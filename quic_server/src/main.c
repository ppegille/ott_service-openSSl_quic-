/**
 * @file main.c
 * @brief HOFLIX QUIC/HTTP3 Server - Main Entry Point
 * @version 2.0
 *
 * Initializes the UDP socket, libevent loop, and runs the QUIC server.
 * Uses OpenSSL 3.2+ QUIC API instead of lsquic.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <errno.h>
#include <stdarg.h>
#include <time.h>
#include <limits.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")

/* Windows getopt implementation */
static char *optarg = NULL;
static int optind = 1;
static int opterr = 1;
static int optopt = 0;

static int getopt(int argc, char *const argv[], const char *optstring) {
    static int sp = 1;
    int c;
    const char *cp;

    if (sp == 1) {
        if (optind >= argc || argv[optind][0] != '-' || argv[optind][1] == '\0') {
            return -1;
        } else if (strcmp(argv[optind], "--") == 0) {
            optind++;
            return -1;
        }
    }

    optopt = c = argv[optind][sp];
    cp = strchr(optstring, c);

    if (c == ':' || cp == NULL) {
        if (opterr) {
            fprintf(stderr, "%s: illegal option -- %c\n", argv[0], c);
        }
        if (argv[optind][++sp] == '\0') {
            optind++;
            sp = 1;
        }
        return '?';
    }

    if (*++cp == ':') {
        if (argv[optind][sp + 1] != '\0') {
            optarg = &argv[optind++][sp + 1];
        } else if (++optind >= argc) {
            if (opterr) {
                fprintf(stderr, "%s: option requires an argument -- %c\n", argv[0], c);
            }
            sp = 1;
            return '?';
        } else {
            optarg = argv[optind++];
        }
        sp = 1;
    } else {
        if (argv[optind][++sp] == '\0') {
            sp = 1;
            optind++;
        }
        optarg = NULL;
    }

    return c;
}
#else
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <fcntl.h>
#endif

#include <event2/event.h>

/* OpenSSL QUIC headers */
#include <openssl/ssl.h>
#include <openssl/err.h>

#include "quic_server.h"

/* Global server context for signal handling */
static server_ctx_t *g_server = NULL;

/**
 * @brief Log message with timestamp
 */
void quic_log(const char *level, const char *fmt, ...) {
    time_t now = time(NULL);
    struct tm tm_buf;
    char time_str[32];

#ifdef _WIN32
    localtime_s(&tm_buf, &now);
#else
    localtime_r(&now, &tm_buf);
#endif
    strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", &tm_buf);

    fprintf(stderr, "[%s] [%s] ", time_str, level);

    va_list args;
    va_start(args, fmt);
    vfprintf(stderr, fmt, args);
    va_end(args);

    fprintf(stderr, "\n");
}

/**
 * @brief Signal handler for graceful shutdown
 */
static void signal_handler(int signum) {
    quic_log("INFO", "Received signal %d, shutting down...", signum);
    if (g_server) {
        g_server->running = false;
        if (g_server->event_base) {
            event_base_loopbreak(g_server->event_base);
        }
    }
}

/**
 * @brief Create and bind UDP socket
 */
static socket_t create_udp_socket(uint16_t port, struct sockaddr_in *addr) {
    socket_t sock;
    int optval = 1;

#ifdef _WIN32
    WSADATA wsa_data;
    if (WSAStartup(MAKEWORD(2, 2), &wsa_data) != 0) {
        quic_log("ERROR", "WSAStartup failed");
        return INVALID_SOCKET_VAL;
    }
#endif

    sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock == INVALID_SOCKET_VAL) {
        quic_log("ERROR", "Failed to create socket: %s", strerror(errno));
        return INVALID_SOCKET_VAL;
    }

    /* Set socket options */
    if (setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, (const char *)&optval, sizeof(optval)) < 0) {
        quic_log("WARN", "Failed to set SO_REUSEADDR: %s", strerror(errno));
    }

    /* Set non-blocking */
