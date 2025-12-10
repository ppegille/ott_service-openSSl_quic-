/**
 * @file video_scanner.c
 * @brief Video folder scanning and thumbnail generation for HOFLIX
 * @version 3.0
 *
 * This module scans the videos directory for MP4 files,
 * extracts metadata using FFmpeg, generates thumbnails,
 * and applies MP4 Fast Start optimization.
 */

#include "hoflix.h"
#include <sys/stat.h>
#include <dirent.h>
#include <errno.h>

#ifdef _WIN32
    #include <direct.h>     /* For _mkdir on Windows */
    #include <io.h>         /* For _unlink on Windows */
    #include <process.h>    /* For _getpid on Windows */

    /* Function mappings for cross-platform compatibility */
    #define mkdir(path, mode) _mkdir(path)
    #define unlink(path) _unlink(path)
    #define getpid() _getpid()
    #define strcasecmp _stricmp
    #define popen _popen
    #define pclose _pclose

    /* strerror_r has different signature on Windows (strerror_s) */
    #define strerror_r(errnum, buf, buflen) strerror_s(buf, buflen, errnum)

    /* gmtime_r replacement for Windows (gmtime_s has swapped params) */
    static inline struct tm *gmtime_r_compat(const time_t *timep, struct tm *result) {
        return (gmtime_s(result, timep) == 0) ? result : NULL;
    }
    #define gmtime_r(timep, result) gmtime_r_compat(timep, result)

    /* Windows doesn't have WEXITSTATUS, define simple version */
    #ifndef WIFEXITED
        #define WIFEXITED(status) (1)
    #endif
    #ifndef WEXITSTATUS
        #define WEXITSTATUS(status) (status)
    #endif
#else
    #include <sys/wait.h>   /* For WEXITSTATUS on Unix */
    #include <unistd.h>
    #include <strings.h>    /* For strcasecmp on Unix */
#endif

/* ============================================
 * Constants
 * ============================================ */

#define VIDEOS_DIR      "videos"
#define THUMBNAILS_DIR  "thumbnails"
#define THUMBNAIL_POS   10      /* Position percentage for thumbnail (10%) */
#define MAX_FOUND_FILES 1000    /* Maximum number of video files to track */

/* ============================================
 * Static Function Declarations
 * ============================================ */

static bool is_video_file(const char *filename);
static bool is_safe_filename(const char *filename);
static int get_file_mtime(const char *path, time_t *mtime);
static double parse_duration_string(const char *str);
static int get_video_duration_ffprobe(const char *video_path);
static off_t get_file_size(const char *path);
static int generate_thumbnail(const char *video_path, const char *thumb_path, int duration);
static bool is_faststart_optimized(const char *video_path);
static int apply_faststart(const char *video_path);
static bool is_mp4_file(const char *filename);
static char *extract_title_from_filename(const char *filename);
static int db_insert_or_update_video(const char *title, const char *filename,
                                      int duration, off_t file_size,
                                      const char *thumbnail_path, time_t mtime);
static int db_get_video_mtime(const char *filename, time_t *db_mtime);
static int db_mark_missing_videos(const char **found_files, int count);

/* ============================================
 * Public Functions
 * ============================================ */

/**
 * @brief Scan videos directory and update database
 * @return Number of videos processed, -1 on error
 */
