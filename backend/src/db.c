/**
 * @file db.c
 * @brief Database operations for HOFLIX
 * @version 3.0
 */

#include "hoflix.h"

/* Windows compatibility for gmtime_r */
#ifdef _WIN32
static inline struct tm *gmtime_r_compat(const time_t *timep, struct tm *result) {
    return (gmtime_s(result, timep) == 0) ? result : NULL;
}
#define gmtime_r(timep, result) gmtime_r_compat(timep, result)
#endif

/* Database connection (thread-local for safety) */
#ifdef _WIN32
static __declspec(thread) sqlite3 *db = NULL;
#else
static __thread sqlite3 *db = NULL;
#endif
static char db_path[MAX_PATH_SIZE] = {0};

/* Mutex for thread safety */
#ifdef _WIN32
static CRITICAL_SECTION db_mutex;
static int db_mutex_initialized = 0;
#define DB_MUTEX_LOCK() do { \
    if (!db_mutex_initialized) { InitializeCriticalSection(&db_mutex); db_mutex_initialized = 1; } \
    EnterCriticalSection(&db_mutex); \
} while(0)
#define DB_MUTEX_UNLOCK() LeaveCriticalSection(&db_mutex)
#else
static pthread_mutex_t db_mutex = PTHREAD_MUTEX_INITIALIZER;
#define DB_MUTEX_LOCK() pthread_mutex_lock(&db_mutex)
#define DB_MUTEX_UNLOCK() pthread_mutex_unlock(&db_mutex)
#endif

/**
 * @brief Safe wrapper for sqlite3_column_text that handles NULL
 */
static const char *safe_text(sqlite3_stmt *stmt, int col) {
    const char *text = (const char *)sqlite3_column_text(stmt, col);
    return text ? text : "";
}

/**
 * @brief Initialize database connection
 *
 * FIX for Issue 29: Added sqlite3_busy_timeout for concurrent access handling.
 * Without this, SQLite operations can fail immediately with SQLITE_BUSY
 * when another connection holds a lock. With busy_timeout, SQLite will
 * retry for up to the specified milliseconds before returning SQLITE_BUSY.
 */
int db_init(const char *path) {
    strncpy(db_path, path, MAX_PATH_SIZE - 1);
    db_path[MAX_PATH_SIZE - 1] = '\0';

    if (sqlite3_open(db_path, &db) != SQLITE_OK) {
        LOG_ERROR("Cannot open database: %s", sqlite3_errmsg(db));
        return -1;
    }

    /*
     * FIX for Issue 29: Set busy timeout to 5 seconds (5000ms).
     * This prevents immediate SQLITE_BUSY errors during concurrent access.
     * SQLite will retry the operation for up to 5 seconds before failing.
     */
    sqlite3_busy_timeout(db, 5000);

    /* Enable foreign keys */
    sqlite3_exec(db, "PRAGMA foreign_keys = ON;", NULL, NULL, NULL);

    /* Enable WAL mode for better concurrency */
    sqlite3_exec(db, "PRAGMA journal_mode = WAL;", NULL, NULL, NULL);

    return 0;
}

/**
 * @brief Close database connection
 */
void db_close(void) {
    if (db) {
        sqlite3_close(db);
        db = NULL;
    }
}

/**
 * @brief Get database connection
 *
 * FIX for Issue 29: Also set busy_timeout when opening new connections.
 * This ensures all thread-local connections have proper timeout handling.
 */
sqlite3 *db_get_connection(void) {
    if (!db) {
        if (sqlite3_open(db_path, &db) != SQLITE_OK) {
            LOG_ERROR("Cannot open database: %s", sqlite3_errmsg(db));
            return NULL;
        }
        /* FIX for Issue 29: Set busy timeout for concurrent access */
        sqlite3_busy_timeout(db, 5000);
        sqlite3_exec(db, "PRAGMA foreign_keys = ON;", NULL, NULL, NULL);
    }
    return db;
}

/**
 * @brief Find user by username
 */
