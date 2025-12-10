# QUIC Streaming Server Architecture Design

## 개요

lsquic 라이브러리를 사용한 비디오 스트리밍 전용 QUIC 서버 설계

**역할**: 비디오 파일 스트리밍만 담당 (API는 nginx가 처리)

## 시스템 요구사항

### 기능 요구사항
1. QUIC 연결 수락 (TLS 1.3 핸드셰이크)
2. 커스텀 프로토콜 메시지 파싱
3. 비디오 파일 Range 기반 읽기
4. QUIC 스트림을 통한 청크 전송
5. 시청 위치 DB 저장
6. 멀티스레드 동시 연결 처리 (5명 이상)

### 비기능 요구사항
1. 처리량: 단일 연결당 10Mbps 이상
2. 지연시간: 초기 청크 전송 < 500ms
3. 동시 연결: 최소 5개 이상
4. 안정성: 99% uptime

## 아키텍처 설계

### 모듈 구성

```
quic-server/
├── src/
│   ├── main.c                 # 메인 함수, 초기화
│   ├── quic_engine.c          # lsquic 엔진 관리
│   ├── connection.c           # 커넥션 핸들러
│   ├── stream.c               # 스트림 핸들러
│   ├── protocol.c             # 커스텀 프로토콜 파서
│   ├── video_streamer.c       # 비디오 파일 읽기/전송
│   ├── db.c                   # SQLite DB 연동
│   └── config.c               # 설정 파일 로드
├── include/
│   ├── quic_server.h
│   ├── protocol.h
│   └── video_streamer.h
├── certs/                     # TLS 인증서
│   ├── server.crt
│   └── server.key
├── videos/                    # 비디오 파일
└── Makefile
```

### 데이터 흐름

```
[클라이언트]
    ↓ QUIC Handshake
[lsquic Engine] → connection_cb() → TLS 협상
    ↓ Stream Created
[Stream Handler] → on_read()
    ↓ 메시지 수신
[Protocol Parser] → parse_message()
    ↓ STREAM_REQUEST
[Video Streamer] → read_video_chunk()
    ↓ 파일 읽기
[Stream Writer] → on_write() → send_chunk()
    ↓ STREAM_DATA 전송
[클라이언트] ← 비디오 청크 수신
```

## lsquic 기본 사용법

### 1. 엔진 초기화

```c
#include <lsquic.h>

// 엔진 설정
struct lsquic_engine_settings settings;
lsquic_engine_init_settings(&settings, LSENG_SERVER);
settings.es_versions = (1 << LSQVER_I001);  // QUIC v1

// 스트림 인터페이스
struct lsquic_stream_if stream_if = {
    .on_new_conn = on_new_conn_cb,
    .on_conn_closed = on_conn_closed_cb,
    .on_new_stream = on_new_stream_cb,
    .on_read = on_read_cb,
    .on_write = on_write_cb,
    .on_close = on_close_cb,
};

// 엔진 생성
struct lsquic_engine_api api = {
    .ea_settings = &settings,
    .ea_stream_if = &stream_if,
    .ea_stream_if_ctx = &server_ctx,
};

lsquic_engine_t *engine = lsquic_engine_new(LSENG_SERVER, &api);
```

### 2. 커넥션 핸들링

```c
// 새 커넥션 콜백
static lsquic_conn_ctx_t *
on_new_conn_cb(void *stream_if_ctx, lsquic_conn_t *conn) {
    // 커넥션 컨텍스트 할당
    conn_ctx_t *ctx = malloc(sizeof(*ctx));
    ctx->conn = conn;
    ctx->video_id = 0;
    ctx->position = 0;

    printf("[QUIC] New connection established\n");
    return (lsquic_conn_ctx_t *)ctx;
}

// 커넥션 종료 콜백
static void
on_conn_closed_cb(lsquic_conn_t *conn) {
    conn_ctx_t *ctx = (conn_ctx_t *)lsquic_conn_get_ctx(conn);

    // 시청 위치 저장
    if (ctx->video_id > 0) {
        save_watch_position(ctx->video_id, ctx->position);
    }

    free(ctx);
    printf("[QUIC] Connection closed\n");
}
```

