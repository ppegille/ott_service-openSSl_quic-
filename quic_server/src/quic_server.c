/**
 * @file quic_server.c
 * @brief HOFLIX QUIC/HTTP3 Server - OpenSSL 3.5+ QUIC Engine Management
 * @version 3.0
 *
 * Handles OpenSSL 3.5+ QUIC server initialization, connection management,
 * and packet processing using the native OpenSSL QUIC Server API.
 *
 * IMPORTANT: OpenSSL 3.5+ is REQUIRED for QUIC server functionality.
 * OpenSSL 3.2-3.4 only support QUIC client, not server.
 *
 * Key API functions (OpenSSL 3.5+):
 *   - SSL_CTX_new(OSSL_QUIC_server_method()) - Create QUIC server context
 *   - SSL_new_listener() - Create QUIC listener
 *   - SSL_listen() - Start listening for connections
 *   - SSL_accept_connection() - Accept incoming QUIC connection
 *   - SSL_accept_stream() - Accept incoming stream on connection
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#define strncasecmp _strnicmp
#else
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <strings.h>  /* for strncasecmp */
#include <fcntl.h>
#endif

#include <openssl/ssl.h>
#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/x509.h>
#include <openssl/bio.h>
#include <openssl/quic.h>  /* OpenSSL 3.5+ QUIC API */

#include "quic_server.h"

/* ============================================================================
 * SSL/TLS Context Management for OpenSSL QUIC
 * ============================================================================ */

/**
 * @brief ALPN selection callback for HTTP/3
 *
 * This callback is called during TLS handshake to select the application
 * protocol. For HTTP/3 over QUIC, we must advertise "h3".
 */
static int alpn_select_cb(SSL *ssl, const unsigned char **out, unsigned char *outlen,
                          const unsigned char *in, unsigned int inlen, void *arg) {
    (void)ssl;
    (void)arg;

    /* Search for "h3" in client's offered protocols */
    const unsigned char *p = in;
    const unsigned char *end = in + inlen;

    while (p < end) {
        unsigned char len = *p++;
        if (p + len > end) {
            break;
        }

        /* Check for "h3" (length 2, then 'h', '3') */
        if (len == 2 && p[0] == 'h' && p[1] == '3') {
            *out = p;
            *outlen = len;
            return SSL_TLSEXT_ERR_OK;
        }
        p += len;
    }

    /* h3 not found in client's offered protocols */
    quic_log("WARN", "Client did not offer h3 ALPN protocol");
    return SSL_TLSEXT_ERR_NOACK;
}

/**
 * @brief Create SSL context for QUIC server
 *
 * Uses OSSL_QUIC_server_method() for OpenSSL 3.5+ QUIC server support.
 * NOTE: This function requires OpenSSL 3.5 or later.
 */
static SSL_CTX *create_ssl_ctx(const char *cert_path, const char *key_path) {
    SSL_CTX *ssl_ctx;

    /*
     * Create SSL context using QUIC server method
     * OSSL_QUIC_server_method() is only available in OpenSSL 3.5+
     */
    ssl_ctx = SSL_CTX_new(OSSL_QUIC_server_method());
    if (!ssl_ctx) {
        quic_log("ERROR", "Failed to create QUIC SSL context: %s", quic_ssl_error_string());
        quic_log("ERROR", "Make sure OpenSSL 3.5+ is installed (QUIC server requires 3.5+)");
        return NULL;
    }

    /* Load certificate chain */
    if (SSL_CTX_use_certificate_chain_file(ssl_ctx, cert_path) <= 0) {
        quic_log("ERROR", "Failed to load certificate: %s - %s", cert_path, quic_ssl_error_string());
        SSL_CTX_free(ssl_ctx);
        return NULL;
    }

    /* Load private key */
    if (SSL_CTX_use_PrivateKey_file(ssl_ctx, key_path, SSL_FILETYPE_PEM) <= 0) {
        quic_log("ERROR", "Failed to load private key: %s - %s", key_path, quic_ssl_error_string());
        SSL_CTX_free(ssl_ctx);
        return NULL;
    }

    /* Verify private key matches certificate */
    if (!SSL_CTX_check_private_key(ssl_ctx)) {
        quic_log("ERROR", "Private key does not match certificate");
        SSL_CTX_free(ssl_ctx);
        return NULL;
    }

    /* Set ALPN selection callback for HTTP/3 negotiation */
    SSL_CTX_set_alpn_select_cb(ssl_ctx, alpn_select_cb, NULL);

    quic_log("INFO", "QUIC SSL context created successfully (OpenSSL 3.5+ QUIC Server)");
    return ssl_ctx;
}