int db_find_user(const char *username, User *user) {
    sqlite3 *conn = db_get_connection();
    if (!conn) return -1;

    const char *sql =
        "SELECT id, username, password_hash, login_attempts, locked_until, created_at "
        "FROM users WHERE username = ?";

    sqlite3_stmt *stmt;
    int rc = sqlite3_prepare_v2(conn, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        LOG_ERROR("Prepare failed: %s", sqlite3_errmsg(conn));
        return -1;
    }

    sqlite3_bind_text(stmt, 1, username, -1, SQLITE_TRANSIENT);

    rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        user->id = sqlite3_column_int(stmt, 0);
        strncpy(user->username, safe_text(stmt, 1), MAX_USERNAME_SIZE - 1);
        user->username[MAX_USERNAME_SIZE - 1] = '\0';
        strncpy(user->password_hash, safe_text(stmt, 2), HASH_SIZE - 1);
        user->password_hash[HASH_SIZE - 1] = '\0';
        user->login_attempts = sqlite3_column_int(stmt, 3);

        const char *locked = (const char *)sqlite3_column_text(stmt, 4);
        user->locked_until = locked ? parse_iso_time(locked) : 0;

        const char *created = (const char *)sqlite3_column_text(stmt, 5);
        user->created_at = created ? parse_iso_time(created) : 0;

        sqlite3_finalize(stmt);
        return 0;
    }

    sqlite3_finalize(stmt);
    return -1;
}

/**
 * @brief Update user login attempts
 */
int db_update_login_attempts(int user_id, int attempts, time_t locked_until) {
    sqlite3 *conn = db_get_connection();
    if (!conn) return -1;

    const char *sql;
    sqlite3_stmt *stmt;
    int rc;

    if (locked_until > 0) {
        char time_buf[32];
        struct tm tm_buf;
        struct tm *tm = gmtime_r(&locked_until, &tm_buf);
        if (!tm) {
            LOG_ERROR("gmtime_r failed for locked_until time");
            return -1;
        }
        strftime(time_buf, sizeof(time_buf), "%Y-%m-%dT%H:%M:%SZ", tm);

        sql = "UPDATE users SET login_attempts = ?, locked_until = ? WHERE id = ?";
        rc = sqlite3_prepare_v2(conn, sql, -1, &stmt, NULL);
        if (rc != SQLITE_OK) return -1;

        sqlite3_bind_int(stmt, 1, attempts);
        /* Use SQLITE_TRANSIENT because time_buf is a local variable */
        sqlite3_bind_text(stmt, 2, time_buf, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(stmt, 3, user_id);
    } else {
        sql = "UPDATE users SET login_attempts = ?, locked_until = NULL WHERE id = ?";
        rc = sqlite3_prepare_v2(conn, sql, -1, &stmt, NULL);
        if (rc != SQLITE_OK) return -1;

        sqlite3_bind_int(stmt, 1, attempts);
        sqlite3_bind_int(stmt, 2, user_id);
    }

    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    return (rc == SQLITE_DONE) ? 0 : -1;
}

/**
 * @brief Create new session
 */
int db_create_session(const Session *session) {
    sqlite3 *conn = db_get_connection();
    if (!conn) return -1;

    const char *sql =
        "INSERT INTO sessions (id, user_id, created_at, last_activity) "
        "VALUES (?, ?, datetime('now'), datetime('now'))";

    sqlite3_stmt *stmt;
    int rc = sqlite3_prepare_v2(conn, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) return -1;

    sqlite3_bind_text(stmt, 1, session->id, -1, SQLITE_STATIC);
    sqlite3_bind_int(stmt, 2, session->user_id);

    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    return (rc == SQLITE_DONE) ? 0 : -1;
}

/**
 * @brief Find session by ID
 */
int db_find_session(const char *session_id, Session *session) {
    sqlite3 *conn = db_get_connection();
    if (!conn) return -1;

    const char *sql =
        "SELECT id, user_id, created_at, last_activity FROM sessions WHERE id = ?";

    sqlite3_stmt *stmt;
    int rc = sqlite3_prepare_v2(conn, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) return -1;

    sqlite3_bind_text(stmt, 1, session_id, -1, SQLITE_STATIC);

    rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        strncpy(session->id, safe_text(stmt, 0), SESSION_ID_SIZE);
        session->id[SESSION_ID_SIZE] = '\0';
        session->user_id = sqlite3_column_int(stmt, 1);

        const char *created = (const char *)sqlite3_column_text(stmt, 2);
        session->created_at = created ? parse_iso_time(created) : 0;

        const char *activity = (const char *)sqlite3_column_text(stmt, 3);
        session->last_activity = activity ? parse_iso_time(activity) : 0;

        sqlite3_finalize(stmt);
        return 0;
    }

    sqlite3_finalize(stmt);
    return -1;
}