### 3. 스트림 핸들링

```c
// 새 스트림 생성 콜백
static lsquic_stream_ctx_t *
on_new_stream_cb(void *stream_if_ctx, lsquic_stream_t *stream) {
    stream_ctx_t *ctx = malloc(sizeof(*ctx));
    ctx->stream = stream;
    ctx->buffer = malloc(CHUNK_SIZE);
    ctx->buffer_size = 0;

    // 읽기 모드 활성화
    lsquic_stream_wantread(stream, 1);

    printf("[QUIC] New stream created\n");
    return (lsquic_stream_ctx_t *)ctx;
}

// 스트림 읽기 콜백
static void
on_read_cb(lsquic_stream_t *stream, lsquic_stream_ctx_t *ctx) {
    stream_ctx_t *s_ctx = (stream_ctx_t *)ctx;
    unsigned char buf[4096];
    ssize_t nread;

    // 데이터 읽기
    nread = lsquic_stream_read(stream, buf, sizeof(buf));
    if (nread > 0) {
        // 프로토콜 메시지 파싱
        process_message(s_ctx, buf, nread);
    } else if (nread == 0) {
        // EOF
        lsquic_stream_shutdown(stream, 0);
    } else {
        // 오류
        printf("[QUIC] Read error: %zd\n", nread);
    }
}

// 스트림 쓰기 콜백
static void
on_write_cb(lsquic_stream_t *stream, lsquic_stream_ctx_t *ctx) {
    stream_ctx_t *s_ctx = (stream_ctx_t *)ctx;

    // 버퍼에 데이터가 있으면 전송
    if (s_ctx->buffer_size > 0) {
        ssize_t nw = lsquic_stream_write(stream, s_ctx->buffer, s_ctx->buffer_size);
        if (nw > 0) {
            s_ctx->buffer_size -= nw;
            memmove(s_ctx->buffer, s_ctx->buffer + nw, s_ctx->buffer_size);
        }

        // 버퍼가 비었으면 쓰기 비활성화
        if (s_ctx->buffer_size == 0) {
            lsquic_stream_wantwrite(stream, 0);
        }
    }
}
```

## 커스텀 프로토콜 구현

### 메시지 형식

```c
// protocol.h
#define MSG_TYPE_STREAM_REQUEST   0x01
#define MSG_TYPE_STREAM_DATA      0x02
#define MSG_TYPE_PROGRESS_UPDATE  0x03
#define MSG_TYPE_ERROR            0xFF

typedef struct {
    uint8_t type;
    uint32_t length;
} msg_header_t;

typedef struct {
    uint32_t video_id;
    uint64_t start_byte;
    uint64_t end_byte;
} stream_request_t;

typedef struct {
    uint32_t video_id;
    uint32_t position_ms;
} progress_update_t;
```

### 메시지 파싱

```c
// protocol.c
int parse_stream_request(const unsigned char *data, size_t len, stream_request_t *req) {
    if (len < 1 + 4 + 4 + 8 + 8) {
        return -1; // Invalid length
    }

    size_t offset = 0;
    uint8_t type = data[offset++];
    if (type != MSG_TYPE_STREAM_REQUEST) {
        return -1; // Invalid type
    }

    uint32_t length = ntohl(*(uint32_t *)(data + offset));
    offset += 4;

    req->video_id = ntohl(*(uint32_t *)(data + offset));
    offset += 4;

    req->start_byte = be64toh(*(uint64_t *)(data + offset));
    offset += 8;

    req->end_byte = be64toh(*(uint64_t *)(data + offset));

    return 0;
}

int encode_stream_data(unsigned char *buf, size_t buf_size,
                       const unsigned char *chunk, size_t chunk_size) {
    if (buf_size < 1 + 4 + chunk_size) {
        return -1; // Buffer too small
    }

    size_t offset = 0;
    buf[offset++] = MSG_TYPE_STREAM_DATA;

    *(uint32_t *)(buf + offset) = htonl(chunk_size);
    offset += 4;

    memcpy(buf + offset, chunk, chunk_size);

    return 1 + 4 + chunk_size;
}
```

