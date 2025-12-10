#!/bin/bash
#
# HOFLIX - Stop Services Script
#

echo "Stopping HOFLIX services..."

# Stop FastCGI backend
pkill -f "hoflix_api" 2>/dev/null && echo "FastCGI backend stopped" || echo "FastCGI not running"

# Stop spawn-fcgi
pkill -f "spawn-fcgi.*9000" 2>/dev/null || true

# Stop nginx
sudo nginx -s stop 2>/dev/null && echo "nginx stopped" || echo "nginx not running"

echo "All services stopped."
