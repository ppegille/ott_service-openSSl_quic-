/**
 * @file stream_handler.c
 * @brief HOFLIX QUIC/HTTP3 Server - Stream Management
 * @version 3.0
 *
 * Handles stream lifecycle and data transfer for video streaming.
 * Uses OpenSSL 3.5+ QUIC Server API (SSL_read_ex/SSL_write_ex).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

#ifdef _WIN32
#include <winsock2.h>
#include <io.h>
#include <sys/types.h>
#define close _close
#define read _read
#define lseek _lseeki64
/* Windows uses __int64 for file offsets with _lseeki64 */
typedef __int64 off_t;
#else
#include <unistd.h>
#include <sys/types.h>
#endif

/* Use a smaller, safer chunk size for stack allocation */
#define SAFE_CHUNK_SIZE (64 * 1024)  /* 64KB - safer for stack */

/* OpenSSL QUIC headers */
#include <openssl/ssl.h>
#include <openssl/err.h>
#include <openssl/quic.h>

#include "quic_server.h"

/* ============================================================================
 * Stream Context Management
 * ============================================================================ */

/**
 * @brief Create new stream context
 *
 * Creates a new stream context for handling HTTP/3 requests over QUIC.
 * Uses OpenSSL SSL object for QUIC stream I/O.
 */
stream_ctx_t *stream_ctx_create(conn_ctx_t *conn_ctx, SSL *stream) {
    stream_ctx_t *ctx;

    if (!conn_ctx || !stream) {
        return NULL;
    }

    ctx = (stream_ctx_t *)calloc(1, sizeof(stream_ctx_t));
    if (!ctx) {
        quic_log("ERROR", "Failed to allocate stream context");
        return NULL;
    }

    ctx->conn_ctx = conn_ctx;
    ctx->stream = stream;
    ctx->type = STREAM_TYPE_REQUEST;
    ctx->headers_complete = false;
    ctx->headers_sent = false;
    ctx->video_fd = -1;
    ctx->video_id = 0;
    ctx->file_size = 0;
    ctx->current_offset = 0;
    ctx->end_offset = 0;

    /* Initialize request struct */
    memset(&ctx->request, 0, sizeof(ctx->request));
    ctx->request.range_start = 0;
    ctx->request.range_end = -1;
    ctx->request.has_range = false;

    /* Allocate read buffer */
    ctx->read_buf = (unsigned char *)malloc(QUIC_READ_BUFFER_SIZE);
    if (!ctx->read_buf) {
        quic_log("ERROR", "Failed to allocate read buffer");
        free(ctx);
        return NULL;
    }
    ctx->read_buf_size = QUIC_READ_BUFFER_SIZE;
    ctx->read_buf_used = 0;

    /* Allocate write buffer */
    ctx->write_buf = (unsigned char *)malloc(QUIC_WRITE_BUFFER_SIZE);
    if (!ctx->write_buf) {
        quic_log("ERROR", "Failed to allocate write buffer");
        free(ctx->read_buf);
        free(ctx);
        return NULL;
    }
    ctx->write_buf_size = QUIC_WRITE_BUFFER_SIZE;
    ctx->write_buf_used = 0;

    return ctx;
}

/**
 * @brief Destroy stream context
 *
 * Cleans up stream resources including video file handle and buffers.
 * Note: The SSL stream object is managed by the connection, not freed here.
 */
void stream_ctx_destroy(stream_ctx_t *stream_ctx) {
    if (!stream_ctx) {
        return;
    }

    /* Close video file if open */
    if (stream_ctx->video_fd >= 0) {
        close(stream_ctx->video_fd);
        stream_ctx->video_fd = -1;
    }

    /* Free buffers */
    if (stream_ctx->read_buf) {
        free(stream_ctx->read_buf);
        stream_ctx->read_buf = NULL;
    }

    if (stream_ctx->write_buf) {
        free(stream_ctx->write_buf);
        stream_ctx->write_buf = NULL;
    }

    free(stream_ctx);
}

/* ============================================================================
 * Stream Event Handlers
 * ============================================================================ */

/**
 * @brief Handle stream read event
 *
 * Reads data from the QUIC stream using OpenSSL 3.5+ SSL_read_ex().
 * Parses HTTP request and routes to appropriate handler.
 */