/* ============================================================================
 * OpenSSL QUIC Engine Functions
 * ============================================================================ */

/**
 * @brief Initialize OpenSSL 3.5+ QUIC engine
 *
 * Sets up the SSL context, creates a UDP socket, and creates the QUIC listener.
 * Uses the new OpenSSL 3.5+ QUIC server API:
 *   - SSL_new_listener() to create a QUIC listener
 *   - SSL_set_fd() to associate UDP socket
 *   - SSL_listen() to start accepting connections
 */
int quic_engine_init(server_ctx_t *server) {
    if (!server) {
        return -1;
    }

    /* Create SSL context for QUIC server */
    server->ssl_ctx = create_ssl_ctx(server->config.cert_path, server->config.key_path);
    if (!server->ssl_ctx) {
        quic_log("ERROR", "Failed to create QUIC SSL context");
        return -1;
    }

    /* Create UDP socket */
    server->sock_fd = (socket_t)BIO_socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP, 0);
    if (server->sock_fd == INVALID_SOCKET_VAL) {
        quic_log("ERROR", "Failed to create UDP socket: %s", strerror(errno));
        SSL_CTX_free(server->ssl_ctx);
        server->ssl_ctx = NULL;
        return -1;
    }

    /* Set socket options */
    int opt = 1;
#ifdef _WIN32
    setsockopt(server->sock_fd, SOL_SOCKET, SO_REUSEADDR, (const char *)&opt, sizeof(opt));
#else
    setsockopt(server->sock_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
#endif

    /* Bind socket */
    memset(&server->local_addr, 0, sizeof(server->local_addr));
    server->local_addr.sin_family = AF_INET;
    server->local_addr.sin_addr.s_addr = INADDR_ANY;
    server->local_addr.sin_port = htons(server->config.port);

    if (bind(server->sock_fd, (struct sockaddr *)&server->local_addr,
             sizeof(server->local_addr)) < 0) {
        quic_log("ERROR", "Failed to bind UDP socket to port %u: %s",
                 server->config.port, strerror(errno));
        BIO_closesocket(server->sock_fd);
        server->sock_fd = INVALID_SOCKET_VAL;
        SSL_CTX_free(server->ssl_ctx);
        server->ssl_ctx = NULL;
        return -1;
    }

    /*
     * Create QUIC listener (OpenSSL 3.5+)
     * SSL_new_listener() creates a QUIC Listener State Object (QLSO)
     */
    server->listener = SSL_new_listener(server->ssl_ctx, 0);
    if (!server->listener) {
        quic_log("ERROR", "Failed to create QUIC listener: %s", quic_ssl_error_string());
        BIO_closesocket(server->sock_fd);
        server->sock_fd = INVALID_SOCKET_VAL;
        SSL_CTX_free(server->ssl_ctx);
        server->ssl_ctx = NULL;
        return -1;
    }

    /* Associate UDP socket with the listener */
    if (!SSL_set_fd(server->listener, (int)server->sock_fd)) {
        quic_log("ERROR", "Failed to set listener socket: %s", quic_ssl_error_string());
        SSL_free(server->listener);
        server->listener = NULL;
        BIO_closesocket(server->sock_fd);
        server->sock_fd = INVALID_SOCKET_VAL;
        SSL_CTX_free(server->ssl_ctx);
        server->ssl_ctx = NULL;
        return -1;
    }

    /* Start listening for QUIC connections */
    if (!SSL_listen(server->listener)) {
        quic_log("ERROR", "Failed to start QUIC listener: %s", quic_ssl_error_string());
        SSL_free(server->listener);
        server->listener = NULL;
        BIO_closesocket(server->sock_fd);
        server->sock_fd = INVALID_SOCKET_VAL;
        SSL_CTX_free(server->ssl_ctx);
        server->ssl_ctx = NULL;
        return -1;
    }

    /* Set non-blocking mode for the listener */
    if (!SSL_set_blocking_mode(server->listener, 0)) {
        quic_log("WARN", "Failed to set non-blocking mode on listener");
        /* Continue anyway - blocking mode will work but may affect performance */
    }

    /* BIO is managed by SSL_set_fd, set to NULL */
    server->dgram_bio = NULL;

    quic_log("INFO", "OpenSSL 3.5+ QUIC server initialized on port %u", server->config.port);
    return 0;
}

/**
 * @brief Accept new QUIC connection (OpenSSL 3.5+)
 *
 * Uses SSL_accept_connection() to accept incoming QUIC connections.
 * This is the OpenSSL 3.5+ way of accepting QUIC connections.
 */