int video_scanner_scan(void) {
    char errbuf[128];  /* Buffer for strerror_r */

    DIR *dir = opendir(VIDEOS_DIR);
    if (!dir) {
        strerror_r(errno, errbuf, sizeof(errbuf));
        LOG_ERROR("Cannot open videos directory: %s", errbuf);
        return -1;
    }

    /* Ensure thumbnails directory exists */
    struct stat st;
    if (stat(THUMBNAILS_DIR, &st) == -1) {
        /* Directory doesn't exist, create it */
        /* mkdir macro handles Windows/Unix differences */
        if (mkdir(THUMBNAILS_DIR, 0755) == -1) {
            strerror_r(errno, errbuf, sizeof(errbuf));
            LOG_ERROR("Cannot create thumbnails directory: %s", errbuf);
            closedir(dir);
            return -1;
        }
        LOG_INFO("Created thumbnails directory: %s", THUMBNAILS_DIR);
    } else if (!S_ISDIR(st.st_mode)) {
        /* Path exists but is not a directory */
        LOG_ERROR("Thumbnails path exists but is not a directory: %s", THUMBNAILS_DIR);
        closedir(dir);
        return -1;
    }

    struct dirent *entry;
    int processed = 0;
    int errors = 0;

    /* Array to track found files for marking missing videos */
    char *found_files[MAX_FOUND_FILES];
    memset(found_files, 0, sizeof(found_files));  /* Initialize to NULL */
    int found_count = 0;

    LOG_INFO("Starting video scan in %s", VIDEOS_DIR);

    while ((entry = readdir(dir)) != NULL) {
        /* Skip hidden files and directories */
        if (entry->d_name[0] == '.') {
            continue;
        }

        /* Check if it's a video file */
        if (!is_video_file(entry->d_name)) {
            continue;
        }

        /* Security: Skip files with unsafe characters (command injection prevention) */
        if (!is_safe_filename(entry->d_name)) {
            LOG_WARN("Skipping file with unsafe filename: %s", entry->d_name);
            continue;
        }

        /* Build full path */
        char video_path[MAX_PATH_SIZE];
        snprintf(video_path, sizeof(video_path), "%s/%s", VIDEOS_DIR, entry->d_name);

        /* Get file modification time */
        time_t file_mtime;
        if (get_file_mtime(video_path, &file_mtime) != 0) {
            LOG_WARN("Cannot get mtime for %s", entry->d_name);
            continue;
        }

        /* Check if video needs update (compare with database) */
        time_t db_mtime = 0;

        if (db_get_video_mtime(entry->d_name, &db_mtime) == 0) {
            /* Video exists in database, check if file was modified */
            if (db_mtime >= file_mtime) {
                LOG_DEBUG("Video unchanged: %s", entry->d_name);

                /* Track as found */
                if (found_count < MAX_FOUND_FILES) {
                    char *dup = strdup(entry->d_name);
                    if (dup) {
                        found_files[found_count] = dup;
                        found_count++;
                    }
                }
                continue;  /* Skip unchanged videos */
            }
            LOG_INFO("Video modified: %s (updating)", entry->d_name);
        } else {
            LOG_INFO("New video found: %s", entry->d_name);
        }

        /* Track as found */
        if (found_count < MAX_FOUND_FILES) {
            char *dup = strdup(entry->d_name);
            if (dup) {
                found_files[found_count] = dup;
                found_count++;
            }
        }

        /* Get video duration using ffprobe */
        int duration = get_video_duration_ffprobe(video_path);
        if (duration <= 0) {
            LOG_WARN("Cannot get duration for %s, using default", entry->d_name);
            duration = 0;
        }

        /* Get file size */
        off_t file_size = get_file_size(video_path);

        /* Generate thumbnail filename */
        char thumb_filename[MAX_PATH_SIZE];
        const char *dot = strrchr(entry->d_name, '.');
        if (dot) {
            size_t base_len = dot - entry->d_name;
            snprintf(thumb_filename, sizeof(thumb_filename), "%.*s.jpg",
                     (int)base_len, entry->d_name);
        } else {
            snprintf(thumb_filename, sizeof(thumb_filename), "%s.jpg", entry->d_name);
        }

        char thumb_path[MAX_PATH_SIZE];
        snprintf(thumb_path, sizeof(thumb_path), "%s/%s", THUMBNAILS_DIR, thumb_filename);

        /* Generate thumbnail */
        if (generate_thumbnail(video_path, thumb_path, duration) != 0) {
            LOG_WARN("Failed to generate thumbnail for %s", entry->d_name);
            /* Continue anyway - thumbnail is optional */
        }

        /* Apply MP4 Fast Start for MP4 files (case-insensitive, exact extension match) */
        if (is_mp4_file(entry->d_name)) {
            if (apply_faststart(video_path) != 0) {
                LOG_WARN("Fast start optimization failed for %s", entry->d_name);
                /* Continue anyway - optimization is optional */
            }
        }

        /* Extract title from filename */
        char *title = extract_title_from_filename(entry->d_name);
        const char *safe_title = title ? title : "Unknown";

        /* Database thumbnail path (relative for web serving) */
        char db_thumb_path[MAX_PATH_SIZE];
        snprintf(db_thumb_path, sizeof(db_thumb_path), "/thumbnails/%s", thumb_filename);

        /* Insert or update in database */
        if (db_insert_or_update_video(safe_title, entry->d_name, duration,
                                       file_size, db_thumb_path, file_mtime) == 0) {
            LOG_INFO("Processed: %s (duration: %ds, size: %lld bytes)",
                     entry->d_name, duration, (long long)file_size);
            processed++;
        } else {
            LOG_ERROR("Failed to update database for %s", entry->d_name);
            errors++;
        }

        free(title);  /* free(NULL) is safe */
    }

    closedir(dir);

    /* Mark videos not found in directory as deleted */
    db_mark_missing_videos((const char **)found_files, found_count);

    /* Free found_files memory */
    for (int i = 0; i < found_count; i++) {
        free(found_files[i]);
    }

    LOG_INFO("Video scan complete: %d processed, %d errors", processed, errors);
    return processed;
}

