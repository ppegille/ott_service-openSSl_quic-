#!/bin/bash
# ============================================================================
# HOFLIX - Server Stop Script
# Version: 1.1
# Description: Stops all HOFLIX server components
# Usage: ./stop_server.sh [--all]  (--all stops nginx without prompt)
# ============================================================================

# Parse arguments
STOP_NGINX=false
if [ "$1" = "--all" ]; then
    STOP_NGINX=true
fi

# Colors
RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
BLUE='\033[0;34m'
NC='\033[0m'

echo -e "${BLUE}============================================${NC}"
echo -e "${BLUE}HOFLIX Server Shutdown${NC}"
echo -e "${BLUE}============================================${NC}"
echo ""

# ============================================================================
# Stop QUIC server
# ============================================================================
echo -e "${YELLOW}[1/3] Stopping QUIC server...${NC}"

if pgrep -f "quic_server" > /dev/null; then
    pkill -f "quic_server"
    echo -e "${GREEN}  QUIC server stopped${NC}"
else
    echo -e "${YELLOW}  QUIC server was not running${NC}"
fi

# ============================================================================
# Stop FastCGI backend
# ============================================================================
echo -e "${YELLOW}[2/3] Stopping FastCGI backend...${NC}"

if pgrep -f "hoflix_api" > /dev/null; then
    pkill -f "hoflix_api"
    echo -e "${GREEN}  FastCGI backend stopped${NC}"
else
    echo -e "${YELLOW}  FastCGI backend was not running${NC}"
fi

# ============================================================================
# Stop nginx (optional)
# ============================================================================
echo -e "${YELLOW}[3/3] Stopping nginx...${NC}"

# Check if we should stop nginx
if [ "$STOP_NGINX" = true ]; then
    REPLY="y"
elif [ -t 0 ]; then
    # Interactive mode - ask user
    read -p "Stop nginx? This may affect other sites. [y/N] " -n 1 -r
    echo ""
else
    # Non-interactive mode - skip nginx
    REPLY="n"
    echo -e "${YELLOW}  Non-interactive mode: skipping nginx (use --all to stop)${NC}"
fi

if [[ $REPLY =~ ^[Yy]$ ]]; then
    if pgrep -x "nginx" > /dev/null; then
        sudo systemctl stop nginx 2>/dev/null || sudo nginx -s stop
        echo -e "${GREEN}  nginx stopped${NC}"
    else
        echo -e "${YELLOW}  nginx was not running${NC}"
    fi
else
    echo -e "${YELLOW}  nginx left running${NC}"
fi

echo ""
echo -e "${BLUE}============================================${NC}"
echo -e "${GREEN}Server shutdown complete${NC}"
echo -e "${BLUE}============================================${NC}"