conn_ctx_t *quic_accept_connection(server_ctx_t *server) {
    if (!server || !server->listener) {
        return NULL;
    }

    /*
     * Accept a QUIC connection using OpenSSL 3.5+ API
     * SSL_accept_connection() returns a new QUIC Connection State Object (QCSO)
     * This is similar to accept() for TCP sockets
     */
    SSL *conn_ssl = SSL_accept_connection(server->listener, 0);
    if (!conn_ssl) {
        /* No pending connection or would block in non-blocking mode */
        int ssl_err = SSL_get_error(server->listener, 0);
        if (ssl_err != SSL_ERROR_WANT_READ && ssl_err != SSL_ERROR_WANT_WRITE) {
            /* Real error occurred */
            unsigned long err = ERR_peek_error();
            if (err != 0) {
                quic_log("DEBUG", "SSL_accept_connection error: %s", quic_ssl_error_string());
            }
        }
        return NULL;
    }

    /* Set non-blocking mode on the connection */
    if (!SSL_set_blocking_mode(conn_ssl, 0)) {
        quic_log("WARN", "Failed to set non-blocking mode on connection");
    }

    /* Create connection context */
    conn_ctx_t *conn_ctx = (conn_ctx_t *)calloc(1, sizeof(conn_ctx_t));
    if (!conn_ctx) {
        quic_log("ERROR", "Failed to allocate connection context");
        SSL_free(conn_ssl);
        return NULL;
    }

    conn_ctx->server = server;
    conn_ctx->ssl = conn_ssl;
    conn_ctx->state = CONN_STATE_AUTHENTICATED;  /* Handshake already done by SSL_accept_connection */
    conn_ctx->user_id = 0;
    conn_ctx->created_at = time(NULL);
    conn_ctx->last_activity = conn_ctx->created_at;

    quic_log("INFO", "New QUIC connection accepted (OpenSSL 3.5+)");
    return conn_ctx;
}

/**
 * @brief Process QUIC events (OpenSSL 3.5+)
 *
 * In OpenSSL 3.5+, QUIC events are handled automatically by the SSL layer.
 * This function processes timers and pending I/O.
 */
void quic_process_events(server_ctx_t *server) {
    if (!server || !server->listener) {
        return;
    }

    /*
     * OpenSSL 3.5+ handles QUIC packet processing internally.
     * We just need to call SSL_handle_events() to process any pending events.
     *
     * For non-blocking mode, this handles:
     * - Incoming packets
     * - Timer events
     * - Connection state updates
     */
    SSL_handle_events(server->listener);
}

/**
 * @brief Process single connection (OpenSSL 3.5+)
 *
 * Handles stream acceptance and data transfer for a QUIC connection.
 * Uses SSL_accept_stream() to handle incoming streams.
 */
void quic_process_connection(conn_ctx_t *conn_ctx) {
    if (!conn_ctx || !conn_ctx->ssl) {
        return;
    }

    /* Update last activity time */
    conn_ctx->last_activity = time(NULL);

    /* Process any pending events on this connection */
    SSL_handle_events(conn_ctx->ssl);

    /*
     * Accept incoming streams on this connection (OpenSSL 3.5+)
     * SSL_accept_stream() returns a new QUIC Stream State Object (QSSO)
     */
    SSL *stream = SSL_accept_stream(conn_ctx->ssl, SSL_ACCEPT_STREAM_NO_BLOCK);
    if (stream) {
        quic_log("DEBUG", "Accepted new stream on connection");

        /* Create stream context and process */
        stream_ctx_t *stream_ctx = stream_ctx_create(conn_ctx, stream);
        if (stream_ctx) {
            /* Set non-blocking mode on stream */
            SSL_set_blocking_mode(stream, 0);

            /* Process the stream (read request, handle it) */
            stream_on_read(stream_ctx);

            /* If video streaming started, the stream stays open */
            /* Otherwise, clean up after response is sent */
            if (stream_ctx->type != STREAM_TYPE_VIDEO || stream_ctx->video_fd < 0) {
                stream_ctx_destroy(stream_ctx);
                SSL_free(stream);
            }
        } else {
            SSL_free(stream);
        }
    }
}

/**
 * @brief Cleanup OpenSSL 3.5+ QUIC engine
 */
