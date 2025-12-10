#!/bin/bash
# ============================================================================
# HOFLIX - Server Status Check Script
# Version: 1.4
# Description: Quick status check for all HOFLIX components
# Changes: v1.4 - Added curl timeout to API health checks (prevent CI/CD hangs)
#          v1.3 - Fixed port matching regex (prevent :80 matching :8080)
# ============================================================================

# NOTE: Do NOT use 'set -e' in status check scripts
# We want to continue checking even if some components are down

# Colors
RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
BLUE='\033[0;34m'
NC='\033[0m'

# Configuration
NGINX_PORT=${NGINX_PORT:-443}
QUIC_PORT=${QUIC_PORT:-8443}
FCGI_PORT=${FCGI_PORT:-9000}
BASE_URL="https://localhost"

# Cross-platform port check function
# NOTE: Uses word boundary patterns to avoid matching :9000 when searching :900
check_tcp_port() {
    local port=$1
    if command -v ss &> /dev/null; then
        # Use grep -E with word boundary: match :PORT followed by space or end
        ss -tlnp 2>/dev/null | grep -qE ":${port}(\s|$)"
    elif command -v netstat &> /dev/null; then
        # macOS uses different netstat options
        if [[ "$OSTYPE" == "darwin"* ]]; then
            # macOS: .PORT followed by space and LISTEN
            netstat -an -p tcp 2>/dev/null | grep -qE "\.${port}\s+.*LISTEN"
        else
            netstat -tlnp 2>/dev/null | grep -qE ":${port}(\s|$)"
        fi
    elif command -v lsof &> /dev/null; then
        lsof -i :${port} -sTCP:LISTEN &> /dev/null
    else
        return 1
    fi
}

check_udp_port() {
    local port=$1
    if command -v ss &> /dev/null; then
        ss -ulnp 2>/dev/null | grep -qE ":${port}(\s|$)"
    elif command -v netstat &> /dev/null; then
        if [[ "$OSTYPE" == "darwin"* ]]; then
            netstat -an -p udp 2>/dev/null | grep -qE "\.${port}(\s|$)"
        else
            netstat -ulnp 2>/dev/null | grep -qE ":${port}(\s|$)"
        fi
    elif command -v lsof &> /dev/null; then
        lsof -i UDP:${port} &> /dev/null
    else
        return 1
    fi
}

echo -e "${BLUE}============================================${NC}"
echo -e "${BLUE}HOFLIX Server Status Check${NC}"
echo -e "${BLUE}============================================${NC}"
echo ""

# Track overall status
ALL_OK=true

# ============================================================================
# Check nginx
# ============================================================================
echo -e "${YELLOW}[1/5] Checking nginx...${NC}"

if command -v nginx &> /dev/null; then
    if pgrep -x "nginx" > /dev/null; then
        echo -e "  ${GREEN}[OK]${NC} nginx is running"
    else
        echo -e "  ${RED}[FAIL]${NC} nginx is not running"
        echo -e "       Start with: ${YELLOW}sudo systemctl start nginx${NC}"
        ALL_OK=false
    fi
else
    echo -e "  ${RED}[FAIL]${NC} nginx is not installed"
    ALL_OK=false
fi

# Check nginx listening on 443
if check_tcp_port $NGINX_PORT; then
    echo -e "  ${GREEN}[OK]${NC} Port $NGINX_PORT is listening"
else
    echo -e "  ${YELLOW}[WARN]${NC} Port $NGINX_PORT may not be listening"
fi

echo ""

# ============================================================================
# Check FastCGI Backend
# ============================================================================
echo -e "${YELLOW}[2/5] Checking FastCGI backend...${NC}"

if check_tcp_port $FCGI_PORT; then
    echo -e "  ${GREEN}[OK]${NC} FastCGI is running on port $FCGI_PORT"
else
    echo -e "  ${RED}[FAIL]${NC} FastCGI is not running on port $FCGI_PORT"
    echo -e "       Start with: ${YELLOW}spawn-fcgi -a 127.0.0.1 -p $FCGI_PORT -n ./backend/hoflix_api${NC}"
    ALL_OK=false
fi

# Check if binary exists
if [ -f "./backend/hoflix_api" ]; then
    echo -e "  ${GREEN}[OK]${NC} Backend binary exists"
else
    echo -e "  ${RED}[FAIL]${NC} Backend binary not found"
    echo -e "       Build with: ${YELLOW}cd backend && make${NC}"
    ALL_OK=false
fi

echo ""

# ============================================================================
# Check QUIC Server
# ============================================================================
echo -e "${YELLOW}[3/5] Checking QUIC server...${NC}"

if pgrep -f "quic_server" > /dev/null; then
    echo -e "  ${GREEN}[OK]${NC} QUIC server is running"
else
    echo -e "  ${RED}[FAIL]${NC} QUIC server is not running"
    echo -e "       Start with: ${YELLOW}./quic_server/quic_server${NC}"
    ALL_OK=false
fi

# Check UDP port
if check_udp_port $QUIC_PORT; then
    echo -e "  ${GREEN}[OK]${NC} UDP port $QUIC_PORT is listening"
else
    echo -e "  ${YELLOW}[WARN]${NC} UDP port $QUIC_PORT may not be listening"
fi

# Check if binary exists
if [ -f "./quic_server/quic_server" ]; then
    echo -e "  ${GREEN}[OK]${NC} QUIC server binary exists"