void stream_on_read(stream_ctx_t *stream_ctx) {
    if (!stream_ctx || !stream_ctx->stream) {
        return;
    }

    /* Read data from stream using OpenSSL 3.5+ SSL_read_ex */
    unsigned char buf[4096];
    size_t bytes_read = 0;
    int ret;
    bool stream_fin_received = false;

    while (1) {
        ret = SSL_read_ex(stream_ctx->stream, buf, sizeof(buf), &bytes_read);

        if (ret == 1 && bytes_read > 0) {
            /* Accumulate data in read buffer */
            if (stream_ctx->read_buf_used + bytes_read <= stream_ctx->read_buf_size) {
                memcpy(stream_ctx->read_buf + stream_ctx->read_buf_used, buf, bytes_read);
                stream_ctx->read_buf_used += bytes_read;
            } else {
                /*
                 * Buffer overflow handling:
                 * Send an error response and close the stream.
                 */
                quic_log("WARN", "Read buffer overflow - rejecting request");
                http3_send_error(stream_ctx, HTTP3_STATUS_BAD_REQUEST,
                                 "Request too large");
                return;
            }
        }
        else if (ret == 1 && bytes_read == 0) {
            /* End of stream data (FIN received) */
            stream_fin_received = true;
            break;
        }
        else {
            /*
             * OpenSSL SSL_read_ex error handling:
             * Check SSL_get_error() for the actual error type.
             */
            int ssl_err = SSL_get_error(stream_ctx->stream, ret);
            if (ssl_err == SSL_ERROR_WANT_READ || ssl_err == SSL_ERROR_WANT_WRITE) {
                /* Non-blocking operation would block, try again later */
                break;
            }
            else if (ssl_err == SSL_ERROR_ZERO_RETURN) {
                /* Clean shutdown, treat as FIN */
                stream_fin_received = true;
                break;
            }
            else {
                /* Real error occurred */
                quic_log("ERROR", "SSL_read_ex error: %s", quic_ssl_error_string());
                break;
            }
        }
    }

    /* Check if headers are complete */
    if (!stream_ctx->headers_complete) {
        /* Try to parse headers from accumulated data */
        if (stream_ctx->read_buf_used > 0) {
            if (http3_parse_headers(stream_ctx, stream_ctx->read_buf,
                                    stream_ctx->read_buf_used) == 0) {
                stream_ctx->headers_complete = true;
            }
        }

        if (!stream_ctx->headers_complete) {
            /* Headers not yet complete, wait for more data */
            return;
        }
    }

    /* Route based on method */
    if (strcmp(stream_ctx->request.method, "GET") == 0) {
        /* GET requests don't have body, process immediately */
        if (http3_handle_get(stream_ctx) < 0) {
            /* Error already sent */
        }
    }
    else if (strcmp(stream_ctx->request.method, "POST") == 0) {
        /*
         * For POST requests, wait for complete body (FIN) before processing.
         */
        if (!stream_fin_received) {
            /* Body not complete yet, wait for more data */
            return;
        }
        if (http3_handle_post(stream_ctx, stream_ctx->read_buf, stream_ctx->read_buf_used) < 0) {
            /* Error already sent */
        }
    }
    else if (strcmp(stream_ctx->request.method, "OPTIONS") == 0) {
        /* CORS preflight */
        http3_send_headers(stream_ctx, HTTP3_STATUS_OK, NULL, 0);
        /* Stream will be closed by caller */
    }
    else {
        /*
         * Use HTTP 405 Method Not Allowed for unsupported HTTP methods.
         */
        http3_send_error(stream_ctx, HTTP3_STATUS_METHOD_NOT_ALLOWED, "Method not allowed");
    }
}

/**
 * @brief Handle stream write event
 *
 * Writes video data to the QUIC stream using OpenSSL 3.5+ SSL_write_ex().
 * Handles both video streaming and regular buffer flushing.
 */
void stream_on_write(stream_ctx_t *stream_ctx) {
    if (!stream_ctx || !stream_ctx->stream) {
        return;
    }

    /* Handle video streaming */
    if (stream_ctx->type == STREAM_TYPE_VIDEO && stream_ctx->video_fd >= 0) {
        ssize_t written = stream_write_video_chunk(stream_ctx);

        if (written < 0) {
            /* Error occurred */
            quic_log("ERROR", "Failed to write video chunk");
            /* Stream will be cleaned up by caller */
            return;
        }

        if (written == 0) {
            /* Streaming complete */
            quic_log("INFO", "Video streaming complete for video %u", stream_ctx->video_id);

            /* Close video file */
            close(stream_ctx->video_fd);
            stream_ctx->video_fd = -1;

            /*
             * Signal end of stream using SSL_stream_conclude() for OpenSSL 3.5+
             * This sends the FIN flag to indicate stream completion.
             */
            SSL_stream_conclude(stream_ctx->stream, 0);
        }

        return;
    }

    /* Handle regular write buffer flush using SSL_write_ex */
    if (stream_ctx->write_buf_used > 0) {
        size_t bytes_written = 0;
        int ret = SSL_write_ex(stream_ctx->stream,
                               stream_ctx->write_buf,
                               stream_ctx->write_buf_used,
                               &bytes_written);
        if (ret == 1 && bytes_written > 0) {
            /* Shift remaining data */
            if (bytes_written < stream_ctx->write_buf_used) {
                memmove(stream_ctx->write_buf,
                        stream_ctx->write_buf + bytes_written,
                        stream_ctx->write_buf_used - bytes_written);
            }
            stream_ctx->write_buf_used -= bytes_written;
        }
        else {
            /* Check for non-fatal errors */
            int ssl_err = SSL_get_error(stream_ctx->stream, ret);
            if (ssl_err != SSL_ERROR_WANT_READ && ssl_err != SSL_ERROR_WANT_WRITE) {
                quic_log("ERROR", "SSL_write_ex error: %s", quic_ssl_error_string());
            }
        }
    }
}

