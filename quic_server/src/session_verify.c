/**
 * @file session_verify.c
 * @brief HOFLIX QUIC/HTTP3 Server - Session Verification
 * @version 1.0
 *
 * Verifies user sessions by calling the backend FastCGI API.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
#else
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>  /* for getaddrinfo, gai_strerror */
#endif

#include <openssl/ssl.h>
#include <openssl/err.h>

#include "quic_server.h"

/* Response buffer size */
#define VERIFY_RESPONSE_SIZE 4096

/**
 * @brief Parse JSON response for user_id
 *
 * Expected format: {"valid": true, "user_id": 123, "username": "..."}
 *
 * FIX for Issue 25: Added errno checking for strtoul overflow detection.
 * FIX for Issue 26: Handle all JSON whitespace characters (space, tab, newline, CR).
 */
static bool parse_verify_response(const char *response, uint32_t *user_id) {
    if (!response || !user_id) {
        return false;
    }

    /* Check for "valid": true */
    const char *valid_str = strstr(response, "\"valid\"");
    if (!valid_str) {
        return false;
    }

    /* Find the value after colon */
    const char *value_start = strchr(valid_str, ':');
    if (!value_start) {
        return false;
    }
    value_start++;

    /*
     * FIX for Issue 26: Skip all JSON whitespace characters.
     * JSON spec defines whitespace as: space (0x20), tab (0x09),
     * newline (0x0A), and carriage return (0x0D).
     */
    while (*value_start == ' ' || *value_start == '\t' ||
           *value_start == '\n' || *value_start == '\r') {
        value_start++;
    }

    /* Check for true */
    if (strncmp(value_start, "true", 4) != 0) {
        return false;
    }

    /* Find user_id */
    const char *user_id_str = strstr(response, "\"user_id\"");
    if (!user_id_str) {
        return false;
    }

    value_start = strchr(user_id_str, ':');
    if (!value_start) {
        return false;
    }
    value_start++;

    /* Skip all JSON whitespace (same fix as above) */
    while (*value_start == ' ' || *value_start == '\t' ||
           *value_start == '\n' || *value_start == '\r') {
        value_start++;
    }

    /*
     * FIX for Issue 25: Proper strtoul error checking.
     * strtoul returns ULONG_MAX and sets errno to ERANGE on overflow.
     * We also check endptr to ensure digits were actually parsed.
     */
    char *endptr;
    errno = 0;  /* Reset errno before call */
    unsigned long id = strtoul(value_start, &endptr, 10);

    /* Check for parsing errors */
    if (endptr == value_start || errno == ERANGE) {
        /* No digits parsed or overflow */
        return false;
    }

    /* Validate range */
    if (id == 0 || id > UINT32_MAX) {
        return false;
    }

    *user_id = (uint32_t)id;
    return true;
}

/**
 * @brief Check if host is localhost
 *
 * Returns true for "localhost", "127.0.0.1", "::1", or any "127.x.x.x" address.
 */
static bool is_localhost(const char *host) {
    if (!host) return false;

    /* Check common localhost names */
    if (strcmp(host, "localhost") == 0) return true;
    if (strcmp(host, "127.0.0.1") == 0) return true;
    if (strcmp(host, "::1") == 0) return true;

    /* Check 127.x.x.x range */
    if (strncmp(host, "127.", 4) == 0) return true;

    return false;
}

/**
 * @brief Create HTTPS connection to backend
 *
 * Uses getaddrinfo() instead of deprecated gethostbyname() for:
 * - Thread safety (gethostbyname uses static internal buffer)
 * - IPv6 support
 * - Better error handling
 *
 * SECURITY FIX: SSL certificate verification is only skipped for localhost
 * connections. Remote connections require valid certificates.
 */
