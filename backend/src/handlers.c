/**
 * @file handlers.c
 * @brief API request handlers for HOFLIX
 * @version 3.0
 */

#include "hoflix.h"
#include <limits.h>  /* For INT_MAX */

/* Windows compatibility for gmtime_r */
#ifdef _WIN32
static inline struct tm *gmtime_r_compat(const time_t *timep, struct tm *result) {
    return (gmtime_s(result, timep) == 0) ? result : NULL;
}
#define gmtime_r(timep, result) gmtime_r_compat(timep, result)
#endif

/**
 * @brief Parse form data (application/x-www-form-urlencoded)
 */
static int parse_form_field(const char *body, const char *field, char *value, size_t max_len) {
    if (!body || !field || !value || max_len == 0) return -1;

    size_t field_len = strlen(field);
    const char *start = body;

    while (*start) {
        if (strncmp(start, field, field_len) == 0 && start[field_len] == '=') {
            start += field_len + 1;
            const char *end = start;
            while (*end && *end != '&') end++;

            size_t len = end - start;

            /* Cap to output buffer size */
            if (len >= max_len) len = max_len - 1;

            /* Cap to temp buffer size to prevent overflow */
            if (len >= MAX_BUFFER_SIZE) len = MAX_BUFFER_SIZE - 1;

            /* URL decode */
            char temp[MAX_BUFFER_SIZE];
            strncpy(temp, start, len);
            temp[len] = '\0';
            url_decode(temp, value, max_len);

            return 0;
        }

        /* Skip to next field */
        while (*start && *start != '&') start++;
        if (*start == '&') start++;
    }

    return -1;
}

/**
 * @brief Handle POST /api/login
 */
