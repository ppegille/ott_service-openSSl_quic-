/**
 * @file main.c
 * @brief HOFLIX FastCGI API Server Entry Point
 * @version 3.0
 */

#include "hoflix.h"

/* Global database path */
static const char *DB_PATH = "data/hoflix.db";

/**
 * @brief Main entry point for FastCGI server
 */
int main(void) {
    Request request;
    Response response;

    LOG_INFO("HOFLIX API Server v%s starting...", HOFLIX_VERSION);

    /* Initialize database connection */
    if (db_init(DB_PATH) != 0) {
        LOG_ERROR("Failed to initialize database");
        return 1;
    }

    LOG_INFO("Database connected: %s", DB_PATH);

    /* Initialize and run video scanner */
    if (video_scanner_init() == 0) {
        LOG_INFO("Starting video folder scan...");
        int scanned = video_scanner_scan();
        if (scanned >= 0) {
            LOG_INFO("Video scan complete: %d videos processed", scanned);
        } else {
            LOG_WARN("Video scan encountered errors");
        }
    } else {
        LOG_WARN("Video scanner initialization failed - ffmpeg may not be installed");
    }

    /* Cleanup expired sessions on startup */
    int cleaned = db_cleanup_expired_sessions();
    if (cleaned > 0) {
        LOG_INFO("Cleaned up %d expired sessions", cleaned);
    }

    /* Initialize router */
    router_init();

    LOG_INFO("Router initialized, accepting connections...");

    /* FastCGI request loop */
    while (FCGI_Accept() >= 0) {
        /* Initialize response */
        memset(&response, 0, sizeof(Response));
        response.status = HTTP_OK;
        strcpy(response.content_type, "application/json");

        /* Parse incoming request */
        if (parse_request(&request) != 0) {
            json_error(&response, HTTP_BAD_REQUEST, "Failed to parse request");
            send_response(&response);
            /*
             * BUG FIX: Free response.body before continue to prevent memory leak.
             * json_error allocates memory for response.body which must be freed.
             */
            if (response.body) {
                free(response.body);
                response.body = NULL;
            }
            continue;
        }

        LOG_DEBUG("Request: %s %s", request.method, request.uri);

        /* Route and handle request */
        router_handle(&request, &response);

        /* Send response */
        send_response(&response);

        /* Free response body if allocated */
        if (response.body) {
            free(response.body);
            response.body = NULL;
        }

        /* Free session if allocated */
        if (request.session) {
            free(request.session);
            request.session = NULL;
        }
    }

    /* Cleanup */
    db_close();
    LOG_INFO("Server shutdown complete");

    return 0;
}
