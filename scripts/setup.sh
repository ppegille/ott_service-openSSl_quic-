#!/bin/bash
# HOFLIX Setup Script
# 이 스크립트는 프로젝트를 처음 설정할 때 실행합니다.

set -e

echo "=== HOFLIX Setup Script ==="

# 현재 프로젝트 경로
PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
echo "Project directory: $PROJECT_DIR"

# 1. nginx 디렉토리 생성 및 심볼릭 링크
echo ""
echo "Setting up nginx directories..."
sudo mkdir -p /var/www/hoflix

# 기존 폴더 제거 후 심볼릭 링크 생성
if [ -d "/var/www/hoflix/static" ] || [ -L "/var/www/hoflix/static" ]; then
    sudo rm -rf /var/www/hoflix/static
fi
sudo ln -s "$PROJECT_DIR/static" /var/www/hoflix/static

if [ -d "/var/www/hoflix/thumbnails" ] || [ -L "/var/www/hoflix/thumbnails" ]; then
    sudo rm -rf /var/www/hoflix/thumbnails
fi
sudo ln -s "$PROJECT_DIR/thumbnails" /var/www/hoflix/thumbnails

echo "Created symlinks:"
echo "  /var/www/hoflix/static -> $PROJECT_DIR/static"
echo "  /var/www/hoflix/thumbnails -> $PROJECT_DIR/thumbnails"

# 2. nginx 설정 복사
echo ""
echo "Setting up nginx configuration..."
sudo cp "$PROJECT_DIR/nginx.conf" /etc/nginx/nginx.conf

# Ubuntu는 www-data 사용자 사용
sudo sed -i 's/user nginx;/user www-data;/' /etc/nginx/nginx.conf

# try_files에 .html 추가
sudo sed -i 's/try_files $uri $uri\/ =404;/try_files $uri $uri.html $uri\/ =404;/' /etc/nginx/nginx.conf

# 3. SSL 인증서 생성 (없는 경우)
if [ ! -f "/etc/nginx/ssl/hoflix.crt" ]; then
    echo ""
    echo "Generating SSL certificates..."
    sudo mkdir -p /etc/nginx/ssl
    sudo openssl req -x509 -nodes -days 365 -newkey rsa:2048 \
        -keyout /etc/nginx/ssl/hoflix.key \
        -out /etc/nginx/ssl/hoflix.crt \
        -subj "/CN=localhost"
    echo "SSL certificates generated"
fi

# 4. nginx 테스트 및 재시작
echo ""
echo "Testing nginx configuration..."
sudo nginx -t

echo "Restarting nginx..."
sudo systemctl restart nginx 2>/dev/null || sudo nginx -s reload

# 5. 데이터베이스 초기화 (없는 경우)
if [ ! -f "$PROJECT_DIR/data/hoflix.db" ]; then
    echo ""
    echo "Initializing database..."
    mkdir -p "$PROJECT_DIR/data"
    sqlite3 "$PROJECT_DIR/data/hoflix.db" < "$PROJECT_DIR/sql/init.sql"
    echo "Database initialized"
fi

# 6. Backend 빌드
echo ""
echo "Building backend..."
cd "$PROJECT_DIR/backend"
make clean && make
cd "$PROJECT_DIR"

echo ""
echo "=== Setup Complete ==="
echo ""
echo "To start the server:"
echo "  1. Start FastCGI: spawn-fcgi -a 127.0.0.1 -p 9000 ./hoflix_api"
echo "  2. Open browser: https://localhost"
echo ""
echo "Test accounts:"
echo "  - testuser / password123"
echo "  - admin / admin1234"