void quic_engine_cleanup(server_ctx_t *server) {
    if (!server) {
        return;
    }

    /* Free the QUIC listener */
    if (server->listener) {
        SSL_free(server->listener);
        server->listener = NULL;
    }

    /* BIO is managed by SSL_set_fd, don't free separately */
    server->dgram_bio = NULL;

    /* Close the UDP socket */
    if (server->sock_fd != INVALID_SOCKET_VAL) {
        BIO_closesocket(server->sock_fd);
        server->sock_fd = INVALID_SOCKET_VAL;
    }

    /* Free the SSL context */
    if (server->ssl_ctx) {
        SSL_CTX_free(server->ssl_ctx);
        server->ssl_ctx = NULL;
    }

    quic_log("INFO", "OpenSSL 3.5+ QUIC engine cleaned up");
}

/* ============================================================================
 * Utility Functions
 * ============================================================================ */

/**
 * @brief Get OpenSSL error string (thread-safe version)
 *
 * Uses thread-local storage to avoid race conditions in multi-threaded server.
 */
const char *quic_ssl_error_string(void) {
#ifdef _WIN32
    static __declspec(thread) char buf[256];
#else
    static __thread char buf[256];
#endif
    unsigned long err = ERR_get_error();
    if (err == 0) {
        return "No error";
    }
    ERR_error_string_n(err, buf, sizeof(buf));
    return buf;
}

/**
 * @brief Parse video ID from path
 */
uint32_t parse_video_id(const char *path) {
    if (!path) {
        return 0;
    }

    /* Expected formats: /stream/123, /progress/123 */
    const char *id_start = strrchr(path, '/');
    if (!id_start || id_start[1] == '\0') {
        return 0;
    }

    id_start++;  /* Skip the '/' */

    char *endptr;
    unsigned long id = strtoul(id_start, &endptr, 10);

    /* Validate parsing was successful and ID is reasonable */
    if (*endptr != '\0' && *endptr != '?' && *endptr != '#') {
        return 0;
    }
    if (id == 0 || id > UINT32_MAX) {
        return 0;
    }

    return (uint32_t)id;
}

/**
 * @brief Parse Range header
 *
 * Handles HTTP Range header parsing with overflow protection.
 */
bool parse_range_header(const char *range_header, int64_t *start, int64_t *end) {
    if (!range_header || !start || !end) {
        return false;
    }

    *start = 0;
    *end = -1;  /* -1 means "to end of file" */

    /* Expected format: bytes=START-END or bytes=START- */
    if (strncmp(range_header, "bytes=", 6) != 0) {
        return false;
    }

    const char *range_spec = range_header + 6;

    /* Parse start - check for overflow via errno */
    char *endptr;
    errno = 0;  /* Reset errno before strtoll */
    *start = strtoll(range_spec, &endptr, 10);
    if (errno == ERANGE || *start < 0) {
        quic_log("WARN", "Range header start value overflow or negative");
        return false;
    }

    /* Check for '-' */
    if (*endptr != '-') {
        return false;
    }

    /* Parse end if present - check for overflow via errno */
    if (endptr[1] != '\0') {
        errno = 0;  /* Reset errno before strtoll */
        *end = strtoll(endptr + 1, &endptr, 10);
        if (errno == ERANGE || *end < 0 || *end < *start) {
            quic_log("WARN", "Range header end value overflow, negative, or invalid");
            return false;
        }
    }

    return true;
}

/**
 * @brief Get video file path from video ID
 *
 * Queries the database for the video filename, falling back to
 * {video_id}.mp4 convention if database lookup fails.
 */
bool get_video_path(server_ctx_t *server, uint32_t video_id,
                    char *path_buf, size_t path_buf_size) {
    if (!server || !path_buf || path_buf_size == 0) {
        return false;
    }

    /* Query database for actual filename */
    char filename[256];
    if (quic_db_get_video_filename(video_id, filename, sizeof(filename)) == 0) {
        /* Database lookup succeeded - use the actual filename */
        int written = snprintf(path_buf, path_buf_size, "%s/%s",
                               server->config.video_dir, filename);

        if (written < 0 || (size_t)written >= path_buf_size) {
            quic_log("ERROR", "Video path buffer too small");
            return false;
        }

        quic_log("DEBUG", "Video %u mapped to file: %s", video_id, path_buf);
        return true;
    }

    /* Fallback: try {video_id}.mp4 for backwards compatibility */
    int written = snprintf(path_buf, path_buf_size, "%s/%u.mp4",
                           server->config.video_dir, video_id);

    if (written < 0 || (size_t)written >= path_buf_size) {
        return false;
    }

    quic_log("DEBUG", "Video %u using fallback path: %s", video_id, path_buf);
    return true;
}