/**
 * @brief Initialize video scanner
 * @return 0 on success, -1 on failure
 */
int video_scanner_init(void) {
    int ret;

#ifdef _WIN32
    /* Windows: use 'where' command */
    ret = system("where ffprobe > NUL 2>&1");
#else
    /* Unix/Linux: use 'which' command */
    ret = system("which ffprobe > /dev/null 2>&1");
#endif
    if (ret == -1 || !WIFEXITED(ret) || WEXITSTATUS(ret) != 0) {
        LOG_ERROR("ffprobe not found - please install ffmpeg");
        return -1;
    }

#ifdef _WIN32
    ret = system("where ffmpeg > NUL 2>&1");
#else
    ret = system("which ffmpeg > /dev/null 2>&1");
#endif
    if (ret == -1 || !WIFEXITED(ret) || WEXITSTATUS(ret) != 0) {
        LOG_ERROR("ffmpeg not found - please install ffmpeg");
        return -1;
    }

    LOG_INFO("Video scanner initialized (ffmpeg/ffprobe available)");
    return 0;
}

/* ============================================
 * Static Functions
 * ============================================ */

/**
 * @brief Check if filename has a supported video extension
 * Uses exact extension matching (case-insensitive)
 */
static bool is_video_file(const char *filename) {
    const char *dot = strrchr(filename, '.');
    if (!dot || dot == filename) {
        return false;
    }

    /* Convert extension to lowercase for comparison */
    char ext[16];
    size_t i;
    for (i = 0; dot[i] && i < sizeof(ext) - 1; i++) {
        ext[i] = (dot[i] >= 'A' && dot[i] <= 'Z') ? dot[i] + 32 : dot[i];
    }
    ext[i] = '\0';

    /* Exact extension matching */
    return (strcmp(ext, ".mp4") == 0 ||
            strcmp(ext, ".webm") == 0 ||
            strcmp(ext, ".mkv") == 0 ||
            strcmp(ext, ".mov") == 0);
}

/**
 * @brief Check if filename is safe for shell commands
 * Prevents command injection attacks
 */
static bool is_safe_filename(const char *filename) {
    if (!filename || !filename[0]) {
        return false;
    }

    /* Disallow dangerous characters that could be used for command injection
     * or format string attacks (% can be used in printf-style attacks) */
    const char *dangerous = ";|&$`\\\"'<>(){}[]!#~*?%\n\r\t";

    for (const char *p = filename; *p; p++) {
        /* Check for dangerous characters */
        if (strchr(dangerous, *p) != NULL) {
            return false;
        }
        /* Block control characters (0-31) but allow:
         * - Printable ASCII (32-126)
         * - UTF-8 high bytes (128-255) for international filenames */
        if ((unsigned char)*p < 32) {
            return false;
        }
    }

    /* Disallow filenames starting with dash (could be interpreted as options) */
    if (filename[0] == '-') {
        return false;
    }

    return true;
}

