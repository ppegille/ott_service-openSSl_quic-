#!/bin/bash
#
# HOFLIX - WSL2 Ubuntu Environment Setup Script
# This script installs all required dependencies for the HOFLIX project
#
# Usage: ./setup_wsl.sh
#

set -e  # Exit on error

echo "=========================================="
echo "HOFLIX WSL2 Environment Setup"
echo "=========================================="

# Color codes for output
RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
NC='\033[0m' # No Color

print_status() {
    echo -e "${GREEN}[OK]${NC} $1"
}

print_warning() {
    echo -e "${YELLOW}[WARNING]${NC} $1"
}

print_error() {
    echo -e "${RED}[ERROR]${NC} $1"
}

# Check if running in WSL
if ! grep -q Microsoft /proc/version 2>/dev/null && ! grep -q WSL /proc/version 2>/dev/null; then
    print_warning "This script is designed for WSL2. Continuing anyway..."
fi

echo ""
echo "Step 1: Updating package lists..."
sudo apt update

echo ""
echo "Step 2: Installing build essentials..."
sudo apt install -y \
    build-essential \
    cmake \
    git \
    pkg-config \
    autoconf \
    automake \
    libtool \
    golang

print_status "Build tools installed"

echo ""
echo "Step 3: Installing library dependencies..."
sudo apt install -y \
    libsqlite3-dev \
    libargon2-dev \
    argon2 \
    libfcgi-dev \
    libcjson-dev \
    libevent-dev \
    libssl-dev \
    zlib1g-dev \
    spawn-fcgi

print_status "Library dependencies installed"

echo ""
echo "Step 4: Installing nginx..."
sudo apt install -y nginx
print_status "nginx installed"

echo ""
echo "Step 5: Installing FFmpeg..."
sudo apt install -y ffmpeg
print_status "FFmpeg installed"

echo ""
echo "Step 6: Verifying installations..."

# Verify each installation
echo -n "  - cmake: "
cmake --version | head -n1

echo -n "  - gcc: "
gcc --version | head -n1

echo -n "  - sqlite3: "
sqlite3 --version

echo -n "  - ffmpeg: "
ffmpeg -version 2>&1 | head -n1

echo -n "  - nginx: "
nginx -v 2>&1

echo -n "  - spawn-fcgi: "
which spawn-fcgi

print_status "All basic dependencies verified"

echo ""
echo "=========================================="
echo "Step 7: Building BoringSSL for lsquic"
echo "=========================================="

PROJECT_ROOT=$(pwd)
DEPS_DIR="${PROJECT_ROOT}/deps"

mkdir -p "${DEPS_DIR}"
cd "${DEPS_DIR}"

if [ ! -d "boringssl" ]; then
    echo "Cloning BoringSSL..."
    git clone https://boringssl.googlesource.com/boringssl
    cd boringssl

    echo "Building BoringSSL..."
    cmake -B build -DCMAKE_POSITION_INDEPENDENT_CODE=ON
    cmake --build build -j$(nproc)

    print_status "BoringSSL built successfully"
else
    print_warning "BoringSSL already exists, skipping..."
fi

cd "${DEPS_DIR}"

echo ""
echo "=========================================="
echo "Step 8: Building lsquic"
echo "=========================================="

if [ ! -d "lsquic" ]; then
    echo "Cloning lsquic..."
    git clone https://github.com/litespeedtech/lsquic.git
    cd lsquic
    git submodule update --init --recursive

    echo "Building lsquic..."
    cmake -B build \
        -DBORINGSSL_DIR="${DEPS_DIR}/boringssl" \
        -DCMAKE_BUILD_TYPE=Release
    cmake --build build -j$(nproc)

    print_status "lsquic built successfully"
else
    print_warning "lsquic already exists, skipping..."
fi

cd "${PROJECT_ROOT}"

echo ""
echo "=========================================="
echo "Step 9: Generating SSL certificates"
echo "=========================================="

if [ ! -f "certs/cert.pem" ] || [ ! -f "certs/key.pem" ]; then
    echo "Generating self-signed certificate..."
    mkdir -p certs
    openssl req -x509 -newkey rsa:2048 \
        -keyout certs/key.pem \
        -out certs/cert.pem \
        -days 365 \
        -nodes \
        -subj "/CN=localhost/O=HOFLIX/C=KR"

    chmod 600 certs/key.pem
    print_status "SSL certificates generated"
else
    print_warning "Certificates already exist, skipping..."
fi

echo ""
echo "=========================================="
echo "Step 10: Initializing database"
echo "=========================================="

if [ -f "scripts/init_database.sh" ]; then
    echo "Initializing database with proper password hashes..."
    chmod +x scripts/init_database.sh
    ./scripts/init_database.sh
    print_status "Database initialized with test users"
elif [ -f "sql/init.sql" ]; then
    print_warning "init_database.sh not found, using raw SQL (password hashes may be invalid)"
    mkdir -p data
    sqlite3 data/hoflix.db < sql/init.sql
else
    print_warning "Database initialization scripts not found"
fi

echo ""
echo "=========================================="
echo "Setup Complete!"
echo "=========================================="
echo ""
echo "Next steps:"
echo "  1. Copy test MP4 files to ./videos/"
echo "  2. Configure nginx: sudo cp nginx/hoflix.conf /etc/nginx/sites-available/"
echo "  3. Build backend: cd backend && make"
echo "  4. Build QUIC server: cd quic_server && make"
echo "  5. Start services: ./scripts/start_services.sh"
echo ""
echo "Dependency locations:"
echo "  - BoringSSL: ${DEPS_DIR}/boringssl"
echo "  - lsquic: ${DEPS_DIR}/lsquic"
echo ""
