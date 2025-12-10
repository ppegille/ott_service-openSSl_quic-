/**
 * @file hoflix.h
 * @brief Main header file for HOFLIX backend
 * @version 3.0
 */

/* Feature test macros - must be defined before any includes */
#define _GNU_SOURCE         /* For strdup, gmtime_r, timegm */
#define _POSIX_C_SOURCE 200809L

#ifndef HOFLIX_H
#define HOFLIX_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <time.h>
#include <pthread.h>
#include <sys/types.h>  /* For off_t */

#include <sqlite3.h>
#include <cjson/cJSON.h>
#include <argon2.h>
#include <fcgi_stdio.h>

/* ============================================
 * Constants
 * ============================================ */

#define HOFLIX_VERSION "3.0"

/* Buffer sizes */
#define MAX_BUFFER_SIZE     8192
#define MAX_PATH_SIZE       512
#define MAX_USERNAME_SIZE   21
#define MAX_PASSWORD_SIZE   51
#define SESSION_ID_SIZE     44      /* 32 bytes base64 encoded */
#define HASH_SIZE          128

/* Session settings */
#define SESSION_TIMEOUT_MINUTES 30
#define MAX_LOGIN_ATTEMPTS      5
#define LOCKOUT_MINUTES         5

/* HTTP Status codes */
#define HTTP_OK                 200
#define HTTP_CREATED            201
#define HTTP_NO_CONTENT         204
#define HTTP_MOVED_PERMANENTLY  301
#define HTTP_FOUND              302
#define HTTP_BAD_REQUEST        400
#define HTTP_UNAUTHORIZED       401
#define HTTP_FORBIDDEN          403
#define HTTP_NOT_FOUND          404
#define HTTP_METHOD_NOT_ALLOWED 405
#define HTTP_CONFLICT           409
#define HTTP_RANGE_NOT_SATISFIABLE 416
#define HTTP_TOO_MANY_REQUESTS  429
#define HTTP_INTERNAL_ERROR     500

/* ============================================
 * Data Structures
 * ============================================ */

/**
 * @brief User information structure
 */
typedef struct {
    int id;
    char username[MAX_USERNAME_SIZE];
    char password_hash[HASH_SIZE];
    int login_attempts;
    time_t locked_until;
    time_t created_at;
} User;

/**
 * @brief Video metadata structure
 */
typedef struct {
    int id;
    char title[256];
    char filename[MAX_PATH_SIZE];
    int duration;           /* seconds */
    off_t file_size;        /* bytes (off_t for large file support >2GB) */
    char thumbnail_path[MAX_PATH_SIZE];
    time_t created_at;
    time_t updated_at;
} Video;

/**
 * @brief Watch history entry
 */
typedef struct {
    int id;
    int user_id;
    int video_id;
    int position;           /* seconds */
    time_t updated_at;
} WatchHistory;

/**
 * @brief Session information
 */
typedef struct {
    char id[SESSION_ID_SIZE + 1];
    int user_id;
    time_t created_at;
    time_t last_activity;
} Session;

/**
 * @brief HTTP Request context
 */
typedef struct {
    char method[16];
    char uri[MAX_PATH_SIZE];
    char query_string[MAX_BUFFER_SIZE];
    char content_type[128];
    int content_length;
    char body[MAX_BUFFER_SIZE];
    char cookie[MAX_BUFFER_SIZE];
    char authorization[MAX_BUFFER_SIZE];
    Session *session;       /* Authenticated session, NULL if not authenticated */
} Request;

/**
 * @brief HTTP Response structure
 */
typedef struct {
    int status;
    char content_type[64];
    char *body;
    size_t body_length;
    char headers[MAX_BUFFER_SIZE];
} Response;

/* ============================================
 * Function Declarations - Database (db.c)
 * ============================================ */

/**
 * @brief Initialize database connection
 * @param db_path Path to SQLite database file
 * @return 0 on success, -1 on failure
 */
int db_init(const char *db_path);

/**
 * @brief Close database connection
 */
void db_close(void);

/**
 * @brief Get database connection (thread-safe)
 * @return SQLite database handle
 */
sqlite3 *db_get_connection(void);