/**
 * @brief Get file modification time
 */
static int get_file_mtime(const char *path, time_t *mtime) {
    struct stat st;
    if (stat(path, &st) != 0) {
        return -1;
    }
    *mtime = st.st_mtime;
    return 0;
}

/**
 * @brief Parse duration string with locale-independent decimal parsing
 * ffprobe always outputs with '.' as decimal separator regardless of locale
 */
static double parse_duration_string(const char *str) {
    if (!str) return -1.0;

    /* Skip leading whitespace */
    while (*str == ' ' || *str == '\t') str++;

    double result = 0.0;
    double fraction = 0.0;
    double divisor = 1.0;
    bool negative = false;
    bool has_decimal = false;
    bool has_digits = false;

    /* Handle sign */
    if (*str == '-') {
        negative = true;
        str++;
    } else if (*str == '+') {
        str++;
    }

    /* Parse digits */
    while (*str) {
        if (*str >= '0' && *str <= '9') {
            has_digits = true;
            if (has_decimal) {
                divisor *= 10.0;
                fraction += (*str - '0') / divisor;
            } else {
                result = result * 10.0 + (*str - '0');
            }
        } else if (*str == '.' && !has_decimal) {
            has_decimal = true;
        } else {
            break;  /* Stop at non-numeric character */
        }
        str++;
    }

    if (!has_digits) return -1.0;

    result += fraction;
    return negative ? -result : result;
}

/**
 * @brief Get video duration using ffprobe
 *
 * FIX for Issue 30: Added detailed error logging for debugging.
 * When ffprobe fails, it's helpful to know why for troubleshooting.
 */
static int get_video_duration_ffprobe(const char *video_path) {
    char cmd[MAX_PATH_SIZE * 2];
    char errbuf[128];  /* Buffer for strerror_r */

#ifdef _WIN32
    snprintf(cmd, sizeof(cmd),
        "ffprobe -v error -show_entries format=duration "
        "-of default=noprint_wrappers=1:nokey=1 \"%s\" 2>NUL",
        video_path);
#else
    snprintf(cmd, sizeof(cmd),
        "ffprobe -v error -show_entries format=duration "
        "-of default=noprint_wrappers=1:nokey=1 \"%s\" 2>/dev/null",
        video_path);
#endif

    FILE *fp = popen(cmd, "r");
    if (!fp) {
        /* FIX for Issue 30: Log popen failure with errno */
        strerror_r(errno, errbuf, sizeof(errbuf));
        LOG_ERROR("popen failed for ffprobe: %s (file: %s)", errbuf, video_path);
        return -1;
    }

    char output[64];
    if (fgets(output, sizeof(output), fp) == NULL) {
        /* FIX for Issue 30: Log when ffprobe produces no output */
        LOG_DEBUG("ffprobe produced no output for: %s", video_path);
        pclose(fp);
        return -1;
    }

    int status = pclose(fp);
    if (status == -1 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        /* FIX for Issue 30: Log ffprobe exit status for debugging */
        LOG_DEBUG("ffprobe failed with status %d for: %s", status, video_path);
        return -1;  /* ffprobe command failed */
    }

    /* Parse duration using locale-independent parser
     * (ffprobe always uses '.' as decimal separator) */
    double duration = parse_duration_string(output);
    if (duration < 0) {
        /* FIX for Issue 30: Log parse failure */
        LOG_DEBUG("Failed to parse duration '%s' for: %s", output, video_path);
        return -1;  /* No valid number parsed */
    }

    return (int)(duration + 0.5);  /* Round to nearest second */
}

/**
 * @brief Get file size in bytes
 * Returns off_t to handle large files (>2GB)
 */
static off_t get_file_size(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) {
        return 0;
    }
    return st.st_size;
}

