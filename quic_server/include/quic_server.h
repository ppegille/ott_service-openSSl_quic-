/**
 * @file quic_server.h
 * @brief HOFLIX QUIC/HTTP3 Server Header
 * @version 2.0
 *
 * Main header file for the OpenSSL 3.2+ QUIC-based HTTP/3 streaming server.
 * Uses OpenSSL's native QUIC API instead of lsquic.
 */

#ifndef QUIC_SERVER_H
#define QUIC_SERVER_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <time.h>

#include <openssl/ssl.h>
#include <openssl/err.h>
#include <openssl/bio.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <BaseTsd.h>
typedef SOCKET socket_t;
typedef SSIZE_T ssize_t;
#define INVALID_SOCKET_VAL INVALID_SOCKET

/* Windows doesn't have iovec/msghdr, define compatible structures */
struct iovec {
    void   *iov_base;
    size_t  iov_len;
};

struct msghdr {
    void         *msg_name;
    int           msg_namelen;
    struct iovec *msg_iov;
    size_t        msg_iovlen;
    void         *msg_control;
    size_t        msg_controllen;
    int           msg_flags;
};
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
typedef int socket_t;
#define INVALID_SOCKET_VAL (-1)
#endif

/* Forward declarations for libevent types */
struct event_base;
struct event;

/* Configuration constants */
#define QUIC_DEFAULT_PORT       8443
#define QUIC_MAX_CONNECTIONS    100
#define QUIC_MAX_STREAMS        1000
#define QUIC_READ_BUFFER_SIZE   65536
#define QUIC_WRITE_BUFFER_SIZE  65536
#define QUIC_CHUNK_SIZE         (256 * 1024)  /* 256KB per chunk */
#define QUIC_MAX_HEADER_SIZE    8192
#define QUIC_SESSION_ID_LEN     64

/* ALPN protocol for HTTP/3 */
#define QUIC_ALPN_H3            "h3"
#define QUIC_ALPN_H3_LEN        2

/* HTTP/3 Status Codes */
#define HTTP3_STATUS_OK                     200
#define HTTP3_STATUS_PARTIAL_CONTENT        206
#define HTTP3_STATUS_BAD_REQUEST            400
#define HTTP3_STATUS_UNAUTHORIZED           401
#define HTTP3_STATUS_FORBIDDEN              403
#define HTTP3_STATUS_NOT_FOUND              404
#define HTTP3_STATUS_METHOD_NOT_ALLOWED     405  /* For unsupported HTTP methods */
#define HTTP3_STATUS_RANGE_NOT_SATISFIABLE  416  /* For invalid Range requests */
#define HTTP3_STATUS_INTERNAL_ERROR         500

/* Server state */
typedef enum {
    SERVER_STATE_INIT = 0,
    SERVER_STATE_RUNNING,
    SERVER_STATE_STOPPING,
    SERVER_STATE_STOPPED
} server_state_t;

/* Connection state */
typedef enum {
    CONN_STATE_NEW = 0,
    CONN_STATE_HANDSHAKING,
    CONN_STATE_AUTHENTICATED,
    CONN_STATE_STREAMING,
    CONN_STATE_CLOSING
} conn_state_t;

/* Stream type */
typedef enum {
    STREAM_TYPE_UNKNOWN = 0,
    STREAM_TYPE_REQUEST,
    STREAM_TYPE_VIDEO,
    STREAM_TYPE_PROGRESS
} stream_type_t;

/**
 * @brief Server configuration
 */
typedef struct {
    uint16_t        port;                   /* UDP port */
    const char     *cert_path;              /* TLS certificate path */
    const char     *key_path;               /* TLS private key path */
    const char     *video_dir;              /* Video files directory */
    const char     *db_path;                /* SQLite database path */
    const char     *api_host;               /* Backend API host for session verification */
    uint16_t        api_port;               /* Backend API port */
    int             num_threads;            /* Number of worker threads */
    bool            verbose;                /* Verbose logging */
} server_config_t;

/**
 * @brief Server context - main server state
 *
 * Uses OpenSSL's SSL_CTX and SSL (listener) for QUIC server functionality.
 */
typedef struct {
    server_state_t          state;
    server_config_t         config;
    socket_t                sock_fd;        /* UDP socket */
    struct sockaddr_in      local_addr;

    /* OpenSSL QUIC components */
    SSL_CTX                *ssl_ctx;        /* OpenSSL SSL context */
    SSL                    *listener;       /* QUIC listener (QLSO) */
    BIO                    *dgram_bio;      /* Datagram BIO for UDP */

    /* libevent components */
    struct event_base      *event_base;     /* libevent base */
    struct event           *sock_event;     /* Socket read event */
    struct event           *timer_event;    /* Timer for QUIC processing */

    volatile bool           running;
} server_ctx_t;