static SSL *create_https_connection(const char *host, uint16_t port, int *sock_out) {
    struct addrinfo hints, *result, *rp;
    int sock = -1;
    SSL_CTX *ctx;
    SSL *ssl;
    char port_str[8];
    int err;

    /* Convert port to string for getaddrinfo */
    snprintf(port_str, sizeof(port_str), "%u", port);

    /* Set up hints for getaddrinfo */
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;      /* IPv4 for now */
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;

    /* Resolve hostname - thread-safe unlike gethostbyname */
    err = getaddrinfo(host, port_str, &hints, &result);
    if (err != 0) {
        quic_log("ERROR", "Failed to resolve host %s: %s", host, gai_strerror(err));
        return NULL;
    }

    /* Try each address until we successfully connect */
    for (rp = result; rp != NULL; rp = rp->ai_next) {
        sock = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        if (sock < 0) {
            continue;
        }

        if (connect(sock, rp->ai_addr, (int)rp->ai_addrlen) == 0) {
            break;  /* Success */
        }

#ifdef _WIN32
        closesocket(sock);
#else
        close(sock);
#endif
        sock = -1;
    }

    freeaddrinfo(result);

    if (sock < 0) {
        quic_log("ERROR", "Failed to connect to %s:%u: %s", host, port, strerror(errno));
        return NULL;
    }

    /* Create SSL context */
    ctx = SSL_CTX_new(TLS_client_method());
    if (!ctx) {
        quic_log("ERROR", "Failed to create SSL context");
#ifdef _WIN32
        closesocket(sock);
#else
        close(sock);
#endif
        return NULL;
    }

    /*
     * SECURITY FIX: Only skip certificate verification for localhost.
     * Remote connections should verify server certificates to prevent MITM attacks.
     * In production, you should also call SSL_CTX_load_verify_locations() for
     * non-localhost connections to specify trusted CA certificates.
     */
    if (is_localhost(host)) {
        SSL_CTX_set_verify(ctx, SSL_VERIFY_NONE, NULL);
        quic_log("DEBUG", "Skipping SSL verification for localhost connection");
    } else {
        /* For non-localhost, enable peer verification */
        SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL);
        /* Load default CA certificates */
        if (SSL_CTX_set_default_verify_paths(ctx) != 1) {
            quic_log("WARN", "Failed to load default CA certificates, continuing anyway");
        }
    }

    /* Create SSL connection */
    ssl = SSL_new(ctx);
    if (!ssl) {
        quic_log("ERROR", "Failed to create SSL object");
        SSL_CTX_free(ctx);
#ifdef _WIN32
        closesocket(sock);
#else
        close(sock);
#endif
        return NULL;
    }

    SSL_set_fd(ssl, sock);

    if (SSL_connect(ssl) <= 0) {
        quic_log("ERROR", "SSL handshake failed");
        SSL_free(ssl);
        SSL_CTX_free(ctx);
#ifdef _WIN32
        closesocket(sock);
#else
        close(sock);
#endif
        return NULL;
    }

    *sock_out = sock;
    return ssl;
}

/**
 * @brief Close HTTPS connection
 */
static void close_https_connection(SSL *ssl, int sock) {
    if (ssl) {
        SSL_CTX *ctx = SSL_get_SSL_CTX(ssl);
        SSL_shutdown(ssl);
        SSL_free(ssl);
        if (ctx) {
            SSL_CTX_free(ctx);
        }
    }

    if (sock >= 0) {
#ifdef _WIN32
        closesocket(sock);
#else
        close(sock);
#endif
    }
}

/**
 * @brief Check if session ID contains only safe characters
 *
 * SECURITY FIX: Prevents HTTP header injection attacks.
 * Session IDs should only contain alphanumeric characters, hyphens, and underscores.
 * Characters like \r, \n, or other control characters could be used to inject
 * arbitrary HTTP headers.
 */
static bool is_safe_session_id(const char *session_id, size_t len) {
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)session_id[i];
        /* Allow: a-z, A-Z, 0-9, hyphen, underscore, period */
        if (!((c >= 'a' && c <= 'z') ||
              (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') ||
              c == '-' || c == '_' || c == '.')) {
            return false;
        }
    }
    return true;
}

