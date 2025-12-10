# HOFLIX 7일 개발 계획서

**프로젝트**: HOFLIX - HTTP/3 + WebTransport 기반 OTT 스트리밍 서버
**개발자**: 1인
**기간**: 7일 (2025년 12월 1일 ~ 12월 7일)
**마감일**: 2025년 12월 10일

---

## 개발 전략

### 핵심 원칙
> "동작하는 것부터, 완벽한 것은 나중에"

- **MVP 우선**: 핵심 기능부터 구현, 부가 기능은 후순위
- **점진적 확장**: 각 단계가 동작하는 것을 확인 후 다음 단계
- **Fallback 준비**: OpenSSL QUIC 실패 시 nginx 스트리밍으로 대체 가능

### 기술 복잡도 분석

| 영역 | 복잡도 | 예상 시간 | 비고 |
|------|--------|-----------|------|
| OpenSSL QUIC + HTTP/3 | 🟡 중간 | 2-3일 | OpenSSL 경험 활용 가능 |
| nginx + FastCGI | 🟡 중간 | 1-2일 | 설정 + C 백엔드 |
| SQLite + API | 🟢 낮음 | 1일 | 표준적인 작업 |
| 프론트엔드 | 🟢 낮음 | 1일 | HTML/CSS/JS |

---

## 의존성 다이어그램

```
[Day 1] 인프라 기초
    │
    ├── OpenSSL 인증서 ──┐
    ├── OpenSSL QUIC 설정 ┼──→ [Day 4] QUIC 서버 ──→ [Day 5] 스트리밍
    ├── SQLite 설치 ─────┼──→ [Day 2] DB + 인증
    ├── nginx 설치 ──────┘         │
    │                              ▼
    │                    [Day 3] API + 프론트엔드
    │                              │
    │                              ▼
    └────────────────────→ [Day 6] 통합 ──→ [Day 7] 마무리
```

---

## Day 1: 인프라 기초 (예상 8-10시간)

### 목표
> 모든 개발의 기반이 되는 환경 구축

### 작업 체크리스트

#### 1.1 WSL2 환경 확인 (30분)
- [ ] WSL2 설치 및 Ubuntu 버전 확인 (20.04+)
- [ ] 기본 빌드 도구 설치
  ```bash
  sudo apt update
  sudo apt install -y build-essential cmake git pkg-config
  ```

#### 1.2 OpenSSL 자체 서명 인증서 생성 (30분)
- [ ] 프로젝트 디렉토리 구조 생성
  ```bash
  mkdir -p certs data logs static/css static/js thumbnails videos
  ```
- [ ] RSA 2048비트 키 및 인증서 생성
  ```bash
  openssl req -x509 -newkey rsa:2048 -keyout certs/key.pem \
    -out certs/cert.pem -days 365 -nodes \
    -subj "/CN=localhost"
  ```

#### 1.3 OpenSSL 3.2+ QUIC 설정 (2-3시간)
- [ ] OpenSSL 3.2+ 설치 (QUIC 지원 버전)
  ```bash
  # Ubuntu 24.04+ 또는 소스 빌드
  sudo apt install -y libssl-dev   # 3.2+ 버전 확인 필요

  # 또는 소스에서 빌드 (QUIC 지원 활성화)
  git clone https://github.com/openssl/openssl.git
  cd openssl
  git checkout openssl-3.2
  ./Configure enable-quic
  make -j$(nproc)
  sudo make install
  ```
- [ ] libevent 설치
  ```bash
  sudo apt install -y libevent-dev
  ```
- [ ] OpenSSL QUIC API 테스트
  ```bash
  openssl version   # 3.2.0 이상 확인
  ```
- [ ] 예제 코드로 QUIC 연결 테스트

#### 1.4 라이브러리 설치 (1시간)
- [ ] SQLite3 개발 패키지
  ```bash
  sudo apt install -y libsqlite3-dev
  ```
- [ ] libargon2 설치
  ```bash
  sudo apt install -y libargon2-dev
  ```
- [ ] libfcgi 설치 (FastCGI용)
  ```bash
  sudo apt install -y libfcgi-dev spawn-fcgi
  ```
- [ ] libcjson 설치 (JSON 처리)
  ```bash
  sudo apt install -y libcjson-dev
  ```

#### 1.5 FFmpeg 설치 (30분)
- [ ] FFmpeg 설치 및 테스트
  ```bash
  sudo apt install -y ffmpeg
  ffprobe -version
  ```

#### 1.6 nginx 설치 및 기본 설정 (2시간)
- [ ] nginx 설치
  ```bash
  sudo apt install -y nginx
  ```
