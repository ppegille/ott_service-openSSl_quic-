/**
 * @file quic_db.c
 * @brief HOFLIX QUIC/HTTP3 Server - Database Operations
 * @version 1.0
 *
 * Provides SQLite database connectivity for the QUIC server
 * to save watch positions and retrieve video metadata.
 *
 * Thread Safety Design:
 * ---------------------
 * This module uses Thread-Local Storage (TLS) for database connections.
 * Each thread that accesses the database gets its own sqlite3* connection,
 * which is automatically created on first use (lazy initialization).
 *
 * Benefits:
 * - No locking required for sqlite3 operations (each thread has own connection)
 * - Safe concurrent access from multiple threads
 * - WAL mode enables concurrent reads with writes
 *
 * Limitations:
 * - quic_db_close() only closes the calling thread's connection
 * - Each thread must manage its own connection lifecycle
 * - See quic_db_close() documentation for cleanup recommendations
 *
 * Code Review Fixes Applied:
 * - Issue 1: Windows mutex race condition (InitOnceExecuteOnce)
 * - Issue 2: stmt variable reuse bug (separate variables)
 * - Issue 3: g_db_path read synchronization (volatile flag + lock)
 * - Issue 4: SQLITE_STATIC → SQLITE_TRANSIENT for safety
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#endif

#include <sqlite3.h>
#include "quic_server.h"

/* Database path storage - protected by mutex */
static char g_db_path[512] = {0};
static volatile int g_db_initialized = 0;  /* Flag to indicate path is set */

/* Thread-local database connection */
#ifdef _WIN32
static __declspec(thread) sqlite3 *tls_db = NULL;
#else
static __thread sqlite3 *tls_db = NULL;
#endif

/*
 * Mutex for protecting g_db_path initialization.
 *
 * FIX for Issue 1: Windows CRITICAL_SECTION race condition.
 * Previous code checked db_mutex_initialized without synchronization,
 * which could cause two threads to initialize the mutex simultaneously.
 *
 * Solution: Use InitOnceExecuteOnce for thread-safe one-time initialization
 * on Windows, and PTHREAD_MUTEX_INITIALIZER on POSIX (already thread-safe).
 */
#ifdef _WIN32
static INIT_ONCE db_init_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION db_mutex;

static BOOL CALLBACK init_mutex_callback(PINIT_ONCE InitOnce, PVOID Parameter, PVOID *Context) {
    (void)InitOnce;
    (void)Parameter;
    (void)Context;
    InitializeCriticalSection(&db_mutex);
    return TRUE;
}

static void ensure_mutex_initialized(void) {
    InitOnceExecuteOnce(&db_init_once, init_mutex_callback, NULL, NULL);
}

#define DB_LOCK() do { ensure_mutex_initialized(); EnterCriticalSection(&db_mutex); } while(0)
#define DB_UNLOCK() LeaveCriticalSection(&db_mutex)
#else
static pthread_mutex_t db_mutex = PTHREAD_MUTEX_INITIALIZER;
#define DB_LOCK() pthread_mutex_lock(&db_mutex)
#define DB_UNLOCK() pthread_mutex_unlock(&db_mutex)
#endif

/* ============================================================================
 * Internal Helper Functions
 * ============================================================================ */

/**
 * @brief Get thread-local database connection
 * @return Database connection or NULL on failure
 *
 * FIX for Issue 3: g_db_path read synchronization.
 * Uses g_db_initialized flag (set atomically after path is complete)
 * to avoid reading partial path data.
 */
static sqlite3 *get_db_connection(void) {
    if (tls_db) {
        return tls_db;
    }

    /*
     * Check initialization flag first (read is atomic for int on most platforms).
     * This avoids taking the lock in the common case where DB is already initialized.
     */
    if (!g_db_initialized) {
        quic_log("ERROR", "Database path not initialized");
        return NULL;
    }

    /*
     * Copy path under lock to ensure we get a complete, consistent path.
     * This protects against concurrent quic_db_init() calls (unlikely but possible).
     */
    char local_path[512];
    DB_LOCK();
    strncpy(local_path, g_db_path, sizeof(local_path) - 1);
    local_path[sizeof(local_path) - 1] = '\0';
    DB_UNLOCK();

    if (local_path[0] == '\0') {
        quic_log("ERROR", "Database path is empty");
        return NULL;
    }

    int rc = sqlite3_open(local_path, &tls_db);
    if (rc != SQLITE_OK) {
        quic_log("ERROR", "Cannot open database: %s", sqlite3_errmsg(tls_db));
        if (tls_db) {
            sqlite3_close(tls_db);
            tls_db = NULL;
        }
        return NULL;
    }

    /* Enable foreign keys and WAL mode */
    sqlite3_exec(tls_db, "PRAGMA foreign_keys = ON;", NULL, NULL, NULL);
    sqlite3_exec(tls_db, "PRAGMA journal_mode = WAL;", NULL, NULL, NULL);

    quic_log("DEBUG", "Opened new database connection");
    return tls_db;
}

