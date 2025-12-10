# HOFLIX - Hybrid OTT Streaming Server with HTTP/3 + QUIC

**버전**: 4.1 (nginx + OpenSSL 3.5 QUIC Server Architecture)
**개발 기간**: 2025년 11월 27일 ~ 2025년 12월 10일
**프로젝트 유형**: 네트워크 프로그래밍 기말 프로젝트
**GitHub**: https://github.com/ppegille/ott_service-openSSl_quic-

## 프로젝트 개요

HOFLIX는 nginx와 QUIC 프로토콜(HTTP/3 + WebTransport)을 결합한 하이브리드 OTT(Over-The-Top) 비디오 스트리밍 플랫폼입니다. nginx가 정적 파일 및 API를 담당하고, QUIC 기반 C 서버가 HTTP/3 + WebTransport를 통해 비디오 스트리밍을 전담합니다.

### 핵심 특징

- **nginx + HTTP/3 하이브리드**: 브라우저 호환성과 QUIC 성능을 동시에 확보
- **WebTransport API**: 브라우저에서 직접 QUIC 서버와 통신
- **HTTP/3 표준 프로토콜**: Range Request 기반 비디오 스트리밍
- **HOL Blocking 해결**: QUIC의 독립 스트림으로 패킷 손실 영향 최소화
- **보안 강화**: Argon2id 해싱, TLS 1.3, 세션 관리

## 시스템 아키텍처

```
┌─────────────────────────────────────────────────────────────────┐
│                        웹 브라우저 (Chrome)                       │
└─────────────────────────────────────────────────────────────────┘
         │                                    │
         │ HTTPS (443/TCP)                    │ WebTransport (8443/UDP)
         ▼                                    ▼
┌─────────────────────┐              ┌─────────────────────┐
│   nginx 웹 서버      │              │   QUIC 스트리밍 서버  │
├─────────────────────┤              ├─────────────────────┤
│ • 정적 파일 서빙     │              │ • HTTP/3 프로토콜    │
│   (HTML, CSS, JS)   │              │ • Range Request     │
│ • FastCGI API       │              │ • 비디오 스트리밍    │
│ • 썸네일 이미지      │              │ • 시청 위치 추적     │
└─────────────────────┘              └─────────────────────┘
         │                                    │
         ▼                                    ▼
┌─────────────────────────────────────────────────────────────────┐
│                   SQLite 데이터베이스 (WAL 모드)                   │
│         사용자, 세션, 비디오, 시청 기록, 추천 데이터                 │
└─────────────────────────────────────────────────────────────────┘
```

### 역할 분담

| 컴포넌트 | 역할 | 프로토콜 | 포트 |
|---------|------|---------|------|
| nginx | 정적 파일, API, 썸네일 | HTTPS (HTTP/1.1) | 443/TCP |
| QUIC Server | 비디오 스트리밍, 시청 위치 추적 | HTTP/3 + WebTransport | 8443/UDP |
| FastCGI Backend | 인증, DB 쿼리, 세션 관리 | FastCGI | 9000/TCP |

## 주요 기능

### 필수 기능
- [x] **사용자 인증**: ID/Password 기반 로그인/로그아웃
- [x] **동영상 목록**: 서버의 모든 동영상 목록 표시
- [x] **썸네일 표시**: FFmpeg 자동 추출
- [x] **비디오 스트리밍**: HTTP/3 + WebTransport Range Request
- [x] **시청 기록**: 이어보기 기능 (마지막 위치 저장)
- [x] **특정 시간 재생**: 원하는 시점부터 재생
- [x] **추천 시스템**: 시청 기록 기반 추천

### 보안 기능
- [x] **Argon2id 해싱**: 메모리 하드 해싱 (64MB, 3회 반복)
- [x] **TLS 1.3**: 최신 암호화 프로토콜
- [x] **세션 관리**: HttpOnly, Secure, SameSite=Strict 쿠키
- [x] **로그인 제한**: 5회 실패 시 5분 잠금
- [x] **입력 검증**: SQL Injection, XSS, Directory Traversal 방지

## 기술 스택

### 백엔드
- **nginx**: 웹 서버 (정적 파일, API 프록시)
- **C + OpenSSL QUIC**: QUIC 스트리밍 서버 (HTTP/3 + WebTransport)
- **C + FastCGI**: API 백엔드 (spawn-fcgi)
- **SQLite**: 데이터베이스 (WAL 모드, 스레드 로컬 연결)
- **FFmpeg**: 썸네일 추출, MP4 Fast Start
- **OpenSSL**: TLS 1.3 암호화
- **Argon2**: 비밀번호 해싱