/**
 * @brief Update session last activity
 */
int db_update_session_activity(const char *session_id) {
    sqlite3 *conn = db_get_connection();
    if (!conn) return -1;

    const char *sql = "UPDATE sessions SET last_activity = datetime('now') WHERE id = ?";

    sqlite3_stmt *stmt;
    int rc = sqlite3_prepare_v2(conn, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) return -1;

    sqlite3_bind_text(stmt, 1, session_id, -1, SQLITE_STATIC);

    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    return (rc == SQLITE_DONE) ? 0 : -1;
}

/**
 * @brief Delete session
 */
int db_delete_session(const char *session_id) {
    sqlite3 *conn = db_get_connection();
    if (!conn) return -1;

    const char *sql = "DELETE FROM sessions WHERE id = ?";

    sqlite3_stmt *stmt;
    int rc = sqlite3_prepare_v2(conn, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) return -1;

    sqlite3_bind_text(stmt, 1, session_id, -1, SQLITE_STATIC);

    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    return (rc == SQLITE_DONE) ? 0 : -1;
}

/**
 * @brief Delete expired sessions
 */
int db_cleanup_expired_sessions(void) {
    sqlite3 *conn = db_get_connection();
    if (!conn) return 0;

    char sql[256];
    snprintf(sql, sizeof(sql),
        "DELETE FROM sessions WHERE "
        "datetime(last_activity, '+%d minutes') < datetime('now')",
        SESSION_TIMEOUT_MINUTES);

    char *err_msg = NULL;
    int rc = sqlite3_exec(conn, sql, NULL, NULL, &err_msg);

    if (rc != SQLITE_OK) {
        LOG_ERROR("Session cleanup failed: %s", err_msg);
        sqlite3_free(err_msg);
        return 0;
    }

    return sqlite3_changes(conn);
}

/**
 * @brief Get all videos (active only)
 */
int db_get_videos(Video *videos, int max_count) {
    sqlite3 *conn = db_get_connection();
    if (!conn) return 0;

    const char *sql =
        "SELECT id, title, filename, duration, file_size, thumbnail_path, created_at, updated_at "
        "FROM videos WHERE deleted_at IS NULL ORDER BY created_at DESC LIMIT ?";

    sqlite3_stmt *stmt;
    int rc = sqlite3_prepare_v2(conn, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) return 0;

    sqlite3_bind_int(stmt, 1, max_count);

    int count = 0;
    while (sqlite3_step(stmt) == SQLITE_ROW && count < max_count) {
        videos[count].id = sqlite3_column_int(stmt, 0);
        strncpy(videos[count].title, safe_text(stmt, 1), 255);
        videos[count].title[255] = '\0';
        strncpy(videos[count].filename, safe_text(stmt, 2), MAX_PATH_SIZE - 1);
        videos[count].filename[MAX_PATH_SIZE - 1] = '\0';
        videos[count].duration = sqlite3_column_int(stmt, 3);
        videos[count].file_size = sqlite3_column_int64(stmt, 4);
        strncpy(videos[count].thumbnail_path, safe_text(stmt, 5), MAX_PATH_SIZE - 1);
        videos[count].thumbnail_path[MAX_PATH_SIZE - 1] = '\0';

        const char *created = (const char *)sqlite3_column_text(stmt, 6);
        videos[count].created_at = created ? parse_iso_time(created) : 0;

        const char *updated = (const char *)sqlite3_column_text(stmt, 7);
        videos[count].updated_at = updated ? parse_iso_time(updated) : 0;

        count++;
    }

    sqlite3_finalize(stmt);
    return count;
}

/**
 * @brief Get video by ID
 */