#ifdef _WIN32
    unsigned long nonblock = 1;
    if (ioctlsocket(sock, FIONBIO, &nonblock) != 0) {
        quic_log("ERROR", "Failed to set non-blocking: %d", WSAGetLastError());
        closesocket(sock);
        return INVALID_SOCKET_VAL;
    }
#else
    int flags = fcntl(sock, F_GETFL, 0);
    if (flags < 0 || fcntl(sock, F_SETFL, flags | O_NONBLOCK) < 0) {
        quic_log("ERROR", "Failed to set non-blocking: %s", strerror(errno));
        close(sock);
        return INVALID_SOCKET_VAL;
    }
#endif

    /* Bind socket */
    memset(addr, 0, sizeof(*addr));
    addr->sin_family = AF_INET;
    addr->sin_addr.s_addr = INADDR_ANY;
    addr->sin_port = htons(port);

    if (bind(sock, (struct sockaddr *)addr, sizeof(*addr)) < 0) {
        quic_log("ERROR", "Failed to bind to port %u: %s", port, strerror(errno));
#ifdef _WIN32
        closesocket(sock);
#else
        close(sock);
#endif
        return INVALID_SOCKET_VAL;
    }

    quic_log("INFO", "UDP socket bound to port %u", port);
    return sock;
}

/**
 * @brief Socket read callback for libevent
 *
 * Handles incoming UDP packets for QUIC processing.
 * Uses OpenSSL QUIC API for packet handling.
 */
static void socket_read_cb(evutil_socket_t fd, short events, void *arg) {
    server_ctx_t *server = (server_ctx_t *)arg;

    (void)events; /* Unused */
    (void)fd;     /* Unused - we use the BIO directly */

    /* Process QUIC events using OpenSSL */
    quic_process_events(server);
}

/**
 * @brief Timer callback for QUIC engine processing
 *
 * Periodic callback to process QUIC state machines, handle timeouts,
 * and accept new connections.
 */
static void timer_cb(evutil_socket_t fd, short events, void *arg) {
    server_ctx_t *server = (server_ctx_t *)arg;

    (void)fd;     /* Unused */
    (void)events; /* Unused */

    /* Process QUIC events using OpenSSL */
    quic_process_events(server);

    /* Accept new connections */
    conn_ctx_t *conn = quic_accept_connection(server);
    if (conn) {
        quic_log("INFO", "New QUIC connection accepted");
        /* Process the new connection */
        quic_process_connection(conn);
    }
}

/**
 * @brief Initialize the QUIC server
 *
 * Sets up UDP socket, libevent, OpenSSL QUIC context, and database.
 */
