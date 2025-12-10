#!/bin/bash
#
# HOFLIX - SSL Certificate Generation Script
# Generates self-signed certificates for nginx and QUIC server
#

set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(dirname "$SCRIPT_DIR")"
CERTS_DIR="${PROJECT_ROOT}/certs"

echo "Generating SSL certificates for HOFLIX..."

mkdir -p "${CERTS_DIR}"

# Generate private key and self-signed certificate
openssl req -x509 -newkey rsa:2048 \
    -keyout "${CERTS_DIR}/key.pem" \
    -out "${CERTS_DIR}/cert.pem" \
    -days 365 \
    -nodes \
    -subj "/CN=localhost/O=HOFLIX/OU=Development/C=KR/ST=Seoul/L=Seoul"

# Set appropriate permissions
chmod 600 "${CERTS_DIR}/key.pem"
chmod 644 "${CERTS_DIR}/cert.pem"

echo ""
echo "Certificates generated successfully!"
echo "  - Certificate: ${CERTS_DIR}/cert.pem"
echo "  - Private Key: ${CERTS_DIR}/key.pem"
echo ""
echo "To view certificate details:"
echo "  openssl x509 -in ${CERTS_DIR}/cert.pem -text -noout"
echo ""