/**
 * @brief Write video chunk to stream
 * @return Bytes written, 0 if complete, -1 on error
 *
 * Uses OpenSSL 3.5+ SSL_write_ex() for QUIC stream I/O.
 * Uses SAFE_CHUNK_SIZE (64KB) to prevent stack overflow.
 */
ssize_t stream_write_video_chunk(stream_ctx_t *stream_ctx) {
    if (!stream_ctx || stream_ctx->video_fd < 0) {
        return -1;
    }

    /* Check if we've reached the end */
    if (stream_ctx->current_offset > stream_ctx->end_offset) {
        return 0;  /* Complete */
    }

    /* Calculate how much to read - use safe chunk size to avoid stack overflow */
    int64_t remaining = stream_ctx->end_offset - stream_ctx->current_offset + 1;
    size_t to_read = (remaining < SAFE_CHUNK_SIZE) ? (size_t)remaining : SAFE_CHUNK_SIZE;

    /* Read from file - using safe chunk size for stack allocation */
    unsigned char chunk[SAFE_CHUNK_SIZE];
    ssize_t nread = read(stream_ctx->video_fd, chunk, to_read);

    if (nread < 0) {
        quic_log("ERROR", "Failed to read video file: %s", strerror(errno));
        return -1;
    }

    if (nread == 0) {
        /* Unexpected EOF */
        quic_log("WARN", "Unexpected EOF in video file");
        return 0;
    }

    /* Write to stream using OpenSSL 3.5+ SSL_write_ex */
    size_t bytes_written = 0;
    int ret = SSL_write_ex(stream_ctx->stream, chunk, (size_t)nread, &bytes_written);

    if (ret != 1 || bytes_written == 0) {
        /*
         * OpenSSL SSL_write_ex error handling:
         * Check SSL_get_error() for the actual error type.
         */
        int ssl_err = SSL_get_error(stream_ctx->stream, ret);

        if (ssl_err == SSL_ERROR_WANT_READ || ssl_err == SSL_ERROR_WANT_WRITE) {
            /*
             * Non-blocking operation would block.
             * We've already read `nread` bytes from the file,
             * advancing the file position. We MUST seek back so the next call
             * reads the same data.
             */
            if (lseek(stream_ctx->video_fd, -nread, SEEK_CUR) == (off_t)-1) {
                quic_log("ERROR", "Failed to seek back after write block: %s", strerror(errno));
                return -1;  /* Fatal error - cannot continue streaming */
            }
            quic_log("DEBUG", "SSL_write_ex would block, seeked back %zd bytes, will retry later", nread);
            return 1;  /* Still have data to send, try again later */
        }
        else {
            /* Real error occurred */
            quic_log("ERROR", "SSL_write_ex error: %s", quic_ssl_error_string());
            return -1;
        }
    }

    /* Update offset */
    stream_ctx->current_offset += (int64_t)bytes_written;

    /* If we wrote less than read, we need to seek back */
    if ((ssize_t)bytes_written < nread) {
        /* Seek back to unwritten position */
        int64_t seek_back = nread - (ssize_t)bytes_written;
        stream_ctx->current_offset -= seek_back;

        if (lseek(stream_ctx->video_fd, -seek_back, SEEK_CUR) == (off_t)-1) {
            quic_log("ERROR", "Failed to seek video file: %s", strerror(errno));
            return -1;  /* Fatal error - cannot continue streaming */
        }
    }

    /* Check if more data to send */
    if (stream_ctx->current_offset <= stream_ctx->end_offset) {
        return (ssize_t)bytes_written;  /* More data pending */
    }

    return 0;  /* Complete */
}

/* Session verification is implemented in session_verify.c */
