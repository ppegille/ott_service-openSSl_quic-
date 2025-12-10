/**
 * @file http3_handler.c
 * @brief HOFLIX QUIC/HTTP3 Server - HTTP/3 Request Handler
 * @version 2.0
 *
 * Handles HTTP/3 request parsing, routing, and response generation.
 * Uses OpenSSL 3.2+ QUIC API instead of lsquic.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <limits.h>  /* For INT_MAX */

#ifdef _WIN32
#include <winsock2.h>
#include <io.h>
#include <fcntl.h>
#include <sys/stat.h>
#define open _open
#define close _close
#define read _read
#define lseek _lseeki64
#define O_RDONLY _O_RDONLY
#define O_BINARY _O_BINARY
#define strncasecmp _strnicmp
#else
#include <unistd.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <strings.h>  /* for strncasecmp */
/* Linux doesn't need O_BINARY, define as 0 */
#define O_BINARY 0
#endif

#include <openssl/ssl.h>
#include <openssl/err.h>

#include "quic_server.h"

/* ============================================================================
 * HTTP/3 Response Helpers
 * ============================================================================ */

/**
 * @brief Build and send HTTP/3 response headers
 *
 * For OpenSSL QUIC, we send HTTP/3 headers as formatted text since OpenSSL
 * doesn't have built-in HTTP/3 framing. This is a simplified approach.
 */
static int build_response_headers(stream_ctx_t *stream_ctx, int status,
                                   const char *content_type, int64_t content_length,
                                   int64_t range_start, int64_t range_end, int64_t total_size) {
    if (!stream_ctx || !stream_ctx->stream) {
        return -1;
    }

    /* Build HTTP/1.1-style response for simplicity */
    char header_buf[1024];
    int offset = 0;

    /* Status line */
    const char *status_text = "OK";
    if (status == HTTP3_STATUS_PARTIAL_CONTENT) status_text = "Partial Content";
    else if (status == HTTP3_STATUS_BAD_REQUEST) status_text = "Bad Request";
    else if (status == HTTP3_STATUS_UNAUTHORIZED) status_text = "Unauthorized";
    else if (status == HTTP3_STATUS_NOT_FOUND) status_text = "Not Found";
    else if (status == HTTP3_STATUS_INTERNAL_ERROR) status_text = "Internal Server Error";
    else if (status == HTTP3_STATUS_METHOD_NOT_ALLOWED) status_text = "Method Not Allowed";
    else if (status == HTTP3_STATUS_RANGE_NOT_SATISFIABLE) status_text = "Range Not Satisfiable";

    offset += snprintf(header_buf + offset, sizeof(header_buf) - offset,
                       "HTTP/1.1 %d %s\r\n", status, status_text);

    /* Content-Type */
    if (content_type && content_type[0]) {
        offset += snprintf(header_buf + offset, sizeof(header_buf) - offset,
                           "Content-Type: %s\r\n", content_type);
    }

    /* Content-Length */
    if (content_length >= 0) {
        offset += snprintf(header_buf + offset, sizeof(header_buf) - offset,
                           "Content-Length: %lld\r\n", (long long)content_length);
    }

    /* Content-Range for 206 responses */
    if (status == HTTP3_STATUS_PARTIAL_CONTENT && total_size > 0) {
        offset += snprintf(header_buf + offset, sizeof(header_buf) - offset,
                           "Content-Range: bytes %lld-%lld/%lld\r\n",
                           (long long)range_start, (long long)range_end, (long long)total_size);
    }

    /* Accept-Ranges for video content */
    if ((status == HTTP3_STATUS_OK || status == HTTP3_STATUS_PARTIAL_CONTENT) &&
        content_type && strncmp(content_type, "video/", 6) == 0) {
        offset += snprintf(header_buf + offset, sizeof(header_buf) - offset,
                           "Accept-Ranges: bytes\r\n");
    }

    /* CORS header */
    offset += snprintf(header_buf + offset, sizeof(header_buf) - offset,
                       "Access-Control-Allow-Origin: *\r\n");

    /* End of headers */
    offset += snprintf(header_buf + offset, sizeof(header_buf) - offset, "\r\n");

    /* Send headers via SSL_write */
    int written = SSL_write(stream_ctx->stream, header_buf, offset);
    if (written <= 0) {
        int ssl_err = SSL_get_error(stream_ctx->stream, written);
        quic_log("ERROR", "Failed to send HTTP headers: SSL error %d", ssl_err);
        return -1;
    }

    stream_ctx->headers_sent = true;
    stream_ctx->status_code = status;

    return 0;
}