/**
 * @brief Connection context - per-connection state
 *
 * Represents a QUIC Connection State Object (QCSO) from OpenSSL.
 */
typedef struct {
    server_ctx_t           *server;
    SSL                    *ssl;            /* QUIC connection SSL object */
    conn_state_t            state;
    uint32_t                user_id;
    char                    session_id[QUIC_SESSION_ID_LEN + 1];
    time_t                  created_at;
    time_t                  last_activity;
} conn_ctx_t;

/**
 * @brief HTTP/3 request structure
 */
typedef struct {
    char    method[16];
    char    path[256];
    char    authorization[256];
    int64_t range_start;
    int64_t range_end;
    bool    has_range;
} http3_request_t;

/**
 * @brief Stream context - per-stream state
 *
 * Represents a QUIC Stream State Object (QSSO) from OpenSSL.
 */
typedef struct {
    conn_ctx_t             *conn_ctx;
    SSL                    *stream;         /* QUIC stream SSL object */
    stream_type_t           type;

    /* Request parsing */
    http3_request_t         request;
    bool                    headers_complete;

    /* Response state */
    int                     status_code;
    bool                    headers_sent;

    /* Video streaming state */
    int                     video_fd;
    uint32_t                video_id;
    int64_t                 file_size;
    int64_t                 current_offset;
    int64_t                 end_offset;

    /* Buffers */
    unsigned char          *read_buf;
    size_t                  read_buf_size;
    size_t                  read_buf_used;
    unsigned char          *write_buf;
    size_t                  write_buf_size;
    size_t                  write_buf_used;

    /* Response header buffers - per-stream to avoid thread-safety issues */
    char                    hdr_status_str[16];
    char                    hdr_content_len_str[32];
    char                    hdr_content_range_str[128];

    /* HTTP/3 header buffer */
    char                    hdr_buf[512];
    size_t                  hdr_buf_off;
} stream_ctx_t;

/* ============================================================================
 * Server lifecycle functions (main.c)
 * ============================================================================ */

/**
 * @brief Initialize the QUIC server
 * @param config Server configuration
 * @return Server context or NULL on failure
 */
server_ctx_t *server_init(const server_config_t *config);

/**
 * @brief Run the server main loop
 * @param server Server context
 * @return 0 on success, -1 on failure
 */
int server_run(server_ctx_t *server);

/**
 * @brief Stop the server
 * @param server Server context
 */
void server_stop(server_ctx_t *server);

/**
 * @brief Cleanup server resources
 * @param server Server context
 */
void server_cleanup(server_ctx_t *server);

/* ============================================================================
 * QUIC engine functions (quic_server.c)
 * ============================================================================ */

/**
 * @brief Initialize OpenSSL QUIC engine
 * @param server Server context
 * @return 0 on success, -1 on failure
 */
int quic_engine_init(server_ctx_t *server);

/**
 * @brief Process QUIC events and handle incoming connections
 * @param server Server context
 */
void quic_process_events(server_ctx_t *server);

/**
 * @brief Accept new QUIC connection
 * @param server Server context
 * @return Connection context or NULL if no pending connection
 */
conn_ctx_t *quic_accept_connection(server_ctx_t *server);

/**
 * @brief Process single connection
 * @param conn_ctx Connection context
 */
void quic_process_connection(conn_ctx_t *conn_ctx);

/**
 * @brief Cleanup OpenSSL QUIC engine
 * @param server Server context
 */
void quic_engine_cleanup(server_ctx_t *server);

/* ============================================================================
 * HTTP/3 handler functions (http3_handler.c)
 * ============================================================================ */

/**
 * @brief Parse HTTP/3 headers from stream
 * @param stream_ctx Stream context
 * @param data Header data
 * @param len Data length
 * @return 0 on success, -1 on failure
 */
int http3_parse_headers(stream_ctx_t *stream_ctx, const unsigned char *data, size_t len);

/**
 * @brief Handle HTTP/3 GET request
 * @param stream_ctx Stream context
 * @return 0 on success, -1 on failure
 */
int http3_handle_get(stream_ctx_t *stream_ctx);

/**
 * @brief Handle HTTP/3 POST request
 * @param stream_ctx Stream context
 * @param body Request body
 * @param body_len Body length
 * @return 0 on success, -1 on failure
 */
int http3_handle_post(stream_ctx_t *stream_ctx, const unsigned char *body, size_t body_len);

/**
 * @brief Send HTTP/3 response headers
 * @param stream_ctx Stream context
 * @param status HTTP status code
 * @param content_type Content type
 * @param content_length Content length (-1 for chunked)
 * @return 0 on success, -1 on failure
 */
int http3_send_headers(stream_ctx_t *stream_ctx, int status,
                       const char *content_type, int64_t content_length);

