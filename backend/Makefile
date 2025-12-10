# ============================================
# HOFLIX Backend Makefile
# FastCGI API Server
# ============================================

CC = gcc
CFLAGS = -Wall -Wextra -std=c11 -O2 -g
LDFLAGS = -lfcgi -lsqlite3 -largon2 -lcjson -lpthread

# Directories
SRC_DIR = src
INC_DIR = include
OBJ_DIR = obj
BIN_DIR = ..

# Target
TARGET = $(BIN_DIR)/hoflix_api

# Source files
SRCS = $(wildcard $(SRC_DIR)/*.c)
OBJS = $(patsubst $(SRC_DIR)/%.c,$(OBJ_DIR)/%.o,$(SRCS))

# Header files
HDRS = $(wildcard $(INC_DIR)/*.h)

# Default target
all: dirs $(TARGET)

# Create directories
dirs:
	@mkdir -p $(OBJ_DIR)

# Link
$(TARGET): $(OBJS)
	$(CC) $(OBJS) -o $@ $(LDFLAGS)
	@echo "Built: $(TARGET)"

# Compile
$(OBJ_DIR)/%.o: $(SRC_DIR)/%.c $(HDRS)
	$(CC) $(CFLAGS) -I$(INC_DIR) -c $< -o $@

# Clean
clean:
	rm -rf $(OBJ_DIR)
	rm -f $(TARGET)

# Rebuild
rebuild: clean all

# Debug build
debug: CFLAGS += -DDEBUG -g3 -O0
debug: all

# Install (copy to system location)
install: all
	@echo "Installing hoflix_api..."
	sudo cp $(TARGET) /usr/local/bin/

# Run with spawn-fcgi
run: all
	spawn-fcgi -p 9000 -n $(TARGET)

# Test database initialization
init-db:
	sqlite3 ../data/hoflix.db < ../sql/init.sql

.PHONY: all dirs clean rebuild debug install run init-db