/**
 * @brief Check if file has .mp4 extension (case-insensitive, exact match)
 */
static bool is_mp4_file(const char *filename) {
    if (!filename) {
        return false;
    }

    const char *dot = strrchr(filename, '.');
    if (!dot) {
        return false;
    }

    /* Case-insensitive comparison for .mp4 */
    return (strcasecmp(dot, ".mp4") == 0);
}

/**
 * @brief Generate thumbnail at 10% position using ffmpeg
 */
static int generate_thumbnail(const char *video_path, const char *thumb_path, int duration) {
    if (duration <= 0) {
        duration = 60;  /* Default to 1 minute if unknown */
    }

    /* Calculate timestamp at 10% position */
    int timestamp = duration * THUMBNAIL_POS / 100;
    if (timestamp < 1) {
        timestamp = 1;  /* Minimum 1 second */
    }

    char cmd[MAX_PATH_SIZE * 3];

#ifdef _WIN32
    const char *null_device = "NUL";
#else
    const char *null_device = "/dev/null";
#endif

    snprintf(cmd, sizeof(cmd),
        "ffmpeg -y -ss %d -i \"%s\" "
        "-vframes 1 -q:v 2 -vf \"scale=320:-1\" "
        "\"%s\" 2>%s",
        timestamp, video_path, thumb_path, null_device);

    int ret = system(cmd);
    bool success = (ret != -1 && WIFEXITED(ret) && WEXITSTATUS(ret) == 0);

    if (!success) {
        /* Try at beginning if position failed */
        snprintf(cmd, sizeof(cmd),
            "ffmpeg -y -ss 0 -i \"%s\" "
            "-vframes 1 -q:v 2 -vf \"scale=320:-1\" "
            "\"%s\" 2>%s",
            video_path, thumb_path, null_device);
        ret = system(cmd);
        success = (ret != -1 && WIFEXITED(ret) && WEXITSTATUS(ret) == 0);
    }

    return success ? 0 : -1;
}

/**
 * @brief Check if MP4 file already has faststart optimization
 * Reads first 4KB of file and checks if moov atom appears before mdat atom.
 * This is a cross-platform implementation using direct file reading.
 * @param video_path Path to the MP4 file
 * @return true if moov appears before mdat (optimized), false otherwise
 */
static bool is_faststart_optimized(const char *video_path) {
    /*
     * Check if moov atom appears before mdat atom.
     * Read first 4KB of file and search for atom markers.
     * moov = 0x6D6F6F76, mdat = 0x6D646174
     * If moov appears before mdat, the file has faststart.
     */
    FILE *fp = fopen(video_path, "rb");
    if (!fp) {
        return false;
    }

    unsigned char buffer[4096];
    size_t bytes_read = fread(buffer, 1, sizeof(buffer), fp);
    fclose(fp);

    if (bytes_read < 8) {
        return false;  /* File too small */
    }

    /* Search for moov and mdat atoms in the buffer */
    int moov_pos = -1;
    int mdat_pos = -1;

    for (size_t i = 0; i + 4 <= bytes_read; i++) {
        /* Check for 'moov' atom (0x6D 0x6F 0x6F 0x76) */
        if (buffer[i] == 0x6D && buffer[i+1] == 0x6F &&
            buffer[i+2] == 0x6F && buffer[i+3] == 0x76) {
            if (moov_pos < 0) moov_pos = (int)i;
        }
        /* Check for 'mdat' atom (0x6D 0x64 0x61 0x74) */
        if (buffer[i] == 0x6D && buffer[i+1] == 0x64 &&
            buffer[i+2] == 0x61 && buffer[i+3] == 0x74) {
            if (mdat_pos < 0) mdat_pos = (int)i;
        }
    }

    /*
     * If moov found before mdat (or mdat not found in first 4KB),
     * consider it optimized. If mdat found but no moov, not optimized.
     */
    if (moov_pos >= 0 && (mdat_pos < 0 || moov_pos < mdat_pos)) {
        return true;
    }
    if (mdat_pos >= 0 && moov_pos < 0) {
        return false;  /* mdat found early, moov probably at end */
    }

    /* Neither found in first 4KB - assume not optimized to be safe */
    return false;
}

