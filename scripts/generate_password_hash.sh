#!/bin/bash
#
# HOFLIX - Password Hash Generator
# Generates Argon2id password hashes for database initialization
#
# Usage: ./generate_password_hash.sh <password>
#

set -e

if [ -z "$1" ]; then
    echo "Usage: $0 <password>"
    echo "Example: $0 password123"
    exit 1
fi

PASSWORD="$1"

# Check if argon2 command is available
if ! command -v argon2 &> /dev/null; then
    echo "Error: argon2 command not found"
    echo "Install with: sudo apt-get install argon2"
    exit 1
fi

# Generate a random 16-byte salt
SALT=$(openssl rand -base64 16 | tr -d '=' | head -c 16)

# Generate the hash using argon2id with HOFLIX parameters
# -id: Argon2id variant
# -t 3: Time cost (iterations)
# -m 16: Memory cost (2^16 = 65536 KB = 64 MB)
# -p 4: Parallelism
# -l 32: Hash length
# -e: Encoded output (includes salt and parameters)
HASH=$(echo -n "$PASSWORD" | argon2 "$SALT" -id -t 3 -m 16 -p 4 -l 32 -e)

echo "Password: $PASSWORD"
echo "Hash: $HASH"
echo ""
echo "SQL Insert:"
echo "INSERT INTO users (username, password_hash) VALUES ('username', '$HASH');"