int db_get_video(int video_id, Video *video) {
    sqlite3 *conn = db_get_connection();
    if (!conn) return -1;

    const char *sql =
        "SELECT id, title, filename, duration, file_size, thumbnail_path, created_at, updated_at "
        "FROM videos WHERE id = ? AND deleted_at IS NULL";

    sqlite3_stmt *stmt;
    int rc = sqlite3_prepare_v2(conn, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) return -1;

    sqlite3_bind_int(stmt, 1, video_id);

    rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        video->id = sqlite3_column_int(stmt, 0);
        strncpy(video->title, safe_text(stmt, 1), 255);
        video->title[255] = '\0';
        strncpy(video->filename, safe_text(stmt, 2), MAX_PATH_SIZE - 1);
        video->filename[MAX_PATH_SIZE - 1] = '\0';
        video->duration = sqlite3_column_int(stmt, 3);
        video->file_size = sqlite3_column_int64(stmt, 4);
        strncpy(video->thumbnail_path, safe_text(stmt, 5), MAX_PATH_SIZE - 1);
        video->thumbnail_path[MAX_PATH_SIZE - 1] = '\0';

        const char *created = (const char *)sqlite3_column_text(stmt, 6);
        video->created_at = created ? parse_iso_time(created) : 0;

        const char *updated = (const char *)sqlite3_column_text(stmt, 7);
        video->updated_at = updated ? parse_iso_time(updated) : 0;

        sqlite3_finalize(stmt);
        return 0;
    }

    sqlite3_finalize(stmt);
    return -1;
}

/**
 * @brief Get watch history for user
 */
int db_get_watch_history(int user_id, WatchHistory *history, int max_count) {
    sqlite3 *conn = db_get_connection();
    if (!conn) return 0;

    const char *sql =
        "SELECT id, user_id, video_id, position, updated_at "
        "FROM watch_history WHERE user_id = ? ORDER BY updated_at DESC LIMIT ?";

    sqlite3_stmt *stmt;
    int rc = sqlite3_prepare_v2(conn, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) return 0;

    sqlite3_bind_int(stmt, 1, user_id);
    sqlite3_bind_int(stmt, 2, max_count);

    int count = 0;
    while (sqlite3_step(stmt) == SQLITE_ROW && count < max_count) {
        history[count].id = sqlite3_column_int(stmt, 0);
        history[count].user_id = sqlite3_column_int(stmt, 1);
        history[count].video_id = sqlite3_column_int(stmt, 2);
        history[count].position = sqlite3_column_int(stmt, 3);

        const char *updated = (const char *)sqlite3_column_text(stmt, 4);
        history[count].updated_at = updated ? parse_iso_time(updated) : 0;

        count++;
    }

    sqlite3_finalize(stmt);
    return count;
}

/**
 * @brief Get watch history for specific video
 */
int db_get_video_history(int user_id, int video_id, WatchHistory *history) {
    sqlite3 *conn = db_get_connection();
    if (!conn) return -1;

    const char *sql =
        "SELECT id, user_id, video_id, position, updated_at "
        "FROM watch_history WHERE user_id = ? AND video_id = ?";

    sqlite3_stmt *stmt;
    int rc = sqlite3_prepare_v2(conn, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) return -1;

    sqlite3_bind_int(stmt, 1, user_id);
    sqlite3_bind_int(stmt, 2, video_id);

    rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        history->id = sqlite3_column_int(stmt, 0);
        history->user_id = sqlite3_column_int(stmt, 1);
        history->video_id = sqlite3_column_int(stmt, 2);
        history->position = sqlite3_column_int(stmt, 3);

        const char *updated = (const char *)sqlite3_column_text(stmt, 4);
        history->updated_at = updated ? parse_iso_time(updated) : 0;

        sqlite3_finalize(stmt);
        return 0;
    }

    sqlite3_finalize(stmt);
    return -1;
}

/**
 * @brief Save or update watch position
 */
int db_save_watch_position(int user_id, int video_id, int position) {
    sqlite3 *conn = db_get_connection();
    if (!conn) return -1;

    const char *sql =
        "INSERT INTO watch_history (user_id, video_id, position, updated_at) "
        "VALUES (?, ?, ?, datetime('now')) "
        "ON CONFLICT(user_id, video_id) DO UPDATE SET "
        "position = excluded.position, updated_at = excluded.updated_at";

    sqlite3_stmt *stmt;
    int rc = sqlite3_prepare_v2(conn, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        LOG_ERROR("Prepare failed: %s", sqlite3_errmsg(conn));
        return -1;
    }

    sqlite3_bind_int(stmt, 1, user_id);
    sqlite3_bind_int(stmt, 2, video_id);
    sqlite3_bind_int(stmt, 3, position);

    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    return (rc == SQLITE_DONE) ? 0 : -1;
}