/**
 * @brief Apply MP4 Fast Start optimization (moov atom at beginning)
 */
static int apply_faststart(const char *video_path) {
    /* Check if already optimized */
    if (is_faststart_optimized(video_path)) {
        LOG_DEBUG("Fast Start already applied: %s", video_path);
        return 0;  /* Already optimized, skip */
    }

    /* Create temporary output file with unique suffix */
    char temp_path[MAX_PATH_SIZE];
    snprintf(temp_path, sizeof(temp_path), "%s.faststart.%d.tmp",
             video_path, (int)getpid());

#ifdef _WIN32
    const char *null_device = "NUL";
#else
    const char *null_device = "/dev/null";
#endif

    /* Apply faststart using ffmpeg */
    char cmd[MAX_PATH_SIZE * 3];
    snprintf(cmd, sizeof(cmd),
        "ffmpeg -y -i \"%s\" -c copy -movflags +faststart \"%s\" 2>%s",
        video_path, temp_path, null_device);

    int ret = system(cmd);
    if (ret == -1 || !WIFEXITED(ret) || WEXITSTATUS(ret) != 0) {
        /* Remove temp file if failed */
        unlink(temp_path);
        return -1;
    }

    /* Verify temp file exists and has content */
    struct stat st;
    if (stat(temp_path, &st) != 0 || st.st_size == 0) {
        LOG_ERROR("Fast start optimization produced empty file");
        unlink(temp_path);
        return -1;
    }

    /* Replace original with optimized version */
    if (rename(temp_path, video_path) != 0) {
        LOG_ERROR("Failed to replace original with faststart version");
        unlink(temp_path);
        return -1;
    }

    LOG_DEBUG("Applied Fast Start to %s", video_path);
    return 0;
}

/**
 * @brief Extract human-readable title from filename
 * @return Allocated string (caller must free), or static "Unknown" on failure
 */
static char *extract_title_from_filename(const char *filename) {
    /* Fallback constant for allocation failures */
    static char unknown_title[] = "Unknown";

    /* Copy filename without extension */
    char *title = strdup(filename);
    if (!title) {
        /* Return static string - caller should not free this on failure,
         * but since this is internal and we always call free(title),
         * we need to return an allocated copy */
        title = strdup(unknown_title);
        if (!title) {
            /* Extremely rare: both strdup failed. Use static string.
             * Note: This is safe because caller calls free() which handles NULL. */
            return NULL;
        }
        return title;
    }

    /* Remove extension */
    char *dot = strrchr(title, '.');
    if (dot) {
        *dot = '\0';
    }

    /* Replace underscores and hyphens with spaces */
    for (char *p = title; *p; p++) {
        if (*p == '_' || *p == '-') {
            *p = ' ';
        }
    }

    /* Capitalize first letter of each word */
    bool new_word = true;
    for (char *p = title; *p; p++) {
        if (*p == ' ') {
            new_word = true;
        } else if (new_word && *p >= 'a' && *p <= 'z') {
            *p = *p - 32;  /* Convert to uppercase */
            new_word = false;
        } else {
            new_word = false;
        }
    }

    return title;
}

/**
 * @brief Get video mtime from database
 */
static int db_get_video_mtime(const char *filename, time_t *db_mtime) {
    sqlite3 *conn = db_get_connection();
    if (!conn) return -1;

    const char *sql = "SELECT updated_at FROM videos WHERE filename = ? AND deleted_at IS NULL";

    sqlite3_stmt *stmt;
    int rc = sqlite3_prepare_v2(conn, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) return -1;

    sqlite3_bind_text(stmt, 1, filename, -1, SQLITE_STATIC);

    rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        const char *updated = (const char *)sqlite3_column_text(stmt, 0);
        *db_mtime = updated ? parse_iso_time(updated) : 0;
        sqlite3_finalize(stmt);
        return 0;
    }

    sqlite3_finalize(stmt);
    return -1;
}