void handle_login(const Request *req, Response *res) {
    char username[MAX_USERNAME_SIZE] = {0};
    char password[MAX_PASSWORD_SIZE] = {0};

    /* Check request method */
    if (strcmp(req->method, "POST") != 0) {
        json_error(res, HTTP_METHOD_NOT_ALLOWED, "Method not allowed");
        return;
    }

    /* Parse login credentials from body */
    /* Support both form-urlencoded and JSON */
    if (strstr(req->content_type, "application/json") != NULL) {
        /* Parse JSON body */
        cJSON *json = cJSON_Parse(req->body);
        if (!json) {
            json_error(res, HTTP_BAD_REQUEST, "Invalid JSON");
            return;
        }

        cJSON *j_username = cJSON_GetObjectItem(json, "username");
        cJSON *j_password = cJSON_GetObjectItem(json, "password");

        if (cJSON_IsString(j_username)) {
            strncpy(username, j_username->valuestring, MAX_USERNAME_SIZE - 1);
        }
        if (cJSON_IsString(j_password)) {
            strncpy(password, j_password->valuestring, MAX_PASSWORD_SIZE - 1);
        }

        cJSON_Delete(json);
    } else {
        /* Parse form-urlencoded */
        parse_form_field(req->body, "username", username, MAX_USERNAME_SIZE);
        parse_form_field(req->body, "password", password, MAX_PASSWORD_SIZE);
    }

    /* Validate input */
    if (username[0] == '\0' || password[0] == '\0') {
        json_error(res, HTTP_BAD_REQUEST, "Username and password are required");
        return;
    }

    /* Find user */
    User user;
    if (db_find_user(username, &user) != 0) {
        json_error(res, HTTP_UNAUTHORIZED, "Invalid username or password");
        return;
    }

    /* Check if account is locked */
    if (auth_is_account_locked(&user)) {
        int remaining = auth_get_lockout_remaining(&user);
        char msg[128];
        snprintf(msg, sizeof(msg), "Account locked. Try again in %d seconds", remaining);

        res->status = HTTP_TOO_MANY_REQUESTS;
        strcpy(res->content_type, "application/json");

        cJSON *json = cJSON_CreateObject();
        if (!json) {
            res->body = strdup("{\"error\":\"Account locked\"}");
            res->body_length = res->body ? strlen(res->body) : 0;
            snprintf(res->headers, sizeof(res->headers), "Retry-After: %d\r\n", remaining);
            return;
        }

        cJSON_AddNumberToObject(json, "status", HTTP_TOO_MANY_REQUESTS);
        cJSON_AddStringToObject(json, "error", msg);
        cJSON_AddNumberToObject(json, "retry_after", remaining);
        cJSON_AddNumberToObject(json, "lockout_remaining", remaining);

        res->body = cJSON_PrintUnformatted(json);
        if (!res->body) {
            res->body = strdup("{\"error\":\"Account locked\"}");
        }
        res->body_length = res->body ? strlen(res->body) : 0;
        cJSON_Delete(json);

        /* Add Retry-After header */
        snprintf(res->headers, sizeof(res->headers), "Retry-After: %d\r\n", remaining);
        return;
    }

    /* Verify password */
    if (!auth_verify_password(password, user.password_hash)) {
        /* Increment login attempts */
        int attempts = user.login_attempts + 1;
        time_t locked_until = 0;

        if (attempts >= MAX_LOGIN_ATTEMPTS) {
            locked_until = time(NULL) + (LOCKOUT_MINUTES * 60);
            attempts = 0; /* Reset after lockout */
        }

        db_update_login_attempts(user.id, attempts, locked_until);

        if (locked_until > 0) {
            json_error(res, HTTP_TOO_MANY_REQUESTS,
                       "Too many failed attempts. Account locked for 5 minutes");
        } else {
            json_error(res, HTTP_UNAUTHORIZED, "Invalid username or password");
        }
        return;
    }

    /* Reset login attempts on successful login */
    db_update_login_attempts(user.id, 0, 0);

    /* Create session */
    Session session;
    if (session_create(user.id, &session) != 0) {
        json_error(res, HTTP_INTERNAL_ERROR, "Failed to create session");
        return;
    }

    LOG_INFO("User logged in: %s (user_id: %d)", username, user.id);

    /* Set response with cookie */
    res->status = HTTP_OK;
    strcpy(res->content_type, "application/json");

    /* Set cookie header */
    snprintf(res->headers, sizeof(res->headers),
             "Set-Cookie: session_id=%s; Path=/; Max-Age=%d; HttpOnly; Secure; SameSite=Strict\r\n",
             session.id, SESSION_TIMEOUT_MINUTES * 60);

    /* Create response body */
    cJSON *json = cJSON_CreateObject();
    if (!json) {
        res->body = strdup("{\"success\":true,\"redirect\":\"/videos\"}");
        res->body_length = res->body ? strlen(res->body) : 0;
        return;
    }

    cJSON_AddBoolToObject(json, "success", true);
    cJSON_AddStringToObject(json, "message", "Login successful");
    cJSON_AddStringToObject(json, "redirect", "/videos");

    /* User object for frontend sessionStorage */
    cJSON *user_obj = cJSON_CreateObject();
    if (user_obj) {
        cJSON_AddNumberToObject(user_obj, "id", user.id);
        cJSON_AddStringToObject(user_obj, "username", user.username);
        cJSON_AddItemToObject(json, "user", user_obj);
    }

    res->body = cJSON_PrintUnformatted(json);
    if (!res->body) {
        res->body = strdup("{\"success\":true,\"redirect\":\"/videos\"}");
    }
    res->body_length = res->body ? strlen(res->body) : 0;
    cJSON_Delete(json);
}

/**
 * @brief Handle POST /api/logout
 */
void handle_logout(const Request *req, Response *res) {
    if (strcmp(req->method, "POST") != 0) {
        json_error(res, HTTP_METHOD_NOT_ALLOWED, "Method not allowed");
        return;
    }

    /* Destroy session */
    if (req->session) {
        session_destroy(req->session->id);
        LOG_INFO("User logged out: user_id=%d", req->session->user_id);
    }

    /* Clear cookie */
    res->status = HTTP_OK;
    strcpy(res->content_type, "application/json");
    snprintf(res->headers, sizeof(res->headers),
             "Set-Cookie: session_id=; Path=/; Max-Age=0; HttpOnly; Secure; SameSite=Strict\r\n");

    cJSON *json = cJSON_CreateObject();
    if (!json) {
        res->body = strdup("{\"success\":true,\"redirect\":\"/\"}");
        res->body_length = res->body ? strlen(res->body) : 0;
        return;
    }

    cJSON_AddBoolToObject(json, "success", true);
    cJSON_AddStringToObject(json, "message", "Logout successful");
    cJSON_AddStringToObject(json, "redirect", "/");

    res->body = cJSON_PrintUnformatted(json);
    if (!res->body) {
        res->body = strdup("{\"success\":true,\"redirect\":\"/\"}");
    }
    res->body_length = res->body ? strlen(res->body) : 0;
    cJSON_Delete(json);
}