/**
 * @brief Find user by username
 * @param username Username to search
 * @param user Output user structure
 * @return 0 on success, -1 if not found
 */
int db_find_user(const char *username, User *user);

/**
 * @brief Update user login attempts
 * @param user_id User ID
 * @param attempts New attempt count
 * @param locked_until Lock expiry time (0 to unlock)
 * @return 0 on success, -1 on failure
 */
int db_update_login_attempts(int user_id, int attempts, time_t locked_until);

/**
 * @brief Create new session
 * @param session Session to create
 * @return 0 on success, -1 on failure
 */
int db_create_session(const Session *session);

/**
 * @brief Find session by ID
 * @param session_id Session ID to search
 * @param session Output session structure
 * @return 0 on success, -1 if not found
 */
int db_find_session(const char *session_id, Session *session);

/**
 * @brief Update session last activity
 * @param session_id Session ID
 * @return 0 on success, -1 on failure
 */
int db_update_session_activity(const char *session_id);

/**
 * @brief Delete session
 * @param session_id Session ID to delete
 * @return 0 on success, -1 on failure
 */
int db_delete_session(const char *session_id);

/**
 * @brief Delete expired sessions
 * @return Number of deleted sessions
 */
int db_cleanup_expired_sessions(void);

/**
 * @brief Get all videos (active only)
 * @param videos Output array of videos
 * @param max_count Maximum videos to retrieve
 * @return Number of videos retrieved
 */
int db_get_videos(Video *videos, int max_count);

/**
 * @brief Get video by ID
 * @param video_id Video ID
 * @param video Output video structure
 * @return 0 on success, -1 if not found
 */
int db_get_video(int video_id, Video *video);

/**
 * @brief Get watch history for user
 * @param user_id User ID
 * @param history Output array of history entries
 * @param max_count Maximum entries to retrieve
 * @return Number of entries retrieved
 */
int db_get_watch_history(int user_id, WatchHistory *history, int max_count);

/**
 * @brief Get watch history for specific video
 * @param user_id User ID
 * @param video_id Video ID
 * @param history Output history entry
 * @return 0 on success, -1 if not found
 */
int db_get_video_history(int user_id, int video_id, WatchHistory *history);

/**
 * @brief Save or update watch position
 * @param user_id User ID
 * @param video_id Video ID
 * @param position Position in seconds
 * @return 0 on success, -1 on failure
 */
int db_save_watch_position(int user_id, int video_id, int position);

/* ============================================
 * Function Declarations - Authentication (auth.c)
 * ============================================ */

/**
 * @brief Verify password against stored hash
 * @param password Plain text password
 * @param hash Stored Argon2 hash
 * @return true if password matches, false otherwise
 */
bool auth_verify_password(const char *password, const char *hash);

/**
 * @brief Hash password using Argon2id
 * @param password Plain text password
 * @param hash Output hash buffer (minimum HASH_SIZE bytes)
 * @return 0 on success, -1 on failure
 */
int auth_hash_password(const char *password, char *hash);

/**
 * @brief Generate random session ID
 * @param session_id Output buffer (minimum SESSION_ID_SIZE + 1 bytes)
 * @return 0 on success, -1 on failure
 */
int auth_generate_session_id(char *session_id);

/**
 * @brief Check if user account is locked
 * @param user User to check
 * @return true if locked, false otherwise
 */
bool auth_is_account_locked(const User *user);

/**
 * @brief Get remaining lockout time in seconds
 * @param user User to check
 * @return Remaining seconds, 0 if not locked
 */
int auth_get_lockout_remaining(const User *user);

/* ============================================
 * Function Declarations - Session (session.c)
 * ============================================ */

/**
 * @brief Create new session for user
 * @param user_id User ID
 * @param session Output session structure
 * @return 0 on success, -1 on failure
 */
int session_create(int user_id, Session *session);

/**
 * @brief Validate session
 * @param session_id Session ID to validate
 * @param session Output session structure (if valid)
 * @return 0 if valid, -1 if invalid or expired
 */
int session_validate(const char *session_id, Session *session);