### 프론트엔드
- **HTML5**: 웹 페이지 구조
- **CSS3**: 반응형 스타일링
- **JavaScript**: WebTransport 클라이언트, 비디오 재생
- **WebTransport API**: 브라우저 QUIC 연결

## 디렉토리 구조

```
기말프로젝트2/
├── SRS.md                      # 소프트웨어 요구사항 명세서 (v3.0)
├── README.md                   # 프로젝트 설명 (본 문서)
├── plan.md                     # 7일 개발 계획
├── quic-client-design.md       # JavaScript QUIC 클라이언트 설계
├── quic-server-design.md       # C QUIC 서버 아키텍처 설계
│
├── backend/                    # FastCGI 백엔드
│   ├── src/
│   │   ├── main.c              # FastCGI 진입점
│   │   ├── router.c            # URL 라우팅
│   │   ├── handlers.c          # API 핸들러
│   │   ├── auth.c              # 인증 모듈 (Argon2id)
│   │   ├── session.c           # 세션 관리
│   │   ├── db.c                # SQLite 연동 (스레드 로컬)
│   │   ├── video_scanner.c     # 비디오/썸네일 스캐너
│   │   └── utils.c             # 유틸리티 함수
│   ├── include/
│   │   └── hoflix.h            # 통합 헤더
│   └── Makefile
│
├── quic_server/                # QUIC 스트리밍 서버
│   ├── src/
│   │   ├── main.c              # QUIC 서버 진입점
│   │   ├── quic_server.c       # OpenSSL QUIC 엔진 관리
│   │   ├── http3_handler.c     # HTTP/3 요청 처리
│   │   ├── stream_handler.c    # WebTransport 스트림
│   │   ├── session_verify.c    # 세션 검증
│   │   └── quic_db.c           # 시청 기록 DB
│   ├── include/
│   │   └── quic_server.h       # QUIC 서버 헤더
│   ├── certs/                  # TLS 인증서
│   └── Makefile
│
├── nginx/                      # nginx 설정
│   └── hoflix.conf             # nginx 사이트 설정
│
├── static/                     # 정적 파일
│   ├── index.html              # 로그인 페이지
│   ├── videos.html             # 동영상 목록
│   ├── player.html             # 비디오 재생기
│   ├── css/
│   │   └── styles.css          # 스타일시트
│   └── js/
│       ├── login.js            # 로그인 처리
│       ├── videos.js           # 비디오 목록 표시
│       └── player.js           # WebTransport 비디오 플레이어
│
├── sql/                        # 데이터베이스
│   └── init.sql                # 스키마 + 초기 데이터
│
├── videos/                     # 비디오 파일 (.mp4)
├── thumbnails/                 # 썸네일 이미지
├── data/                       # SQLite DB 파일
│
├── tests/                      # 테스트 스크립트
│   ├── concurrent_test.sh      # Bash 동시 접속 테스트
│   └── api_test.py             # Python API 테스트 (스트레스/동시성)
│
├── scripts/                    # 운영 스크립트
│   ├── start_server.sh         # 서버 시작 (자동화)
│   ├── stop_server.sh          # 서버 종료
│   └── check_status.sh         # 상태 확인
│
└── docs/                       # 문서
    └── report.pdf              # 최종 보고서
```

## 설치 및 실행

### 1. 의존성 설치

#### Ubuntu/Debian
```bash
# 시스템 업데이트
sudo apt update && sudo apt upgrade -y

# 기본 빌드 도구
sudo apt install -y build-essential cmake git pkg-config

# nginx 설치
sudo apt install -y nginx

# lsquic 의존성
sudo apt install -y libssl-dev zlib1g-dev libevent-dev libev-dev

# SQLite
sudo apt install -y sqlite3 libsqlite3-dev

# FastCGI
sudo apt install -y libfcgi-dev spawn-fcgi

# FFmpeg
sudo apt install -y ffmpeg

# Argon2
sudo apt install -y libargon2-dev

# JSON 파서
sudo apt install -y libjson-c-dev
```

#### OpenSSL 3.5+ 설치 (QUIC 서버 지원 필수)
```bash
# OpenSSL 3.5+는 QUIC 서버 기능이 필요합니다
# (3.2-3.4는 클라이언트만 지원)

# 소스에서 빌드
git clone https://github.com/openssl/openssl.git
cd openssl
git checkout openssl-3.5
./Configure --prefix=/usr/local/ssl enable-quic
make -j$(nproc)
sudo make install
sudo ldconfig
cd ..

# 버전 확인
/usr/local/ssl/bin/openssl version  # OpenSSL 3.5.x 확인
```