/**
 * @brief Handle GET /api/verify-session
 * Used by QUIC server to verify session validity
 */
void handle_verify_session(const Request *req, Response *res) {
    char session_id[SESSION_ID_SIZE + 1] = {0};

    /* Extract session from Authorization header */
    if (req->authorization[0] != '\0' && strncmp(req->authorization, "Bearer ", 7) == 0) {
        strncpy(session_id, req->authorization + 7, SESSION_ID_SIZE);
    } else {
        /* Try cookie as fallback */
        if (get_cookie(req->cookie, "session_id", session_id, sizeof(session_id)) != 0) {
            res->status = HTTP_UNAUTHORIZED;
            strcpy(res->content_type, "application/json");

            cJSON *json = cJSON_CreateObject();
            if (!json) {
                res->body = strdup("{\"valid\":false,\"error\":\"No session provided\"}");
                res->body_length = res->body ? strlen(res->body) : 0;
                return;
            }

            cJSON_AddBoolToObject(json, "valid", false);
            cJSON_AddStringToObject(json, "error", "No session provided");

            res->body = cJSON_PrintUnformatted(json);
            if (!res->body) {
                res->body = strdup("{\"valid\":false,\"error\":\"No session provided\"}");
            }
            res->body_length = res->body ? strlen(res->body) : 0;
            cJSON_Delete(json);
            return;
        }
    }

    /* Validate session */
    Session session;
    if (session_validate(session_id, &session) != 0) {
        res->status = HTTP_UNAUTHORIZED;
        strcpy(res->content_type, "application/json");

        cJSON *json = cJSON_CreateObject();
        if (!json) {
            res->body = strdup("{\"valid\":false,\"error\":\"Invalid or expired session\"}");
            res->body_length = res->body ? strlen(res->body) : 0;
            return;
        }

        cJSON_AddBoolToObject(json, "valid", false);
        cJSON_AddStringToObject(json, "error", "Invalid or expired session");

        res->body = cJSON_PrintUnformatted(json);
        if (!res->body) {
            res->body = strdup("{\"valid\":false,\"error\":\"Invalid or expired session\"}");
        }
        res->body_length = res->body ? strlen(res->body) : 0;
        cJSON_Delete(json);
        return;
    }

    /* Find user for username */
    User user;
    memset(&user, 0, sizeof(user));
    const char *username = "unknown";
    /* We need to query the user to get username */
    sqlite3 *conn = db_get_connection();
    if (conn) {
        sqlite3_stmt *stmt;
        const char *sql = "SELECT username FROM users WHERE id = ?";
        if (sqlite3_prepare_v2(conn, sql, -1, &stmt, NULL) == SQLITE_OK) {
            sqlite3_bind_int(stmt, 1, session.user_id);
            if (sqlite3_step(stmt) == SQLITE_ROW) {
                const char *db_username = (const char *)sqlite3_column_text(stmt, 0);
                if (db_username) {
                    strncpy(user.username, db_username, MAX_USERNAME_SIZE - 1);
                    user.username[MAX_USERNAME_SIZE - 1] = '\0';
                    username = user.username;
                }
            }
            sqlite3_finalize(stmt);
        }
    }

    /* Valid session */
    res->status = HTTP_OK;
    strcpy(res->content_type, "application/json");

    cJSON *json = cJSON_CreateObject();
    if (!json) {
        res->body = strdup("{\"valid\":true}");
        res->body_length = res->body ? strlen(res->body) : 0;
        return;
    }

    cJSON_AddBoolToObject(json, "valid", true);
    cJSON_AddNumberToObject(json, "user_id", session.user_id);
    cJSON_AddStringToObject(json, "username", username);

    res->body = cJSON_PrintUnformatted(json);
    if (!res->body) {
        res->body = strdup("{\"valid\":true}");
    }
    res->body_length = res->body ? strlen(res->body) : 0;
    cJSON_Delete(json);
}

/**
 * @brief Handle GET /api/videos
 */