/**
 * @brief Destroy session
 * @param session_id Session ID to destroy
 * @return 0 on success, -1 on failure
 */
int session_destroy(const char *session_id);

/**
 * @brief Update session activity timestamp
 * @param session_id Session ID
 * @return 0 on success, -1 on failure
 */
int session_touch(const char *session_id);

/* ============================================
 * Function Declarations - Router (router.c)
 * ============================================ */

/**
 * @brief Initialize router
 */
void router_init(void);

/**
 * @brief Route and handle HTTP request
 * @param request Parsed HTTP request
 * @param response Response to fill
 */
void router_handle(const Request *request, Response *response);

/* ============================================
 * Function Declarations - Handlers (handlers.c)
 * ============================================ */

/* Authentication handlers */
void handle_login(const Request *req, Response *res);
void handle_logout(const Request *req, Response *res);
void handle_verify_session(const Request *req, Response *res);

/* Video handlers */
void handle_get_videos(const Request *req, Response *res);
void handle_get_video(const Request *req, Response *res, int video_id);

/* History handlers */
void handle_get_history(const Request *req, Response *res);
void handle_get_video_history(const Request *req, Response *res, int video_id);
void handle_save_history(const Request *req, Response *res, int video_id);

/* Recommendation handler */
void handle_recommendations(const Request *req, Response *res);

/* ============================================
 * Function Declarations - Utilities (utils.c)
 * ============================================ */

/**
 * @brief Parse HTTP request from FastCGI environment
 * @param request Output request structure
 * @return 0 on success, -1 on failure
 */
int parse_request(Request *request);

/**
 * @brief Send HTTP response
 * @param response Response to send
 */
void send_response(const Response *response);

/**
 * @brief Create JSON error response
 * @param response Response to fill
 * @param status HTTP status code
 * @param message Error message
 */
void json_error(Response *response, int status, const char *message);

/**
 * @brief Create JSON success response
 * @param response Response to fill
 * @param status HTTP status code
 * @param data JSON data object (will be freed)
 */
void json_success(Response *response, int status, cJSON *data);

/**
 * @brief Extract cookie value
 * @param cookies Cookie header string
 * @param name Cookie name to find
 * @param value Output buffer
 * @param max_len Maximum output length
 * @return 0 on success, -1 if not found
 */
int get_cookie(const char *cookies, const char *name, char *value, size_t max_len);

/**
 * @brief URL decode string
 * @param src Source string
 * @param dst Destination buffer
 * @param dst_len Destination buffer size
 */
void url_decode(const char *src, char *dst, size_t dst_len);

/**
 * @brief Check for directory traversal attack
 * @param path Path to check
 * @return true if path is safe, false if suspicious
 */
bool is_path_safe(const char *path);

/**
 * @brief Get current time as ISO 8601 string
 * @param buffer Output buffer
 * @param size Buffer size
 */
void get_iso_time(char *buffer, size_t size);

/**
 * @brief Parse ISO 8601 time string
 * @param str Time string
 * @return time_t value, or 0 on failure
 */
time_t parse_iso_time(const char *str);

/* ============================================
 * Function Declarations - Video Scanner (video_scanner.c)
 * ============================================ */

/**
 * @brief Initialize video scanner
 * @return 0 on success, -1 on failure
 */
int video_scanner_init(void);

/**
 * @brief Scan videos directory and update database
 * @return Number of videos processed, -1 on error
 */
int video_scanner_scan(void);

/* ============================================
 * Logging Macros
 * ============================================ */

#ifdef DEBUG
#define LOG_DEBUG(fmt, ...) fprintf(stderr, "[DEBUG] " fmt "\n", ##__VA_ARGS__)
#else
#define LOG_DEBUG(fmt, ...)
#endif

#define LOG_INFO(fmt, ...)  fprintf(stderr, "[INFO] " fmt "\n", ##__VA_ARGS__)
#define LOG_WARN(fmt, ...)  fprintf(stderr, "[WARN] " fmt "\n", ##__VA_ARGS__)
#define LOG_ERROR(fmt, ...) fprintf(stderr, "[ERROR] " fmt "\n", ##__VA_ARGS__)

#endif /* HOFLIX_H */