/* ============================================================================
 * Session Verification Helper
 * ============================================================================ */

/**
 * @brief Verify session from Authorization header
 * @param stream_ctx Stream context containing the request
 * @param user_id Output: User ID if verified
 * @param required If true, return error when no authorization header present
 * @return true if session is valid, false otherwise
 */
static bool verify_request_session(stream_ctx_t *stream_ctx, uint32_t *user_id,
                                    bool required) {
    if (!stream_ctx || !user_id) {
        return false;
    }

    if (!stream_ctx->conn_ctx) {
        quic_log("ERROR", "Session verification failed: no connection context");
        return false;
    }

    /* Check if authorization header is present */
    if (!stream_ctx->request.authorization[0]) {
        if (required) {
            quic_log("DEBUG", "Session verification failed: no authorization header");
        }
        return false;
    }

    /* Extract session ID, stripping "Bearer " prefix if present */
    const char *session_id = stream_ctx->request.authorization;
    if (strncmp(session_id, "Bearer ", 7) == 0) {
        session_id += 7;
    }

    /* Validate session ID is not empty after stripping prefix */
    if (session_id[0] == '\0') {
        quic_log("DEBUG", "Session verification failed: empty session ID");
        return false;
    }

    /* Try database verification first, fall back to API */
    bool verified = quic_db_verify_session(session_id, user_id);
    const char *method = "database";

    if (!verified) {
        verified = verify_session(stream_ctx->conn_ctx->server, session_id, user_id);
        method = "API";
    }

    if (verified) {
        /* Update connection context with verified session info */
        stream_ctx->conn_ctx->user_id = *user_id;
        strncpy(stream_ctx->conn_ctx->session_id, session_id, QUIC_SESSION_ID_LEN);
        stream_ctx->conn_ctx->session_id[QUIC_SESSION_ID_LEN] = '\0';
        stream_ctx->conn_ctx->state = CONN_STATE_AUTHENTICATED;
        quic_log("DEBUG", "Session verified via %s for user %u", method, *user_id);
    }

    return verified;
}

/* ============================================================================
 * Request Handlers
 * ============================================================================ */

/**
 * @brief Handle GET /stream/{id} - Video streaming with Range support
 */
