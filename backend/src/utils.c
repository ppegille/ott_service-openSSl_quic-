/**
 * @file utils.c
 * @brief Utility functions for HOFLIX
 * @version 3.0
 */

#include "hoflix.h"

/* Windows compatibility for gmtime_r and timegm */
#ifdef _WIN32
static inline struct tm *gmtime_r_compat(const time_t *timep, struct tm *result) {
    return (gmtime_s(result, timep) == 0) ? result : NULL;
}
#define gmtime_r(timep, result) gmtime_r_compat(timep, result)

static inline time_t timegm_compat(struct tm *tm) {
    return _mkgmtime(tm);
}
#define timegm(tm) timegm_compat(tm)
#endif

/**
 * @brief Parse HTTP request from FastCGI environment
 */
int parse_request(Request *request) {
    if (!request) {
        return -1;
    }

    memset(request, 0, sizeof(Request));

    /* Get request method */
    const char *method = getenv("REQUEST_METHOD");
    if (method) {
        strncpy(request->method, method, sizeof(request->method) - 1);
    }

    /* Get request URI */
    const char *uri = getenv("REQUEST_URI");
    if (uri) {
        /* Remove query string from URI */
        const char *query_start = strchr(uri, '?');
        if (query_start) {
            size_t uri_len = query_start - uri;
            strncpy(request->uri, uri, uri_len < MAX_PATH_SIZE ? uri_len : MAX_PATH_SIZE - 1);
        } else {
            strncpy(request->uri, uri, MAX_PATH_SIZE - 1);
        }
    }

    /* Get query string */
    const char *query = getenv("QUERY_STRING");
    if (query) {
        strncpy(request->query_string, query, MAX_BUFFER_SIZE - 1);
    }

    /* Get content type */
    const char *content_type = getenv("CONTENT_TYPE");
    if (content_type) {
        strncpy(request->content_type, content_type, sizeof(request->content_type) - 1);
    }

    /* Get content length - use strtol for safe parsing */
    const char *content_length = getenv("CONTENT_LENGTH");
    if (content_length && content_length[0] != '\0') {
        char *endptr;
        long len = strtol(content_length, &endptr, 10);
        /* Validate: successful parse, non-negative, within reasonable bounds */
        if (*endptr == '\0' && len >= 0 && len < MAX_BUFFER_SIZE) {
            request->content_length = (int)len;
        } else {
            request->content_length = 0;
        }
    }

    /* Read request body */
    if (request->content_length > 0 && request->content_length < MAX_BUFFER_SIZE) {
        size_t read = fread(request->body, 1, request->content_length, stdin);
        request->body[read] = '\0';
    }

    /* Get cookies */
    const char *cookies = getenv("HTTP_COOKIE");
    if (cookies) {
        strncpy(request->cookie, cookies, MAX_BUFFER_SIZE - 1);
    }

    /* Get Authorization header */
    const char *auth = getenv("HTTP_AUTHORIZATION");
    if (auth) {
        strncpy(request->authorization, auth, MAX_BUFFER_SIZE - 1);
    }

    return 0;
}

/**
 * @brief Send HTTP response
 */
void send_response(const Response *response) {
    if (!response) {
        return;
    }

    /* Status line */
    const char *status_text;
    switch (response->status) {
        case HTTP_OK: status_text = "OK"; break;
        case HTTP_CREATED: status_text = "Created"; break;
        case HTTP_NO_CONTENT: status_text = "No Content"; break;
        case HTTP_FOUND: status_text = "Found"; break;
        case HTTP_BAD_REQUEST: status_text = "Bad Request"; break;
        case HTTP_UNAUTHORIZED: status_text = "Unauthorized"; break;
        case HTTP_FORBIDDEN: status_text = "Forbidden"; break;
        case HTTP_NOT_FOUND: status_text = "Not Found"; break;
        case HTTP_METHOD_NOT_ALLOWED: status_text = "Method Not Allowed"; break;
        case HTTP_TOO_MANY_REQUESTS: status_text = "Too Many Requests"; break;
        case HTTP_INTERNAL_ERROR: status_text = "Internal Server Error"; break;
        default: status_text = "Unknown"; break;
    }

    printf("Status: %d %s\r\n", response->status, status_text);

    /* Content-Type header */
    if (response->content_type[0]) {
        printf("Content-Type: %s\r\n", response->content_type);
    }

    /* Custom headers */
    if (response->headers[0]) {
        printf("%s", response->headers);
    }

    /* Content-Length */
    if (response->body && response->body_length > 0) {
        printf("Content-Length: %lu\r\n", (unsigned long)response->body_length);
    }

    /* End of headers */
    printf("\r\n");

    /* Body */
    if (response->body && response->body_length > 0) {
        fwrite(response->body, 1, response->body_length, stdout);
    }

    /* Flush output to ensure FastCGI sends complete response */
    fflush(stdout);
}

/**
 * @brief Create JSON error response
 */
void json_error(Response *response, int status, const char *message) {
    response->status = status;
    strcpy(response->content_type, "application/json");

    cJSON *json = cJSON_CreateObject();
    if (!json) {
        /* Fallback to static error message on allocation failure */
        response->body = strdup("{\"error\":\"Internal server error\"}");
        response->body_length = response->body ? strlen(response->body) : 0;
        return;
    }

    cJSON_AddNumberToObject(json, "status", status);
    cJSON_AddStringToObject(json, "error", message);

    response->body = cJSON_PrintUnformatted(json);
    if (response->body) {
        response->body_length = strlen(response->body);
    } else {
        response->body = strdup("{\"error\":\"Internal server error\"}");
        response->body_length = response->body ? strlen(response->body) : 0;
    }

    cJSON_Delete(json);
}