## 비디오 스트리밍 구현

### 비디오 파일 읽기

```c
// video_streamer.c
#define CHUNK_SIZE (256 * 1024)  // 256KB per chunk

typedef struct {
    int fd;
    uint64_t file_size;
    uint64_t current_offset;
} video_file_t;

video_file_t *open_video_file(uint32_t video_id) {
    char path[256];
    snprintf(path, sizeof(path), "/var/www/hoflix/videos/%u.mp4", video_id);

    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        perror("open");
        return NULL;
    }

    struct stat st;
    if (fstat(fd, &st) < 0) {
        perror("fstat");
        close(fd);
        return NULL;
    }

    video_file_t *vf = malloc(sizeof(*vf));
    vf->fd = fd;
    vf->file_size = st.st_size;
    vf->current_offset = 0;

    return vf;
}

ssize_t read_video_chunk(video_file_t *vf, uint64_t start, uint64_t end,
                         unsigned char *buf, size_t buf_size) {
    size_t to_read = (end - start < buf_size) ? (end - start) : buf_size;

    if (lseek(vf->fd, start, SEEK_SET) < 0) {
        perror("lseek");
        return -1;
    }

    return read(vf->fd, buf, to_read);
}

void close_video_file(video_file_t *vf) {
    if (vf) {
        close(vf->fd);
        free(vf);
    }
}
```

### 스트리밍 로직

```c
void handle_stream_request(stream_ctx_t *ctx, stream_request_t *req) {
    // 비디오 파일 열기
    video_file_t *vf = open_video_file(req->video_id);
    if (!vf) {
        send_error(ctx, 404, "Video not found");
        return;
    }

    ctx->video_file = vf;
    ctx->start_byte = req->start_byte;
    ctx->end_byte = req->end_byte;
    ctx->current_offset = req->start_byte;

    // 쓰기 모드 활성화
    lsquic_stream_wantwrite(ctx->stream, 1);
}

void stream_video_chunk(stream_ctx_t *ctx) {
    unsigned char chunk[CHUNK_SIZE];
    unsigned char msg_buf[CHUNK_SIZE + 1024];

    // 비디오 청크 읽기
    ssize_t nread = read_video_chunk(ctx->video_file, ctx->current_offset,
                                      ctx->end_byte, chunk, sizeof(chunk));
    if (nread <= 0) {
        // 스트리밍 완료
        lsquic_stream_close(ctx->stream);
        return;
    }

    // STREAM_DATA 메시지 인코딩
    int msg_len = encode_stream_data(msg_buf, sizeof(msg_buf), chunk, nread);
    if (msg_len < 0) {
        fprintf(stderr, "Failed to encode stream data\n");
        return;
    }

    // 버퍼에 추가
    memcpy(ctx->buffer + ctx->buffer_size, msg_buf, msg_len);
    ctx->buffer_size += msg_len;

    ctx->current_offset += nread;
}
```

## 멀티스레드 처리

```c
// main.c
#include <pthread.h>

#define NUM_THREADS 4

typedef struct {
    lsquic_engine_t *engine;
    int thread_id;
} thread_ctx_t;

void *engine_thread(void *arg) {
    thread_ctx_t *ctx = (thread_ctx_t *)arg;

    printf("[Thread %d] Started\n", ctx->thread_id);

    while (running) {
        // 엔진 프로세싱
        lsquic_engine_process_conns(ctx->engine);

        // 이벤트 대기 (epoll/kqueue)
        int timeout_ms = lsquic_engine_earliest_adv_tick(ctx->engine, NULL);
        wait_for_events(timeout_ms);
    }

    printf("[Thread %d] Stopped\n", ctx->thread_id);
    return NULL;
}

int main(int argc, char **argv) {
    // lsquic 초기화
    if (lsquic_global_init(LSQUIC_GLOBAL_SERVER) != 0) {
        fprintf(stderr, "Failed to initialize lsquic\n");
        return 1;
    }

    // 엔진 생성
    lsquic_engine_t *engine = create_engine();

    // 워커 스레드 생성
    pthread_t threads[NUM_THREADS];
    thread_ctx_t thread_ctxs[NUM_THREADS];

    for (int i = 0; i < NUM_THREADS; i++) {
        thread_ctxs[i].engine = engine;
        thread_ctxs[i].thread_id = i;
        pthread_create(&threads[i], NULL, engine_thread, &thread_ctxs[i]);
    }

    // 메인 루프 (시그널 대기)
    wait_for_shutdown_signal();

    // 정리
    running = 0;
    for (int i = 0; i < NUM_THREADS; i++) {
        pthread_join(threads[i], NULL);
    }

    lsquic_engine_destroy(engine);
    lsquic_global_cleanup();

    return 0;
}
```

