/**
 * @file auth.c
 * @brief Authentication utilities for HOFLIX
 * @version 3.0
 */

#define _GNU_SOURCE
#include "hoflix.h"

#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")
#else
#include <fcntl.h>
#include <unistd.h>
/* Try to use getrandom if available (Linux 3.17+), otherwise fall back to /dev/urandom */
#ifdef __linux__
#include <sys/syscall.h>
#include <linux/random.h>
#endif
#endif

/* Base64 encoding table */
static const char base64_table[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

/**
 * @brief Get cryptographically secure random bytes (portable)
 * Uses BCryptGenRandom on Windows, getrandom on Linux, /dev/urandom as fallback
 */
static int get_random_bytes(unsigned char *buf, size_t len) {
#ifdef _WIN32
    /* Use BCryptGenRandom on Windows (Vista+) */
    NTSTATUS status = BCryptGenRandom(NULL, buf, (ULONG)len, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (status == 0) {  /* STATUS_SUCCESS */
        return 0;
    }
    LOG_ERROR("BCryptGenRandom failed: 0x%lx", status);
    return -1;
#else
#ifdef __linux__
    /* Try getrandom syscall first (Linux 3.17+) */
    #ifdef SYS_getrandom
    ssize_t ret = syscall(SYS_getrandom, buf, len, 0);
    if (ret == (ssize_t)len) {
        return 0;
    }
    #endif
#endif

    /* Fallback to /dev/urandom */
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0) {
        LOG_ERROR("Failed to open /dev/urandom");
        return -1;
    }

    ssize_t total = 0;
    while ((size_t)total < len) {
        ssize_t ret = read(fd, buf + total, len - total);
        if (ret <= 0) {
            close(fd);
            LOG_ERROR("Failed to read from /dev/urandom");
            return -1;
        }
        total += ret;
    }

    close(fd);
    return 0;
#endif
}

/**
 * @brief Base64 URL-safe encode
 */
static void base64_encode(const unsigned char *input, size_t len, char *output) {
    size_t i, j;
    for (i = 0, j = 0; i < len; i += 3, j += 4) {
        uint32_t n = ((uint32_t)input[i]) << 16;
        if (i + 1 < len) n |= ((uint32_t)input[i + 1]) << 8;
        if (i + 2 < len) n |= ((uint32_t)input[i + 2]);

        output[j] = base64_table[(n >> 18) & 0x3F];
        output[j + 1] = base64_table[(n >> 12) & 0x3F];
        output[j + 2] = (i + 1 < len) ? base64_table[(n >> 6) & 0x3F] : '=';
        output[j + 3] = (i + 2 < len) ? base64_table[n & 0x3F] : '=';
    }
    output[j] = '\0';
}

/**
 * @brief Verify password against stored hash
 */
bool auth_verify_password(const char *password, const char *hash) {
    if (!password || !hash) {
        return false;
    }

    /* Use argon2id_verify from libargon2 */
    int result = argon2id_verify(hash, password, strlen(password));

    return (result == ARGON2_OK);
}

/**
 * @brief Hash password using Argon2id
 */
int auth_hash_password(const char *password, char *hash) {
    if (!password || !hash) {
        return -1;
    }

    /* Generate random salt */
    unsigned char salt[16];
    if (get_random_bytes(salt, sizeof(salt)) != 0) {
        LOG_ERROR("Failed to generate salt");
        return -1;
    }

    /* Hash parameters from config */
    uint32_t t_cost = 3;        /* Time cost (iterations) */
    uint32_t m_cost = 65536;    /* Memory cost (64 MB) */
    uint32_t parallelism = 4;   /* Parallelism */
    size_t hashlen = 32;        /* Hash length */

    /* Encode hash */
    int result = argon2id_hash_encoded(
        t_cost, m_cost, parallelism,
        password, strlen(password),
        salt, sizeof(salt),
        hashlen,
        hash, HASH_SIZE
    );

    if (result != ARGON2_OK) {
        LOG_ERROR("Argon2 hash failed: %s", argon2_error_message(result));
        return -1;
    }

    return 0;
}

/**
 * @brief Generate random session ID
 */
int auth_generate_session_id(char *session_id) {
    unsigned char random_bytes[32];

    /* Get cryptographically secure random bytes */
    if (get_random_bytes(random_bytes, sizeof(random_bytes)) != 0) {
        LOG_ERROR("Failed to generate random bytes");
        return -1;
    }

    /* Base64 URL-safe encode */
    base64_encode(random_bytes, sizeof(random_bytes), session_id);

    return 0;
}

/**
 * @brief Check if user account is locked
 */
bool auth_is_account_locked(const User *user) {
    if (!user || user->locked_until == 0) {
        return false;
    }

    time_t now = time(NULL);
    return (user->locked_until > now);
}

/**
 * @brief Get remaining lockout time in seconds
 */
int auth_get_lockout_remaining(const User *user) {
    if (!user || user->locked_until == 0) {
        return 0;
    }

    time_t now = time(NULL);
    if (user->locked_until <= now) {
        return 0;
    }

    return (int)(user->locked_until - now);
}
