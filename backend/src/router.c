/**
 * @file router.c
 * @brief URL routing for HOFLIX API
 * @version 3.0
 */

#include "hoflix.h"
#include <errno.h>
#include <limits.h>

/* Route table entry */
typedef struct {
    const char *pattern;
    const char *method;
    void (*handler)(const Request *, Response *);
    bool requires_auth;
    bool has_param;
} Route;

/* Forward declarations for handlers with parameters */
static void route_video_detail(const Request *req, Response *res);
static void route_history_video(const Request *req, Response *res);

/* Route table */
static Route routes[] = {
    /* Authentication - no auth required */
    { "/api/login",          "POST", handle_login,          false, false },
    { "/api/logout",         "POST", handle_logout,         true,  false },
    { "/api/verify-session", "GET",  handle_verify_session, false, false },

    /* Videos - auth required */
    { "/api/videos",         "GET",  handle_get_videos,     true,  false },
    { "/api/videos/",        "GET",  route_video_detail,    true,  true  },

    /* History - auth required */
    { "/api/history",        "GET",  handle_get_history,    true,  false },
    { "/api/history/",       "GET",  route_history_video,   true,  true  },
    { "/api/history/",       "POST", route_history_video,   true,  true  },
    { "/api/history/",       "PUT",  route_history_video,   true,  true  },

    /* Recommendations - auth required */
    { "/api/recommendations", "GET", handle_recommendations, true, false },

    /* Sentinel */
    { NULL, NULL, NULL, false, false }
};

/**
 * @brief Extract session from request
 */
static Session *extract_session(const Request *request) {
    char session_id[SESSION_ID_SIZE + 1] = {0};

    /* Try cookie first */
    if (request->cookie[0] != '\0') {
        if (get_cookie(request->cookie, "session_id", session_id, sizeof(session_id)) == 0) {
            Session *session = malloc(sizeof(Session));
            if (session && session_validate(session_id, session) == 0) {
                return session;
            }
            free(session);
        }
    }

    /* Try Authorization header (for QUIC server) */
    if (request->authorization[0] != '\0') {
        /* Format: Bearer <session_id> */
        if (strncmp(request->authorization, "Bearer ", 7) == 0) {
            strncpy(session_id, request->authorization + 7, SESSION_ID_SIZE);
            session_id[SESSION_ID_SIZE] = '\0';

            Session *session = malloc(sizeof(Session));
            if (session && session_validate(session_id, session) == 0) {
                return session;
            }
            free(session);
        }
    }

    return NULL;
}

/**
 * @brief Extract numeric parameter from path
 */
static int extract_path_param(const char *uri, const char *prefix) {
    size_t prefix_len = strlen(prefix);
    if (strncmp(uri, prefix, prefix_len) != 0) {
        return -1;
    }

    const char *param_start = uri + prefix_len;
    char *end;

    /* Reset errno before calling strtol */
    errno = 0;
    long value = strtol(param_start, &end, 10);

    /* Check that we parsed a valid number and reached end or query string */
    if (end == param_start || (*end != '\0' && *end != '?' && *end != '/')) {
        return -1;
    }

    /* Check for overflow/underflow */
    if (errno == ERANGE || value < 0 || value > INT_MAX) {
        return -1;
    }

    return (int)value;
}

/**
 * @brief Handler for /api/videos/{id}
 */
static void route_video_detail(const Request *req, Response *res) {
    int video_id = extract_path_param(req->uri, "/api/videos/");
    if (video_id < 0) {
        json_error(res, HTTP_BAD_REQUEST, "Invalid video ID");
        return;
    }
    handle_get_video(req, res, video_id);
}

/**
 * @brief Handler for /api/history/{video_id}
 */
static void route_history_video(const Request *req, Response *res) {
    int video_id = extract_path_param(req->uri, "/api/history/");
    if (video_id < 0) {
        json_error(res, HTTP_BAD_REQUEST, "Invalid video ID");
        return;
    }

    if (strcmp(req->method, "GET") == 0) {
        handle_get_video_history(req, res, video_id);
    } else if (strcmp(req->method, "POST") == 0 || strcmp(req->method, "PUT") == 0) {
        handle_save_history(req, res, video_id);
    } else {
        json_error(res, HTTP_METHOD_NOT_ALLOWED, "Method not allowed");
    }
}

/**
 * @brief Match route pattern
 */
static bool match_route(const char *uri, const Route *route) {
    if (route->has_param) {
        /* Prefix match for routes with parameters */
        return strncmp(uri, route->pattern, strlen(route->pattern)) == 0;
    } else {
        /* Exact match */
        return strcmp(uri, route->pattern) == 0;
    }
}

/**
 * @brief Initialize router
 */
void router_init(void) {
    LOG_INFO("Router initialized with %zu routes",
             sizeof(routes) / sizeof(routes[0]) - 1);
}

/**
 * @brief Route and handle HTTP request
 */
void router_handle(const Request *request, Response *response) {
    /* Cast away const for session assignment */
    Request *req = (Request *)request;

    LOG_DEBUG("Routing: %s %s", request->method, request->uri);

    /* Find matching route */
    for (int i = 0; routes[i].pattern != NULL; i++) {
        Route *route = &routes[i];

        /* Check URI match */
        if (!match_route(request->uri, route)) {
            continue;
        }

        /* Check method match */
        if (strcmp(request->method, route->method) != 0) {
            /* URI matches but method doesn't - continue to find exact match */
            continue;
        }

        /* Check authentication */
        if (route->requires_auth) {
            req->session = extract_session(request);
            if (!req->session) {
                json_error(response, HTTP_UNAUTHORIZED, "Authentication required");
                return;
            }
        }

        /* Call handler */
        route->handler(request, response);
        /* Note: session memory is freed in main.c after response is sent */
        return;
    }

    /* No route found */
    json_error(response, HTTP_NOT_FOUND, "Endpoint not found");
}
