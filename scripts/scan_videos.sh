#!/bin/bash
#
# HOFLIX - Video Scanner Script
# Scans the videos directory and generates thumbnails
#

set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(dirname "$SCRIPT_DIR")"
VIDEOS_DIR="${PROJECT_ROOT}/videos"
THUMBNAILS_DIR="${PROJECT_ROOT}/thumbnails"
DB_PATH="${PROJECT_ROOT}/data/hoflix.db"

# Color codes
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
NC='\033[0m'

echo "=========================================="
echo "HOFLIX Video Scanner"
echo "=========================================="

# Create directories if needed
mkdir -p "${THUMBNAILS_DIR}"

# Check if database exists
if [ ! -f "${DB_PATH}" ]; then
    echo "Database not found. Initializing..."
    mkdir -p "${PROJECT_ROOT}/data"
    sqlite3 "${DB_PATH}" < "${PROJECT_ROOT}/sql/init.sql"
fi

# Find all MP4 files
echo ""
echo "Scanning ${VIDEOS_DIR} for MP4 files..."

count=0
for video_file in "${VIDEOS_DIR}"/*.mp4; do
    if [ ! -f "$video_file" ]; then
        continue
    fi

    filename=$(basename "$video_file")
    title="${filename%.*}"

    echo ""
    echo -e "${YELLOW}Processing:${NC} $filename"

    # Check if already in database
    existing=$(sqlite3 "${DB_PATH}" "SELECT id FROM videos WHERE filename='${filename}' AND deleted_at IS NULL;")

    if [ -n "$existing" ]; then
        echo "  Already in database (id: $existing)"
        continue
    fi

    # Get video duration using ffprobe
    duration=$(ffprobe -v error -show_entries format=duration -of default=noprint_wrappers=1:nokey=1 "$video_file" 2>/dev/null | cut -d. -f1)
    if [ -z "$duration" ]; then
        duration=0
    fi

    # Get file size
    file_size=$(stat -c%s "$video_file" 2>/dev/null || stat -f%z "$video_file" 2>/dev/null)

    # Generate thumbnail at 10% position
    thumbnail_path="thumbnails/${title}.jpg"
    thumbnail_full="${PROJECT_ROOT}/${thumbnail_path}"

    if [ ! -f "$thumbnail_full" ]; then
        # Calculate 10% position
        thumb_time=$((duration / 10))
        if [ "$thumb_time" -lt 1 ]; then
            thumb_time=1
        fi

        echo "  Generating thumbnail at ${thumb_time}s..."
        ffmpeg -y -ss "$thumb_time" -i "$video_file" -vframes 1 -vf "scale=320:-1" -q:v 2 "$thumbnail_full" 2>/dev/null

        if [ -f "$thumbnail_full" ]; then
            echo -e "  ${GREEN}Thumbnail created${NC}"
        fi
    else
        echo "  Thumbnail already exists"
    fi

    # Apply Fast Start if needed
    echo "  Checking moov atom position..."
    moov_at_start=$(ffprobe -v trace "$video_file" 2>&1 | grep -c "type:'moov'" | head -1 || echo "0")

    # Insert into database
    echo "  Adding to database..."
    sqlite3 "${DB_PATH}" <<EOF
INSERT INTO videos (title, filename, duration, file_size, thumbnail_path, created_at, updated_at)
VALUES ('${title}', '${filename}', ${duration}, ${file_size}, '${thumbnail_path}', datetime('now'), datetime('now'));
EOF

    new_id=$(sqlite3 "${DB_PATH}" "SELECT last_insert_rowid();")
    echo -e "  ${GREEN}Added to database (id: $new_id)${NC}"
    echo "  Duration: ${duration}s, Size: $((file_size / 1024 / 1024))MB"

    count=$((count + 1))
done

echo ""
echo "=========================================="
echo "Scan Complete!"
echo "=========================================="
echo "  New videos added: $count"

# Show current video count
total=$(sqlite3 "${DB_PATH}" "SELECT COUNT(*) FROM videos WHERE deleted_at IS NULL;")
echo "  Total videos in database: $total"
echo ""
