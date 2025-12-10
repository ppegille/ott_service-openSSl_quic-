# HOFLIX - 소프트웨어 요구사항 명세서 (SRS)

**프로젝트명**: HOFLIX (Hybrid OTT Streaming Server with QUIC)
**버전**: 4.0 (nginx + HTTP/3 + WebTransport + OpenSSL QUIC Architecture)
**작성일**: 2025년 12월 1일
**마감일**: 2025년 12월 10일

---

## 목차

1. [개요](#1-개요)
2. [시스템 아키텍처](#2-시스템-아키텍처)
3. [기능 요구사항](#3-기능-요구사항)
4. [비기능 요구사항](#4-비기능-요구사항)
5. [외부 인터페이스 요구사항](#5-외부-인터페이스-요구사항)
6. [데이터베이스 설계](#6-데이터베이스-설계)
7. [API 명세](#7-api-명세)
8. [보안 요구사항](#8-보안-요구사항)
9. [제약사항 및 제외 항목](#9-제약사항-및-제외-항목)
10. [개발 일정](#10-개발-일정)

---

## 1. 개요

### 1.1 프로젝트 목적

HOFLIX는 nginx와 QUIC 프로토콜을 결합한 하이브리드 OTT(Over-The-Top) 비디오 스트리밍 플랫폼이다. nginx는 정적 파일 제공 및 API 처리를, QUIC 기반 C 서버는 비디오 스트리밍을 담당하여 각 기술의 장점을 최대한 활용한다. 다수의 사용자가 웹 브라우저를 통해 동시에 동영상을 시청할 수 있으며, QUIC 프로토콜의 HOL(Head-of-Line) Blocking 해결 및 낮은 지연시간 특성을 학습하는 것을 핵심 목표로 한다.

### 1.2 프로젝트 범위

본 프로젝트는 다음 기능을 포함한다:
- ID/Password 기반 사용자 인증 시스템
- MP4 형식 동영상의 스트리밍 서비스
- 동영상 목록 및 썸네일 표시
- 시청 기록 저장 및 이어보기 기능
- 특정 시간부터 재생 기능
- 최근 시청 기반 비디오 추천

### 1.3 용어 정의

| 용어 | 정의 |
|------|------|
| QUIC | Quick UDP Internet Connections의 약자로, UDP 기반의 전송 계층 프로토콜 |
| OpenSSL QUIC | OpenSSL 3.2+에서 제공하는 내장 QUIC 프로토콜 구현 API |
| nginx | 고성능 웹 서버 및 리버스 프록시 서버 소프트웨어 |
| 커스텀 프로토콜 | QUIC 위에서 동작하는 비디오 스트리밍 전용 프로토콜 (HTTP/3 아님) |
| TLS 1.3 | Transport Layer Security 버전 1.3, 암호화 통신 프로토콜 |
| Range Request | HTTP 부분 요청, 대용량 파일의 특정 구간만 전송 요청하는 방식 |
| Self-signed Certificate | 공인 인증기관 없이 자체 서명한 인증서 |
| Argon2 | 비밀번호 해싱을 위한 키 유도 함수 |
| 썸네일 | 동영상의 대표 이미지로 사용되는 축소 이미지 |
| 세션 | 사용자의 인증 상태를 유지하는 서버 측 데이터 |
| Directory Traversal | 파일 경로 조작을 통해 허용되지 않은 디렉토리에 접근하는 공격 기법 |
| HOL Blocking | Head-of-Line Blocking, TCP에서 하나의 패킷 손실이 전체 스트림을 막는 현상 |

### 1.4 참조 문서

- RFC 9000: QUIC: A UDP-Based Multiplexed and Secure Transport
- RFC 8446: The Transport Layer Security (TLS) Protocol Version 1.3
- RFC 7233: Hypertext Transfer Protocol (HTTP/1.1): Range Requests
- OpenSSL 공식 문서 (QUIC API 포함)
- OpenSSL QUIC 개발자 가이드
- FFmpeg 공식 문서
- SQLite 공식 문서

---

## 2. 시스템 아키텍처

### 2.1 전체 시스템 구성

HOFLIX 시스템은 nginx와 QUIC 서버를 조합한 하이브리드 구조로 구성된다:

```
[클라이언트 계층]
    웹 브라우저 (Chrome 등)
         ↓ HTTPS (TCP/443)
[nginx 웹 서버]
    ┌─────────────────────────────────────────┐
    │  정적 파일 서빙 (HTML, CSS, JS)           │
    │  API 엔드포인트 처리                       │
    │  - /api/login, /api/logout               │
    │  - /api/videos, /api/recommendations     │
    │  - /api/history, /thumbnails/*           │
    └─────────────────────────────────────────┘
         ↓ (내부 통신)
[애플리케이션 계층]
    ┌─────────────────────────────────────────┐
    │  인증 모듈  │  세션 관리  │  보안 모듈     │
    └─────────────────────────────────────────┘
         ↓
[데이터 계층]
    ┌─────────────────────────────────────────┐
    │  SQLite DB  │  파일 시스템 (썸네일)        │
    └─────────────────────────────────────────┘

[클라이언트 계층]
    WebTransport 클라이언트 (JavaScript)
         ↓ HTTP/3 + WebTransport (UDP/8443)
[QUIC 스트리밍 서버] (C + OpenSSL QUIC)
    ┌─────────────────────────────────────────┐
    │  HTTP/3 요청 처리                         │
    │  - GET /stream/{id} (Range Request)      │
    │  - POST /progress/{id} (시청 위치 저장)   │
    │  WebTransport 스트림 관리                 │
    └─────────────────────────────────────────┘
         ↓
[데이터 계층]
    ┌─────────────────────────────────────────┐
    │  파일 시스템 (동영상 MP4)                  │
    └─────────────────────────────────────────┘
```

**서버 구성 설명**:
- **nginx 웹 서버 (포트 443/TCP)**:
  - 정적 파일(HTML, CSS, JS) 제공
  - RESTful API 처리 (인증, 목록, 추천 등)
  - 썸네일 이미지 제공
  - 프로토콜: HTTPS (HTTP/1.1)

- **QUIC 스트리밍 서버 (포트 8443/UDP)**:
  - 비디오 스트리밍 전용
  - HTTP/3 + WebTransport 프로토콜
  - 시청 위치 추적
  - 프로토콜: HTTP/3 over QUIC (OpenSSL QUIC API)

**하이브리드 구조의 장점**:
- ✅ 브라우저 호환성: nginx가 표준 HTTPS로 최초 페이지 제공, WebTransport로 스트리밍
- ✅ 개발 효율성: nginx는 설정만, QUIC 서버는 스트리밍에만 집중
- ✅ QUIC 학습 목표 달성: HTTP/3 + WebTransport로 HOL Blocking 해결 경험
- ✅ 표준 프로토콜 사용: HTTP/3 표준 요청으로 브라우저와 직접 통신

### 2.2 모듈 구성

#### A. nginx 웹 서버 모듈

##### 2.2.1 HTTP 서버 모듈
- nginx 설정 파일 기반 HTTP/HTTPS 처리
- 정적 파일 서빙 (HTML, CSS, JS, 썸네일)
- FastCGI/uWSGI를 통한 백엔드 API 연결
- TLS 1.3 인증서 관리 (Self-signed)

##### 2.2.2 인증 모듈 (C FastCGI)
- **구현 언어**: C 전용 (Python 사용 안 함)
- 사용자 로그인/로그아웃 처리
- Argon2 기반 비밀번호 검증
- 세션 생성 및 검증
- 로그인 시도 제한 (5회 실패 시 5분 잠금)

##### 2.2.3 API 핸들러 모듈
- RESTful API 엔드포인트 구현
- JSON 응답 생성
- 데이터베이스 쿼리 처리 (SQLite)
- 썸네일 이미지 제공

##### 2.2.4 세션 관리 모듈
- 서버 측 세션 저장 및 관리
- 쿠키 기반 세션 ID 전달
- 세션 만료 처리 (30분 비활동 시)
- 만료 세션 정리: 로그인/로그아웃 시점에 lazy cleanup 수행

##### 2.2.5 보안 모듈
- URL 경로 검증 (Directory Traversal 방지)
- 입력값 검증 및 살균
- CORS 헤더 설정

#### B. QUIC 스트리밍 서버 모듈 (C + OpenSSL QUIC)

##### 2.2.6 QUIC 네트워크 모듈
- OpenSSL 3.2+ QUIC API를 활용한 QUIC 프로토콜 처리
- TLS 1.3 핸드셰이크 및 암호화 통신
- 멀티스레드(pthread) 기반 동시 연결 처리
- 커넥션 관리 및 스트림 다중화

##### 2.2.7 HTTP/3 요청 핸들러
- HTTP/3 표준 요청 처리
  - GET /stream/{id}: Range Request 기반 비디오 스트리밍
  - POST /progress/{id}: 시청 위치 저장
- WebTransport 세션 관리
- 요청 파싱 및 응답 생성

##### 2.2.8 스트리밍 모듈
- Range 기반 동영상 청크 읽기
- QUIC 스트림을 통한 데이터 전송
- 시청 위치 추적 및 저장 (30초 간격)
- MP4 Fast Start 지원

##### 2.2.9 파일 시스템 모듈
- 동영상 파일 접근 및 읽기
- 파일 경로 검증 (보안)
- 동영상 메타데이터 캐싱

### 2.3 데이터 흐름

#### 2.3.1 로그인 데이터 흐름
1. 클라이언트가 로그인 페이지 요청
2. 서버가 로그인 폼 HTML 응답
3. 클라이언트가 ID/Password 전송
4. 서버가 Argon2로 비밀번호 검증
5. 검증 성공 시 세션 생성 및 쿠키 설정
6. 클라이언트를 동영상 목록 페이지로 리다이렉트

#### 2.3.2 스트리밍 데이터 흐름 (HTTP/3 + WebTransport 기반)
1. 클라이언트(JavaScript)가 WebTransport 연결 생성 (포트 8443)
2. HTTP/3 GET /stream/{id} 요청 전송 (Range 헤더 포함)
3. QUIC 서버가 세션 검증 및 파일 확인
4. QUIC 서버가 MP4 파일에서 요청 범위 읽기
5. HTTP/3 206 Partial Content 응답으로 비디오 청크 전송
6. 클라이언트가 30초마다 POST /progress/{id} 요청 전송
7. QUIC 서버가 시청 위치를 DB에 저장

---

### 2.4 라우팅 구조

#### A. nginx 웹 서버 라우팅 (포트 443/TCP)

| 요청 경로 | 처리 방식 | 설명 |
|-----------|-----------|------|
| / | 정적 파일 | 로그인 페이지 (index.html) |
| /videos | 정적 파일 | 동영상 목록 페이지 (videos.html) |
| /player | 정적 파일 | 동영상 재생 페이지 (player.html) |
| /css/* | 정적 파일 | CSS 리소스 |
| /js/* | 정적 파일 | JavaScript 리소스 (QUIC 클라이언트 포함) |
| /thumbnails/* | 정적 파일 | 썸네일 이미지 (JPEG/PNG) |
| /api/login | FastCGI | 사용자 로그인 |
| /api/logout | FastCGI | 사용자 로그아웃 |
| /api/videos | FastCGI | 동영상 목록 조회 (JSON) |
| /api/videos/{id} | FastCGI | 동영상 상세 정보 (JSON) |
| /api/history | FastCGI | 시청 기록 조회 (JSON) |
| /api/recommendations | FastCGI | 추천 동영상 조회 (JSON) |

**nginx 설정 특징**:
- 정적 파일: `./static/` 디렉토리에서 제공
- FastCGI: C 백엔드 프로그램과 통신 (Unix 소켓)
- CORS: JavaScript에서 QUIC 서버 접근 허용
- 캐싱: 정적 리소스 24시간, 썸네일 1주일

#### B. QUIC 스트리밍 서버 (HTTP/3 + WebTransport, 포트 8443/UDP)

**HTTP/3 엔드포인트**:

| 메서드 | 경로 | 설명 |
|--------|------|------|
| GET | /stream/{video_id} | 비디오 스트리밍 (Range Request 지원) |
| POST | /progress/{video_id} | 시청 위치 저장 |

**비디오 스트리밍 요청**:
```
GET /stream/123 HTTP/3
Host: server:8443
Authorization: Bearer {session_id}
Range: bytes=0-1048575
```

**비디오 스트리밍 응답**:
```
HTTP/3 206 Partial Content
Content-Type: video/mp4
Content-Range: bytes 0-1048575/52428800
Accept-Ranges: bytes

[비디오 바이너리 데이터]
```

**시청 위치 저장 요청**:
```
POST /progress/123 HTTP/3
Host: server:8443
Authorization: Bearer {session_id}
Content-Type: application/json

{"position_ms": 125000}
```

**시청 위치 저장 응답**:
```
HTTP/3 200 OK
Content-Type: application/json

{"status": "ok"}
```

**인증 절차**:
- 모든 HTTP/3 요청에 Authorization 헤더로 session_id 전달
- QUIC 서버는 session_id를 nginx API(`/api/verify-session`)에 전달하여 검증
- 유효하지 않은 session_id는 401 Unauthorized 응답

**QUIC 서버 처리 흐름**:
1. WebTransport 연결 수락 (TLS 1.3 + HTTP/3 핸드셰이크)
2. HTTP/3 요청 수신 및 파싱
3. 세션 검증 (nginx API 호출)
4. 요청 경로에 따라 핸들러 호출
5. HTTP/3 응답 생성 및 전송

---

## 3. 기능 요구사항

### FR-001: 사용자 로그인

**설명**: 사용자가 ID와 Password를 입력하여 시스템에 인증하는 기능

**입력 데이터**:
- 사용자 ID (문자열, 최소 4자, 최대 20자, 영문+숫자)
- 비밀번호 (문자열, 최소 8자, 최대 50자)

**성공 시나리오**:
1. 사용자가 로그인 페이지에 접속한다
2. 사용자가 유효한 ID와 Password를 입력한다
3. 서버가 DB에서 사용자 정보를 조회한다
4. 서버가 Argon2로 비밀번호를 검증한다
5. 검증 성공 시 새 세션을 생성한다
6. 세션 ID를 쿠키로 클라이언트에 전달한다
7. 클라이언트를 동영상 목록 페이지로 리다이렉트한다

**출력 데이터 (성공)**:
- HTTP 상태 코드: 302 Found
- Set-Cookie 헤더: session_id 값 포함
- Location 헤더: /videos 페이지 경로

**실패 시나리오**:

| 실패 유형 | 조건 | HTTP 상태 | 에러 메시지 |
|-----------|------|-----------|-------------|
| 잘못된 ID/Password | ID 미존재 또는 비밀번호 불일치 | 401 Unauthorized | 아이디 또는 비밀번호가 올바르지 않습니다 |
| 입력값 누락 | ID 또는 Password 미입력 | 400 Bad Request | 필수 입력값이 누락되었습니다 |
| 계정 잠금 | 5회 연속 로그인 실패 | 429 Too Many Requests | 로그인 시도 횟수 초과. N분 후 재시도하세요 |
| 형식 오류 | ID/Password 형식 불일치 | 400 Bad Request | 입력값 형식이 올바르지 않습니다 |

---

### FR-002: 사용자 로그아웃

**설명**: 인증된 사용자가 세션을 종료하는 기능

**입력 데이터**:
- 세션 쿠키 (session_id)

**성공 시나리오**:
1. 인증된 사용자가 로그아웃을 요청한다
2. 서버가 세션 쿠키를 검증한다
3. 서버가 DB에서 해당 세션을 삭제한다
4. 클라이언트의 세션 쿠키를 만료 처리한다
5. 클라이언트를 로그인 페이지로 리다이렉트한다

**출력 데이터 (성공)**:
- HTTP 상태 코드: 302 Found
- Set-Cookie 헤더: session_id 만료 설정
- Location 헤더: /login 페이지 경로

**실패 시나리오**:

| 실패 유형 | 조건 | HTTP 상태 | 에러 메시지 |
|-----------|------|-----------|-------------|
| 세션 없음 | 유효하지 않은 세션 | 401 Unauthorized | 로그인이 필요합니다 |

---

### FR-003: 동영상 목록 조회

**설명**: 서버에 저장된 모든 동영상의 목록을 조회하는 기능

**입력 데이터**:
- 세션 쿠키 (session_id)
- 페이지 번호 (선택적, 기본값 1)

**성공 시나리오**:
1. 인증된 사용자가 동영상 목록 페이지를 요청한다
2. 서버가 세션을 검증한다
3. 서버가 DB에서 동영상 메타데이터를 조회한다
4. 각 동영상의 썸네일 경로를 포함하여 응답한다
5. 사용자의 시청 기록을 기반으로 추천 동영상을 표시한다

**출력 데이터 (성공)**:
- HTTP 상태 코드: 200 OK
- Content-Type: text/html 또는 application/json
- 동영상 목록 (각 항목: ID, 제목, 썸네일 경로, 재생 시간)
- 시청 기록이 있는 경우: position (초) 포함
- 진행률은 클라이언트에서 계산: `progress = (position / duration) * 100`
- 추천 동영상 섹션 (시청 상태별 분류)

**실패 시나리오**:

| 실패 유형 | 조건 | HTTP 상태 | 에러 메시지 |
|-----------|------|-----------|-------------|
| 미인증 | 세션 없음 또는 만료 | 401 Unauthorized | 로그인이 필요합니다 |
| 서버 오류 | DB 조회 실패 | 500 Internal Server Error | 서버 내부 오류가 발생했습니다 |

---

### FR-004: 동영상 스트리밍

**설명**: 선택한 동영상을 HTTP Range Request를 통해 스트리밍하는 기능

**입력 데이터**:
- 세션 쿠키 (session_id)
- 동영상 ID (경로 파라미터)
- Range 헤더 (선택적, 예: bytes=0-1048575)

**성공 시나리오**:
1. 인증된 사용자가 특정 동영상 스트리밍을 요청한다
2. 서버가 세션과 동영상 ID를 검증한다
3. Range 헤더가 있으면 해당 구간만, 없으면 전체 파일 응답 준비
4. 동영상 파일에서 요청된 범위의 데이터를 읽는다
5. 206 Partial Content (Range 요청) 또는 200 OK (전체) 응답

**출력 데이터 (성공 - Range Request)**:
- HTTP 상태 코드: 206 Partial Content
- Content-Type: video/mp4
- Content-Range: bytes 시작-끝/전체크기
- Accept-Ranges: bytes
- 요청된 범위의 동영상 데이터

**출력 데이터 (성공 - 전체 요청)**:
- HTTP 상태 코드: 200 OK
- Content-Type: video/mp4
- Content-Length: 파일 전체 크기
- 동영상 전체 데이터

**실패 시나리오**:

| 실패 유형 | 조건 | HTTP 상태 | 에러 메시지 |
|-----------|------|-----------|-------------|
| 미인증 | 세션 없음 또는 만료 | 401 Unauthorized | 로그인이 필요합니다 |
| 동영상 없음 | 존재하지 않는 ID | 404 Not Found | 요청한 동영상을 찾을 수 없습니다 |
| 범위 오류 | 유효하지 않은 Range | 416 Range Not Satisfiable | 요청한 범위가 유효하지 않습니다 |
| 경로 조작 | Directory Traversal 시도 | 403 Forbidden | 접근이 거부되었습니다 |

---

### FR-005: 썸네일 조회

**설명**: 동영상의 썸네일 이미지를 조회하는 기능

**입력 데이터**:
- 세션 쿠키 (session_id)
- 동영상 ID (경로 파라미터)

**성공 시나리오**:
1. 클라이언트가 특정 동영상의 썸네일을 요청한다
2. 서버가 세션을 검증한다
3. 동영상 ID에 해당하는 썸네일 파일 경로를 확인한다
4. 썸네일 이미지 파일을 읽어 응답한다

**출력 데이터 (성공)**:
- HTTP 상태 코드: 200 OK
- Content-Type: image/jpeg
- 썸네일 이미지 데이터

**실패 시나리오**:

| 실패 유형 | 조건 | HTTP 상태 | 에러 메시지 |
|-----------|------|-----------|-------------|
| 미인증 | 세션 없음 또는 만료 | 401 Unauthorized | 로그인이 필요합니다 |
| 썸네일 없음 | 파일 미존재 | 404 Not Found | 썸네일을 찾을 수 없습니다 |
| 경로 조작 | Directory Traversal 시도 | 403 Forbidden | 접근이 거부되었습니다 |

**썸네일 생성 규칙**:
- FFmpeg를 사용하여 동영상 전체 길이의 10% 지점에서 프레임 추출
- JPEG 형식으로 저장
- 해상도: 원본 비율 유지, 최대 너비 320픽셀

---

### FR-006: 시청 기록 저장 및 이어보기

**설명**: 사용자의 시청 위치를 저장하고, 다시 시청 시 이어서 볼 수 있는 기능

**입력 데이터 (시청 위치 저장)**:
- 세션 쿠키 (session_id)
- 동영상 ID
- 현재 재생 위치 (초 단위)

**성공 시나리오 (시청 위치 저장)**:
1. 클라이언트가 30초 간격으로 현재 재생 위치를 서버에 전송한다
2. 서버가 세션과 동영상 ID를 검증한다
3. DB에 사용자별 시청 기록을 업데이트한다 (기존 기록이 있으면 갱신)

**출력 데이터 (저장 성공)**:
- HTTP 상태 코드: 200 OK
- 응답 본문: 저장 완료 확인 메시지

**성공 시나리오 (이어보기)**:
1. 사용자가 이전에 시청한 동영상을 선택한다
2. 서버가 해당 사용자의 시청 기록을 조회한다
3. 시청 기록이 존재하면 이어보기/처음부터 선택 옵션 제공
4. 사용자가 이어보기 선택 시 저장된 위치부터 재생 시작

**출력 데이터 (이어보기 정보)**:
- HTTP 상태 코드: 200 OK
- 마지막 시청 위치 (초)
- 전체 재생 시간 대비 진행률 (퍼센트)
- 마지막 시청 일시

**실패 시나리오**:

| 실패 유형 | 조건 | HTTP 상태 | 에러 메시지 |
|-----------|------|-----------|-------------|
| 미인증 | 세션 없음 또는 만료 | 401 Unauthorized | 로그인이 필요합니다 |
| 동영상 없음 | 존재하지 않는 ID | 404 Not Found | 동영상을 찾을 수 없습니다 |
| 저장 실패 | DB 오류 | 500 Internal Server Error | 시청 기록 저장에 실패했습니다 |

---

### FR-007: 특정 시간 재생 (Seek)

**설명**: 사용자가 동영상의 특정 시간으로 이동하여 재생하는 기능

**구현 방식**:
HTML5 `<video>` 태그의 시간 탐색(seek) 기능은 **브라우저가 자동으로 처리**한다. 사용자가 진행 바를 클릭하거나 드래그하면, 브라우저가 자동으로 적절한 Range Request를 생성하여 서버에 요청한다.

**서버 역할**:
- 서버는 Range Request(FR-004)만 올바르게 지원하면 됨
- 별도의 시간→바이트 변환 로직 불필요
- MP4 파일의 moov 아톰이 파일 앞부분에 위치해야 빠른 시작 가능

**클라이언트 역할**:
- JavaScript에서 `video.currentTime = 초` 설정으로 특정 시간 이동
- 이어보기 기능에서 저장된 위치로 자동 이동 시 사용

**성공 시나리오**:
1. 사용자가 비디오 플레이어의 진행 바에서 특정 위치를 클릭한다
2. 브라우저가 해당 위치에 맞는 Range Request를 서버에 전송한다
3. 서버가 요청된 바이트 범위의 데이터를 206 응답으로 반환한다
4. 브라우저가 해당 위치부터 재생을 시작한다

**전제 조건**:
- MP4 파일의 moov 아톰이 파일 앞부분에 위치 (Fast Start 인코딩)
- 서버가 Range Request를 올바르게 지원

**MP4 Fast Start 처리**:
서버는 동영상 등록 시 FFmpeg를 사용하여 자동으로 Fast Start 최적화를 수행한다:
```bash
# moov atom이 파일 끝에 있는 경우 자동 재배치
ffmpeg -i input.mp4 -c copy -movflags faststart output.mp4
```
- 최적화된 파일은 원본을 대체하여 저장
- 이미 Fast Start 인코딩된 파일은 건너뜀
- 처리 결과를 로그에 기록

---

### FR-008: 세션 관리

**설명**: 사용자 인증 상태를 유지하고 관리하는 기능

**세션 생성**:
- 로그인 성공 시 랜덤 세션 ID 생성 (최소 32바이트)
- 세션 정보를 DB에 저장 (세션 ID, 사용자 ID, 생성 시간, 마지막 활동 시간)
- 세션 ID를 HttpOnly, Secure 속성의 쿠키로 클라이언트에 전달

**세션 검증**:
- 모든 인증이 필요한 요청에서 세션 쿠키 검증
- 세션 ID로 DB 조회 후 유효성 확인
- 유효한 세션이면 마지막 활동 시간 갱신

**세션 만료**:
- 만료 조건: 마지막 활동으로부터 30분 경과
- 만료된 세션은 DB에서 삭제
- 만료된 세션으로 접근 시 로그인 페이지로 리다이렉트

**세션 쿠키 속성**:
- Name: session_id
- HttpOnly: true (JavaScript 접근 차단)
- Secure: true (HTTPS에서만 전송)
- SameSite: Strict (CSRF 방지)
- Max-Age: 1800 (30분)

---

### FR-009: 비디오 추천

**설명**: 사용자의 시청 기록을 기반으로 동영상을 분류하여 제공하는 기능

**입력 데이터**:
- 세션 쿠키 (session_id)

**성공 시나리오**:
1. 사용자가 동영상 목록 페이지에 접속한다
2. 서버가 해당 사용자의 시청 기록을 조회한다
3. 시청 상태별로 동영상을 분류한다
4. 분류된 섹션을 우선순위에 따라 표시한다

**추천 로직 (우선순위순)**:
1. **"시청 중인 콘텐츠"** (progress > 0 AND progress < 95)
   - 마지막 시청 시간순 정렬 (최근 시청한 것부터)
   - 진행률 표시
   - 최대 5개

2. **"최근 추가된 콘텐츠"** (아직 시청하지 않은 동영상)
   - 동영상 등록일순 정렬 (created_at DESC)
   - 최대 5개

3. **"모든 동영상"**
   - 전체 동영상 목록 (페이지네이션)

**출력 데이터 (성공)**:
- 섹션별 동영상 목록
  - 섹션명: "시청 중인 콘텐츠", "최근 추가된 콘텐츠"
  - 각 동영상: id, title, thumbnail_path, duration
  - 시청 중인 콘텐츠의 경우 progress 포함

---

## 4. 비기능 요구사항

### NFR-001: 성능

**동시 접속 처리**:
- 최대 동시 접속자: 10명
- 평균 예상 동시 접속자: 2명
- 각 접속자별 독립적인 스트리밍 세션 보장

**응답 시간**:
- 로그인 요청: 500ms 이내
- 동영상 목록 조회: 1초 이내
- 스트리밍 첫 바이트 응답: 200ms 이내
- 썸네일 로딩: 500ms 이내

**처리량**:
- 동시 10명 스트리밍 시 각 사용자에게 최소 5Mbps 대역폭 제공
- 시청 기록 저장 (30초 간격): 100ms 이내 완료

**멀티스레드 처리**:
- pthread 기반 워커 스레드 풀 사용
- 스레드 수: 최소 10개 (동시 접속자 수 고려)
- 스레드 간 데이터 경쟁 방지를 위한 뮤텍스 적용

---

### NFR-002: 보안

**암호화 통신**:
- 모든 통신은 TLS 1.3으로 암호화
- QUIC 프로토콜을 통한 전송
- Self-signed 인증서 사용 (브라우저 보안 경고 허용)

**인증 보안**:
- 비밀번호는 Argon2로 해싱하여 저장
- 로그인 5회 실패 시 5분간 계정 잠금
- 세션 쿠키에 HttpOnly, Secure, SameSite 속성 적용

**입력 검증**:
- 모든 사용자 입력에 대한 검증 수행
- Directory Traversal 공격 방지 (경로에 ".." 포함 시 차단)
- SQL Injection 방지 (파라미터화된 쿼리 사용)

---

### NFR-003: 가용성

**서버 안정성**:
- 단일 사용자 오류가 전체 서버에 영향을 미치지 않도록 격리
- 예외 상황 발생 시 적절한 에러 응답 후 정상 운영 지속

**에러 처리**:
- 모든 에러는 적절한 HTTP 상태 코드와 메시지로 응답
- 서버 내부 오류 시 상세 정보는 로그에만 기록, 클라이언트에게는 일반 메시지 전달

**로깅**:
- 모든 요청/응답에 대한 로그 기록
- 에러 발생 시 상세 스택 트레이스 로그 저장
- 로그 레벨: DEBUG, INFO, WARN, ERROR

---

### NFR-004: 확장성

**모듈화 설계**:
- 네트워크, 인증, 스트리밍, 보안 모듈 분리
- 각 모듈 독립적으로 수정 및 교체 가능

**설정 관리**:
- 서버 포트, DB 경로, 인증서 경로 등 JSON 설정 파일(config.json)로 관리
- 상세 설정 항목은 5.4절 참조
- 하드코딩 최소화

---

## 5. 외부 인터페이스 요구사항

### 5.1 사용자 인터페이스 (HOFLIX 웹 UI)

**UI 디자인 컨셉**: 넷플릭스 스타일의 모던 스트리밍 UI

**로그인 페이지 (index.html)**:
- HOFLIX 로고 중앙 상단 배치
- ID 입력 필드
- Password 입력 필드 (마스킹 처리)
- 로그인 버튼
- 로그인 실패 시 에러 메시지 표시 영역
- 계정 잠금 시 남은 시간 표시

**동영상 목록 페이지 (videos.html)**:
- 상단 네비게이션 바 (HOFLIX 로고, 로그아웃 버튼)
- 추천 동영상 섹션 ("시청 중인 콘텐츠", "추천 콘텐츠")
- 전체 동영상 그리드 뷰
  - 각 동영상 카드: 썸네일, 제목, 재생 시간
  - 호버 시 재생 버튼 표시
  - 시청 중인 동영상은 진행률 바 표시

**동영상 재생 페이지 (player.html)**:
- 전체 화면 비디오 플레이어
- 컨트롤 바: 재생/일시정지, 음량, 전체화면, 진행 바
- 진행 바에서 특정 시간 선택 가능 (클릭/드래그)
- 이어보기 팝업 (이전 시청 기록이 있는 경우)
  - "이어서 보기" 버튼
  - "처음부터 보기" 버튼
- 돌아가기 버튼 (동영상 목록으로)

**색상 및 스타일**:
- 배경: 다크 테마 (검정/진회색)
- 강조색: 빨간색 (HOFLIX 브랜드 컬러)
- 폰트: 가독성 높은 산세리프 폰트

---

### 5.2 API 인터페이스

모든 API는 nginx를 통한 HTTPS로 제공된다.

**기본 URL**: https://서버주소:443 (또는 https://서버주소)

**공통 헤더**:
- Content-Type: application/json (JSON 요청 시)
- Cookie: session_id=세션값 (인증 필요 API)

**공통 에러 응답 형식**:
- status: HTTP 상태 코드
- error: 에러 유형
- message: 사용자 친화적 에러 메시지

---

### 5.3 하드웨어 인터페이스

**서버 요구사항**:
- 운영체제: Linux (Ubuntu 20.04 LTS 이상 권장)
- CPU: 멀티코어 프로세서 (최소 2코어)
- 메모리: 최소 4GB RAM
- 저장소: 동영상 파일 저장 용량에 따라 결정
- 네트워크: 100Mbps 이상 (동시 10명 스트리밍 고려)

**클라이언트 요구사항**:
- 웹 브라우저: Chrome 최신 버전 권장 (WebTransport 지원 필수)
- 네트워크: 5Mbps 이상 (원활한 스트리밍)

**개발 환경**:
- 코딩 환경: Windows (네이티브)
- 빌드/테스트 환경: WSL2 (Ubuntu)
- QUIC 라이브러리: OpenSSL 3.2+ (내장 QUIC API 사용)
- nginx: WSL2 Ubuntu에서 실행
- FastCGI 통신: TCP 소켓 사용 (Unix 소켓 대신, Windows 호환성)

---

### 5.4 설정 파일 (config.json)

서버 동작에 필요한 모든 설정은 JSON 형식의 설정 파일로 관리한다.

**파일 위치**: ./config.json (실행 파일과 동일 디렉토리)

**설정 파일 구조**:
```json
{
  "server": {
    "port": 8443,
    "host": "0.0.0.0",
    "worker_threads": 10
  },
  "database": {
    "path": "./data/hoflix.db"
  },
  "ssl": {
    "cert": "./certs/cert.pem",
    "key": "./certs/key.pem"
  },
  "paths": {
    "static": "./static",
    "videos": "./videos",
    "thumbnails": "./thumbnails"
  },
  "session": {
    "timeout_minutes": 30
  },
  "media": {
    "thumbnail_width": 320,
    "thumbnail_position_percent": 10,
    "auto_faststart": true
  },
  "log": {
    "level": "INFO",
    "path": "./logs/hoflix.log"
  }
}
```

**설정 항목 설명**:

| 섹션 | 키 | 기본값 | 설명 |
|------|-----|--------|------|
| server | port | 8443 | QUIC 서버 포트 번호 (UDP) |
| server | host | 0.0.0.0 | 바인딩할 네트워크 인터페이스 |
| server | worker_threads | 10 | pthread 워커 스레드 수 (동시 접속자 수) |
| database | path | ./data/hoflix.db | SQLite 데이터베이스 파일 경로 |
| ssl | cert | ./certs/cert.pem | TLS 인증서 파일 경로 |
| ssl | key | ./certs/key.pem | TLS 개인키 파일 경로 |
| paths | static | ./static | 정적 파일 (HTML, CSS, JS) 디렉토리 |
| paths | videos | ./videos | 동영상 파일 저장 디렉토리 |
| paths | thumbnails | ./thumbnails | 썸네일 이미지 저장 디렉토리 |
| session | timeout_minutes | 30 | 세션 만료 시간 (분) |
| media | thumbnail_width | 320 | 썸네일 최대 너비 (픽셀) |
| media | thumbnail_position_percent | 10 | 썸네일 추출 위치 (%) |
| media | auto_faststart | true | MP4 자동 Fast Start 최적화 |
| log | level | INFO | 로그 레벨 (DEBUG, INFO, WARN, ERROR) |
| log | path | ./logs/hoflix.log | 로그 파일 경로 |

---

## 6. 데이터베이스 설계

### 6.1 데이터베이스 개요

- DBMS: SQLite
- 파일 위치: 설정 파일에서 지정 (기본값: ./data/hoflix.db)
- 초기화 방식: init.sql 스크립트 + 동영상 폴더 스캔 (상세 내용 6.4절 참조)

### 6.2 테이블 설계

#### 6.2.1 users (사용자 테이블)

| 컬럼명 | 데이터 타입 | 제약조건 | 설명 |
|--------|-------------|----------|------|
| id | INTEGER | PRIMARY KEY, AUTOINCREMENT | 사용자 고유 식별자 |
| username | TEXT | NOT NULL, UNIQUE | 사용자 ID (로그인용) |
| password_hash | TEXT | NOT NULL | Argon2 해싱된 비밀번호 |
| created_at | TEXT | NOT NULL | 계정 생성 일시 (ISO 8601) |
| login_attempts | INTEGER | DEFAULT 0 | 연속 로그인 실패 횟수 |
| locked_until | TEXT | NULL | 계정 잠금 해제 일시 |

#### 6.2.2 videos (동영상 테이블)

| 컬럼명 | 데이터 타입 | 제약조건 | 설명 |
|--------|-------------|----------|------|
| id | INTEGER | PRIMARY KEY, AUTOINCREMENT | 동영상 고유 식별자 |
| title | TEXT | NOT NULL | 동영상 제목 |
| filename | TEXT | NOT NULL, UNIQUE | 파일명 (확장자 포함) |
| duration | INTEGER | NOT NULL | 재생 시간 (초) |
| file_size | INTEGER | NOT NULL | 파일 크기 (바이트) |
| thumbnail_path | TEXT | NOT NULL | 썸네일 이미지 경로 |
| created_at | TEXT | NOT NULL | 등록 일시 |
| updated_at | TEXT | NOT NULL | 수정 일시 (증분 업데이트용) |
| deleted_at | TEXT | NULL | 삭제 일시 (soft delete, NULL이면 활성) |

#### 6.2.3 watch_history (시청 기록 테이블)

| 컬럼명 | 데이터 타입 | 제약조건 | 설명 |
|--------|-------------|----------|------|
| id | INTEGER | PRIMARY KEY, AUTOINCREMENT | 기록 고유 식별자 |
| user_id | INTEGER | NOT NULL, FOREIGN KEY | 사용자 ID |
| video_id | INTEGER | NOT NULL, FOREIGN KEY | 동영상 ID |
| position | INTEGER | NOT NULL | 마지막 시청 위치 (초) |
| updated_at | TEXT | NOT NULL | 마지막 갱신 일시 |

**복합 유니크 제약**: (user_id, video_id) - 사용자별 동영상당 하나의 기록만 유지

**진행률 계산**:
- 진행률(%) = (position / video.duration) × 100
- 클라이언트 또는 API 응답에서 동적으로 계산
- 데이터베이스에 저장하지 않음 (정규화 원칙)

#### 6.2.4 sessions (세션 테이블)

| 컬럼명 | 데이터 타입 | 제약조건 | 설명 |
|--------|-------------|----------|------|
| id | TEXT | PRIMARY KEY | 세션 ID (랜덤 생성) |
| user_id | INTEGER | NOT NULL, FOREIGN KEY | 사용자 ID |
| created_at | TEXT | NOT NULL | 세션 생성 일시 |
| last_activity | TEXT | NOT NULL | 마지막 활동 일시 |

**세션 만료 판정**:
- 만료 조건: `현재시간 - last_activity > 30분`
- expires_at 컬럼 불필요 (last_activity로 계산 가능)
- 세션 검증 시 또는 로그인/로그아웃 시 만료 세션 정리

### 6.3 인덱스 설계

| 테이블 | 인덱스명 | 대상 컬럼 | 목적 |
|--------|----------|-----------|------|
| users | idx_users_username | username | 로그인 시 빠른 조회 |
| sessions | idx_sessions_user | user_id | 사용자별 세션 조회 |
| sessions | idx_sessions_activity | last_activity | 만료 세션 정리 시 빠른 검색 |
| watch_history | idx_history_user | user_id | 사용자별 시청 기록 조회 |
| watch_history | idx_history_video | video_id | 동영상별 시청 통계 |
| watch_history | idx_history_user_video | (user_id, video_id) | 특정 사용자의 특정 동영상 기록 조회 |

---

### 6.4 데이터 초기화

**초기화 방식**: 하이브리드 (SQL 스크립트 + 서버 시작 시 폴더 스캔)

#### 6.4.1 init.sql 스크립트

서버 최초 실행 시 또는 데이터베이스 초기화 시 실행되는 SQL 스크립트.

**포함 내용**:
- 테이블 스키마 생성 (CREATE TABLE IF NOT EXISTS)
- 인덱스 생성
- 초기 테스트 사용자 계정 생성 (개발/테스트용)

**초기 사용자 예시**:
```sql
-- 테스트용 초기 사용자 (비밀번호: password123)
INSERT OR IGNORE INTO users (username, password_hash, created_at)
VALUES ('testuser', '$argon2id$...해시값...', datetime('now'));
```

#### 6.4.2 동영상 폴더 자동 스캔

서버 시작 시 videos/ 폴더를 스캔하여 변경된 동영상만 처리한다 (증분 업데이트 방식).

**스캔 프로세스**:
1. videos/ 디렉토리 내 모든 .mp4 파일 목록 조회
2. 각 파일에 대해:
   - DB에 등록된 파일인지 확인 (filename 기준)
   - **파일 수정 시간(mtime) 비교**로 변경 여부 판단
3. **신규 파일** 또는 **수정된 파일** 발견 시:
   - FFmpeg로 메타데이터 추출 (duration, file_size)
   - MP4 Fast Start 최적화 수행 (moov atom 재배치)
   - FFmpeg로 썸네일 생성 (10% 지점 프레임)
   - DB에 동영상 정보 INSERT 또는 UPDATE
4. DB에 있으나 파일이 삭제된 경우:
   - 해당 레코드 soft delete (deleted_at 컬럼 설정)
   - 또는 즉시 삭제 (설정 가능)

**증분 업데이트 최적화**:
```c
// 파일 변경 감지 로직
struct stat file_stat;
stat(video_path, &file_stat);
time_t file_mtime = file_stat.st_mtime;

// DB에서 마지막 처리 시간 조회
time_t db_updated_at = get_video_updated_at(filename);

if (file_mtime > db_updated_at) {
    // 변경된 파일만 재처리
    process_video_file(video_path);
}
```

**썸네일 생성 규칙**:
- 동영상 전체 길이의 10% 지점에서 프레임 추출
- JPEG 형식, 최대 너비 320픽셀 (비율 유지)
- 저장 경로: thumbnails/{filename}.jpg

**FFmpeg 명령어 예시**:
```bash
# 메타데이터 추출
ffprobe -v quiet -print_format json -show_format -show_streams video.mp4

# MP4 Fast Start 최적화 (moov atom 재배치)
ffmpeg -i input.mp4 -c copy -movflags faststart output.mp4

# 썸네일 생성 (10% 지점)
ffmpeg -ss {duration*0.1} -i video.mp4 -vframes 1 -vf scale=320:-1 thumbnail.jpg
```

**성능 개선 효과**:
- 100개 동영상 중 1개만 변경 시: 전체 스캔 대비 99% 시간 절감
- 서버 재시작 시간 대폭 단축

---

## 7. API 명세

### 7.1 인증 API

#### POST /api/login

**설명**: 사용자 로그인

**요청 본문**:
- username: 사용자 ID (필수)
- password: 비밀번호 (필수)

**응답 (성공)**:
- 상태: 302 Found
- Location: /videos (동영상 목록 페이지로 리다이렉트)
- Set-Cookie: session_id 설정

**응답 (실패)**:
- 상태: 401 Unauthorized / 400 Bad Request / 429 Too Many Requests
- 본문: 에러 메시지

---

#### POST /api/logout

**설명**: 사용자 로그아웃

**요청 헤더**:
- Cookie: session_id (필수)

**응답 (성공)**:
- 상태: 200 OK
- Set-Cookie: session_id 만료 설정
- 본문: 로그아웃 성공 메시지

---

#### GET /api/verify-session

**설명**: 세션 유효성 검증 (QUIC 서버에서 호출)

**요청 헤더**:
- Authorization: Bearer {session_id} (필수)

**응답 (성공 - 유효한 세션)**:
- 상태: 200 OK
- Content-Type: application/json
- 본문:
```json
{
  "valid": true,
  "user_id": 123,
  "username": "testuser"
}
```

**응답 (실패 - 유효하지 않은 세션)**:
- 상태: 401 Unauthorized
- Content-Type: application/json
- 본문:
```json
{
  "valid": false,
  "error": "Invalid or expired session"
}
```

---

### 7.2 동영상 API

#### GET /api/videos

**설명**: 동영상 목록 조회

**요청 헤더**:
- Cookie: session_id (필수)

**요청 파라미터**:
- page: 페이지 번호 (선택, 기본값 1)
- limit: 페이지당 항목 수 (선택, 기본값 20)

**응답 (성공)**:
- 상태: 200 OK
- 본문: 동영상 목록 배열 (id, title, duration, thumbnail_path)
- 시청 기록이 있는 경우 position (초) 포함
- 진행률은 클라이언트에서 계산

---

#### GET /api/videos/{id}

**설명**: 특정 동영상 상세 정보 조회

**요청 헤더**:
- Cookie: session_id (필수)

**경로 파라미터**:
- id: 동영상 ID

**응답 (성공)**:
- 상태: 200 OK
- 본문: 동영상 상세 정보 (id, title, duration, file_size, created_at)

---

#### ~~GET /api/stream/{id}~~ (삭제됨)

> **참고**: 비디오 스트리밍은 nginx API가 아닌 QUIC 서버(HTTP/3)를 통해 제공됩니다.
> QUIC 서버의 `GET /stream/{id}` 엔드포인트를 사용하세요. (2.4절 B 참조)

---

#### GET /api/thumbnail/{id}

**설명**: 동영상 썸네일 이미지 조회

**요청 헤더**:
- Cookie: session_id (필수)

**경로 파라미터**:
- id: 동영상 ID

**응답 (성공)**:
- 상태: 200 OK
- Content-Type: image/jpeg
- 본문: 썸네일 이미지 데이터

---

### 7.3 시청 기록 API

#### GET /api/history

**설명**: 현재 사용자의 시청 기록 조회

**요청 헤더**:
- Cookie: session_id (필수)

**응답 (성공)**:
- 상태: 200 OK
- 본문: 시청 기록 배열 (video_id, position, updated_at)
- 진행률은 클라이언트에서 계산: `progress = (position / video.duration) * 100`

---

#### GET /api/history/{video_id}

**설명**: 특정 동영상의 시청 기록 조회

**요청 헤더**:
- Cookie: session_id (필수)

**경로 파라미터**:
- video_id: 동영상 ID

**응답 (성공)**:
- 상태: 200 OK
- 본문: position (초), updated_at (일시)
- 진행률은 클라이언트에서 계산

**응답 (기록 없음)**:
- 상태: 200 OK
- 본문: position=0

---

#### PUT /api/history/{video_id}

**설명**: 시청 위치 저장/갱신

**요청 헤더**:
- Cookie: session_id (필수)
- Content-Type: application/json

**경로 파라미터**:
- video_id: 동영상 ID

**요청 본문**:
- position: 현재 재생 위치 (초, 필수)

**응답 (성공)**:
- 상태: 200 OK
- 본문: 저장 완료 메시지

---

### 7.4 추천 API

#### GET /api/recommendations

**설명**: 현재 사용자를 위한 추천 동영상 조회

**요청 헤더**:
- Cookie: session_id (필수)

**응답 (성공)**:
- 상태: 200 OK
- 본문: 섹션별 동영상 배열
  - sections: [
      {
        "name": "시청 중인 콘텐츠",
        "videos": [{id, title, thumbnail_path, duration, position}]
      },
      {
        "name": "최근 추가된 콘텐츠",
        "videos": [{id, title, thumbnail_path, duration}]
      }
    ]

---

## 8. 보안 요구사항

### SEC-001: TLS 1.3 암호화 통신

**요구사항**:
- 모든 클라이언트-서버 통신은 TLS 1.3으로 암호화한다
- QUIC 프로토콜의 내장 TLS를 활용한다
- 지원 암호화 스위트: TLS_AES_256_GCM_SHA384, TLS_CHACHA20_POLY1305_SHA256

**검증 방법**:
- 암호화되지 않은 HTTP 요청은 거부한다
- TLS 버전이 1.3 미만인 연결은 거부한다

---

### SEC-002: Self-signed 인증서 관리

**인증서 생성 요구사항**:
- OpenSSL을 사용하여 RSA 2048비트 이상의 키 쌍 생성
- 인증서 유효기간: 최소 1년
- Subject에 서버 호스트명 포함

**인증서 로드**:
- 서버 시작 시 설정된 경로에서 인증서와 개인 키 로드
- 인증서 파일이 존재하지 않으면 서버 시작 실패 및 에러 로그 기록
- 개인 키 파일이 존재하지 않으면 서버 시작 실패 및 에러 로그 기록
- 인증서와 개인 키 불일치 시 서버 시작 실패 및 에러 로그 기록

**성공 시나리오**:
1. 서버가 설정 파일에서 인증서 경로 확인
2. 인증서 파일(cert.pem)과 개인 키 파일(key.pem) 로드
3. OpenSSL로 인증서 유효성 검증
4. QUIC 컨텍스트에 인증서 설정
5. 서버 정상 시작

**실패 시나리오**:

| 실패 유형 | 원인 | 처리 |
|-----------|------|------|
| 파일 미존재 | cert.pem 또는 key.pem 없음 | 서버 시작 중단, 에러 메시지 출력 |
| 권한 오류 | 파일 읽기 권한 없음 | 서버 시작 중단, 권한 확인 안내 |
| 형식 오류 | PEM 형식이 아님 | 서버 시작 중단, 형식 확인 안내 |
| 키 불일치 | 인증서와 개인 키 쌍 불일치 | 서버 시작 중단, 재생성 안내 |
| 인증서 만료 | 유효기간 초과 | 경고 로그 출력, 서버는 시작 (운영자 알림) |

---

### SEC-003: Directory Traversal 방지

**요구사항**:
- URL 경로에 ".." 문자열 포함 시 요청 거부
- 경로 정규화 후에도 허용된 디렉토리 범위 외 접근 차단
- 심볼릭 링크를 통한 경로 우회 방지

**검증 로직**:
1. URL 디코딩 수행 (이중 인코딩 공격 방지를 위해 한 번만)
2. 경로에 ".." 또는 이를 인코딩한 변형(%2e%2e, %252e%252e 등) 존재 여부 확인
3. 절대 경로로 변환 후 허용된 기본 디렉토리로 시작하는지 확인
4. 실제 파일 시스템 경로 확인 (realpath 활용)

**차단 응답**:
- HTTP 상태 코드: 403 Forbidden
- 에러 메시지: 접근이 거부되었습니다
- 보안 로그에 공격 시도 기록 (클라이언트 IP, 요청 경로, 시간)

---

### SEC-004: Argon2 비밀번호 해싱

**해싱 파라미터**:
- 알고리즘: Argon2id (Argon2i와 Argon2d의 하이브리드)
- 메모리 비용: 64MB (65536 KB)
- 시간 비용: 3 반복
- 병렬 처리: 4 스레드
- 해시 길이: 32바이트
- 솔트 길이: 16바이트 (랜덤 생성)

**비밀번호 저장**:
- 솔트를 랜덤 생성하여 해시와 함께 저장
- 저장 형식: Argon2 표준 인코딩 형식 사용

**비밀번호 검증**:
- 저장된 해시에서 파라미터와 솔트 추출
- 입력된 비밀번호로 동일 파라미터로 해싱
- 해시 값 비교 (타이밍 공격 방지를 위한 상수 시간 비교)

---

### SEC-005: 세션 보안

**세션 ID 생성**:
- 암호학적으로 안전한 난수 생성기(CSPRNG) 사용
- 최소 256비트(32바이트) 길이
- Base64 URL-safe 인코딩

**세션 쿠키 보안**:
- HttpOnly: true (JavaScript 접근 차단)
- Secure: true (HTTPS에서만 전송)
- SameSite: Strict (CSRF 방지)
- Path: /
- Max-Age: 1800 (30분)

**세션 관리**:
- 로그인마다 새 세션 생성 (세션 고정 공격 방지)
- 로그아웃 시 서버와 클라이언트 양쪽에서 세션 삭제
- 주기적 만료 세션 정리 (백그라운드 태스크)

---

### SEC-006: 로그인 시도 제한

**제한 규칙**:
- 동일 계정에 대해 5회 연속 로그인 실패 시 계정 잠금
- 잠금 기간: 5분
- 잠금 중 로그인 시도 시 남은 잠금 시간 안내

**구현 방법**:
- users 테이블의 login_attempts 컬럼에 실패 횟수 기록
- 로그인 성공 시 login_attempts를 0으로 초기화
- locked_until 컬럼에 잠금 해제 시각 저장

**응답**:
- 상태: 429 Too Many Requests
- Retry-After 헤더: 남은 잠금 시간 (초)
- 메시지: 로그인 시도 횟수 초과. N분 N초 후 재시도하세요

---

## 9. 제약사항 및 제외 항목

### 9.1 기술적 제약사항

**지원 동영상 형식**:
- MP4 컨테이너 형식만 지원
- 코덱: H.264 (AVC) 권장
- 오디오: AAC 권장

**브라우저 호환성**:
- Chrome 최신 버전 공식 지원
- 기타 브라우저는 동작 보장하지 않음

**Self-signed 인증서**:
- 브라우저에서 "안전하지 않음" 경고 표시됨
- 사용자가 수동으로 예외 허용 필요

**네트워크 환경**:
- 서버와 클라이언트 간 UDP 통신 가능해야 함 (QUIC/HTTP3 요구사항)
- 방화벽 설정:
  - 포트 8443/UDP 허용 (QUIC)
  - 일부 네트워크 환경에서는 QUIC이 차단될 수 있음
  - QUIC 연결 실패 시 HTTP/3 fallback 고려 가능

### 9.2 제외 항목

다음 기능은 본 프로젝트 범위에서 **제외**된다:

| 제외 항목 | 사유 |
|-----------|------|
| 결제 및 구독 시스템 | 교육 목적 프로젝트로 무료 서비스 |
| 실시간 라이브 스트리밍 | VOD 전용 서비스로 한정 |
| 모바일 앱 | 웹 브라우저 접근만 고려 |
| 영상 트랜스코딩 | 원본 MP4 그대로 스트리밍 |
| 공인 인증서(CA) | Self-signed 인증서 사용 |
| 회원가입 기능 | 사전 등록된 계정만 사용 |
| 비밀번호 찾기/변경 | MVP 범위 외 |
| 자막 기능 | MVP 범위 외 |
| 다국어 지원 | 한국어 전용 |
| 관리자 페이지 | 직접 DB/파일 관리 |

---

## 10. 개발 일정

**총 개발 기간**: 2주 (2025년 11월 27일 ~ 2025년 12월 10일)

**아키텍처 변경사항 (v2.0)**:
- ✅ nginx + QUIC 하이브리드 구조 도입
- ✅ nginx는 설정만으로 정적 파일 + API 처리
- ✅ QUIC는 비디오 스트리밍 전용 (커스텀 프로토콜)
- ✅ HTTP/3 구현 제거 → 개발 시간 대폭 단축
- ✅ 2주 내 완성 가능한 현실적 설계

### 1주차 (11월 27일 ~ 12월 3일)

| 일자 | 작업 내용 | 산출물 | 예상 시간 |
|------|-----------|--------|-----------|
| 11/27 | 개발 환경 구축 (nginx, lsquic, OpenSSL, FFmpeg) | Makefile, 의존성 설정 | 3시간 |
| 11/27 | nginx 설정 파일 작성 (정적 파일 + FastCGI) | nginx.conf | 2시간 |
| 11/28 | C 백엔드 API 구현 (로그인, 목록, 추천) | API 모듈 (FastCGI) | 8시간 |
| 11/29 | 데이터베이스 스키마 및 초기 데이터 생성 | schema.sql, seed.sql | 4시간 |
| 11/30-12/1 | 프론트엔드 개발 (HTML, CSS, JS) | 정적 파일들 | 12시간 |
| 12/2-3 | OpenSSL QUIC API 학습 및 QUIC 서버 기본 구조 | QUIC 네트워크 모듈 | 10시간 |

**1주차 목표**: nginx로 웹페이지 서빙 성공, API 동작 확인

### 2주차 (12월 4일 ~ 12월 10일)

| 일자 | 작업 내용 | 산출물 | 예상 시간 |
|------|-----------|--------|-----------|
| 12/4 | 커스텀 프로토콜 설계 및 구현 | 프로토콜 파서 | 6시간 |
| 12/5 | QUIC 스트리밍 서버 구현 (파일 읽기 + 전송) | 스트리밍 모듈 | 8시간 |
| 12/6 | JavaScript QUIC 클라이언트 개발 | quic-client.js | 8시간 |
| 12/7 | 시청 위치 추적 및 DB 저장 기능 | 히스토리 추적 | 6시간 |
| 12/8 | FFmpeg 연동 (썸네일, Fast Start) | 미디어 처리 모듈 | 4시간 |
| 12/9 | 통합 테스트 및 디버깅 | 테스트 결과, 버그 수정 | 8시간 |
| 12/10 | 멀티유저 테스트 및 최종 문서 작성 | 최종 보고서, 시연 자료 | 8시간 |

**2주차 목표**: QUIC 스트리밍 동작 확인 및 5명 이상 동시 시청 테스트 통과

### 마일스톤

| 마일스톤 | 완료 기준 | 목표일 |
|----------|-----------|--------|
| M1: 인프라 | nginx 웹 서버 동작, API 응답 정상 | 12/1 |
| M2: 프론트엔드 | 로그인, 목록 조회, UI 렌더링 완성 | 12/2 |
| M3: QUIC 기본 | QUIC 커넥션 생성, TLS 핸드셰이크 성공 | 12/3 |
| M4: 스트리밍 | QUIC로 비디오 청크 전송 성공 | 12/6 |
| M5: 통합 | 브라우저에서 비디오 재생 확인 | 12/8 |
| M6: 최종 | 동시 접속 테스트(5명), 보고서 완성 | 12/10 |

### 위험 요소 및 대응 방안

| 위험 | 확률 | 영향 | 대응 방안 |
|------|------|------|-----------|
| OpenSSL QUIC API 학습 곡선 | 낮음 | 중간 | - OpenSSL 공식 문서 및 예제 활용<br>- 기존 OpenSSL/TLS 경험 활용<br>- 풍부한 커뮤니티 지원 |
| JavaScript QUIC 클라이언트 | 높음 | 중간 | - WebTransport 폴리필 라이브러리 고려<br>- 또는 WebSocket 폴백 준비 |
| nginx FastCGI 연동 | 낮음 | 낮음 | - spawn-fcgi 또는 systemd 사용<br>- 예제 코드 참조 |
| 동시 접속 성능 | 중간 | 중간 | - pthread 스레드 풀 활용<br>- 부하 테스트 도구 사용 |

---

## 문서 이력

| 버전 | 일자 | 작성자 | 변경 내용 |
|------|------|--------|-----------|
| 1.0 | 2025-11-26 | - | 초안 작성 |
| 1.1 | 2025-11-27 | Claude | 아키텍처 단순화 및 최적화<br>- nginx 제거, QUIC 통합 서버로 변경<br>- DB 스키마 중복 제거 (expires_at, progress)<br>- 동영상 스캔 로직 증분 업데이트로 개선<br>- 추천 알고리즘 구체화<br>- 세션 정리 로직 최적화<br>- MP4 Fast Start 처리 추가<br>- 개발 일정 현실화<br>- API 응답 구조 개선 |
| 2.0 | 2025-11-27 | Claude | **nginx + QUIC 하이브리드 아키텍처로 전면 재설계**<br>- ✅ 브라우저 호환성 문제 해결 (방안 A-1 채택)<br>- nginx: 정적 파일 + API 처리 (HTTPS/443)<br>- QUIC 서버: 비디오 스트리밍 전용 (UDP/8443)<br>- HTTP/3 구현 제거 → 커스텀 프로토콜 사용<br>- 프론트엔드: JavaScript QUIC 클라이언트 추가<br>- 개발 일정 재조정 (2주 내 완성 가능)<br>- 용어 정의 추가 (nginx, 커스텀 프로토콜, HOL Blocking)<br>- 마일스톤 6단계로 세분화 |
| 3.0 | 2025-12-01 | Claude | **HTTP/3 + WebTransport 아키텍처로 재설계**<br>- ✅ 브라우저 WebTransport API 활용 (HTTP/3 필수)<br>- 커스텀 프로토콜 제거 → HTTP/3 표준 요청 사용<br>- /api/stream/{id} 삭제 (QUIC 서버로 이관)<br>- /api/verify-session API 추가<br>- videos 테이블에 updated_at, deleted_at 컬럼 추가<br>- 개발 환경 명시 (Windows + WSL2)<br>- lsquic으로 HTTP/3 구현 확정 |
| 4.0 | 2025-12-10 | Claude | **OpenSSL QUIC API로 구현 라이브러리 변경**<br>- ✅ lsquic 제거 → OpenSSL 3.2+ 내장 QUIC API 사용<br>- 의존성 단순화: BoringSSL + lsquic → OpenSSL만 필요<br>- 빌드 복잡도 감소 및 유지보수성 향상<br>- 기존 OpenSSL/TLS 경험 활용 가능<br>- 학습 곡선 및 위험도 감소<br>- 용어 정의, 참조 문서, 모듈 구성 전면 업데이트 |

---

**문서 끝**