void handle_get_videos(const Request *req, Response *res) {
    Video videos[100];
    int count = db_get_videos(videos, 100);

    cJSON *json = cJSON_CreateObject();
    cJSON *videos_array = cJSON_CreateArray();

    /* Check for allocation failures */
    if (!json || !videos_array) {
        if (json) cJSON_Delete(json);
        if (videos_array) cJSON_Delete(videos_array);
        json_error(res, HTTP_INTERNAL_ERROR, "Memory allocation failed");
        return;
    }

    for (int i = 0; i < count; i++) {
        cJSON *video = cJSON_CreateObject();
        if (!video) {
            continue;  /* Skip this item on allocation failure */
        }

        cJSON_AddNumberToObject(video, "id", videos[i].id);
        cJSON_AddStringToObject(video, "title", videos[i].title);
        cJSON_AddStringToObject(video, "filename", videos[i].filename);
        cJSON_AddNumberToObject(video, "duration", videos[i].duration);
        cJSON_AddNumberToObject(video, "file_size", videos[i].file_size);
        cJSON_AddStringToObject(video, "thumbnail_path", videos[i].thumbnail_path);

        /* Get watch position if user has history */
        if (req->session) {
            WatchHistory history;
            if (db_get_video_history(req->session->user_id, videos[i].id, &history) == 0) {
                cJSON_AddNumberToObject(video, "position", history.position);
            }
        }

        cJSON_AddItemToArray(videos_array, video);
    }

    cJSON_AddItemToObject(json, "videos", videos_array);
    cJSON_AddNumberToObject(json, "total", count);

    json_success(res, HTTP_OK, json);
}

/**
 * @brief Handle GET /api/videos/{id}
 */
void handle_get_video(const Request *req, Response *res, int video_id) {
    Video video;
    if (db_get_video(video_id, &video) != 0) {
        json_error(res, HTTP_NOT_FOUND, "Video not found");
        return;
    }

    cJSON *json = cJSON_CreateObject();
    cJSON *video_obj = cJSON_CreateObject();

    /* Check for allocation failures */
    if (!json || !video_obj) {
        if (json) cJSON_Delete(json);
        if (video_obj) cJSON_Delete(video_obj);
        json_error(res, HTTP_INTERNAL_ERROR, "Memory allocation failed");
        return;
    }

    cJSON_AddNumberToObject(video_obj, "id", video.id);
    cJSON_AddStringToObject(video_obj, "title", video.title);
    cJSON_AddStringToObject(video_obj, "filename", video.filename);
    cJSON_AddNumberToObject(video_obj, "duration", video.duration);
    cJSON_AddNumberToObject(video_obj, "file_size", video.file_size);
    cJSON_AddStringToObject(video_obj, "thumbnail_path", video.thumbnail_path);

    /* Get watch position if user has history */
    if (req->session) {
        WatchHistory history;
        if (db_get_video_history(req->session->user_id, video.id, &history) == 0) {
            cJSON_AddNumberToObject(video_obj, "position", history.position);
        }
    }

    cJSON_AddItemToObject(json, "video", video_obj);
    json_success(res, HTTP_OK, json);
}

/**
 * @brief Handle GET /api/history
 */
void handle_get_history(const Request *req, Response *res) {
    if (!req->session) {
        json_error(res, HTTP_UNAUTHORIZED, "Authentication required");
        return;
    }

    WatchHistory history[100];
    int count = db_get_watch_history(req->session->user_id, history, 100);

    cJSON *json = cJSON_CreateObject();
    cJSON *history_array = cJSON_CreateArray();

    /* Check for allocation failures */
    if (!json || !history_array) {
        if (json) cJSON_Delete(json);
        if (history_array) cJSON_Delete(history_array);
        json_error(res, HTTP_INTERNAL_ERROR, "Memory allocation failed");
        return;
    }

    for (int i = 0; i < count; i++) {
        cJSON *entry = cJSON_CreateObject();
        if (!entry) {
            continue;  /* Skip this item on allocation failure */
        }

        cJSON_AddNumberToObject(entry, "video_id", history[i].video_id);
        cJSON_AddNumberToObject(entry, "position", history[i].position);

        char time_buf[32];
        struct tm tm_buf;
        struct tm *tm = gmtime_r(&history[i].updated_at, &tm_buf);
        if (tm) {
            strftime(time_buf, sizeof(time_buf), "%Y-%m-%dT%H:%M:%SZ", tm);
            cJSON_AddStringToObject(entry, "updated_at", time_buf);
        } else {
            cJSON_AddStringToObject(entry, "updated_at", "1970-01-01T00:00:00Z");
        }

        cJSON_AddItemToArray(history_array, entry);
    }

    cJSON_AddItemToObject(json, "history", history_array);
    cJSON_AddNumberToObject(json, "total", count);

    json_success(res, HTTP_OK, json);
}

