# HOFLIX QUIC/HTTP3 Streaming Server

HTTP/3 기반 비디오 스트리밍 서버 (lsquic 사용)

## 개요

이 서버는 QUIC 프로토콜(RFC 9000)과 HTTP/3을 사용하여 비디오 파일을 스트리밍합니다.
lsquic 라이브러리를 기반으로 구현되었으며, Range Request를 지원합니다.

## 주요 기능

- **HTTP/3 프로토콜**: QUIC v1 (RFC 9000) 기반
- **Range Request 지원**: 부분 콘텐츠 전송 (HTTP 206)
- **비동기 이벤트 처리**: libevent 기반 이벤트 루프
- **TLS 1.3 암호화**: BoringSSL/OpenSSL 사용
- **세션 검증**: 백엔드 API를 통한 사용자 인증

## API 엔드포인트

### GET /stream/{video_id}
비디오 스트리밍 (Range Request 지원)

**요청 헤더:**
- `Authorization: Bearer {session_id}` - 세션 인증
- `Range: bytes=start-end` - 범위 요청 (선택)

**응답:**
- `200 OK` - 전체 파일
- `206 Partial Content` - 부분 파일
- `401 Unauthorized` - 인증 실패
- `404 Not Found` - 비디오 없음

### POST /progress/{video_id}
시청 위치 저장

**요청 헤더:**
- `Authorization: Bearer {session_id}` - 세션 인증

**요청 본문:**
```json
{
  "position": 12345
}
```

### GET /health
서버 상태 확인

**응답:**
```json
{
  "status": "ok",
  "server": "HOFLIX QUIC"
}
```

## 빌드 요구사항

### 필수 라이브러리
- lsquic (>= 3.0)
- BoringSSL 또는 OpenSSL (>= 1.1.1)
- libevent (>= 2.1)

### Ubuntu/Debian 설치
```bash
# 기본 빌드 도구
sudo apt install build-essential cmake git

# libevent
sudo apt install libevent-dev

# BoringSSL (lsquic에서 권장)
git clone https://boringssl.googlesource.com/boringssl
cd boringssl
cmake -B build -DCMAKE_POSITION_INDEPENDENT_CODE=ON
cmake --build build

# lsquic
git clone https://github.com/litespeedtech/lsquic.git
cd lsquic
git submodule update --init
cmake -B build -DBORINGSSL_DIR=/path/to/boringssl
cmake --build build
sudo cmake --install build
```

## 빌드

```bash
cd quic_server

# 기본 빌드
make

# 디버그 빌드
make debug

# 환경 변수로 라이브러리 경로 지정
make LSQUIC_DIR=/opt/lsquic BORINGSSL_DIR=/opt/boringssl
```

## 실행

```bash
# 인증서 생성 (처음 한 번)
make certs

# 서버 실행
./bin/quic-server -p 8443 -c ../certs/cert.pem -k ../certs/key.pem -d ../videos

# 옵션 설명
#   -p <port>     UDP 포트 (기본: 8443)
#   -c <path>     TLS 인증서 경로 (필수)
#   -k <path>     TLS 개인키 경로 (필수)
#   -d <path>     비디오 디렉토리 (기본: ../videos)
#   -D <path>     데이터베이스 경로 (기본: ../data/hoflix.db)
#   -a <host>     API 호스트 (기본: localhost)
#   -A <port>     API 포트 (기본: 443)
#   -v            상세 로깅
```

## 테스트

### lsquic http_client로 테스트
```bash
# lsquic 예제 클라이언트 사용
./http_client -H localhost -p 8443 -s localhost -M GET -P /health
```

### curl로 테스트 (HTTP/3 지원 필요)
```bash
# curl 7.66+ with HTTP/3 support
curl --http3 -k https://localhost:8443/health

# Range Request 테스트
curl --http3 -k -H "Range: bytes=0-1023" https://localhost:8443/stream/1
```

## 프로젝트 구조

```
quic_server/
├── src/
│   ├── main.c              # 메인 진입점, UDP 소켓, 이벤트 루프
│   ├── quic_server.c       # lsquic 엔진 초기화 및 콜백
│   ├── http3_handler.c     # HTTP/3 요청 라우팅 및 처리
│   ├── stream_handler.c    # 스트림 관리 및 비디오 전송
│   └── session_verify.c    # 세션 검증 (백엔드 API 호출)
├── include/
│   └── quic_server.h       # 공통 헤더
├── obj/                    # 컴파일 오브젝트 파일
├── bin/                    # 실행 파일
├── Makefile
└── README.md
```

## 아키텍처

```
                                    ┌─────────────────────┐
                                    │   Browser/Client    │
                                    │  (WebTransport)     │
                                    └──────────┬──────────┘
                                               │ QUIC (UDP/8443)
                                               ▼
┌──────────────────────────────────────────────────────────────┐
│                      QUIC Server                              │
│  ┌─────────────┐    ┌─────────────┐    ┌─────────────┐       │
│  │   main.c    │    │quic_server.c│    │http3_handler│       │
│  │             │    │             │    │             │       │
│  │ UDP Socket  │───▶│  lsquic     │───▶│  Request    │       │
│  │ Event Loop  │    │  Engine     │    │  Router     │       │
│  │ (libevent)  │    │  Callbacks  │    │             │       │
│  └─────────────┘    └─────────────┘    └──────┬──────┘       │
│                                               │               │
│                     ┌─────────────┐    ┌──────▼──────┐       │
│                     │session_verify│◀───│stream_handler│      │
│                     │             │    │             │       │
│                     │ Backend API │    │Video Stream │       │
│                     │   Check     │    │   I/O      │       │
│                     └─────────────┘    └─────────────┘       │
└──────────────────────────────────────────────────────────────┘
                           │
                           ▼ HTTP/1.1 (localhost)
              ┌─────────────────────────────┐
              │    nginx + FastCGI Backend  │
              │    /api/verify-session      │
              └─────────────────────────────┘
```

## 트러블슈팅

### 포트 바인딩 실패
```bash
# 다른 프로세스가 포트를 사용 중인지 확인
sudo netstat -ulnp | grep 8443
# 또는
sudo ss -ulnp | grep 8443
```

### TLS 핸드셰이크 실패
- 인증서와 개인키 경로 확인
- 인증서 형식 확인 (PEM)
- 개인키와 인증서 매칭 확인:
  ```bash
  openssl x509 -noout -modulus -in cert.pem | md5sum
  openssl rsa -noout -modulus -in key.pem | md5sum
  # 두 해시값이 같아야 함
  ```

### 연결 즉시 종료
- lsquic 버전 확인 (최소 3.0 이상)
- ALPN 설정 확인 (h3)
- 클라이언트가 QUIC v1을 지원하는지 확인

## 참고 자료

- [lsquic GitHub](https://github.com/litespeedtech/lsquic)
- [lsquic Documentation](https://lsquic.readthedocs.io/)
- [QUIC RFC 9000](https://datatracker.ietf.org/doc/html/rfc9000)
- [HTTP/3 RFC 9114](https://datatracker.ietf.org/doc/html/rfc9114)

## 라이선스

이 프로젝트는 교육 목적으로 개발되었습니다.