/**
 * @brief Safe wrapper for sqlite3_column_text
 */
static const char *safe_text(sqlite3_stmt *stmt, int col) {
    const char *text = (const char *)sqlite3_column_text(stmt, col);
    return text ? text : "";
}

/* ============================================================================
 * Public Database Functions
 * ============================================================================ */

/**
 * @brief Initialize database module
 * @param db_path Path to SQLite database file
 * @return 0 on success, -1 on failure
 */
int quic_db_init(const char *db_path) {
    if (!db_path || db_path[0] == '\0') {
        quic_log("ERROR", "Invalid database path");
        return -1;
    }

    DB_LOCK();
    strncpy(g_db_path, db_path, sizeof(g_db_path) - 1);
    g_db_path[sizeof(g_db_path) - 1] = '\0';
    /*
     * Memory barrier: Set initialized flag AFTER path is complete.
     * This ensures other threads see the complete path when they see the flag.
     */
    g_db_initialized = 1;
    DB_UNLOCK();

    /* Test connection */
    sqlite3 *db = get_db_connection();
    if (!db) {
        /* Reset flag on failure */
        DB_LOCK();
        g_db_initialized = 0;
        g_db_path[0] = '\0';
        DB_UNLOCK();
        return -1;
    }

    quic_log("INFO", "Database initialized: %s", db_path);
    return 0;
}

/**
 * @brief Close thread-local database connection
 *
 * IMPORTANT (Issue 6 documentation): This function only closes the calling
 * thread's database connection due to thread-local storage design.
 *
 * Thread-Local Storage Implications:
 * - Each thread maintains its own sqlite3* connection in TLS
 * - Calling quic_db_close() from thread A will NOT close thread B's connection
 * - Each worker thread should call quic_db_close() before terminating
 * - The main thread's call in server_cleanup() only closes the main thread's connection
 *
 * Recommended Usage:
 * - Worker threads: Call quic_db_close() in thread cleanup/exit handler
 * - For lsquic streams: Connection is per-callback-thread, typically managed
 *   by the event loop's single-threaded nature (lsquic is not multi-threaded)
 *
 * In current HOFLIX architecture, this is acceptable because:
 * - lsquic uses a single-threaded event loop model
 * - All DB operations happen on the same thread as the event loop
 * - Only one TLS connection is typically active
 *
 * For future multi-threaded expansion, consider:
 * - Implementing a connection pool instead of TLS
 * - Using thread-exit callbacks (pthread_key_create with destructor)
 */
void quic_db_close(void) {
    if (tls_db) {
        sqlite3_close(tls_db);
        tls_db = NULL;
        quic_log("DEBUG", "Closed database connection for current thread");
    }
}

/**
 * @brief Get video filename from database by video ID
 * @param video_id Video ID
 * @param filename Output buffer for filename
 * @param filename_size Size of filename buffer
 * @return 0 on success, -1 if not found or error
 */
int quic_db_get_video_filename(uint32_t video_id, char *filename, size_t filename_size) {
    /*
     * FIX for Issue 19: Validate output parameters before use.
     * Prevents NULL pointer dereference and ensures we have space
     * to store at least an empty string.
     */
    if (!filename || filename_size == 0) {
        quic_log("ERROR", "get_video_filename: invalid output buffer");
        return -1;
    }

    /* Initialize output to empty string in case of early return */
    filename[0] = '\0';

    sqlite3 *db = get_db_connection();
    if (!db) {
        return -1;
    }

    const char *sql =
        "SELECT filename FROM videos WHERE id = ? AND deleted_at IS NULL";

    sqlite3_stmt *stmt;
    int rc = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        quic_log("ERROR", "Prepare failed: %s", sqlite3_errmsg(db));
        return -1;
    }

    sqlite3_bind_int(stmt, 1, (int)video_id);

    rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        const char *db_filename = safe_text(stmt, 0);
        strncpy(filename, db_filename, filename_size - 1);
        filename[filename_size - 1] = '\0';
        sqlite3_finalize(stmt);
        return 0;
    }

    sqlite3_finalize(stmt);
    return -1;  /* Not found */
}