- [ ] 기본 HTTPS 설정 (nginx.conf 작성 시작)
- [ ] 정적 파일 경로 설정
- [ ] 기본 동작 확인 (HTTPS 접속)

#### 1.7 테스트 동영상 준비 (30분)
- [ ] 테스트용 MP4 파일 복사 (videos/)
- [ ] FFmpeg로 Fast Start 최적화
  ```bash
  ffmpeg -i input.mp4 -c copy -movflags faststart output.mp4
  ```

### Day 1 완료 기준
- [x] WSL2에서 OpenSSL QUIC 예제가 실행됨
- [x] nginx가 HTTPS로 기본 페이지를 제공함
- [x] 인증서가 정상 로드됨

---

## Day 2: 데이터베이스 + 인증 (예상 10시간)

### 목표
> 사용자가 로그인하고 세션을 유지할 수 있어야 함

### 작업 체크리스트

#### 2.1 init.sql 작성 (1시간)
- [ ] users 테이블 생성
  ```sql
  CREATE TABLE users (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    username TEXT NOT NULL UNIQUE,
    password_hash TEXT NOT NULL,
    created_at TEXT NOT NULL DEFAULT (datetime('now')),
    login_attempts INTEGER DEFAULT 0,
    locked_until TEXT NULL
  );
  ```
- [ ] videos 테이블 생성 (updated_at, deleted_at 포함)
  ```sql
  CREATE TABLE videos (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    title TEXT NOT NULL,
    filename TEXT NOT NULL UNIQUE,
    duration INTEGER NOT NULL,
    file_size INTEGER NOT NULL,
    thumbnail_path TEXT NOT NULL,
    created_at TEXT NOT NULL DEFAULT (datetime('now')),
    updated_at TEXT NOT NULL DEFAULT (datetime('now')),
    deleted_at TEXT NULL
  );
  ```
- [ ] watch_history 테이블 생성
- [ ] sessions 테이블 생성
- [ ] 인덱스 생성

#### 2.2 테스트 사용자 생성 (30분)
- [ ] Argon2 해시 생성 유틸리티 작성
- [ ] 테스트 사용자 INSERT (testuser / password123)
- [ ] DB 초기화 스크립트 (init_db.sh)

#### 2.3 nginx.conf 완성 (2시간)
- [ ] server 블록 설정 (443 HTTPS)
- [ ] 정적 파일 라우팅
  ```nginx
  location / {
      root /path/to/static;
      try_files $uri $uri/ /index.html;
  }
  ```
- [ ] FastCGI 라우팅
  ```nginx
  location /api/ {
      fastcgi_pass 127.0.0.1:9000;
      include fastcgi_params;
  }
  ```