## DB 연동 (시청 위치 저장)

```c
// db.c
#include <sqlite3.h>

sqlite3 *db = NULL;

int init_db(const char *db_path) {
    int rc = sqlite3_open(db_path, &db);
    if (rc != SQLITE_OK) {
        fprintf(stderr, "Cannot open database: %s\n", sqlite3_errmsg(db));
        return -1;
    }
    return 0;
}

int save_watch_position(uint32_t user_id, uint32_t video_id, uint32_t position_ms) {
    const char *sql =
        "INSERT INTO watch_history (user_id, video_id, last_position, updated_at) "
        "VALUES (?, ?, ?, datetime('now')) "
        "ON CONFLICT(user_id, video_id) DO UPDATE SET "
        "last_position = ?, updated_at = datetime('now')";

    sqlite3_stmt *stmt;
    int rc = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        fprintf(stderr, "Failed to prepare statement: %s\n", sqlite3_errmsg(db));
        return -1;
    }

    sqlite3_bind_int(stmt, 1, user_id);
    sqlite3_bind_int(stmt, 2, video_id);
    sqlite3_bind_int(stmt, 3, position_ms);
    sqlite3_bind_int(stmt, 4, position_ms);

    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    return (rc == SQLITE_DONE) ? 0 : -1;
}
```

## Makefile

```makefile
CC = gcc
CFLAGS = -Wall -Wextra -O2 -pthread -I./include -I/usr/local/include
LDFLAGS = -L/usr/local/lib -llsquic -lssl -lcrypto -lsqlite3 -lpthread

SRC_DIR = src
OBJ_DIR = obj
BIN_DIR = bin

SOURCES = $(wildcard $(SRC_DIR)/*.c)
OBJECTS = $(SOURCES:$(SRC_DIR)/%.c=$(OBJ_DIR)/%.o)
TARGET = $(BIN_DIR)/quic-server

all: $(TARGET)

$(TARGET): $(OBJECTS)
	@mkdir -p $(BIN_DIR)
	$(CC) $(OBJECTS) -o $@ $(LDFLAGS)

$(OBJ_DIR)/%.o: $(SRC_DIR)/%.c
	@mkdir -p $(OBJ_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -rf $(OBJ_DIR) $(BIN_DIR)

.PHONY: all clean
```

## 테스트 계획

### 단위 테스트
1. ✅ 프로토콜 메시지 인코딩/디코딩
2. ✅ 비디오 파일 읽기
3. ✅ DB 연동 (저장/조회)

### 통합 테스트
1. ✅ lsquic 엔진 초기화
2. ✅ QUIC 핸드셰이크
3. ✅ 스트림 생성/종료
4. ✅ 비디오 청크 전송

### 성능 테스트
1. ✅ 단일 연결 처리량 측정
2. ✅ 동시 5개 연결 안정성
3. ✅ 초기 응답 지연시간 측정

## 참고 자료

- [lsquic GitHub](https://github.com/litespeedtech/lsquic)
- [lsquic Documentation](https://lsquic.readthedocs.io/)
- [QUIC RFC 9000](https://datatracker.ietf.org/doc/html/rfc9000)
- [lsquic Echo Server Example](https://github.com/litespeedtech/lsquic/tree/master/bin)