/**
 * @brief Send HTTP/3 error response
 * @param stream_ctx Stream context
 * @param status HTTP status code
 * @param message Error message
 */
void http3_send_error(stream_ctx_t *stream_ctx, int status, const char *message);

/* ============================================================================
 * Stream handler functions (stream_handler.c)
 * ============================================================================ */

/**
 * @brief Create new stream context
 * @param conn_ctx Connection context
 * @param stream OpenSSL QUIC stream
 * @return Stream context or NULL on failure
 */
stream_ctx_t *stream_ctx_create(conn_ctx_t *conn_ctx, SSL *stream);

/**
 * @brief Destroy stream context
 * @param stream_ctx Stream context
 */
void stream_ctx_destroy(stream_ctx_t *stream_ctx);

/**
 * @brief Handle stream read event
 * @param stream_ctx Stream context
 */
void stream_on_read(stream_ctx_t *stream_ctx);

/**
 * @brief Handle stream write event
 * @param stream_ctx Stream context
 */
void stream_on_write(stream_ctx_t *stream_ctx);

/**
 * @brief Handle video streaming write
 * @param stream_ctx Stream context
 * @return Bytes written or -1 on error
 */
ssize_t stream_write_video_chunk(stream_ctx_t *stream_ctx);

/* ============================================================================
 * Session verification (session_verify.c)
 * ============================================================================ */

/**
 * @brief Verify session with backend API
 * @param server Server context
 * @param session_id Session ID from Authorization header
 * @param user_id Output: User ID if valid
 * @return true if session is valid, false otherwise
 */
bool verify_session(server_ctx_t *server, const char *session_id, uint32_t *user_id);

/* ============================================================================
 * Database functions (quic_db.c)
 * ============================================================================ */

/**
 * @brief Initialize database module
 * @param db_path Path to SQLite database file
 * @return 0 on success, -1 on failure
 */
int quic_db_init(const char *db_path);

/**
 * @brief Close thread-local database connection
 */
void quic_db_close(void);

/**
 * @brief Get video filename from database
 * @param video_id Video ID
 * @param filename Output buffer
 * @param filename_size Buffer size
 * @return 0 on success, -1 on failure
 */
int quic_db_get_video_filename(uint32_t video_id, char *filename, size_t filename_size);

/**
 * @brief Get video duration from database
 * @param video_id Video ID
 * @return Duration in seconds (positive), 0 if video not found, or -1 on error
 */
int quic_db_get_video_duration(uint32_t video_id);

/**
 * @brief Save or update watch position (UPSERT)
 * @param user_id User ID
 * @param video_id Video ID
 * @param position Position in seconds
 * @return 0 on success, -1 on failure
 */
int quic_db_save_watch_position(uint32_t user_id, uint32_t video_id, int position);

/**
 * @brief Get watch position for a video
 * @param user_id User ID
 * @param video_id Video ID
 * @return Position in seconds, or 0 if not found
 */
int quic_db_get_watch_position(uint32_t user_id, uint32_t video_id);

/**
 * @brief Check if video exists in database
 * @param video_id Video ID
 * @return true if exists, false otherwise
 */
bool quic_db_video_exists(uint32_t video_id);

/**
 * @brief Verify session via database (alternative to API)
 * @param session_id Session ID
 * @param user_id Output: User ID if valid
 * @return true if valid, false otherwise
 */
bool quic_db_verify_session(const char *session_id, uint32_t *user_id);

/* ============================================================================
 * Utility functions
 * ============================================================================ */

/**
 * @brief Parse video ID from path (e.g., "/stream/123" -> 123)
 * @param path URL path
 * @return Video ID or 0 on failure
 */
uint32_t parse_video_id(const char *path);

/**
 * @brief Parse Range header
 * @param range_header Range header value (e.g., "bytes=0-1024")
 * @param start Output: Range start
 * @param end Output: Range end (-1 if not specified)
 * @return true on success, false on failure
 */
bool parse_range_header(const char *range_header, int64_t *start, int64_t *end);

/**
 * @brief Get video file path from video ID
 * @param server Server context
 * @param video_id Video ID
 * @param path_buf Output buffer
 * @param path_buf_size Buffer size
 * @return true on success, false on failure
 */
bool get_video_path(server_ctx_t *server, uint32_t video_id,
                    char *path_buf, size_t path_buf_size);

/**
 * @brief Log message with timestamp
 * @param level Log level (INFO, WARN, ERROR, DEBUG)
 * @param fmt Format string
 */
void quic_log(const char *level, const char *fmt, ...);

/**
 * @brief Get OpenSSL error string
 * @return Static buffer with error description
 */
const char *quic_ssl_error_string(void);

#endif /* QUIC_SERVER_H */
