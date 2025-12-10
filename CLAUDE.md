# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.
you must answer korean!!

## Project Overview

HOFLIX is a hybrid OTT (Over-The-Top) video streaming platform combining nginx with a custom QUIC/HTTP3 server. The system uses a dual-server architecture:

- **nginx (port 443/TCP)**: Serves static files, API requests via FastCGI, thumbnails
- **QUIC Server (port 8443/UDP)**: Handles HTTP/3 video streaming with WebTransport support

## Build Commands

### Backend (FastCGI API)
```bash
cd backend
make              # Release build
make debug        # Debug build with symbols
make clean        # Clean build artifacts
```
Output: `hoflix_api` binary in project root

### QUIC Server
```bash
cd quic_server
make              # Release build
make debug        # Debug build
make clean        # Clean artifacts
make certs        # Generate self-signed TLS certificates
```
Output: `bin/quic-server` binary

### Environment Variables for QUIC Build
```bash
make OPENSSL_DIR=/path/to/openssl    # OpenSSL 3.2+ with QUIC support required
```

## Running the Server

### Automated (Recommended)
```bash
./scripts/start_server.sh    # Start all services
./scripts/stop_server.sh     # Stop FastCGI and QUIC (nginx continues)
./scripts/stop_server.sh --all  # Stop everything including nginx
./scripts/check_status.sh    # Check service status
```

### Manual
```bash
# Terminal 1: FastCGI backend
spawn-fcgi -a 127.0.0.1 -p 9000 ./hoflix_api

# Terminal 2: QUIC server
./quic_server/bin/quic-server -p 8443 -c certs/cert.pem -k certs/key.pem -d videos -v
```

## Database

SQLite database at `data/hoflix.db` (WAL mode for concurrent access)

```bash
# Initialize/reset database
sqlite3 data/hoflix.db < sql/init.sql

# Initialize with proper password hashes
./scripts/init_database.sh
```

**Test accounts**: `testuser/password123`, `admin/admin1234`

## Testing

```bash
# Quick smoke test
python3 tests/api_test.py

# Full test suite
python3 tests/api_test.py --full

# Concurrent access (n users)
python3 tests/api_test.py --concurrent 5

# Stress test (n requests)
python3 tests/api_test.py --stress 100

# Bash-based concurrent test
./tests/concurrent_test.sh --full --users 5
```

## Architecture

```
Browser (Chrome)
    |
    +-- HTTPS (443/TCP) --> nginx --> FastCGI (9000) --> hoflix_api --> SQLite
    |                          |
    |                          +-- Static files (HTML/CSS/JS)
    |                          +-- Thumbnails
    |
    +-- WebTransport (8443/UDP) --> quic-server --> SQLite
                                        |
                                        +-- Video streaming (Range requests)
                                        +-- Watch position tracking
```

### Backend (FastCGI) - `backend/src/`
| File | Purpose |
|------|---------|
| main.c | FastCGI accept loop |
| router.c | URL routing to handlers |
| handlers.c | API endpoint implementations |
| auth.c | Argon2id password hashing/verification |
| session.c | Session creation/validation |
| db.c | SQLite operations (thread-local connections) |
| video_scanner.c | Video/thumbnail scanning |
| utils.c | HTTP parsing, JSON helpers |

### QUIC Server - `quic_server/src/`
| File | Purpose |
|------|---------|
| main.c | Server initialization, event loop |
| quic_server.c | OpenSSL QUIC engine management |
| http3_handler.c | HTTP/3 request/response handling |
| stream_handler.c | WebTransport stream management |
| session_verify.c | Session validation against backend API |
| quic_db.c | Watch history persistence |

### Key Data Structures

**Backend** (`backend/include/hoflix.h`):
- `Request` - Parsed HTTP request context
- `Response` - HTTP response builder
- `Session` - User session data
- `Video` - Video metadata

**QUIC Server** (`quic_server/include/quic_server.h`):
- `server_ctx_t` - Global server state
- `conn_ctx_t` - Per-connection state
- `stream_ctx_t` - Per-stream state with video streaming buffers

## API Endpoints

**Authentication** (nginx -> FastCGI):
- `POST /api/login` - Login with username/password
- `POST /api/logout` - End session
- `GET /api/verify-session` - Validate session

**Videos** (nginx -> FastCGI):
- `GET /api/videos` - List all videos
- `GET /api/videos/{id}` - Video details
- `GET /api/recommendations` - Personalized recommendations

**History** (nginx -> FastCGI):
- `GET /api/history` - Watch history
- `POST /api/history/{id}` - Save watch position

**Streaming** (QUIC Server):
- `GET /stream/{id}` - Video streaming with Range requests
- `POST /progress/{id}` - Update watch position

## Dependencies

- **OpenSSL 3.2+**: QUIC/HTTP3 support (built-in QUIC API)
- **libevent**: Event-driven I/O
- **libfcgi**: FastCGI protocol
- **libargon2**: Password hashing
- **libcjson**: JSON parsing
- **sqlite3**: Database
- **ffmpeg**: Thumbnail extraction (runtime)

## Chrome WebTransport Setup

For testing with self-signed certificates:
1. Navigate to `chrome://flags/#allow-insecure-localhost` -> Enable
2. Navigate to `chrome://flags/#enable-experimental-web-platform-features` -> Enable
3. Restart Chrome
4. Access `https://localhost:8443` and accept certificate warning

## Logs

- nginx: `/var/log/nginx/hoflix_*.log`
- QUIC server: `/tmp/quic_server.log`
- FastCGI: stderr (visible in spawn-fcgi terminal or systemd journal)
