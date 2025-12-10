#!/bin/bash
#
# HOFLIX - Database Initialization Script
# Creates the database schema and generates proper password hashes for test users
#

set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(dirname "$SCRIPT_DIR")"
DB_PATH="${PROJECT_ROOT}/data/hoflix.db"
SQL_PATH="${PROJECT_ROOT}/sql/init.sql"

# Color codes
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
RED='\033[0;31m'
NC='\033[0m'

echo "=========================================="
echo "HOFLIX Database Initialization"
echo "=========================================="

# Check dependencies
if ! command -v sqlite3 &> /dev/null; then
    echo -e "${RED}Error: sqlite3 not found${NC}"
    exit 1
fi

if ! command -v argon2 &> /dev/null; then
    echo -e "${RED}Error: argon2 not found${NC}"
    echo "Install with: sudo apt-get install argon2"
    exit 1
fi

# Create data directory
mkdir -p "${PROJECT_ROOT}/data"

# Remove old database if exists
if [ -f "$DB_PATH" ]; then
    echo -e "${YELLOW}Removing existing database...${NC}"
    rm -f "$DB_PATH"
fi

# Create schema (without test data)
echo "Creating database schema..."
sqlite3 "$DB_PATH" << 'EOF'
PRAGMA foreign_keys = ON;

CREATE TABLE IF NOT EXISTS users (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    username TEXT NOT NULL UNIQUE,
    password_hash TEXT NOT NULL,
    created_at TEXT NOT NULL DEFAULT (datetime('now')),
    login_attempts INTEGER DEFAULT 0,
    locked_until TEXT NULL
);

CREATE INDEX IF NOT EXISTS idx_users_username ON users(username);

CREATE TABLE IF NOT EXISTS videos (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    title TEXT NOT NULL,
    filename TEXT NOT NULL UNIQUE,
    duration INTEGER NOT NULL,
    file_size INTEGER NOT NULL,
    thumbnail_path TEXT NOT NULL,
    created_at TEXT NOT NULL DEFAULT (datetime('now')),
    updated_at TEXT NOT NULL DEFAULT (datetime('now')),
    deleted_at TEXT NULL
);

CREATE INDEX IF NOT EXISTS idx_videos_active ON videos(deleted_at) WHERE deleted_at IS NULL;

CREATE TABLE IF NOT EXISTS watch_history (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    user_id INTEGER NOT NULL,
    video_id INTEGER NOT NULL,
    position INTEGER NOT NULL DEFAULT 0,
    updated_at TEXT NOT NULL DEFAULT (datetime('now')),
    FOREIGN KEY (user_id) REFERENCES users(id) ON DELETE CASCADE,
    FOREIGN KEY (video_id) REFERENCES videos(id) ON DELETE CASCADE,
    UNIQUE(user_id, video_id)
);

CREATE INDEX IF NOT EXISTS idx_history_user ON watch_history(user_id);
CREATE INDEX IF NOT EXISTS idx_history_video ON watch_history(video_id);
CREATE INDEX IF NOT EXISTS idx_history_user_video ON watch_history(user_id, video_id);
CREATE INDEX IF NOT EXISTS idx_history_updated ON watch_history(updated_at DESC);

CREATE TABLE IF NOT EXISTS sessions (
    id TEXT PRIMARY KEY,
    user_id INTEGER NOT NULL,
    created_at TEXT NOT NULL DEFAULT (datetime('now')),
    last_activity TEXT NOT NULL DEFAULT (datetime('now')),
    FOREIGN KEY (user_id) REFERENCES users(id) ON DELETE CASCADE
);

CREATE INDEX IF NOT EXISTS idx_sessions_user ON sessions(user_id);
CREATE INDEX IF NOT EXISTS idx_sessions_activity ON sessions(last_activity);

