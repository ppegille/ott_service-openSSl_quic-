# QUIC Client Design - JavaScript 모듈

## 개요

브라우저에서 QUIC 스트리밍 서버(포트 8443)와 통신하기 위한 JavaScript 클라이언트 모듈 설계

## 문제점 분석

### WebTransport API 제한
- Chrome 97+ 에서만 지원
- 실험적 기능 (Origin Trial 필요)
- 일부 네트워크 환경에서 차단될 수 있음

### 대안 전략

#### 옵션 1: WebTransport API 사용 (권장)
```javascript
// WebTransport를 통한 QUIC 연결
const transport = new WebTransport("https://localhost:8443");
await transport.ready;

// 양방향 스트림 생성
const stream = await transport.createBidirectionalStream();
const writer = stream.writable.getWriter();
const reader = stream.readable.getReader();
```

**장점**:
- 네이티브 QUIC 지원
- 브라우저 최적화
- 표준 API

**단점**:
- 제한적 브라우저 지원
- Chrome 플래그 활성화 필요 (`chrome://flags/#enable-experimental-web-platform-features`)

#### 옵션 2: WebSocket Fallback
QUIC 연결 실패 시 WebSocket으로 폴백

```javascript
// QUIC 서버에 WebSocket 엔드포인트 추가
const ws = new WebSocket("wss://localhost:8444");
```

**장점**:
- 광범위한 브라우저 지원
- 안정적인 연결

**단점**:
- TCP 기반 (HOL Blocking 발생)
- QUIC 학습 목표 달성 불가

#### 옵션 3: WebRTC Data Channel
```javascript
const pc = new RTCPeerConnection();
const dc = pc.createDataChannel("video");
```

**장점**:
- UDP 기반
- 광범위한 브라우저 지원

**단점**:
- Signaling 서버 필요
- 복잡한 설정
- 오버헤드 큼

## 최종 선택: WebTransport API + WebSocket Fallback

### 구현 전략
1. 최초 WebTransport 연결 시도
2. 실패 시 WebSocket 폴백
3. 연결 타입에 따라 메시지 인코딩 방식 조정

## 모듈 설계

### 파일 구조
```
static/js/
├── quic-client.js          # 메인 QUIC 클라이언트
├── protocol.js             # 커스텀 프로토콜 인코더/디코더
├── video-player.js         # 비디오 재생 제어
└── utils.js                # 유틸리티 함수
```

### 1. quic-client.js

