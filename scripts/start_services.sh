#!/bin/bash
#
# HOFLIX - Start Services Script
# Starts nginx and FastCGI backend
#

set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(dirname "$SCRIPT_DIR")"

# Color codes
RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
NC='\033[0m'

print_status() { echo -e "${GREEN}[OK]${NC} $1"; }
print_warning() { echo -e "${YELLOW}[WARNING]${NC} $1"; }
print_error() { echo -e "${RED}[ERROR]${NC} $1"; }

echo "=========================================="
echo "Starting HOFLIX Services"
echo "=========================================="

# Check if backend binary exists
if [ ! -f "${PROJECT_ROOT}/hoflix_api" ]; then
    print_error "Backend binary not found: ${PROJECT_ROOT}/hoflix_api"
    echo "Please build the backend first: cd backend && make"
    exit 1
fi

# Check if database exists
if [ ! -f "${PROJECT_ROOT}/data/hoflix.db" ]; then
    print_warning "Database not found, initializing..."
    if [ -f "${SCRIPT_DIR}/init_database.sh" ]; then
        cd "${PROJECT_ROOT}"
        "${SCRIPT_DIR}/init_database.sh"
        print_status "Database initialized with test users"
    else
        mkdir -p "${PROJECT_ROOT}/data"
        sqlite3 "${PROJECT_ROOT}/data/hoflix.db" < "${PROJECT_ROOT}/sql/init.sql"
        print_warning "Database initialized (passwords may need manual setup)"
    fi
fi

# Check if certificates exist
if [ ! -f "${PROJECT_ROOT}/certs/cert.pem" ]; then
    print_warning "Certificates not found, generating..."
    "${SCRIPT_DIR}/generate_certs.sh"
fi

# Stop any existing services
echo ""
echo "Stopping existing services..."
pkill -f "hoflix_api" 2>/dev/null || true
pkill -f "spawn-fcgi.*9000" 2>/dev/null || true

# Start FastCGI backend
echo ""
echo "Starting FastCGI backend on port 9000..."
cd "${PROJECT_ROOT}"
spawn-fcgi -p 9000 -n "${PROJECT_ROOT}/hoflix_api" &
FCGI_PID=$!

sleep 1

if kill -0 $FCGI_PID 2>/dev/null; then
    print_status "FastCGI backend started (PID: $FCGI_PID)"
else
    print_error "Failed to start FastCGI backend"
    exit 1
fi

# Update nginx config path and install
echo ""
echo "Configuring nginx..."

# Create nginx site config with correct paths
NGINX_SITE_CONF="/etc/nginx/sites-available/hoflix"
NGINX_ENABLED="/etc/nginx/sites-enabled/hoflix"

sudo sed "s|/home/user/hoflix|${PROJECT_ROOT}|g" "${PROJECT_ROOT}/nginx/hoflix.conf" | sudo tee "${NGINX_SITE_CONF}" > /dev/null

# Enable the site (remove default if it conflicts)
if [ ! -L "${NGINX_ENABLED}" ]; then
    sudo ln -sf "${NGINX_SITE_CONF}" "${NGINX_ENABLED}"
fi

# Test nginx config
if sudo nginx -t 2>&1; then
    print_status "nginx configuration valid"
else
    print_error "nginx configuration error"
    exit 1
fi

# Restart nginx
echo "Starting nginx..."
sudo systemctl restart nginx 2>/dev/null || sudo nginx -s reload 2>/dev/null || sudo nginx
print_status "nginx started"

echo ""
echo "=========================================="
echo "HOFLIX Services Started Successfully!"
echo "=========================================="
echo ""
echo "Access the application:"
echo "  - Web UI: https://localhost/"
echo "  - API: https://localhost/api/videos"
echo ""
echo "Test users:"
echo "  - testuser / password123"
echo "  - admin / admin1234"
echo ""
echo "To stop services: ./scripts/stop_services.sh"
echo ""