server_ctx_t *server_init(const server_config_t *config) {
    server_ctx_t *server;

    if (!config) {
        quic_log("ERROR", "NULL configuration provided");
        return NULL;
    }

    server = (server_ctx_t *)calloc(1, sizeof(server_ctx_t));
    if (!server) {
        quic_log("ERROR", "Failed to allocate server context");
        return NULL;
    }

    /* Copy configuration */
    memcpy(&server->config, config, sizeof(server_config_t));
    server->state = SERVER_STATE_INIT;
    server->running = false;
    server->sock_fd = INVALID_SOCKET_VAL;

    /* Create UDP socket */
    server->sock_fd = create_udp_socket(config->port, &server->local_addr);
    if (server->sock_fd == INVALID_SOCKET_VAL) {
        free(server);
        return NULL;
    }

    /* Initialize libevent */
    server->event_base = event_base_new();
    if (!server->event_base) {
        quic_log("ERROR", "Failed to create event base");
#ifdef _WIN32
        closesocket(server->sock_fd);
#else
        close(server->sock_fd);
#endif
        free(server);
        return NULL;
    }

    /* Add socket read event */
    server->sock_event = event_new(server->event_base, (evutil_socket_t)server->sock_fd,
                                    EV_READ | EV_PERSIST, socket_read_cb, server);
    if (!server->sock_event) {
        quic_log("ERROR", "Failed to create socket event");
        event_base_free(server->event_base);
#ifdef _WIN32
        closesocket(server->sock_fd);
#else
        close(server->sock_fd);
#endif
        free(server);
        return NULL;
    }
    event_add(server->sock_event, NULL);

    /* Add timer event for engine processing (10ms interval) */
    server->timer_event = event_new(server->event_base, -1, EV_PERSIST, timer_cb, server);
    if (server->timer_event) {
        struct timeval tv = { 0, 10000 }; /* 10ms */
        event_add(server->timer_event, &tv);
    }

    /* Initialize OpenSSL QUIC engine */
    if (quic_engine_init(server) < 0) {
        quic_log("ERROR", "Failed to initialize OpenSSL QUIC engine");
        server_cleanup(server);
        return NULL;
    }

    /* Initialize database connection */
    if (config->db_path && config->db_path[0]) {
        if (quic_db_init(config->db_path) < 0) {
            quic_log("WARN", "Failed to initialize database - continuing without DB");
            /* Continue without database - fallback behavior will be used */
        } else {
            quic_log("INFO", "Database initialized: %s", config->db_path);
        }
    }

    server->state = SERVER_STATE_RUNNING;
    quic_log("INFO", "QUIC server initialized on port %u (OpenSSL QUIC)", config->port);

    return server;
}

/**
 * @brief Run the server main loop
 */
int server_run(server_ctx_t *server) {
    if (!server || !server->event_base) {
        return -1;
    }

    server->running = true;
    g_server = server;

    /* Set up signal handlers */
    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);
#ifndef _WIN32
    signal(SIGPIPE, SIG_IGN);
#endif

    quic_log("INFO", "Starting event loop...");

    /* Run the event loop */
    while (server->running) {
        int result = event_base_loop(server->event_base, EVLOOP_ONCE);
        if (result < 0) {
            quic_log("ERROR", "Event loop error");
            break;
        }
    }

    quic_log("INFO", "Event loop stopped");
    return 0;
}

/**
 * @brief Stop the server
 */
void server_stop(server_ctx_t *server) {
    if (!server) {
        return;
    }

    quic_log("INFO", "Stopping server...");
    server->running = false;
    server->state = SERVER_STATE_STOPPING;

    if (server->event_base) {
        event_base_loopbreak(server->event_base);
    }
}

/**
 * @brief Cleanup server resources
 */
void server_cleanup(server_ctx_t *server) {
    if (!server) {
        return;
    }

    quic_log("INFO", "Cleaning up server resources...");

    /* Cleanup database connection */
    quic_db_close();

    /* Cleanup OpenSSL QUIC engine */
    quic_engine_cleanup(server);

    /* Cleanup events */
    if (server->timer_event) {
        event_free(server->timer_event);
        server->timer_event = NULL;
    }
    if (server->sock_event) {
        event_free(server->sock_event);
        server->sock_event = NULL;
    }

    /* Cleanup event base */
    if (server->event_base) {
        event_base_free(server->event_base);
        server->event_base = NULL;
    }

    /* Close socket */
    if (server->sock_fd != INVALID_SOCKET_VAL) {
#ifdef _WIN32
        closesocket(server->sock_fd);
        WSACleanup();
#else
        close(server->sock_fd);
#endif
        server->sock_fd = INVALID_SOCKET_VAL;
    }

    server->state = SERVER_STATE_STOPPED;
    free(server);

    quic_log("INFO", "Server cleanup complete");
}

/**
 * @brief Print usage information
 */