/**
 * @brief Create JSON success response
 */
void json_success(Response *response, int status, cJSON *data) {
    response->status = status;
    strcpy(response->content_type, "application/json");

    if (data) {
        response->body = cJSON_PrintUnformatted(data);
        if (response->body) {
            response->body_length = strlen(response->body);
        } else {
            /* Fallback on print failure */
            response->body = strdup("{}");
            response->body_length = response->body ? 2 : 0;
        }
        cJSON_Delete(data);
    } else {
        response->body = strdup("{}");
        response->body_length = response->body ? 2 : 0;
    }
}

/**
 * @brief Extract cookie value
 */
int get_cookie(const char *cookies, const char *name, char *value, size_t max_len) {
    if (!cookies || !name || !value) {
        return -1;
    }

    size_t name_len = strlen(name);
    const char *start = cookies;

    while (*start) {
        /* Skip whitespace */
        while (*start == ' ' || *start == ';') start++;
        if (!*start) break;

        /* Check if this is the cookie we're looking for */
        if (strncmp(start, name, name_len) == 0 && start[name_len] == '=') {
            start += name_len + 1;

            /* Find end of value */
            const char *end = start;
            while (*end && *end != ';' && *end != ' ') end++;

            size_t value_len = end - start;
            if (value_len >= max_len) value_len = max_len - 1;

            strncpy(value, start, value_len);
            value[value_len] = '\0';

            return 0;
        }

        /* Skip to next cookie */
        while (*start && *start != ';') start++;
    }

    return -1;
}

/**
 * @brief URL decode string
 *
 * SECURITY FIX for Issue 27: Null byte injection prevention.
 * %00 in URL-encoded input decodes to '\0', which truncates C strings.
 * This could allow bypassing string length checks or cause audit confusion.
 * Example: "admin%00attacker" would decode to "admin\0attacker" and be
 * treated as just "admin" by C string functions.
 *
 * Fix: Skip null bytes during decoding to prevent string truncation attacks.
 */
void url_decode(const char *src, char *dst, size_t dst_len) {
    size_t i = 0, j = 0;

    while (src[i] && j < dst_len - 1) {
        if (src[i] == '%' && src[i + 1] && src[i + 2]) {
            char hex[3] = { src[i + 1], src[i + 2], '\0' };
            char decoded = (char)strtol(hex, NULL, 16);

            /*
             * SECURITY FIX: Skip null bytes to prevent string truncation.
             * An attacker could use %00 to truncate strings and potentially
             * bypass validation checks or cause confusion in logging.
             */
            if (decoded != '\0') {
                dst[j++] = decoded;
            }
            /* If decoded is null byte, we skip it entirely */

            i += 3;
        } else if (src[i] == '+') {
            dst[j++] = ' ';
            i++;
        } else {
            dst[j++] = src[i++];
        }
    }

    dst[j] = '\0';
}

/**
 * @brief Check for directory traversal attack
 */
bool is_path_safe(const char *path) {
    if (!path || path[0] == '\0') {
        return false;
    }

    /* Check for ".." */
    if (strstr(path, "..") != NULL) {
        return false;
    }

    /* Check for encoded ".." */
    if (strstr(path, "%2e%2e") != NULL ||
        strstr(path, "%2E%2E") != NULL ||
        strstr(path, "%252e") != NULL) {
        return false;
    }

    /* Check for absolute paths (Unix) */
    if (path[0] == '/') {
        return false;
    }

    /* Check for Windows absolute paths */
    if (strlen(path) >= 2 && path[1] == ':') {
        return false;
    }

    /* Note: Null byte check via strlen is handled by the caller
     * who should use strnlen with the actual buffer size if needed.
     * The path string itself is already null-terminated by C convention.
     */

    return true;
}

/**
 * @brief Get current time as ISO 8601 string
 */
void get_iso_time(char *buffer, size_t size) {
    if (!buffer || size == 0) {
        return;
    }

    time_t now = time(NULL);
    struct tm tm_buf;
    struct tm *tm = gmtime_r(&now, &tm_buf);

    if (tm) {
        strftime(buffer, size, "%Y-%m-%dT%H:%M:%SZ", tm);
    } else {
        /* Fallback to empty string on failure */
        buffer[0] = '\0';
    }
}

/**
 * @brief Parse ISO 8601 time string
 */
time_t parse_iso_time(const char *str) {
    if (!str) {
        return 0;
    }

    struct tm tm = {0};
    int year, month, day, hour, min, sec;

    /* Try different formats */
    if (sscanf(str, "%d-%d-%dT%d:%d:%d", &year, &month, &day, &hour, &min, &sec) == 6) {
        tm.tm_year = year - 1900;
        tm.tm_mon = month - 1;
        tm.tm_mday = day;
        tm.tm_hour = hour;
        tm.tm_min = min;
        tm.tm_sec = sec;
        return timegm(&tm);
    }

    /* SQLite datetime format */
    if (sscanf(str, "%d-%d-%d %d:%d:%d", &year, &month, &day, &hour, &min, &sec) == 6) {
        tm.tm_year = year - 1900;
        tm.tm_mon = month - 1;
        tm.tm_mday = day;
        tm.tm_hour = hour;
        tm.tm_min = min;
        tm.tm_sec = sec;
        return timegm(&tm);
    }

    return 0;
}
