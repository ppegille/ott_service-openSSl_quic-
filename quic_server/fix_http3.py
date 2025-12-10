#!/usr/bin/env python3
"""Fix http3_handler.c to use lsxpack_header_set_offset2 API"""

import os

# Path to the file
file_path = os.path.join(os.path.dirname(__file__), 'src', 'http3_handler.c')

# Read the file
with open(file_path, 'r', encoding='utf-8') as f:
    content = f.read()

# Old function pattern (simpler matching)
old_pattern = '''/* ============================================================================
 * HTTP/3 Response Helpers
 * ============================================================================ */

/**
 * @brief Build HTTP/3 response headers
 *
 * Uses per-stream buffers in stream_ctx to ensure header values remain valid
 * until lsquic finishes processing them. This is thread-safe for concurrent
 * stream handling.
 */
static int build_response_headers(stream_ctx_t *stream_ctx, int status,
                                   const char *content_type, int64_t content_length,
                                   int64_t range_start, int64_t range_end, int64_t total_size) {
    /*
     * THREAD-SAFETY FIX: Use per-stream buffers instead of static buffers.
     * This ensures each stream has its own header value storage, preventing
     * data races when multiple streams send headers concurrently.
     */
    snprintf(stream_ctx->hdr_status_str, sizeof(stream_ctx->hdr_status_str), "%d", status);

    /* Prepare headers for lsquic */
    struct lsxpack_header headers[8];
    int num_headers = 0;

    /* :status */
    lsxpack_header_set_ptr(&headers[num_headers], ":status", 7,
                           stream_ctx->hdr_status_str, strlen(stream_ctx->hdr_status_str));
    num_headers++;

    /* content-type */
    if (content_type && content_type[0]) {
        lsxpack_header_set_ptr(&headers[num_headers], "content-type", 12,
                               content_type, strlen(content_type));
        num_headers++;
    }

    /* content-length */
    if (content_length >= 0) {
        snprintf(stream_ctx->hdr_content_len_str, sizeof(stream_ctx->hdr_content_len_str),
                 "%lld", (long long)content_length);
        lsxpack_header_set_ptr(&headers[num_headers], "content-length", 14,
                               stream_ctx->hdr_content_len_str, strlen(stream_ctx->hdr_content_len_str));
        num_headers++;
    }

    /* content-range for 206 responses */
    if (status == HTTP3_STATUS_PARTIAL_CONTENT && total_size > 0) {
        snprintf(stream_ctx->hdr_content_range_str, sizeof(stream_ctx->hdr_content_range_str),
                 "bytes %lld-%lld/%lld",
                 (long long)range_start, (long long)range_end, (long long)total_size);
        lsxpack_header_set_ptr(&headers[num_headers], "content-range", 13,
                               stream_ctx->hdr_content_range_str, strlen(stream_ctx->hdr_content_range_str));
        num_headers++;
    }

    /*
     * IMPROVEMENT: Add Accept-Ranges header for both 200 OK and 206 Partial Content.
     * This informs clients that the server supports Range requests for video streaming.
     * Without this header, clients might not attempt Range requests for seeking.
     * Only add for video content (video/mp4) to avoid overhead on JSON responses.
     */
    if ((status == HTTP3_STATUS_OK || status == HTTP3_STATUS_PARTIAL_CONTENT) &&
        content_type && strncmp(content_type, "video/", 6) == 0) {
        lsxpack_header_set_ptr(&headers[num_headers], "accept-ranges", 13,
                               "bytes", 5);
        num_headers++;
    }

    /* access-control-allow-origin for CORS */
    lsxpack_header_set_ptr(&headers[num_headers], "access-control-allow-origin", 27,
                           "*", 1);
    num_headers++;

    /* Send headers via lsquic */
    lsquic_http_headers_t http_headers = {
        .count = num_headers,
        .headers = headers
    };

    int result = lsquic_stream_send_headers(stream_ctx->stream, &http_headers, 0);
    if (result != 0) {
        quic_log("ERROR", "Failed to send HTTP/3 headers");
        return -1;
    }

    stream_ctx->headers_sent = true;
    stream_ctx->status_code = status;

    return 0;
}'''