-- Triggers with recursion protection
CREATE TRIGGER IF NOT EXISTS trg_videos_updated_at
AFTER UPDATE ON videos
FOR EACH ROW
WHEN OLD.updated_at = NEW.updated_at
BEGIN
    UPDATE videos SET updated_at = datetime('now') WHERE id = NEW.id;
END;

CREATE TRIGGER IF NOT EXISTS trg_history_updated_at
AFTER UPDATE ON watch_history
FOR EACH ROW
WHEN OLD.updated_at = NEW.updated_at
BEGIN
    UPDATE watch_history SET updated_at = datetime('now') WHERE id = NEW.id;
END;

-- Utility Views

-- View: Active videos with user watch progress
CREATE VIEW IF NOT EXISTS v_videos_with_progress AS
SELECT
    v.id,
    v.title,
    v.filename,
    v.duration,
    v.file_size,
    v.thumbnail_path,
    v.created_at,
    wh.user_id,
    COALESCE(wh.position, 0) as position,
    CASE
        WHEN v.duration > 0 THEN ROUND((COALESCE(wh.position, 0) * 100.0) / v.duration, 1)
        ELSE 0
    END as progress_percent
FROM videos v
LEFT JOIN watch_history wh ON v.id = wh.video_id
WHERE v.deleted_at IS NULL;

-- View: Currently watching videos (progress between 1% and 95%)
CREATE VIEW IF NOT EXISTS v_currently_watching AS
SELECT
    v.id,
    v.title,
    v.filename,
    v.duration,
    v.thumbnail_path,
    wh.user_id,
    wh.position,
    wh.updated_at as last_watched,
    ROUND((wh.position * 100.0) / v.duration, 1) as progress_percent
FROM videos v
INNER JOIN watch_history wh ON v.id = wh.video_id
WHERE v.deleted_at IS NULL
  AND v.duration > 0
  AND (wh.position * 100.0 / v.duration) > 1
  AND (wh.position * 100.0 / v.duration) < 95
ORDER BY wh.updated_at DESC;
EOF

echo -e "${GREEN}Schema created${NC}"

# Generate password hashes and insert test users
echo ""
echo "Creating test users with proper password hashes..."

# Function to generate hash
# Uses argon2id with same parameters as C code:
#   -t 3: time cost (iterations)
#   -m 16: memory cost (2^16 = 65536 KB)
#   -p 4: parallelism
#   -l 32: hash length
#   -e: output encoded hash (required format for argon2id_verify)
generate_hash() {
    local password="$1"
    # Generate 16-byte random salt (binary, will be encoded by argon2)
    local salt=$(head -c 16 /dev/urandom | base64 | head -c 16)
    # Generate encoded hash compatible with libargon2's argon2id_verify
    echo -n "$password" | argon2 "$salt" -id -t 3 -m 16 -p 4 -l 32 -e 2>/dev/null
}

# User 1: testuser / password123
echo -n "  Creating testuser... "
HASH1=$(generate_hash "password123")
sqlite3 "$DB_PATH" "INSERT INTO users (username, password_hash, created_at) VALUES ('testuser', '$HASH1', datetime('now'));"
echo -e "${GREEN}done${NC}"

# User 2: admin / admin1234
echo -n "  Creating admin... "
HASH2=$(generate_hash "admin1234")
sqlite3 "$DB_PATH" "INSERT INTO users (username, password_hash, created_at) VALUES ('admin', '$HASH2', datetime('now'));"
echo -e "${GREEN}done${NC}"

# Verify
echo ""
echo "Verifying database..."
USER_COUNT=$(sqlite3 "$DB_PATH" "SELECT COUNT(*) FROM users;")
echo "  Users in database: $USER_COUNT"

echo ""
echo "=========================================="
echo -e "${GREEN}Database initialization complete!${NC}"
echo "=========================================="
echo "  Database: $DB_PATH"
echo ""
echo "Test credentials:"
echo "  testuser / password123"
echo "  admin / admin1234"
echo ""