/**
 * @brief Get video duration from database
 * @param video_id Video ID
 * @return Duration in seconds, 0 if not found, or -1 on error
 *
 * FIX for Issue 15: Consistent error handling with quic_db_get_watch_position.
 * - Returns -1 on database error (connection, prepare, or step failure)
 * - Returns 0 if video not found or duration is NULL (SQLITE_DONE)
 * - Returns the actual duration if found (SQLITE_ROW)
 */
int quic_db_get_video_duration(uint32_t video_id) {
    sqlite3 *db = get_db_connection();
    if (!db) {
        return -1;
    }

    const char *sql =
        "SELECT duration FROM videos WHERE id = ? AND deleted_at IS NULL";

    sqlite3_stmt *stmt;
    int rc = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        quic_log("ERROR", "get_video_duration prepare failed: %s", sqlite3_errmsg(db));
        return -1;
    }

    sqlite3_bind_int(stmt, 1, (int)video_id);

    int duration = 0;  /* Default to 0 if not found */
    rc = sqlite3_step(stmt);

    if (rc == SQLITE_ROW) {
        /* Found - return the stored duration */
        duration = sqlite3_column_int(stmt, 0);
    } else if (rc == SQLITE_DONE) {
        /* Not found - return 0 */
        duration = 0;
    } else {
        /* Error during step (SQLITE_BUSY, SQLITE_ERROR, etc.) */
        quic_log("ERROR", "get_video_duration step failed: %s", sqlite3_errmsg(db));
        sqlite3_finalize(stmt);
        return -1;
    }

    sqlite3_finalize(stmt);
    return duration;
}

/**
 * @brief Save or update watch position
 * @param user_id User ID
 * @param video_id Video ID
 * @param position Watch position in seconds
 * @return 0 on success, -1 on failure
 *
 * Uses SQLite UPSERT (INSERT ... ON CONFLICT) to either insert
 * a new record or update an existing one.
 */
int quic_db_save_watch_position(uint32_t user_id, uint32_t video_id, int position) {
    sqlite3 *db = get_db_connection();
    if (!db) {
        return -1;
    }

    /* Validate position is non-negative */
    if (position < 0) {
        quic_log("WARN", "Invalid position %d, setting to 0", position);
        position = 0;
    }

    const char *sql =
        "INSERT INTO watch_history (user_id, video_id, position, updated_at) "
        "VALUES (?, ?, ?, datetime('now')) "
        "ON CONFLICT(user_id, video_id) DO UPDATE SET "
        "position = excluded.position, updated_at = excluded.updated_at";

    sqlite3_stmt *stmt;
    int rc = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        quic_log("ERROR", "Prepare failed: %s", sqlite3_errmsg(db));
        return -1;
    }

    sqlite3_bind_int(stmt, 1, (int)user_id);
    sqlite3_bind_int(stmt, 2, (int)video_id);
    sqlite3_bind_int(stmt, 3, position);

    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    if (rc != SQLITE_DONE) {
        quic_log("ERROR", "Failed to save watch position: %s", sqlite3_errmsg(db));
        return -1;
    }

    quic_log("DEBUG", "Saved watch position: user=%u video=%u pos=%d",
             user_id, video_id, position);
    return 0;
}

/**
 * @brief Get watch position for a video
 * @param user_id User ID
 * @param video_id Video ID
 * @return Watch position in seconds, or 0 if not found, -1 on error
 *
 * FIX for Issue 10: Properly distinguish between error, not-found, and success.
 * - Returns -1 on database error (connection, prepare, or step failure)
 * - Returns 0 if no watch history exists (SQLITE_DONE)
 * - Returns the actual position if found (SQLITE_ROW)
 *
 * Note: A position of 0 is valid (user just started watching).
 * Callers should check for -1 to detect errors.
 */
int quic_db_get_watch_position(uint32_t user_id, uint32_t video_id) {
    sqlite3 *db = get_db_connection();
    if (!db) {
        return -1;
    }

    const char *sql =
        "SELECT position FROM watch_history WHERE user_id = ? AND video_id = ?";

    sqlite3_stmt *stmt;
    int rc = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        quic_log("ERROR", "get_watch_position prepare failed: %s", sqlite3_errmsg(db));
        return -1;
    }

    sqlite3_bind_int(stmt, 1, (int)user_id);
    sqlite3_bind_int(stmt, 2, (int)video_id);

    int position = 0;  /* Default to 0 if not found */
    rc = sqlite3_step(stmt);

    if (rc == SQLITE_ROW) {
        /* Found - return the stored position */
        position = sqlite3_column_int(stmt, 0);
    } else if (rc == SQLITE_DONE) {
        /* Not found - return 0 (start from beginning) */
        position = 0;
    } else {
        /* Error during step (SQLITE_BUSY, SQLITE_ERROR, etc.) */
        quic_log("ERROR", "get_watch_position step failed: %s", sqlite3_errmsg(db));
        sqlite3_finalize(stmt);
        return -1;
    }

    sqlite3_finalize(stmt);
    return position;
}

