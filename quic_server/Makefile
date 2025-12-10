# ============================================================================
# HOFLIX QUIC/HTTP3 Server Makefile
# ============================================================================
#
# Build Requirements:
#   - OpenSSL 3.5+ (with QUIC server support)
#   - libevent
#   - SQLite3
#
# Usage:
#   make              - Build the server
#   make clean        - Clean build files
#   make install      - Install to /usr/local/bin
#   make run          - Run with default certificates
#   make debug        - Build with debug symbols
#
# Note: OpenSSL 3.5+ is REQUIRED for QUIC server functionality.
#       OpenSSL 3.2-3.4 only support QUIC client.
#

# Compiler settings
CC = gcc
CFLAGS = -Wall -Wextra -std=c11 -D_POSIX_C_SOURCE=200809L
CFLAGS += -I./include
LDFLAGS =

# Optimization
RELEASE_FLAGS = -O2 -DNDEBUG
DEBUG_FLAGS = -g -O0 -DDEBUG

# Default to release build
CFLAGS += $(RELEASE_FLAGS)

# Directories
SRC_DIR = src
OBJ_DIR = obj
BIN_DIR = bin
INCLUDE_DIR = include

# Source files
SOURCES = $(wildcard $(SRC_DIR)/*.c)
OBJECTS = $(SOURCES:$(SRC_DIR)/%.c=$(OBJ_DIR)/%.o)
TARGET = $(BIN_DIR)/quic-server

# OpenSSL 3.5+ directory
# For Windows: Set to FireDaemon OpenSSL installation path
# For Linux/Mac: Set to custom OpenSSL 3.5 installation path
OPENSSL_DIR ?= /usr/local/ssl

# Platform detection
UNAME_S := $(shell uname -s 2>/dev/null || echo Windows)

ifeq ($(UNAME_S),Linux)
    # Linux - OpenSSL 3.5+ with QUIC server support
    CFLAGS += -I$(OPENSSL_DIR)/include
    CFLAGS += -I/usr/include
    LDFLAGS += -L$(OPENSSL_DIR)/lib -L$(OPENSSL_DIR)/lib64
    LDFLAGS += -lssl -lcrypto -levent -lsqlite3 -lpthread -lm
    LDFLAGS += -Wl,-rpath,$(OPENSSL_DIR)/lib:$(OPENSSL_DIR)/lib64
else ifeq ($(UNAME_S),Darwin)
    # macOS - OpenSSL 3.5+ with QUIC server support
    CFLAGS += -I$(OPENSSL_DIR)/include
    CFLAGS += -I/usr/local/include -I/opt/homebrew/include
    LDFLAGS += -L$(OPENSSL_DIR)/lib
    LDFLAGS += -L/usr/local/lib -L/opt/homebrew/lib
    LDFLAGS += -lssl -lcrypto -levent -lsqlite3 -lpthread
else
    # Windows (MSYS2/MinGW) - OpenSSL 3.5+ required
    # Default: OpenSSL-Win64 installation path
    # Override with: make OPENSSL_DIR_WIN="C:/path/to/openssl"
    OPENSSL_DIR_WIN ?= C:/Program Files/OpenSSL-Win64
    CFLAGS += -I"$(OPENSSL_DIR_WIN)/include"
    CFLAGS += -I/mingw64/include
    LDFLAGS += -L"$(OPENSSL_DIR_WIN)/lib"
    LDFLAGS += -L"$(OPENSSL_DIR_WIN)/lib/VC/x64/MT"
    LDFLAGS += -L/mingw64/lib
    LDFLAGS += -lssl -lcrypto -levent -lsqlite3 -lws2_32
    TARGET = $(BIN_DIR)/quic-server.exe
endif

# Default target
.PHONY: all
all: dirs $(TARGET)

# Create directories
.PHONY: dirs
dirs:
	@mkdir -p $(OBJ_DIR) $(BIN_DIR)

# Link
$(TARGET): $(OBJECTS)
	@echo "Linking $@..."
	$(CC) $(OBJECTS) -o $@ $(LDFLAGS)
	@echo "Build complete: $@"

# Compile
$(OBJ_DIR)/%.o: $(SRC_DIR)/%.c
	@echo "Compiling $<..."
	$(CC) $(CFLAGS) -c $< -o $@

# Debug build
.PHONY: debug
debug: CFLAGS := $(filter-out $(RELEASE_FLAGS),$(CFLAGS))
debug: CFLAGS += $(DEBUG_FLAGS)
debug: clean all

# Clean
.PHONY: clean
clean:
	@echo "Cleaning..."
	rm -rf $(OBJ_DIR) $(BIN_DIR)

# Install
.PHONY: install
install: all
	@echo "Installing to /usr/local/bin..."
	install -m 755 $(TARGET) /usr/local/bin/

# Run with default config
.PHONY: run
run: all
	@echo "Starting QUIC server..."
	./$(TARGET) -p 8443 -c ../certs/cert.pem -k ../certs/key.pem -d ../videos -v

# Generate test certificates
.PHONY: certs
certs:
	@echo "Generating self-signed certificates..."
	@mkdir -p ../certs
	openssl req -x509 -newkey rsa:2048 -keyout ../certs/key.pem \
		-out ../certs/cert.pem -days 365 -nodes \
		-subj "/CN=localhost"
	@echo "Certificates generated in ../certs/"

# Check OpenSSL version
.PHONY: check-openssl
check-openssl:
	@echo "Checking OpenSSL version..."
	@openssl version
	@echo ""
	@echo "OpenSSL QUIC support requires version 3.2.0 or later"
	@echo "If your version is older, build OpenSSL from source with 'enable-quic'"

# Help
.PHONY: help
help:
	@echo "HOFLIX QUIC Server Makefile (OpenSSL 3.2+ QUIC)"
	@echo ""
	@echo "Targets:"
	@echo "  all           - Build the server (default)"
	@echo "  debug         - Build with debug symbols"
	@echo "  clean         - Remove build files"
	@echo "  install       - Install to /usr/local/bin"
	@echo "  run           - Run server with default config"
	@echo "  certs         - Generate self-signed TLS certificates"
	@echo "  check-openssl - Check OpenSSL version for QUIC support"
	@echo "  help          - Show this help"
	@echo ""
	@echo "Environment Variables:"
	@echo "  OPENSSL_DIR   - Path to OpenSSL 3.2+ installation (default: /usr/local)"
	@echo ""
	@echo "Example:"
	@echo "  make OPENSSL_DIR=/opt/openssl-3.2"
	@echo ""
	@echo "Requirements:"
	@echo "  - OpenSSL 3.2.0 or later with QUIC support"
	@echo "  - libevent"
	@echo "  - SQLite3"

# Dependencies
$(OBJ_DIR)/main.o: $(SRC_DIR)/main.c $(INCLUDE_DIR)/quic_server.h
$(OBJ_DIR)/quic_server.o: $(SRC_DIR)/quic_server.c $(INCLUDE_DIR)/quic_server.h
$(OBJ_DIR)/http3_handler.o: $(SRC_DIR)/http3_handler.c $(INCLUDE_DIR)/quic_server.h
$(OBJ_DIR)/stream_handler.o: $(SRC_DIR)/stream_handler.c $(INCLUDE_DIR)/quic_server.h
$(OBJ_DIR)/session_verify.o: $(SRC_DIR)/session_verify.c $(INCLUDE_DIR)/quic_server.h
$(OBJ_DIR)/quic_db.o: $(SRC_DIR)/quic_db.c $(INCLUDE_DIR)/quic_server.h
