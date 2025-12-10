#!/bin/bash
# ============================================================================
# HOFLIX - Server Start Script
# Version: 1.4
# Description: Starts all HOFLIX server components
# Changes: v1.4 - Capture OpenSSL errors instead of suppressing
#          v1.3 - Improved error logging (capture spawn-fcgi output)
# ============================================================================

set -e

# Cross-platform CPU count
get_cpu_count() {
    if command -v nproc &> /dev/null; then
        nproc
    elif command -v sysctl &> /dev/null; then
        sysctl -n hw.ncpu 2>/dev/null || echo 2
    else
        echo 2
    fi
}

# Colors
RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
BLUE='\033[0;34m'
NC='\033[0m'

# Configuration
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(dirname "$SCRIPT_DIR")"
FCGI_PORT=${FCGI_PORT:-9000}

cd "$PROJECT_ROOT"

echo -e "${BLUE}============================================${NC}"
echo -e "${BLUE}HOFLIX Server Startup${NC}"
echo -e "${BLUE}============================================${NC}"
echo ""
echo -e "Project root: ${PROJECT_ROOT}"
echo ""

# ============================================================================
# Pre-flight checks
# ============================================================================
echo -e "${YELLOW}[1/4] Pre-flight checks...${NC}"

# Check database
if [ ! -f "./data/hoflix.db" ]; then
    echo -e "${YELLOW}  Database not found, initializing...${NC}"
    mkdir -p data
    sqlite3 data/hoflix.db < sql/init.sql
    echo -e "${GREEN}  Database initialized${NC}"
else
    echo -e "${GREEN}  Database exists${NC}"
fi

# Check certificates
if [ ! -f "./quic_server/certs/cert.pem" ]; then
    echo -e "${YELLOW}  Certificates not found, generating...${NC}"
    mkdir -p quic_server/certs
    # Capture OpenSSL output for error debugging
    OPENSSL_OUTPUT=$(openssl req -x509 -newkey rsa:4096 \
        -keyout quic_server/certs/key.pem \
        -out quic_server/certs/cert.pem \
        -days 365 -nodes \
        -subj "/CN=localhost" 2>&1)
    OPENSSL_EXIT_CODE=$?

    if [ $OPENSSL_EXIT_CODE -eq 0 ]; then
        echo -e "${GREEN}  Certificates generated${NC}"
    else
        echo -e "${RED}  Certificate generation failed${NC}"
        echo -e "${YELLOW}  OpenSSL error: $OPENSSL_OUTPUT${NC}"
        exit 1
    fi
else
    echo -e "${GREEN}  Certificates exist${NC}"
fi

# Check binaries
if [ ! -f "./backend/hoflix_api" ]; then
    echo -e "${YELLOW}  Backend not built, building...${NC}"
    (cd backend && make -j$(get_cpu_count))
    echo -e "${GREEN}  Backend built${NC}"
else
    echo -e "${GREEN}  Backend binary exists${NC}"
fi

if [ ! -f "./quic_server/bin/quic-server" ]; then
    echo -e "${YELLOW}  QUIC server not built, building...${NC}"
    (cd quic_server && make -j$(get_cpu_count))
    echo -e "${GREEN}  QUIC server built${NC}"
else
    echo -e "${GREEN}  QUIC server binary exists${NC}"
fi

echo ""

# ============================================================================
# Start nginx
# ============================================================================
echo -e "${YELLOW}[2/4] Starting nginx...${NC}"

if pgrep -x "nginx" > /dev/null; then
    echo -e "${GREEN}  nginx already running${NC}"
else
    if sudo systemctl start nginx 2>/dev/null || sudo nginx 2>/dev/null; then
        sleep 1
        if pgrep -x "nginx" > /dev/null; then
            echo -e "${GREEN}  nginx started${NC}"
        else
            echo -e "${RED}  Failed to start nginx${NC}"
            echo -e "${YELLOW}  Check: sudo nginx -t${NC}"
            exit 1
        fi
    else
        echo -e "${RED}  Failed to start nginx${NC}"
        echo -e "${YELLOW}  Check: sudo nginx -t${NC}"
        exit 1
    fi
fi

echo ""

# ============================================================================
# Start FastCGI backend
# ============================================================================
echo -e "${YELLOW}[3/4] Starting FastCGI backend...${NC}"

# Kill existing if running
pkill -f "hoflix_api" 2>/dev/null || true
sleep 1

# Start FastCGI (spawn-fcgi forks automatically, no & needed)
# -n flag keeps it in foreground, but we don't use it here
if ! command -v spawn-fcgi &> /dev/null; then
    echo -e "${RED}  spawn-fcgi not found. Install with: sudo apt install spawn-fcgi${NC}"
    exit 1
fi

# Capture spawn-fcgi output for debugging
FCGI_OUTPUT=$(spawn-fcgi -a 127.0.0.1 -p $FCGI_PORT ./backend/hoflix_api 2>&1)
FCGI_EXIT_CODE=$?

if [ $FCGI_EXIT_CODE -eq 0 ]; then
    sleep 1
    # Double-check that process is actually running
    if pgrep -f "hoflix_api" > /dev/null; then
        echo -e "${GREEN}  FastCGI backend started (port $FCGI_PORT)${NC}"
    else
        echo -e "${RED}  FastCGI process exited immediately${NC}"
        echo -e "${YELLOW}  spawn-fcgi output: $FCGI_OUTPUT${NC}"
        echo -e "${YELLOW}  Check: ./backend/hoflix_api manually for errors${NC}"
        exit 1
    fi
else
    echo -e "${RED}  spawn-fcgi failed to start FastCGI backend${NC}"
    echo -e "${YELLOW}  Error: $FCGI_OUTPUT${NC}"
    echo -e "${YELLOW}  Check port $FCGI_PORT availability: netstat -tlnp | grep $FCGI_PORT${NC}"
    exit 1
fi

echo ""

# ============================================================================
# Start QUIC server
# ============================================================================
echo -e "${YELLOW}[4/4] Starting QUIC server...${NC}"

# Kill existing if running
pkill -f "quic-server" 2>/dev/null || true
sleep 1

# Start QUIC server in background
./quic_server/bin/quic-server -p 8443 -c ./certs/cert.pem -k ./certs/key.pem -d ./videos -D ./data/hoflix.db -v > /tmp/quic_server.log 2>&1 &
QUIC_PID=$!
sleep 2

if kill -0 $QUIC_PID 2>/dev/null; then
    echo -e "${GREEN}  QUIC server started (PID: $QUIC_PID)${NC}"
else
    echo -e "${RED}  Failed to start QUIC server${NC}"
    echo -e "${YELLOW}  Check logs: /tmp/quic_server.log${NC}"
    exit 1
fi

echo ""

# ============================================================================
# Summary
# ============================================================================
echo -e "${BLUE}============================================${NC}"
echo -e "${GREEN}All servers started successfully!${NC}"
echo -e "${BLUE}============================================${NC}"
echo ""
echo -e "Access the site at: ${GREEN}https://localhost${NC}"
echo ""
echo -e "Test accounts:"
echo -e "  Username: testuser  Password: password123"
echo -e "  Username: admin     Password: admin1234"
echo ""
echo -e "Logs:"
echo -e "  nginx:       /var/log/nginx/hoflix_*.log"
echo -e "  QUIC server: /tmp/quic_server.log"
echo ""
echo -e "To stop servers: ${YELLOW}./scripts/stop_server.sh${NC}"
echo ""