### 2. 프로젝트 빌드

```bash
# FastCGI 백엔드 빌드
cd backend
make clean && make
cd ..

# QUIC 서버 빌드
cd quic_server
make clean && make
cd ..
```

### 3. 데이터베이스 초기화

```bash
# 데이터 디렉토리 생성
mkdir -p data

# 데이터베이스 초기화
sqlite3 data/hoflix.db < sql/init.sql

# 권한 설정
chmod 644 data/hoflix.db
```

### 4. TLS 인증서 생성

```bash
# QUIC 서버용 인증서
mkdir -p quic_server/certs
cd quic_server/certs
openssl req -x509 -newkey rsa:4096 \
    -keyout key.pem -out cert.pem \
    -days 365 -nodes \
    -subj "/CN=localhost"
cd ../..

# nginx용 인증서 (같은 인증서 사용 가능)
sudo mkdir -p /etc/nginx/ssl
sudo cp quic_server/certs/cert.pem /etc/nginx/ssl/hoflix.crt
sudo cp quic_server/certs/key.pem /etc/nginx/ssl/hoflix.key
```

### 5. nginx 설정

```bash
# 프로젝트 경로 설정 (hoflix.conf 내 $project_root 수정 필요)
# 예: set $project_root /home/user/hoflix;

# nginx 설정 복사
sudo cp nginx/hoflix.conf /etc/nginx/sites-available/hoflix
sudo ln -sf /etc/nginx/sites-available/hoflix /etc/nginx/sites-enabled/

# 기본 사이트 비활성화 (선택)
sudo rm -f /etc/nginx/sites-enabled/default

# nginx 설정 테스트
sudo nginx -t

# nginx 재시작
sudo systemctl restart nginx
```

### 6. 비디오 폴더 및 썸네일 준비

```bash
# 디렉토리 생성
mkdir -p videos thumbnails

# 테스트 비디오 파일 복사 (MP4 형식)
cp /path/to/your/video.mp4 videos/

# 썸네일은 서버 시작 시 자동 생성됨
```

### 7. 서버 실행

**자동 실행 (권장)**
```bash
# 모든 서버 자동 시작 (nginx, FastCGI, QUIC)
./scripts/start_server.sh

# 서버 상태 확인
./scripts/check_status.sh

# 서버 종료
./scripts/stop_server.sh          # nginx는 유지
./scripts/stop_server.sh --all    # nginx도 종료
```

**수동 실행**
```bash
# 터미널 1: FastCGI 백엔드
cd backend
spawn-fcgi -a 127.0.0.1 -p 9000 -n ./hoflix_api

# 터미널 2: QUIC 스트리밍 서버
cd quic_server
./quic_server

# 또는 백그라운드 실행
spawn-fcgi -a 127.0.0.1 -p 9000 ./backend/hoflix_api &
./quic_server/quic_server &
```

### 8. 브라우저 접속

1. **Chrome 플래그 활성화** (WebTransport 사용 시):
   - `chrome://flags/#enable-experimental-web-platform-features` → Enabled
   - `chrome://flags/#allow-insecure-localhost` → Enabled
   - Chrome 재시작

2. **접속 URL**:
   - `https://localhost`

3. **테스트 계정**:
   | 사용자명 | 비밀번호 | 역할 |
   |---------|---------|------|
   | admin | admin1234 | 관리자 |
   | testuser | password123 | 일반 사용자 |

## API 명세

### 인증 API

| 엔드포인트 | 메서드 | 설명 |
|-----------|--------|------|
| /api/login | POST | 로그인 |
| /api/logout | POST | 로그아웃 |
| /api/verify-session | GET | 세션 검증 |

### 비디오 API

| 엔드포인트 | 메서드 | 설명 |
|-----------|--------|------|
| /api/videos | GET | 비디오 목록 |
| /api/videos/{id} | GET | 비디오 상세 |
| /api/recommendations | GET | 추천 목록 |
| /api/thumbnail/{id} | GET | 썸네일 조회 |

### 시청 기록 API

| 엔드포인트 | 메서드 | 설명 |
|-----------|--------|------|
| /api/history | GET | 시청 기록 |
| /api/history/{video_id} | POST | 위치 저장 |

### QUIC 스트리밍 API (Port 8443)

| 엔드포인트 | 메서드 | 설명 |
|-----------|--------|------|
| /stream/{id} | GET | 비디오 스트리밍 (Range Request) |
| /progress/{id} | POST | 시청 위치 저장 |

## 테스트