/**
 * @brief Handle GET /api/history/{video_id}
 */
void handle_get_video_history(const Request *req, Response *res, int video_id) {
    if (!req->session) {
        json_error(res, HTTP_UNAUTHORIZED, "Authentication required");
        return;
    }

    WatchHistory history;
    cJSON *json = cJSON_CreateObject();

    /* Check for allocation failure */
    if (!json) {
        json_error(res, HTTP_INTERNAL_ERROR, "Memory allocation failed");
        return;
    }

    if (db_get_video_history(req->session->user_id, video_id, &history) == 0) {
        cJSON_AddNumberToObject(json, "video_id", video_id);
        cJSON_AddNumberToObject(json, "position", history.position);

        char time_buf[32];
        struct tm tm_buf;
        struct tm *tm = gmtime_r(&history.updated_at, &tm_buf);
        if (tm) {
            strftime(time_buf, sizeof(time_buf), "%Y-%m-%dT%H:%M:%SZ", tm);
            cJSON_AddStringToObject(json, "updated_at", time_buf);
        } else {
            cJSON_AddStringToObject(json, "updated_at", "1970-01-01T00:00:00Z");
        }
    } else {
        cJSON_AddNumberToObject(json, "video_id", video_id);
        cJSON_AddNumberToObject(json, "position", 0);
    }

    json_success(res, HTTP_OK, json);
}

/**
 * @brief Handle PUT /api/history/{video_id}
 */
void handle_save_history(const Request *req, Response *res, int video_id) {
    if (!req->session) {
        json_error(res, HTTP_UNAUTHORIZED, "Authentication required");
        return;
    }

    /* Parse position from body */
    int position = 0;
    bool position_found = false;

    if (strstr(req->content_type, "application/json") != NULL) {
        cJSON *json = cJSON_Parse(req->body);
        if (!json) {
            /*
             * BUG FIX: Return error on malformed JSON instead of silently using position=0.
             * Previously, malformed JSON would result in saving position 0, corrupting
             * the user's actual watch position. This could happen if:
             * 1. Network issues truncate the request body
             * 2. Client sends malformed JSON
             */
            json_error(res, HTTP_BAD_REQUEST, "Invalid JSON in request body");
            return;
        }

        cJSON *j_position = cJSON_GetObjectItem(json, "position");
        if (cJSON_IsNumber(j_position)) {
            /*
             * FIX for Issue 28: Use valuedouble instead of valueint.
             * cJSON's valueint is an int which could truncate large values.
             * valuedouble preserves the full numeric precision.
             * We then validate the range before casting to int.
             */
            double pos_value = j_position->valuedouble;

            /* Validate range: must be non-negative and within INT_MAX */
            if (pos_value < 0) {
                position = 0;
            } else if (pos_value > (double)INT_MAX) {
                position = INT_MAX;  /* Cap at INT_MAX */
            } else {
                position = (int)pos_value;
            }
            position_found = true;
        }
        cJSON_Delete(json);

        if (!position_found) {
            json_error(res, HTTP_BAD_REQUEST, "Missing 'position' field in request");
            return;
        }
    } else {
        /* Reject non-JSON content types for this endpoint */
        json_error(res, HTTP_BAD_REQUEST, "Content-Type must be application/json");
        return;
    }

    /* Validate video exists */
    Video video;
    if (db_get_video(video_id, &video) != 0) {
        json_error(res, HTTP_NOT_FOUND, "Video not found");
        return;
    }

    /* Save position */
    if (db_save_watch_position(req->session->user_id, video_id, position) != 0) {
        json_error(res, HTTP_INTERNAL_ERROR, "Failed to save watch position");
        return;
    }

    cJSON *json = cJSON_CreateObject();

    /* Check for allocation failure */
    if (!json) {
        json_error(res, HTTP_INTERNAL_ERROR, "Memory allocation failed");
        return;
    }

    cJSON_AddBoolToObject(json, "success", true);
    cJSON_AddStringToObject(json, "message", "Position saved");
    cJSON_AddNumberToObject(json, "video_id", video_id);
    cJSON_AddNumberToObject(json, "position", position);

    json_success(res, HTTP_OK, json);
}

/**
 * @brief Safe wrapper for sqlite3_column_text that handles NULL
 */
static const char *safe_column_text(sqlite3_stmt *stmt, int col) {
    const char *text = (const char *)sqlite3_column_text(stmt, col);
    return text ? text : "";
}