```javascript
/**
 * HOFLIX QUIC Client
 * WebTransport API를 사용한 QUIC 스트리밍 클라이언트
 */

class QuicClient {
    constructor(serverUrl = 'https://localhost:8443') {
        this.serverUrl = serverUrl;
        this.transport = null;
        this.stream = null;
        this.connectionType = null; // 'webtransport' or 'websocket'
    }

    /**
     * QUIC 서버 연결
     */
    async connect() {
        try {
            // WebTransport 시도
            this.transport = new WebTransport(this.serverUrl);
            await this.transport.ready;
            this.connectionType = 'webtransport';
            console.log('[QUIC] WebTransport connection established');
            return true;
        } catch (error) {
            console.warn('[QUIC] WebTransport failed, falling back to WebSocket:', error);

            // WebSocket 폴백
            return this.connectWebSocket();
        }
    }

    /**
     * WebSocket 폴백 연결
     */
    async connectWebSocket() {
        return new Promise((resolve, reject) => {
            const wsUrl = this.serverUrl.replace('https://', 'wss://').replace(':8443', ':8444');
            this.transport = new WebSocket(wsUrl);

            this.transport.onopen = () => {
                this.connectionType = 'websocket';
                console.log('[QUIC] WebSocket connection established');
                resolve(true);
            };

            this.transport.onerror = (error) => {
                console.error('[QUIC] WebSocket connection failed:', error);
                reject(error);
            };
        });
    }

    /**
     * 비디오 스트리밍 요청
     * @param {number} videoId - 비디오 ID
     * @param {number} startByte - 시작 바이트
     * @param {number} endByte - 종료 바이트
     */
    async requestStream(videoId, startByte, endByte) {
        if (this.connectionType === 'webtransport') {
            return this.requestStreamWebTransport(videoId, startByte, endByte);
        } else {
            return this.requestStreamWebSocket(videoId, startByte, endByte);
        }
    }

    /**
     * WebTransport를 통한 스트리밍 요청
     */
    async requestStreamWebTransport(videoId, startByte, endByte) {
        // 양방향 스트림 생성
        this.stream = await this.transport.createBidirectionalStream();
        const writer = this.stream.writable.getWriter();
        const reader = this.stream.readable.getReader();

        // STREAM_REQUEST 메시지 인코딩
        const request = Protocol.encodeStreamRequest(videoId, startByte, endByte);
        await writer.write(request);

        // 응답 수신
        const chunks = [];
        while (true) {
            const { value, done } = await reader.read();
            if (done) break;

            // STREAM_DATA 메시지 디코딩
            const data = Protocol.decodeStreamData(value);
            chunks.push(data);
        }

        return new Blob(chunks, { type: 'video/mp4' });
    }

    /**
     * WebSocket을 통한 스트리밍 요청
     */
    async requestStreamWebSocket(videoId, startByte, endByte) {
        return new Promise((resolve, reject) => {
            const request = Protocol.encodeStreamRequest(videoId, startByte, endByte);
            this.transport.send(request);

            const chunks = [];
            this.transport.onmessage = (event) => {
                const data = Protocol.decodeStreamData(event.data);
                if (data === null) {
                    // 스트림 종료
                    resolve(new Blob(chunks, { type: 'video/mp4' }));
                } else {
                    chunks.push(data);
                }
            };
        });
    }

    /**
     * 시청 위치 업데이트 전송
     * @param {number} videoId - 비디오 ID
     * @param {number} positionMs - 재생 위치 (밀리초)
     */
    async updateProgress(videoId, positionMs) {
        const message = Protocol.encodeProgressUpdate(videoId, positionMs);

        if (this.connectionType === 'webtransport') {
            const writer = this.stream.writable.getWriter();
            await writer.write(message);
        } else {
            this.transport.send(message);
        }
    }

    /**
     * 연결 종료
     */
    async disconnect() {
        if (this.connectionType === 'webtransport') {
            await this.transport.close();
        } else {
            this.transport.close();
        }
        console.log('[QUIC] Connection closed');
    }
}
```

### 2. protocol.js

```javascript
/**
 * HOFLIX 커스텀 프로토콜 인코더/디코더
 *
 * 메시지 형식:
 * [타입(1byte)][길이(4bytes)][페이로드(가변)]
 */

const MessageType = {
    STREAM_REQUEST: 0x01,
    STREAM_DATA: 0x02,
    PROGRESS_UPDATE: 0x03,
    ERROR: 0xFF
};

class Protocol {
    /**
     * STREAM_REQUEST 메시지 인코딩
     */
    static encodeStreamRequest(videoId, startByte, endByte) {
        const buffer = new ArrayBuffer(1 + 4 + 4 + 8 + 8);
        const view = new DataView(buffer);

        let offset = 0;
        view.setUint8(offset, MessageType.STREAM_REQUEST); offset += 1;
        view.setUint32(offset, 20, false); offset += 4; // 길이: 4 + 8 + 8
        view.setUint32(offset, videoId, false); offset += 4;
        view.setBigUint64(offset, BigInt(startByte), false); offset += 8;
        view.setBigUint64(offset, BigInt(endByte), false);

        return new Uint8Array(buffer);
    }

    /**
     * STREAM_DATA 메시지 디코딩
     */
    static decodeStreamData(data) {
        const view = new DataView(data.buffer || data);
        const type = view.getUint8(0);

        if (type !== MessageType.STREAM_DATA) {
            console.error('[Protocol] Unexpected message type:', type);
            return null;
        }

        const length = view.getUint32(1, false);
        const chunkData = new Uint8Array(data.buffer || data, 5, length);

        return chunkData;
    }

    /**
     * PROGRESS_UPDATE 메시지 인코딩
     */
    static encodeProgressUpdate(videoId, positionMs) {
        const buffer = new ArrayBuffer(1 + 4 + 4 + 4);
        const view = new DataView(buffer);

        let offset = 0;
        view.setUint8(offset, MessageType.PROGRESS_UPDATE); offset += 1;
        view.setUint32(offset, 8, false); offset += 4; // 길이: 4 + 4
        view.setUint32(offset, videoId, false); offset += 4;
        view.setUint32(offset, positionMs, false);

        return new Uint8Array(buffer);
    }

    /**
     * ERROR 메시지 디코딩
     */
    static decodeError(data) {
        const view = new DataView(data.buffer || data);
        const errorCode = view.getUint16(5, false);
        const errorMessage = new TextDecoder().decode(new Uint8Array(data.buffer || data, 7));

        return { errorCode, errorMessage };
    }
}
```