# New function with lsxpack_header_set_offset2 API
new_code = '''/* ============================================================================
 * HTTP/3 Response Helpers
 * ============================================================================ */

/**
 * @brief Helper to add a header to the unified buffer
 *
 * Uses lsxpack_header_set_offset2 API which requires all header name/value pairs
 * to be stored in a single buffer with offsets.
 */
static int add_header_to_buf(stream_ctx_t *stream_ctx, struct lsxpack_header *hdr,
                              const char *name, size_t name_len,
                              const char *value, size_t value_len) {
    size_t total_needed = name_len + value_len;

    /* Check if buffer has enough space */
    if (stream_ctx->hdr_buf_off + total_needed > sizeof(stream_ctx->hdr_buf)) {
        quic_log("ERROR", "Header buffer overflow");
        return -1;
    }

    /* Store name */
    size_t name_offset = stream_ctx->hdr_buf_off;
    memcpy(stream_ctx->hdr_buf + stream_ctx->hdr_buf_off, name, name_len);
    stream_ctx->hdr_buf_off += name_len;

    /* Store value */
    size_t val_offset = stream_ctx->hdr_buf_off;
    memcpy(stream_ctx->hdr_buf + stream_ctx->hdr_buf_off, value, value_len);
    stream_ctx->hdr_buf_off += value_len;

    /* Initialize header with offset2 API */
    memset(hdr, 0, sizeof(*hdr));
    lsxpack_header_set_offset2(hdr, stream_ctx->hdr_buf,
                                name_offset, name_len,
                                val_offset, value_len);

    return 0;
}

/**
 * @brief Build HTTP/3 response headers
 *
 * Uses per-stream buffers in stream_ctx to ensure header values remain valid
 * until lsquic finishes processing them. This is thread-safe for concurrent
 * stream handling.
 *
 * Uses lsxpack_header_set_offset2 API for compatibility with newer lsquic versions.
 */
static int build_response_headers(stream_ctx_t *stream_ctx, int status,
                                   const char *content_type, int64_t content_length,
                                   int64_t range_start, int64_t range_end, int64_t total_size) {
    /* Reset header buffer offset */
    stream_ctx->hdr_buf_off = 0;

    /* Prepare status string */
    snprintf(stream_ctx->hdr_status_str, sizeof(stream_ctx->hdr_status_str), "%d", status);

    /* Prepare headers for lsquic */
    struct lsxpack_header headers[8];
    int num_headers = 0;

    /* :status */
    if (add_header_to_buf(stream_ctx, &headers[num_headers],
                          ":status", 7,
                          stream_ctx->hdr_status_str, strlen(stream_ctx->hdr_status_str)) < 0) {
        return -1;
    }
    num_headers++;

    /* content-type */
    if (content_type && content_type[0]) {
        if (add_header_to_buf(stream_ctx, &headers[num_headers],
                              "content-type", 12,
                              content_type, strlen(content_type)) < 0) {
            return -1;
        }
        num_headers++;
    }

    /* content-length */
    if (content_length >= 0) {
        snprintf(stream_ctx->hdr_content_len_str, sizeof(stream_ctx->hdr_content_len_str),
                 "%lld", (long long)content_length);
        if (add_header_to_buf(stream_ctx, &headers[num_headers],
                              "content-length", 14,
                              stream_ctx->hdr_content_len_str, strlen(stream_ctx->hdr_content_len_str)) < 0) {
            return -1;
        }
        num_headers++;
    }

    /* content-range for 206 responses */
    if (status == HTTP3_STATUS_PARTIAL_CONTENT && total_size > 0) {
        snprintf(stream_ctx->hdr_content_range_str, sizeof(stream_ctx->hdr_content_range_str),
                 "bytes %lld-%lld/%lld",
                 (long long)range_start, (long long)range_end, (long long)total_size);
        if (add_header_to_buf(stream_ctx, &headers[num_headers],
                              "content-range", 13,
                              stream_ctx->hdr_content_range_str, strlen(stream_ctx->hdr_content_range_str)) < 0) {
            return -1;
        }
        num_headers++;
    }

    /*
     * IMPROVEMENT: Add Accept-Ranges header for both 200 OK and 206 Partial Content.
     * This informs clients that the server supports Range requests for video streaming.
     * Without this header, clients might not attempt Range requests for seeking.
     * Only add for video content (video/mp4) to avoid overhead on JSON responses.
     */
    if ((status == HTTP3_STATUS_OK || status == HTTP3_STATUS_PARTIAL_CONTENT) &&
        content_type && strncmp(content_type, "video/", 6) == 0) {
        if (add_header_to_buf(stream_ctx, &headers[num_headers],
                              "accept-ranges", 13,
                              "bytes", 5) < 0) {
            return -1;
        }
        num_headers++;
    }

    /* access-control-allow-origin for CORS */
    if (add_header_to_buf(stream_ctx, &headers[num_headers],
                          "access-control-allow-origin", 27,
                          "*", 1) < 0) {
        return -1;
    }
    num_headers++;

    /* Send headers via lsquic */
    lsquic_http_headers_t http_headers = {
        .count = num_headers,
        .headers = headers
    };

    int result = lsquic_stream_send_headers(stream_ctx->stream, &http_headers, 0);
    if (result != 0) {
        quic_log("ERROR", "Failed to send HTTP/3 headers");
        return -1;
    }

    stream_ctx->headers_sent = true;
    stream_ctx->status_code = status;

    return 0;
}'''

if old_pattern in content:
    content = content.replace(old_pattern, new_code)
    with open(file_path, 'w', encoding='utf-8') as f:
        f.write(content)
    print('Successfully replaced build_response_headers function with lsxpack_header_set_offset2 API')
else:
    print('Could not find the old function pattern')
    print('Looking for lsxpack_header_set_ptr...')
    if 'lsxpack_header_set_ptr' in content:
        print('Found lsxpack_header_set_ptr in file - manual fix may be needed')
    else:
        print('No lsxpack_header_set_ptr found - file may already be fixed')