else
    echo -e "  ${RED}[FAIL]${NC} QUIC server binary not found"
    echo -e "       Build with: ${YELLOW}cd quic_server && make${NC}"
    ALL_OK=false
fi

echo ""

# ============================================================================
# Check Database
# ============================================================================
echo -e "${YELLOW}[4/5] Checking database...${NC}"

DB_PATH="./data/hoflix.db"

if [ -f "$DB_PATH" ]; then
    echo -e "  ${GREEN}[OK]${NC} Database file exists"

    # Check database integrity
    if command -v sqlite3 &> /dev/null; then
        INTEGRITY=$(sqlite3 "$DB_PATH" "PRAGMA integrity_check;" 2>/dev/null)
        if [ "$INTEGRITY" = "ok" ]; then
            echo -e "  ${GREEN}[OK]${NC} Database integrity check passed"
        else
            echo -e "  ${RED}[FAIL]${NC} Database integrity check failed"
            ALL_OK=false
        fi

        # Check user count
        USER_COUNT=$(sqlite3 "$DB_PATH" "SELECT COUNT(*) FROM users;" 2>/dev/null)
        echo -e "  ${GREEN}[INFO]${NC} Users in database: $USER_COUNT"

        # Check video count
        VIDEO_COUNT=$(sqlite3 "$DB_PATH" "SELECT COUNT(*) FROM videos WHERE deleted_at IS NULL;" 2>/dev/null)
        echo -e "  ${GREEN}[INFO]${NC} Active videos: $VIDEO_COUNT"
    else
        echo -e "  ${YELLOW}[WARN]${NC} sqlite3 not available for detailed checks"
    fi
else
    echo -e "  ${RED}[FAIL]${NC} Database file not found at $DB_PATH"
    echo -e "       Initialize with: ${YELLOW}sqlite3 $DB_PATH < sql/init.sql${NC}"
    ALL_OK=false
fi

echo ""

# ============================================================================
# Check TLS Certificates
# ============================================================================
echo -e "${YELLOW}[5/5] Checking TLS certificates...${NC}"

CERT_PATH="./quic_server/certs/cert.pem"
KEY_PATH="./quic_server/certs/key.pem"

if [ -f "$CERT_PATH" ] && [ -f "$KEY_PATH" ]; then
    echo -e "  ${GREEN}[OK]${NC} Certificate files exist"

    # Check certificate expiry
    if command -v openssl &> /dev/null; then
        EXPIRY=$(openssl x509 -in "$CERT_PATH" -noout -enddate 2>/dev/null | cut -d= -f2)
        echo -e "  ${GREEN}[INFO]${NC} Certificate expires: $EXPIRY"
    fi
else
    echo -e "  ${RED}[FAIL]${NC} Certificate files not found"
    echo -e "       Generate with:"
    echo -e "       ${YELLOW}mkdir -p quic_server/certs${NC}"
    echo -e "       ${YELLOW}openssl req -x509 -newkey rsa:4096 -keyout $KEY_PATH -out $CERT_PATH -days 365 -nodes -subj '/CN=localhost'${NC}"
    ALL_OK=false
fi

echo ""

# ============================================================================
# API Health Check
# ============================================================================
echo -e "${YELLOW}[BONUS] API Health Check...${NC}"

if command -v curl &> /dev/null; then
    # Use timeout to prevent CI/CD hangs (connect: 5s, total: 10s)
    HTTP_CODE=$(curl -s -o /dev/null -w "%{http_code}" --insecure --connect-timeout 5 --max-time 10 "$BASE_URL/" 2>/dev/null || echo "000")

    if [ "$HTTP_CODE" = "200" ]; then
        echo -e "  ${GREEN}[OK]${NC} Home page accessible (HTTP $HTTP_CODE)"
    elif [ "$HTTP_CODE" = "000" ]; then
        echo -e "  ${RED}[FAIL]${NC} Could not connect to $BASE_URL"
        ALL_OK=false
    else
        echo -e "  ${YELLOW}[WARN]${NC} Home page returned HTTP $HTTP_CODE"
    fi

    # Test API endpoint (with same timeout settings)
    API_CODE=$(curl -s -o /dev/null -w "%{http_code}" --insecure --connect-timeout 5 --max-time 10 "$BASE_URL/api/videos" 2>/dev/null || echo "000")

    if [ "$API_CODE" = "401" ]; then
        echo -e "  ${GREEN}[OK]${NC} API requires authentication (HTTP 401 as expected)"
    elif [ "$API_CODE" = "200" ]; then
        echo -e "  ${GREEN}[OK]${NC} API accessible (HTTP 200)"
    elif [ "$API_CODE" = "000" ]; then
        echo -e "  ${RED}[FAIL]${NC} Could not connect to API"
        ALL_OK=false
    else
        echo -e "  ${YELLOW}[WARN]${NC} API returned HTTP $API_CODE"
    fi
else
    echo -e "  ${YELLOW}[WARN]${NC} curl not available for API checks"
fi

echo ""

# ============================================================================
# Summary
# ============================================================================
echo -e "${BLUE}============================================${NC}"
if [ "$ALL_OK" = true ]; then
    echo -e "${GREEN}All checks passed! Server is ready.${NC}"
else
    echo -e "${RED}Some checks failed. Please review above.${NC}"
fi
echo -e "${BLUE}============================================${NC}"

# Exit with appropriate code
if [ "$ALL_OK" = true ]; then
    exit 0
else
    exit 1
fi