static void print_usage(const char *prog) {
    fprintf(stderr, "Usage: %s [options]\n", prog);
    fprintf(stderr, "Options:\n");
    fprintf(stderr, "  -p <port>     UDP port (default: %d)\n", QUIC_DEFAULT_PORT);
    fprintf(stderr, "  -c <path>     TLS certificate path (required)\n");
    fprintf(stderr, "  -k <path>     TLS private key path (required)\n");
    fprintf(stderr, "  -d <path>     Video directory (default: ../videos)\n");
    fprintf(stderr, "  -D <path>     Database path (default: ../data/hoflix.db)\n");
    fprintf(stderr, "  -a <host>     API host for session verification (default: localhost)\n");
    fprintf(stderr, "  -A <port>     API port (default: 443)\n");
    fprintf(stderr, "  -v            Verbose logging\n");
    fprintf(stderr, "  -h            Show this help\n");
    fprintf(stderr, "\n");
    fprintf(stderr, "This server uses OpenSSL 3.2+ QUIC API for HTTP/3 streaming.\n");
}

/**
 * @brief Main entry point
 */
int main(int argc, char *argv[]) {
    server_config_t config = {
        .port = QUIC_DEFAULT_PORT,
        .cert_path = NULL,
        .key_path = NULL,
        .video_dir = "../videos",
        .db_path = "../data/hoflix.db",
        .api_host = "localhost",
        .api_port = 443,
        .num_threads = 4,
        .verbose = false
    };

    int opt;

    /* Initialize OpenSSL */
    SSL_library_init();
    SSL_load_error_strings();
    OpenSSL_add_all_algorithms();

    /* Parse command line arguments */
    while ((opt = getopt(argc, argv, "p:c:k:d:D:a:A:vh")) != -1) {
        switch (opt) {
        case 'p': {
            char *endptr;
            long port_val = strtol(optarg, &endptr, 10);
            if (*endptr != '\0' || port_val <= 0 || port_val > 65535) {
                fprintf(stderr, "Error: Invalid port number: %s\n", optarg);
                return 1;
            }
            config.port = (uint16_t)port_val;
            break;
        }
        case 'c':
            config.cert_path = optarg;
            break;
        case 'k':
            config.key_path = optarg;
            break;
        case 'd':
            config.video_dir = optarg;
            break;
        case 'D':
            config.db_path = optarg;
            break;
        case 'a':
            config.api_host = optarg;
            break;
        case 'A': {
            char *endptr;
            long port_val = strtol(optarg, &endptr, 10);
            if (*endptr != '\0' || port_val <= 0 || port_val > 65535) {
                fprintf(stderr, "Error: Invalid API port number: %s\n", optarg);
                return 1;
            }
            config.api_port = (uint16_t)port_val;
            break;
        }
        case 'v':
            config.verbose = true;
            break;
        case 'h':
            print_usage(argv[0]);
            return 0;
        default:
            print_usage(argv[0]);
            return 1;
        }
    }

    /* Validate required arguments */
    if (!config.cert_path || !config.key_path) {
        fprintf(stderr, "Error: Certificate and key paths are required\n\n");
        print_usage(argv[0]);
        return 1;
    }

    /* Check OpenSSL version for QUIC support */
    quic_log("INFO", "OpenSSL version: %s", OpenSSL_version(OPENSSL_VERSION));

#if OPENSSL_VERSION_NUMBER < 0x30200000L
    quic_log("WARN", "OpenSSL version may not have full QUIC support (requires 3.2.0+)");
#endif

    quic_log("INFO", "HOFLIX QUIC/HTTP3 Server starting (OpenSSL QUIC)...");
    quic_log("INFO", "Port: %u, Cert: %s, Key: %s", config.port, config.cert_path, config.key_path);
    quic_log("INFO", "Video dir: %s, DB: %s", config.video_dir, config.db_path);

    /* Initialize and run server */
    server_ctx_t *server = server_init(&config);
    if (!server) {
        quic_log("ERROR", "Failed to initialize server");
        return 1;
    }

    int result = server_run(server);

    /* Cleanup */
    server_cleanup(server);

    /* Cleanup OpenSSL */
    EVP_cleanup();
    ERR_free_strings();

    quic_log("INFO", "Server shutdown complete");
    return result;
}