static int handle_stream_request(stream_ctx_t *stream_ctx) {
    if (!stream_ctx->conn_ctx || !stream_ctx->conn_ctx->server) {
        quic_log("ERROR", "Stream request without valid connection context");
        http3_send_error(stream_ctx, HTTP3_STATUS_INTERNAL_ERROR, "Internal server error");
        return -1;
    }

    uint32_t video_id = parse_video_id(stream_ctx->request.path);
    if (video_id == 0) {
        http3_send_error(stream_ctx, HTTP3_STATUS_BAD_REQUEST, "Invalid video ID");
        return -1;
    }

    stream_ctx->video_id = video_id;

    /* Verify session - optional for streaming (allows anonymous viewing) */
    uint32_t user_id = 0;
    verify_request_session(stream_ctx, &user_id, false);

    /* Get video file path */
    char video_path[512];
    if (!get_video_path(stream_ctx->conn_ctx->server, video_id, video_path, sizeof(video_path))) {
        http3_send_error(stream_ctx, HTTP3_STATUS_NOT_FOUND, "Video not found");
        return -1;
    }

    /* Open video file */
    stream_ctx->video_fd = open(video_path, O_RDONLY | O_BINARY);
    if (stream_ctx->video_fd < 0) {
        quic_log("ERROR", "Failed to open video file: %s - %s", video_path, strerror(errno));
        http3_send_error(stream_ctx, HTTP3_STATUS_NOT_FOUND, "Video not found");
        return -1;
    }

    /* Get file size */
#ifdef _WIN32
    struct _stat64 st;
    if (_fstat64(stream_ctx->video_fd, &st) < 0) {
#else
    struct stat st;
    if (fstat(stream_ctx->video_fd, &st) < 0) {
#endif
        quic_log("ERROR", "Failed to stat video file: %s", strerror(errno));
        close(stream_ctx->video_fd);
        stream_ctx->video_fd = -1;
        http3_send_error(stream_ctx, HTTP3_STATUS_INTERNAL_ERROR, "Failed to read video");
        return -1;
    }
    stream_ctx->file_size = st.st_size;

    /* Handle empty files */
    if (stream_ctx->file_size == 0) {
        quic_log("WARN", "Video file is empty: %s", video_path);
        close(stream_ctx->video_fd);
        stream_ctx->video_fd = -1;
        http3_send_error(stream_ctx, HTTP3_STATUS_INTERNAL_ERROR, "Video file is empty");
        return -1;
    }

    /* Handle Range request */
    int64_t range_start = 0;
    int64_t range_end = stream_ctx->file_size - 1;
    int status = HTTP3_STATUS_OK;

    if (stream_ctx->request.has_range) {
        range_start = stream_ctx->request.range_start;
        range_end = stream_ctx->request.range_end;

        /* Validate range */
        if (range_start < 0 || range_start >= stream_ctx->file_size) {
            http3_send_error(stream_ctx, HTTP3_STATUS_RANGE_NOT_SATISFIABLE,
                             "Range start beyond file size");
            close(stream_ctx->video_fd);
            stream_ctx->video_fd = -1;
            return -1;
        }

        if (range_end < 0 || range_end >= stream_ctx->file_size) {
            range_end = stream_ctx->file_size - 1;
        }

        if (range_end < range_start) {
            http3_send_error(stream_ctx, HTTP3_STATUS_RANGE_NOT_SATISFIABLE,
                             "Range end before start");
            close(stream_ctx->video_fd);
            stream_ctx->video_fd = -1;
            return -1;
        }

        status = HTTP3_STATUS_PARTIAL_CONTENT;
    }

    stream_ctx->current_offset = range_start;
    stream_ctx->end_offset = range_end;
    stream_ctx->type = STREAM_TYPE_VIDEO;

    /* Seek to start position */
    if (lseek(stream_ctx->video_fd, range_start, SEEK_SET) < 0) {
        quic_log("ERROR", "Failed to seek video file: %s", strerror(errno));
        close(stream_ctx->video_fd);
        stream_ctx->video_fd = -1;
        http3_send_error(stream_ctx, HTTP3_STATUS_INTERNAL_ERROR, "Failed to read video");
        return -1;
    }

    /* Send response headers */
    int64_t content_length = range_end - range_start + 1;
    if (build_response_headers(stream_ctx, status, "video/mp4", content_length,
                                range_start, range_end, stream_ctx->file_size) < 0) {
        close(stream_ctx->video_fd);
        stream_ctx->video_fd = -1;
        return -1;
    }

    quic_log("INFO", "Streaming video %u: bytes %lld-%lld/%lld",
             video_id, (long long)range_start, (long long)range_end,
             (long long)stream_ctx->file_size);

    /* Start video streaming */
    stream_on_write(stream_ctx);

    return 0;
}

/**
 * @brief Handle POST /progress/{id} - Save watch progress
 */
static int handle_progress_request(stream_ctx_t *stream_ctx,
                                    const unsigned char *body, size_t body_len) {
    uint32_t video_id = parse_video_id(stream_ctx->request.path);
    if (video_id == 0) {
        http3_send_error(stream_ctx, HTTP3_STATUS_BAD_REQUEST, "Invalid video ID");
        return -1;
    }

    /* Verify session - required for saving progress */
    uint32_t user_id = 0;
    if (!verify_request_session(stream_ctx, &user_id, true)) {
        if (!stream_ctx->request.authorization[0]) {
            http3_send_error(stream_ctx, HTTP3_STATUS_UNAUTHORIZED, "Authorization required");
        } else {
            http3_send_error(stream_ctx, HTTP3_STATUS_UNAUTHORIZED, "Invalid session");
        }
        return -1;
    }

    /* Verify video exists */
    if (!quic_db_video_exists(video_id)) {
        http3_send_error(stream_ctx, HTTP3_STATUS_NOT_FOUND, "Video not found");
        return -1;
    }

    int video_duration = quic_db_get_video_duration(video_id);

    /* Parse JSON body */
    if (!body || body_len == 0) {
        http3_send_error(stream_ctx, HTTP3_STATUS_BAD_REQUEST, "Missing request body");
        return -1;
    }

    const size_t MAX_PROGRESS_BODY_SIZE = 1024;
    if (body_len > MAX_PROGRESS_BODY_SIZE) {
        quic_log("WARN", "Progress request body too large: %zu bytes", body_len);
        http3_send_error(stream_ctx, HTTP3_STATUS_BAD_REQUEST, "Request body too large");
        return -1;
    }

    /* Create null-terminated copy */
    char *body_str = (char *)malloc(body_len + 1);
    if (!body_str) {
        http3_send_error(stream_ctx, HTTP3_STATUS_INTERNAL_ERROR, "Memory allocation failed");
        return -1;
    }
    memcpy(body_str, body, body_len);
    body_str[body_len] = '\0';

    /* Parse position field */
    const char *pos_str = strstr(body_str, "\"position\"");
    if (!pos_str) {
        free(body_str);
        http3_send_error(stream_ctx, HTTP3_STATUS_BAD_REQUEST, "Missing position field");
        return -1;
    }

    pos_str = strchr(pos_str, ':');
    if (!pos_str) {
        free(body_str);
        http3_send_error(stream_ctx, HTTP3_STATUS_BAD_REQUEST, "Invalid JSON format");
        return -1;
    }
    pos_str++;

    /* Skip whitespace */
    while (*pos_str == ' ' || *pos_str == '\t' ||
           *pos_str == '\n' || *pos_str == '\r') {
        pos_str++;
    }

    /* Parse position value */
    char *endptr = NULL;
    errno = 0;
    long position = strtol(pos_str, &endptr, 10);

    if (endptr == pos_str || errno == ERANGE) {
        free(body_str);
        http3_send_error(stream_ctx, HTTP3_STATUS_BAD_REQUEST, "Invalid position value");
        return -1;
    }

    free(body_str);

    /* Clamp position */
    if (position < 0) {
        position = 0;
    } else if (position > INT_MAX) {
        position = INT_MAX;
    }

    if (video_duration > 0 && position > video_duration) {
        position = video_duration;
    }

    /* Save watch position */
    if (quic_db_save_watch_position(user_id, video_id, (int)position) < 0) {
        quic_log("ERROR", "Failed to save watch position for user %u video %u",
                 user_id, video_id);
        http3_send_error(stream_ctx, HTTP3_STATUS_INTERNAL_ERROR, "Failed to save progress");
        return -1;
    }

    quic_log("INFO", "Saved progress: user=%u video=%u position=%ld",
             user_id, video_id, position);

    /* Send success response */
    const char *response = "{\"success\": true}";
    build_response_headers(stream_ctx, HTTP3_STATUS_OK, "application/json",
                           strlen(response), 0, 0, 0);

    SSL_write(stream_ctx->stream, response, strlen(response));

    return 0;
}

/**
 * @brief Handle GET /health - Health check endpoint
 */
static int handle_health_request(stream_ctx_t *stream_ctx) {
    const char *response = "{\"status\": \"ok\", \"server\": \"HOFLIX QUIC (OpenSSL)\"}";

    build_response_headers(stream_ctx, HTTP3_STATUS_OK, "application/json",
                           strlen(response), 0, 0, 0);

    SSL_write(stream_ctx->stream, response, strlen(response));

    return 0;
}

/* ============================================================================
 * Public API Functions
 * ============================================================================ */

/**
 * @brief Parse HTTP/3 headers from stream
 *
 * NOTE: OpenSSL provides QUIC transport only, not HTTP/3 framing.
 * This implementation parses HTTP/1.1-style requests for simplicity.
 * A full HTTP/3 implementation would require QPACK header compression
 * and HTTP/3 frame parsing, which is complex.
 *
 * Expected format (HTTP/1.1 style):
 *   GET /path HTTP/1.1\r\n
 *   Host: example.com\r\n
 *   Authorization: Bearer token\r\n
 *   Range: bytes=0-1024\r\n
 *   \r\n
 */
int http3_parse_headers(stream_ctx_t *stream_ctx, const unsigned char *data, size_t len) {
    if (!stream_ctx || !data || len == 0) {
        return -1;
    }

    /* Check for end of headers (\r\n\r\n) */
    const char *header_end = NULL;
    for (size_t i = 0; i + 3 < len; i++) {
        if (data[i] == '\r' && data[i+1] == '\n' &&
            data[i+2] == '\r' && data[i+3] == '\n') {
            header_end = (const char *)&data[i];
            break;
        }
    }

    if (!header_end) {
        /* Headers not complete yet */
        return -1;
    }

    /* Parse request line: METHOD PATH HTTP/VERSION */
    const char *line_start = (const char *)data;
    const char *line_end = strstr(line_start, "\r\n");
    if (!line_end) {
        quic_log("ERROR", "Invalid HTTP request: no request line");
        return -1;
    }

    /* Extract method */
    const char *method_end = strchr(line_start, ' ');
    if (!method_end || method_end > line_end) {
        quic_log("ERROR", "Invalid HTTP request: no method");
        return -1;
    }
    size_t method_len = method_end - line_start;
    if (method_len >= sizeof(stream_ctx->request.method)) {
        method_len = sizeof(stream_ctx->request.method) - 1;
    }
    memcpy(stream_ctx->request.method, line_start, method_len);
    stream_ctx->request.method[method_len] = '\0';

    /* Extract path */
    const char *path_start = method_end + 1;
    const char *path_end = strchr(path_start, ' ');
    if (!path_end || path_end > line_end) {
        path_end = line_end;
    }
    size_t path_len = path_end - path_start;
    if (path_len >= sizeof(stream_ctx->request.path)) {
        path_len = sizeof(stream_ctx->request.path) - 1;
    }
    memcpy(stream_ctx->request.path, path_start, path_len);
    stream_ctx->request.path[path_len] = '\0';

    /* Parse headers */
    line_start = line_end + 2;  /* Skip \r\n */
    while (line_start < header_end) {
        line_end = strstr(line_start, "\r\n");
        if (!line_end) break;

        /* Parse header: Name: Value */
        const char *colon = strchr(line_start, ':');
        if (colon && colon < line_end) {
            size_t name_len = colon - line_start;
            const char *value_start = colon + 1;
            while (*value_start == ' ' && value_start < line_end) {
                value_start++;
            }
            size_t value_len = line_end - value_start;

            /* Check for known headers */
            if (name_len == 13 && strncasecmp(line_start, "Authorization", 13) == 0) {
                if (value_len >= sizeof(stream_ctx->request.authorization)) {
                    value_len = sizeof(stream_ctx->request.authorization) - 1;
                }
                memcpy(stream_ctx->request.authorization, value_start, value_len);
                stream_ctx->request.authorization[value_len] = '\0';
            }
            else if (name_len == 5 && strncasecmp(line_start, "Range", 5) == 0) {
                /* Parse Range header: bytes=START-END */
                char range_buf[128];
                if (value_len >= sizeof(range_buf)) {
                    value_len = sizeof(range_buf) - 1;
                }
                memcpy(range_buf, value_start, value_len);
                range_buf[value_len] = '\0';

                if (parse_range_header(range_buf,
                                       &stream_ctx->request.range_start,
                                       &stream_ctx->request.range_end)) {
                    stream_ctx->request.has_range = true;
                }
            }
        }

        line_start = line_end + 2;
    }

    quic_log("DEBUG", "Parsed request: %s %s (auth: %s, range: %s)",
             stream_ctx->request.method,
             stream_ctx->request.path,
             stream_ctx->request.authorization[0] ? "yes" : "no",
             stream_ctx->request.has_range ? "yes" : "no");

    stream_ctx->headers_complete = true;
    return 0;
}

/**
 * @brief Handle HTTP/3 GET request
 */
int http3_handle_get(stream_ctx_t *stream_ctx) {
    if (!stream_ctx || !stream_ctx->headers_complete) {
        return -1;
    }

    const char *path = stream_ctx->request.path;

    quic_log("DEBUG", "Handling GET %s", path);

    /* Route request */
    if (strncmp(path, "/stream/", 8) == 0) {
        return handle_stream_request(stream_ctx);
    }
    else if (strcmp(path, "/health") == 0 || strcmp(path, "/") == 0) {
        return handle_health_request(stream_ctx);
    }
    else {
        http3_send_error(stream_ctx, HTTP3_STATUS_NOT_FOUND, "Not found");
        return -1;
    }
}

/**
 * @brief Handle HTTP/3 POST request
 */
int http3_handle_post(stream_ctx_t *stream_ctx, const unsigned char *body, size_t body_len) {
    if (!stream_ctx || !stream_ctx->headers_complete) {
        return -1;
    }

    const char *path = stream_ctx->request.path;

    quic_log("DEBUG", "Handling POST %s", path);

    /* Route request */
    if (strncmp(path, "/progress/", 10) == 0) {
        return handle_progress_request(stream_ctx, body, body_len);
    }
    else {
        http3_send_error(stream_ctx, HTTP3_STATUS_NOT_FOUND, "Not found");
        return -1;
    }
}

/**
 * @brief Send HTTP/3 response headers
 */
int http3_send_headers(stream_ctx_t *stream_ctx, int status,
                       const char *content_type, int64_t content_length) {
    return build_response_headers(stream_ctx, status, content_type, content_length,
                                   0, 0, 0);
}

/**
 * @brief Escape a string for safe JSON output
 */
static size_t json_escape_string(const char *input, char *output, size_t output_size) {
    size_t out_pos = 0;

    if (!input || !output || output_size == 0) {
        return 0;
    }

    for (size_t i = 0; input[i] != '\0' && out_pos < output_size - 1; i++) {
        char c = input[i];
        const char *escaped = NULL;

        switch (c) {
            case '"':  escaped = "\\\""; break;
            case '\\': escaped = "\\\\"; break;
            case '\b': escaped = "\\b";  break;
            case '\f': escaped = "\\f";  break;
            case '\n': escaped = "\\n";  break;
            case '\r': escaped = "\\r";  break;
            case '\t': escaped = "\\t";  break;
            default:
                if ((unsigned char)c < 0x20) {
                    if (out_pos + 6 < output_size) {
                        out_pos += snprintf(output + out_pos, output_size - out_pos,
                                            "\\u%04x", (unsigned char)c);
                    }
                    continue;
                }
                output[out_pos++] = c;
                continue;
        }

        size_t esc_len = strlen(escaped);
        if (out_pos + esc_len < output_size) {
            memcpy(output + out_pos, escaped, esc_len);
            out_pos += esc_len;
        } else {
            break;
        }
    }

    output[out_pos] = '\0';
    return out_pos;
}

/**
 * @brief Send HTTP/3 error response
 */
void http3_send_error(stream_ctx_t *stream_ctx, int status, const char *message) {
    if (!stream_ctx) {
        return;
    }

    if (!stream_ctx->stream) {
        quic_log("ERROR", "Cannot send error response: stream is NULL (status=%d, msg=%s)",
                 status, message ? message : "unknown");
        return;
    }

    /* Escape the error message */
    char escaped_msg[128];
    json_escape_string(message ? message : "Unknown error", escaped_msg, sizeof(escaped_msg));

    char body[256];
    int body_len = snprintf(body, sizeof(body),
                            "{\"error\": \"%s\", \"status\": %d}",
                            escaped_msg, status);
    if (body_len < 0 || (size_t)body_len >= sizeof(body)) {
        body_len = snprintf(body, sizeof(body), "{\"error\": \"Internal error\"}");
    }

    if (!stream_ctx->headers_sent) {
        build_response_headers(stream_ctx, status, "application/json",
                               body_len, 0, 0, 0);
    }

    SSL_write(stream_ctx->stream, body, body_len);

    quic_log("WARN", "Sent error response: %d %s", status, message);
}