### 기능 테스트
```bash
# 로그인 테스트
curl -X POST https://localhost/api/login \
  -H "Content-Type: application/json" \
  -d '{"username":"testuser","password":"password123"}' \
  --insecure -c cookies.txt

# 비디오 목록 조회
curl https://localhost/api/videos \
  -b cookies.txt --insecure

# 추천 목록 조회
curl https://localhost/api/recommendations \
  -b cookies.txt --insecure
```

### 동시 접속 테스트

**Bash 테스트 (curl 기반)**
```bash
cd tests
chmod +x concurrent_test.sh
./concurrent_test.sh --full --users 5   # 전체 테스트
./concurrent_test.sh --quick            # 빠른 스모크 테스트
```

**Python 테스트 (requests/urllib3)**
```bash
cd tests
python3 api_test.py                     # 빠른 스모크 테스트
python3 api_test.py --full              # 전체 테스트
python3 api_test.py --concurrent 5      # 동시 접속 테스트
python3 api_test.py --stress 100        # 스트레스 테스트 (100 요청)
```

### 성능 테스트
```bash
# Apache Bench를 통한 부하 테스트
ab -n 1000 -c 10 -H "Cookie: session_id=..." \
   https://localhost/api/videos
```

## 트러블슈팅

### nginx 연결 실패
```bash
# nginx 상태 확인
sudo systemctl status nginx

# 오류 로그 확인
sudo tail -f /var/log/nginx/hoflix_error.log

# FastCGI 연결 확인
netstat -tlnp | grep 9000
```

### QUIC 서버 연결 실패
```bash
# UDP 포트 확인
sudo netstat -ulnp | grep 8443

# 방화벽 설정
sudo ufw allow 8443/udp

# QUIC 서버 로그 확인
./quic_server 2>&1 | tee quic.log
```

### WebTransport 오류
- Chrome 플래그 활성화 확인
- Self-signed 인증서 예외 허용
  - `https://localhost:8443` 접속 후 인증서 수락
- 개발자 도구 콘솔 확인 (F12)

### 데이터베이스 오류
```bash
# 데이터베이스 무결성 검사
sqlite3 data/hoflix.db "PRAGMA integrity_check;"

# 데이터베이스 재생성
rm data/hoflix.db
sqlite3 data/hoflix.db < sql/init.sql
```

## 성능 지표

| 항목 | 목표 | 비고 |
|-----|------|------|
| 동시 연결 | 5명 이상 | pthread 기반 |
| 초기 응답 지연 | < 500ms | QUIC 0-RTT |
| 처리량 (단일 연결) | > 10Mbps | 네트워크 의존 |
| CPU 사용률 (5명) | < 50% | 효율적 이벤트 루프 |
| 메모리 사용량 | < 500MB | 스트림당 버퍼 관리 |

## 보안 고려사항

| 보안 영역 | 구현 내용 |
|----------|----------|
| 비밀번호 | Argon2id (m=65536, t=3, p=4) |
| 통신 암호화 | TLS 1.3 (nginx + QUIC) |
| 세션 | HttpOnly, Secure, SameSite=Strict |
| 인증 제한 | 5회 실패 시 5분 잠금 |
| 입력 검증 | SQL Injection, XSS, Path Traversal 방지 |
| CORS | 동일 출처 정책 + 명시적 허용 |

## 알려진 제한사항

1. **브라우저 지원**: Chrome만 공식 지원 (WebTransport API)
2. **인증서**: Self-signed 인증서로 인한 보안 경고
3. **비디오 형식**: MP4 (H.264 + AAC)만 지원
4. **네트워크**: UDP 8443 포트가 열려 있어야 함
5. **플랫폼**: Linux/macOS 권장 (Windows는 WSL 필요)

## 라이선스

이 프로젝트는 교육 목적으로 개발되었습니다.

## 참고 자료

- [QUIC RFC 9000](https://datatracker.ietf.org/doc/html/rfc9000)
- [HTTP/3 RFC 9114](https://datatracker.ietf.org/doc/html/rfc9114)
- [WebTransport RFC 9220](https://datatracker.ietf.org/doc/html/rfc9220)
- [OpenSSL QUIC Documentation](https://www.openssl.org/docs/man3.2/man7/ossl-guide-quic-introduction.html)
- [WebTransport API (MDN)](https://developer.mozilla.org/en-US/docs/Web/API/WebTransport)
- [nginx Documentation](https://nginx.org/en/docs/)
- [Argon2 Specification](https://github.com/P-H-C/phc-winner-argon2)

## 개발팀

네트워크 프로그래밍 기말 프로젝트 팀