/**
 * @brief Handle GET /api/recommendations
 */
void handle_recommendations(const Request *req, Response *res) {
    if (!req->session) {
        json_error(res, HTTP_UNAUTHORIZED, "Authentication required");
        return;
    }

    sqlite3 *conn = db_get_connection();
    if (!conn) {
        json_error(res, HTTP_INTERNAL_ERROR, "Database error");
        return;
    }

    cJSON *json = cJSON_CreateObject();
    cJSON *watching_array = cJSON_CreateArray();
    cJSON *recent_array = cJSON_CreateArray();

    /* Check for allocation failures */
    if (!json || !watching_array || !recent_array) {
        if (json) cJSON_Delete(json);
        if (watching_array) cJSON_Delete(watching_array);
        if (recent_array) cJSON_Delete(recent_array);
        json_error(res, HTTP_INTERNAL_ERROR, "Memory allocation failed");
        return;
    }

    /* Section 1: Currently Watching (1% < progress < 95%) */
    {
        const char *sql =
            "SELECT v.id, v.title, v.duration, v.file_size, v.thumbnail_path, h.position "
            "FROM videos v "
            "INNER JOIN watch_history h ON v.id = h.video_id "
            "WHERE h.user_id = ? AND v.deleted_at IS NULL "
            "AND v.duration > 0 "
            "AND (h.position * 100.0 / v.duration) > 1 "
            "AND (h.position * 100.0 / v.duration) < 95 "
            "ORDER BY h.updated_at DESC LIMIT 10";

        sqlite3_stmt *stmt;
        if (sqlite3_prepare_v2(conn, sql, -1, &stmt, NULL) == SQLITE_OK) {
            sqlite3_bind_int(stmt, 1, req->session->user_id);

            while (sqlite3_step(stmt) == SQLITE_ROW) {
                cJSON *video = cJSON_CreateObject();
                if (!video) {
                    continue;  /* Skip this item on allocation failure */
                }
                cJSON_AddNumberToObject(video, "id", sqlite3_column_int(stmt, 0));
                cJSON_AddStringToObject(video, "title", safe_column_text(stmt, 1));
                cJSON_AddNumberToObject(video, "duration", sqlite3_column_int(stmt, 2));
                cJSON_AddNumberToObject(video, "file_size", sqlite3_column_int64(stmt, 3));
                cJSON_AddStringToObject(video, "thumbnail_path", safe_column_text(stmt, 4));
                cJSON_AddNumberToObject(video, "progress", sqlite3_column_int(stmt, 5));
                cJSON_AddItemToArray(watching_array, video);
            }
            sqlite3_finalize(stmt);
        }
    }

    /* Section 2: Recently Added (not yet watched or just started) */
    {
        const char *sql =
            "SELECT v.id, v.title, v.duration, v.file_size, v.thumbnail_path "
            "FROM videos v "
            "LEFT JOIN watch_history h ON v.id = h.video_id AND h.user_id = ? "
            "WHERE v.deleted_at IS NULL "
            "AND (h.id IS NULL OR (v.duration > 0 AND (h.position * 100.0 / v.duration) <= 1)) "
            "ORDER BY v.created_at DESC LIMIT 10";

        sqlite3_stmt *stmt;
        if (sqlite3_prepare_v2(conn, sql, -1, &stmt, NULL) == SQLITE_OK) {
            sqlite3_bind_int(stmt, 1, req->session->user_id);

            while (sqlite3_step(stmt) == SQLITE_ROW) {
                cJSON *video = cJSON_CreateObject();
                if (!video) {
                    continue;  /* Skip this item on allocation failure */
                }
                cJSON_AddNumberToObject(video, "id", sqlite3_column_int(stmt, 0));
                cJSON_AddStringToObject(video, "title", safe_column_text(stmt, 1));
                cJSON_AddNumberToObject(video, "duration", sqlite3_column_int(stmt, 2));
                cJSON_AddNumberToObject(video, "file_size", sqlite3_column_int64(stmt, 3));
                cJSON_AddStringToObject(video, "thumbnail_path", safe_column_text(stmt, 4));
                cJSON_AddItemToArray(recent_array, video);
            }
            sqlite3_finalize(stmt);
        }
    }

    /* Response format matching frontend expectations */
    cJSON_AddItemToObject(json, "watching", watching_array);
    cJSON_AddItemToObject(json, "recent", recent_array);

    json_success(res, HTTP_OK, json);
}
