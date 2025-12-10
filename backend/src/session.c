/**
 * @file session.c
 * @brief Session management for HOFLIX
 * @version 3.0
 */

#include "hoflix.h"

/**
 * @brief Create new session for user
 */
int session_create(int user_id, Session *session) {
    if (!session) {
        return -1;
    }

    /* Generate session ID */
    if (auth_generate_session_id(session->id) != 0) {
        LOG_ERROR("Failed to generate session ID");
        return -1;
    }

    session->user_id = user_id;
    session->created_at = time(NULL);
    session->last_activity = session->created_at;

    /* Store in database */
    if (db_create_session(session) != 0) {
        LOG_ERROR("Failed to store session in database");
        return -1;
    }

    /* Cleanup expired sessions on login (lazy cleanup) */
    int cleaned = db_cleanup_expired_sessions();
    if (cleaned > 0) {
        LOG_DEBUG("Cleaned up %d expired sessions", cleaned);
    }

    return 0;
}

/**
 * @brief Validate session
 */
int session_validate(const char *session_id, Session *session) {
    if (!session_id || !session) {
        return -1;
    }

    /* Find session in database */
    if (db_find_session(session_id, session) != 0) {
        LOG_DEBUG("Session not found: %s", session_id);
        return -1;
    }

    /* Check if session has expired */
    time_t now = time(NULL);
    time_t expiry = session->last_activity + (SESSION_TIMEOUT_MINUTES * 60);

    if (now > expiry) {
        LOG_DEBUG("Session expired: %s", session_id);
        /* Delete expired session */
        db_delete_session(session_id);
        return -1;
    }

    /* Update last activity */
    session->last_activity = now;
    db_update_session_activity(session_id);

    return 0;
}

/**
 * @brief Destroy session
 */
int session_destroy(const char *session_id) {
    if (!session_id) {
        return -1;
    }

    /* Cleanup expired sessions on logout (lazy cleanup) */
    db_cleanup_expired_sessions();

    return db_delete_session(session_id);
}

/**
 * @brief Update session activity timestamp
 */
int session_touch(const char *session_id) {
    if (!session_id) {
        return -1;
    }

    return db_update_session_activity(session_id);
}