/**
 * @brief Insert or update video in database
 */
static int db_insert_or_update_video(const char *title, const char *filename,
                                      int duration, off_t file_size,
                                      const char *thumbnail_path, time_t mtime) {
    sqlite3 *conn = db_get_connection();
    if (!conn) return -1;

    /* Convert mtime to ISO format */
    char mtime_str[32];
    struct tm tm_buf;
    struct tm *tm = gmtime_r(&mtime, &tm_buf);
    if (!tm) {
        /* Fallback to current time if gmtime_r fails */
        snprintf(mtime_str, sizeof(mtime_str), "1970-01-01T00:00:00Z");
    } else {
        strftime(mtime_str, sizeof(mtime_str), "%Y-%m-%dT%H:%M:%SZ", tm);
    }

    const char *sql =
        "INSERT INTO videos (title, filename, duration, file_size, thumbnail_path, created_at, updated_at) "
        "VALUES (?, ?, ?, ?, ?, datetime('now'), ?) "
        "ON CONFLICT(filename) DO UPDATE SET "
        "title = excluded.title, "
        "duration = excluded.duration, "
        "file_size = excluded.file_size, "
        "thumbnail_path = excluded.thumbnail_path, "
        "updated_at = excluded.updated_at, "
        "deleted_at = NULL";

    sqlite3_stmt *stmt;
    int rc = sqlite3_prepare_v2(conn, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        LOG_ERROR("Prepare failed: %s", sqlite3_errmsg(conn));
        return -1;
    }

    sqlite3_bind_text(stmt, 1, title, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, filename, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 3, duration);
    sqlite3_bind_int64(stmt, 4, file_size);
    sqlite3_bind_text(stmt, 5, thumbnail_path, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 6, mtime_str, -1, SQLITE_TRANSIENT);

    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    return (rc == SQLITE_DONE) ? 0 : -1;
}

/**
 * @brief Mark videos not found in directory as deleted (soft delete)
 */
static int db_mark_missing_videos(const char **found_files, int count) {
    sqlite3 *conn = db_get_connection();
    if (!conn) return -1;

    /* Build list of found filenames for IN clause */
    if (count == 0) {
        /* No files found - mark all as deleted */
        const char *sql = "UPDATE videos SET deleted_at = datetime('now') WHERE deleted_at IS NULL";
        char *err_msg = NULL;
        int rc = sqlite3_exec(conn, sql, NULL, NULL, &err_msg);
        if (rc != SQLITE_OK) {
            LOG_ERROR("Mark missing failed: %s", err_msg);
            sqlite3_free(err_msg);
            return -1;
        }
        return 0;
    }

    /* For each video in database, check if it was found */
    const char *sql = "SELECT id, filename FROM videos WHERE deleted_at IS NULL";
    sqlite3_stmt *stmt;
    int rc = sqlite3_prepare_v2(conn, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) return -1;

    while (sqlite3_step(stmt) == SQLITE_ROW) {
        int video_id = sqlite3_column_int(stmt, 0);
        const char *filename = (const char *)sqlite3_column_text(stmt, 1);

        /* Skip if filename is NULL (shouldn't happen, but be safe) */
        if (!filename) {
            continue;
        }

        /* Check if filename was found */
        bool found = false;
        for (int i = 0; i < count; i++) {
            if (found_files[i] && strcmp(found_files[i], filename) == 0) {
                found = true;
                break;
            }
        }

        if (!found) {
            /* Mark as deleted */
            const char *delete_sql = "UPDATE videos SET deleted_at = datetime('now') WHERE id = ?";
            sqlite3_stmt *del_stmt;
            if (sqlite3_prepare_v2(conn, delete_sql, -1, &del_stmt, NULL) == SQLITE_OK) {
                sqlite3_bind_int(del_stmt, 1, video_id);
                sqlite3_step(del_stmt);
                sqlite3_finalize(del_stmt);
                LOG_INFO("Marked video as deleted (file missing): %s", filename);
            }
        }
    }

    sqlite3_finalize(stmt);
    return 0;
}