- [ ] 썸네일 라우팅 (/thumbnails/*)
- [ ] CORS 헤더 설정

#### 2.4 FastCGI C 백엔드 구조 (3시간)
- [ ] 프로젝트 구조 생성
  ```
  backend/
  ├── src/
  │   ├── main.c          # FastCGI 루프
  │   ├── router.c        # URL 라우팅
  │   ├── auth.c          # 인증 로직
  │   ├── session.c       # 세션 관리
  │   ├── db.c            # SQLite 연결
  │   └── json_util.c     # JSON 응답
  ├── include/
  │   └── *.h
  └── Makefile
  ```
- [ ] main.c: FCGI_Accept 루프
- [ ] router.c: URL → 핸들러 매핑
- [ ] db.c: sqlite3_open, prepared statements

#### 2.5 /api/login 구현 (2시간)
- [ ] POST 요청 본문 파싱
- [ ] username으로 사용자 조회
- [ ] argon2id_verify로 비밀번호 검증
- [ ] CSPRNG로 세션 ID 생성 (32바이트)
- [ ] sessions 테이블에 INSERT
- [ ] Set-Cookie 헤더 생성

#### 2.6 /api/logout 구현 (1시간)
- [ ] Cookie 헤더에서 session_id 추출
- [ ] sessions 테이블에서 DELETE
- [ ] Set-Cookie: session_id=; Max-Age=0

### Day 2 완료 기준
- [x] nginx + FastCGI 통신 성공
- [x] testuser로 로그인 가능
- [x] 세션 쿠키가 설정됨
- [x] 로그아웃 시 세션이 삭제됨

---

## Day 3: API 완성 + 프론트엔드 기초 (예상 10시간)

### 목표
> 로그인 후 동영상 목록을 볼 수 있어야 함

### 작업 체크리스트

#### 3.1 /api/videos 구현 (2시간)
- [ ] 세션 검증 미들웨어
- [ ] videos 테이블 조회 (deleted_at IS NULL)
- [ ] watch_history LEFT JOIN으로 position 포함
- [ ] JSON 배열 응답
  ```json
  {
    "videos": [
      {"id": 1, "title": "...", "duration": 3600, "thumbnail_path": "...", "position": 120}
    ]
  }
  ```

#### 3.2 /api/videos/{id} 구현 (30분)
- [ ] 경로에서 video_id 추출
- [ ] 단일 동영상 상세 정보 조회

#### 3.3 /api/history 구현 (1시간)
- [ ] GET /api/history: 전체 시청 기록
- [ ] GET /api/history/{video_id}: 특정 동영상 기록
- [ ] PUT /api/history/{video_id}: 시청 위치 저장

#### 3.4 /api/recommendations 구현 (1시간)
- [ ] "시청 중인 콘텐츠" 조회 (0 < progress < 95%)
- [ ] "최근 추가된 콘텐츠" 조회 (아직 시청 안 함)
- [ ] 섹션별 JSON 응답

#### 3.5 /api/verify-session 구현 (1시간)
- [ ] Authorization: Bearer {session_id} 파싱
- [ ] 세션 유효성 검증
- [ ] JSON 응답: {valid, user_id, username}

#### 3.6 index.html 작성 (2시간)
- [ ] HOFLIX 로고 (간단한 텍스트 로고)
- [ ] 로그인 폼 (username, password)
- [ ] 에러 메시지 표시 영역
- [ ] CSS 스타일링 (다크 테마)
- [ ] JavaScript: fetch로 /api/login 호출

#### 3.7 videos.html 작성 (2.5시간)
- [ ] 네비게이션 바 (로고, 로그아웃 버튼)
- [ ] 추천 섹션 (시청 중인 콘텐츠)
- [ ] 동영상 그리드
- [ ] 각 카드: 썸네일, 제목, 재생시간
- [ ] JavaScript: fetch로 /api/videos, /api/recommendations 호출

#### 3.8 Fallback 준비: nginx 스트리밍 설정 (선택, 30분)
- [ ] /api/stream/{id} nginx에서 직접 처리 (mp4 모듈)
- [ ] Range Request 지원 확인
- [ ] 이 설정은 Day 5까지 QUIC 실패 시 활성화

### Day 3 완료 기준
- [x] 로그인 후 videos.html로 리다이렉트
- [x] 동영상 목록이 썸네일과 함께 표시됨
- [x] 시청 기록이 있는 동영상에 진행률 표시
- [x] /api/verify-session이 정상 동작

---

## Day 4: OpenSSL QUIC HTTP/3 서버 기초 (예상 8시간)

### 목표
> OpenSSL QUIC API로 HTTP/3 연결을 수락하고 간단한 응답을 보낼 수 있어야 함

### 작업 체크리스트

#### 4.1 OpenSSL QUIC API 분석 (2시간)
- [x] OpenSSL QUIC 문서 및 예제 분석
- [x] 핵심 구조 파악:
  - SSL_CTX_new() with QUIC method
  - SSL_new_stream() / SSL_accept_stream()
  - SSL_read() / SSL_write() for QUIC streams
- [x] 콜백 및 이벤트 구조 이해
  - SSL_set_blocking_mode()
  - SSL_handle_events()
  - SSL_get_event_timeout()

#### 4.2 QUIC 서버 기본 구조 작성 (4시간)
- [x] 프로젝트 구조
  ```
  quic_server/
  ├── src/
  │   ├── main.c           # 메인 루프
  │   ├── quic_server.c    # lsquic 초기화
  │   ├── http3_handler.c  # HTTP/3 요청 처리
  │   ├── stream_handler.c # 스트림 관리
  │   └── session_verify.c # 세션 검증
  ├── include/
  │   └── quic_server.h    # 공통 헤더
  └── Makefile
  ```
- [x] UDP 소켓 생성 (8443 포트)
- [x] OpenSSL QUIC 엔진 초기화
- [x] TLS 인증서 로드
- [x] 이벤트 루프 (libevent)

#### 4.3 HTTP/3 연결 처리 (2시간)
- [x] on_new_conn 콜백 구현
- [x] on_new_stream 콜백 구현
- [x] 헤더 파싱 (QPACK)
- [x] 간단한 GET 응답 테스트

#### 4.4 테스트 (1시간)
- [ ] curl --http3 로 테스트 (curl이 HTTP/3 지원하는 경우)
- [ ] 또는 OpenSSL s_client로 QUIC 연결 테스트
- [ ] 연결 성공 로그 확인

### Day 4 실패 시 대응
> ⚠️ HTTP/3 연결이 안 되면:
> 1. 에러 로그 분석
> 2. TLS 인증서 문제 확인
> 3. OpenSSL 버전 확인 (3.2+ 필수)
> 4. 그래도 안 되면 Fallback A (nginx 스트리밍) 전환

### Day 4 완료 기준
- [x] OpenSSL QUIC 서버가 8443/UDP에서 실행됨
- [x] HTTP/3 클라이언트로 연결 성공
- [x] 간단한 GET 요청에 200 OK 응답

---

## Day 5: 스트리밍 구현 (예상 10시간)

### 목표
> 비디오 파일을 HTTP/3 Range Request로 스트리밍

### 작업 체크리스트

#### 5.1 세션 검증 구현 (2시간)
- [ ] Authorization 헤더에서 session_id 추출
- [ ] nginx API (/api/verify-session) 호출
- [ ] HTTP/1.1로 localhost:443에 요청
- [ ] 응답 파싱 (user_id 추출)
- [ ] 실패 시 401 Unauthorized 응답

#### 5.2 GET /stream/{id} 구현 (4시간)
- [ ] URL 경로 파싱 (video_id 추출)
- [ ] Range 헤더 파싱
  ```c
  // Range: bytes=0-1048575
  sscanf(range, "bytes=%lld-%lld", &start, &end);
  ```
- [ ] 파일 열기 및 유효성 검증
- [ ] 요청 범위만큼 파일 읽기
- [ ] HTTP/3 206 Partial Content 응답
  ```
  HTTP/3 206 Partial Content
  Content-Type: video/mp4
  Content-Range: bytes 0-1048575/52428800
  Accept-Ranges: bytes
  ```

#### 5.3 POST /progress/{id} 구현 (2시간)
- [ ] 요청 본문 파싱 (position_ms)
- [ ] SQLite 연결 (별도 연결 또는 공유)
- [ ] watch_history UPSERT
  ```sql
  INSERT INTO watch_history (user_id, video_id, position, updated_at)
  VALUES (?, ?, ?, datetime('now'))
  ON CONFLICT(user_id, video_id)
  DO UPDATE SET position=excluded.position, updated_at=excluded.updated_at;
  ```
- [ ] 200 OK 응답

#### 5.4 멀티스레드 처리 (2시간)
- [ ] pthread 워커 스레드 풀 (10개)
- [ ] 요청 큐
- [ ] 뮤텍스로 DB 접근 동기화

### Day 5 실패 시 대응 (Fallback A 전환)
```nginx
# nginx.conf에 추가
location /stream/ {
    alias /path/to/videos/;
    mp4;
    mp4_buffer_size 1m;
    mp4_max_buffer_size 5m;
}
```
- player.html에서 WebTransport 대신 HTML5 video 직접 사용
- src를 /stream/{filename}.mp4로 설정

### Day 5 완료 기준
- [x] HTTP/3으로 비디오 청크 전송 성공
- [x] Range Request가 정상 동작
- [x] 시청 위치가 DB에 저장됨
- [x] 또는 Fallback A가 동작함

---

## Day 6: 통합 + 테스트 (예상 10시간)

### 목표
> 브라우저에서 로그인 → 목록 → 재생까지 전체 흐름 동작

### 작업 체크리스트

#### 6.1 player.html 작성 (3시간)
- [ ] HTML5 video 요소
- [ ] 컨트롤 바 (재생/일시정지, 진행 바, 음량)
- [ ] 전체화면 버튼
- [ ] 돌아가기 버튼

#### 6.2 WebTransport JavaScript 클라이언트 (3시간)
- [ ] WebTransport 연결
  ```javascript
  const transport = new WebTransport('https://localhost:8443');
  await transport.ready;
  ```
- [ ] 비디오 요청 스트림
- [ ] MediaSource API로 비디오 버퍼링
- [ ] 또는 Fallback: HTML5 video src 직접 설정

#### 6.3 이어보기 기능 (1시간)
- [ ] /api/history/{video_id} 조회
- [ ] position > 0이면 팝업 표시
- [ ] "이어서 보기" 클릭 시 video.currentTime 설정
- [ ] "처음부터 보기" 클릭 시 position 0

#### 6.4 시청 위치 자동 저장 (1시간)
- [ ] 30초마다 POST /progress/{id} 호출
- [ ] setInterval + video.currentTime

#### 6.5 썸네일 생성 통합 (1시간)
- [ ] 서버 시작 시 videos/ 스캔
- [ ] 새 동영상 발견 시 FFmpeg로 썸네일 생성
- [ ] thumbnails/ 디렉토리에 저장

#### 6.6 통합 테스트 (1시간)
- [ ] 로그인 → 목록 → 재생 → 이어보기 전체 흐름
- [ ] 콘솔 에러 확인 및 수정

### Day 6 완료 기준
- [x] 브라우저에서 비디오 재생 성공
- [x] 이어보기 팝업 동작
- [x] 시청 위치가 저장되고 복원됨

---

## Day 7: 마무리 (예상 10시간)

### 목표
> 버그 수정, 동시 접속 테스트, 문서화

### 작업 체크리스트

#### 7.1 동시 접속 테스트 (3시간)
- [ ] 2개 브라우저 창에서 동시 시청
- [ ] 각각 다른 사용자로 로그인
- [ ] 두 스트림 모두 원활한지 확인
- [ ] 문제 발생 시 디버깅

#### 7.2 버그 수정 (4시간)
- [ ] 발견된 버그 목록 작성
- [ ] 우선순위별 수정
- [ ] 재테스트

#### 7.3 코드 정리 (1시간)
- [ ] 불필요한 코드 제거
- [ ] 주석 추가
- [ ] 컴파일 경고 제거

#### 7.4 문서화 (2시간)
- [ ] README.md 작성
  - 프로젝트 설명
  - 빌드 방법
  - 실행 방법
  - 테스트 방법
- [ ] 아키텍처 다이어그램

### Day 7 완료 기준
- [x] 2명 동시 접속 테스트 통과
- [x] 주요 버그 수정 완료
- [x] README.md 완성

---

## MVP 우선순위

### 🔴 필수 (Must Have)
1. 로그인/로그아웃
2. 동영상 목록 표시
3. 동영상 스트리밍 (QUIC 또는 nginx fallback)
4. 시청 위치 저장/복원

### 🟡 중요 (Should Have)
5. 이어보기 팝업
6. 추천 섹션
7. 썸네일 생성

### 🟢 선택 (Nice to Have)
8. 동시 접속 10명 지원
9. 로그인 시도 제한 (5회)
10. 계정 잠금 (5분)
11. 만료 세션 자동 정리

---

## Fallback 전략

### Fallback A: nginx 스트리밍
**조건**: Day 5 저녁까지 HTTP/3 스트리밍 실패 시

**변경 사항**:
1. nginx.conf에 /stream/ 추가
2. player.html에서 WebTransport 제거
3. HTML5 video src를 /stream/{filename}.mp4로 설정

**장점**: 빠르게 동작하는 MVP 확보
**단점**: QUIC 학습 목표 부분 달성

### Fallback B: 커스텀 프로토콜
**조건**: WebTransport가 문제일 때

**변경 사항**:
1. HTTP/3 대신 순수 QUIC 스트림 사용
2. 별도 테스트 클라이언트로 시연

---

## 일별 시간 배분

| Day | 예상 시간 | 핵심 산출물 |
|-----|-----------|-------------|
| Day 1 | 6-8h | OpenSSL QUIC 설정, 인증서, 기본 환경 |
| Day 2 | 10h | DB 스키마, 로그인/로그아웃 API |
| Day 3 | 10h | 나머지 API, 로그인/목록 UI |
| Day 4 | 8h | OpenSSL QUIC HTTP/3 서버 기초 |
| Day 5 | 10h | Range Request 스트리밍 |
| Day 6 | 10h | 비디오 플레이어, 통합 |
| Day 7 | 10h | 테스트, 버그 수정, 문서화 |
| **합계** | **~70h** | |

---

## 위험 요소 및 대응

| 위험 | 확률 | 영향 | 대응 |
|------|------|------|------|
| OpenSSL QUIC HTTP/3 구현 지연 | 중간 | 중간 | Fallback A 준비, 풍부한 문서 활용 |
| WebTransport 브라우저 호환 | 중간 | 중간 | Chrome 최신 버전 사용 |
| 동시 접속 성능 문제 | 낮음 | 중간 | 스레드 풀 조정 |
| 시간 부족 | 중간 | 높음 | MVP 우선순위 준수 |

---

## 마일스톤 체크포인트

| 마일스톤 | 완료 기준 | 목표일 |
|----------|-----------|--------|
| M1 | OpenSSL QUIC 설정 + nginx 동작 | Day 1 |
| M2 | 로그인 성공 | Day 2 |
| M3 | 동영상 목록 표시 | Day 3 |
| M4 | HTTP/3 연결 성공 또는 Fallback 결정 | Day 4-5 |
| M5 | 비디오 재생 성공 | Day 6 |
| M6 | 동시 접속 테스트 통과 | Day 7 |

---

**문서 작성일**: 2025년 12월 1일
**최종 수정**: 2025년 12월 1일