/**
 * @brief Verify session with backend API
 *
 * Makes an HTTPS request to /api/verify-session with the session ID
 * in the Authorization header.
 */
bool verify_session_impl(server_ctx_t *server, const char *session_id, uint32_t *user_id) {
    if (!server || !session_id || !user_id) {
        return false;
    }

    /* Validate session_id length */
    size_t session_len = strlen(session_id);
    if (session_len == 0 || session_len > QUIC_SESSION_ID_LEN) {
        quic_log("WARN", "Invalid session ID length: %zu", session_len);
        return false;
    }

    /*
     * SECURITY FIX: Validate session ID characters to prevent HTTP header injection.
     * Malicious session IDs containing \r\n could inject arbitrary HTTP headers.
     */
    if (!is_safe_session_id(session_id, session_len)) {
        quic_log("WARN", "Session ID contains invalid characters - possible injection attempt");
        return false;
    }

    int sock = -1;
    SSL *ssl = create_https_connection(server->config.api_host,
                                         server->config.api_port, &sock);
    if (!ssl) {
        return false;
    }

    /* Build HTTP request */
    char request[1024];
    int req_len = snprintf(request, sizeof(request),
        "GET /api/verify-session HTTP/1.1\r\n"
        "Host: %s:%u\r\n"
        "Authorization: Bearer %s\r\n"
        "Accept: application/json\r\n"
        "Connection: close\r\n"
        "\r\n",
        server->config.api_host, server->config.api_port, session_id);

    if (req_len < 0 || (size_t)req_len >= sizeof(request)) {
        quic_log("ERROR", "Request buffer overflow");
        close_https_connection(ssl, sock);
        return false;
    }

    /* Send request */
    if (SSL_write(ssl, request, req_len) <= 0) {
        quic_log("ERROR", "Failed to send request");
        close_https_connection(ssl, sock);
        return false;
    }

    /* Read response */
    char response[VERIFY_RESPONSE_SIZE];
    int total_read = 0;
    int nread;

    while ((nread = SSL_read(ssl, response + total_read,
                              sizeof(response) - total_read - 1)) > 0) {
        total_read += nread;
        if (total_read >= (int)sizeof(response) - 1) {
            break;
        }
    }
    response[total_read] = '\0';

    close_https_connection(ssl, sock);

    /* Check HTTP status */
    if (strncmp(response, "HTTP/1.1 200", 12) != 0 &&
        strncmp(response, "HTTP/1.0 200", 12) != 0) {
        quic_log("WARN", "Session verification failed: non-200 response");
        return false;
    }

    /* Find JSON body (after \r\n\r\n) */
    const char *body = strstr(response, "\r\n\r\n");
    if (!body) {
        quic_log("WARN", "Invalid response format");
        return false;
    }
    body += 4;

    /* Parse response */
    if (!parse_verify_response(body, user_id)) {
        quic_log("WARN", "Session verification failed: invalid session");
        return false;
    }

    quic_log("DEBUG", "Session verified: user_id=%u", *user_id);
    return true;
}

/**
 * @brief Wrapper for verify_session that can use stub or real implementation
 *
 * Set QUIC_VERIFY_SESSIONS=1 environment variable to enable real verification.
 */
bool verify_session(server_ctx_t *server, const char *session_id, uint32_t *user_id) {
#ifdef DEBUG
    /* In debug mode, check environment variable */
    const char *verify_env = getenv("QUIC_VERIFY_SESSIONS");
    if (!verify_env || strcmp(verify_env, "1") != 0) {
        /* Use stub in debug mode unless explicitly enabled */
        if (user_id) {
            *user_id = 1;
        }
        quic_log("DEBUG", "Session verification stub - allowing session");
        return true;
    }
#endif

    return verify_session_impl(server, session_id, user_id);
}