/**
 * @brief Verify that a video exists in the database
 * @param video_id Video ID to check
 * @return true if video exists and is active, false otherwise
 */
bool quic_db_video_exists(uint32_t video_id) {
    sqlite3 *db = get_db_connection();
    if (!db) {
        return false;
    }

    const char *sql =
        "SELECT 1 FROM videos WHERE id = ? AND deleted_at IS NULL LIMIT 1";

    sqlite3_stmt *stmt;
    int rc = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        return false;
    }

    sqlite3_bind_int(stmt, 1, (int)video_id);

    bool exists = (sqlite3_step(stmt) == SQLITE_ROW);
    sqlite3_finalize(stmt);

    return exists;
}

/**
 * @brief Verify session via database (alternative to API verification)
 * @param session_id Session ID to verify
 * @param user_id Output: User ID if valid
 * @return true if session is valid and not expired, false otherwise
 *
 * This provides a database-based session verification as an alternative
 * to the HTTP-based verification in session_verify.c. Useful when the
 * backend API is not available.
 *
 * FIX for Issue 2: Use separate statement variables for SELECT and UPDATE.
 * FIX for Issue 4: Use SQLITE_TRANSIENT instead of SQLITE_STATIC for safety.
 */
bool quic_db_verify_session(const char *session_id, uint32_t *user_id) {
    sqlite3 *db = get_db_connection();
    if (!db || !session_id || !user_id) {
        return false;
    }

    /* Validate session_id length to prevent buffer issues */
    size_t session_len = strlen(session_id);
    if (session_len == 0 || session_len > QUIC_SESSION_ID_LEN) {
        return false;
    }

    /*
     * Session timeout configuration.
     *
     * Currently hardcoded to 30 minutes. To modify:
     * 1. Change the value below, or
     * 2. Future improvement: Add to server_config_t and pass via quic_db_init()
     *
     * Recommended values:
     * - 30 minutes: Standard web session timeout
     * - 60 minutes: Extended session for video streaming
     * - 480 minutes (8h): Long-lived sessions for binge watching
     */
    const int session_timeout_minutes = 30;

    char sql[512];
    snprintf(sql, sizeof(sql),
        "SELECT user_id FROM sessions "
        "WHERE id = ? AND datetime(last_activity, '+%d minutes') > datetime('now')",
        session_timeout_minutes);

    sqlite3_stmt *select_stmt = NULL;
    int rc = sqlite3_prepare_v2(db, sql, -1, &select_stmt, NULL);
    if (rc != SQLITE_OK) {
        quic_log("ERROR", "Session verify prepare failed: %s", sqlite3_errmsg(db));
        return false;
    }

    /*
     * Use SQLITE_TRANSIENT: SQLite will make its own copy of the string.
     * This is safer than SQLITE_STATIC because the session_id pointer
     * could theoretically be invalidated (though unlikely in this context).
     */
    sqlite3_bind_text(select_stmt, 1, session_id, (int)session_len, SQLITE_TRANSIENT);

    bool valid = false;
    if (sqlite3_step(select_stmt) == SQLITE_ROW) {
        *user_id = (uint32_t)sqlite3_column_int(select_stmt, 0);
        valid = true;
    }

    /* Always finalize the select statement before proceeding */
    sqlite3_finalize(select_stmt);
    select_stmt = NULL;

    /* If session is valid, update last_activity timestamp */
    if (valid) {
        sqlite3_stmt *update_stmt = NULL;
        const char *update_sql =
            "UPDATE sessions SET last_activity = datetime('now') WHERE id = ?";

        rc = sqlite3_prepare_v2(db, update_sql, -1, &update_stmt, NULL);
        if (rc == SQLITE_OK) {
            sqlite3_bind_text(update_stmt, 1, session_id, (int)session_len, SQLITE_TRANSIENT);
            rc = sqlite3_step(update_stmt);
            if (rc != SQLITE_DONE) {
                quic_log("WARN", "Failed to update session activity: %s",
                         sqlite3_errmsg(db));
            }
            sqlite3_finalize(update_stmt);
        } else {
            quic_log("WARN", "Session update prepare failed: %s", sqlite3_errmsg(db));
        }
    }

    return valid;
}