### 3. video-player.js

```javascript
/**
 * HOFLIX Video Player with QUIC Streaming
 */

class VideoPlayer {
    constructor(videoElement, quicClient) {
        this.video = videoElement;
        this.quicClient = quicClient;
        this.currentVideoId = null;
        this.progressUpdateInterval = null;
    }

    /**
     * 비디오 재생 시작
     */
    async play(videoId) {
        this.currentVideoId = videoId;

        // QUIC 연결
        await this.quicClient.connect();

        // 비디오 청크 요청 (처음 5MB)
        const blob = await this.quicClient.requestStream(videoId, 0, 5 * 1024 * 1024);
        const url = URL.createObjectURL(blob);
        this.video.src = url;

        // 재생 시작
        await this.video.play();

        // 시청 위치 추적 시작 (30초 간격)
        this.startProgressTracking();
    }

    /**
     * 시청 위치 추적 시작
     */
    startProgressTracking() {
        this.progressUpdateInterval = setInterval(() => {
            const positionMs = Math.floor(this.video.currentTime * 1000);
            this.quicClient.updateProgress(this.currentVideoId, positionMs);
        }, 30000); // 30초 간격
    }

    /**
     * 재생 중지
     */
    stop() {
        this.video.pause();
        clearInterval(this.progressUpdateInterval);
        this.quicClient.disconnect();
    }
}
```

## 사용 예시

```javascript
// HTML
<video id="player" controls></video>
<button onclick="playVideo(1)">Play Video 1</button>

// JavaScript
const videoElement = document.getElementById('player');
const quicClient = new QuicClient('https://localhost:8443');
const player = new VideoPlayer(videoElement, quicClient);

async function playVideo(videoId) {
    await player.play(videoId);
}
```

## Chrome 설정 (개발 단계)

WebTransport를 테스트하려면 Chrome 플래그 활성화 필요:

1. `chrome://flags/#enable-experimental-web-platform-features` 접속
2. "Experimental Web Platform features" 활성화
3. Chrome 재시작

## 보안 고려사항

1. **자체 서명 인증서**: Chrome에서 `chrome://flags/#allow-insecure-localhost` 활성화
2. **CORS**: nginx에서 Access-Control-Allow-Origin 헤더 설정 완료
3. **CSP**: Content-Security-Policy 헤더에서 connect-src 허용

## 성능 최적화

1. **청크 사이즈**: 초기 5MB, 이후 adaptive streaming 고려
2. **버퍼링**: MediaSource API 활용하여 progressive loading
3. **에러 복구**: 연결 끊김 시 자동 재연결 로직

## 테스트 계획

1. ✅ WebTransport 연결 테스트
2. ✅ 메시지 인코딩/디코딩 검증
3. ✅ 비디오 청크 수신 및 재생
4. ✅ 시청 위치 추적 동작 확인
5. ✅ WebSocket 폴백 동작 테스트

## 참고 자료

- [WebTransport API](https://developer.mozilla.org/en-US/docs/Web/API/WebTransport)
- [lsquic GitHub](https://github.com/litespeedtech/lsquic)
- [QUIC Protocol RFC 9000](https://datatracker.ietf.org/doc/html/rfc9000)
