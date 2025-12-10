/**
 * HOFLIX - Video Player JavaScript
 * Handles video playback with WebTransport/QUIC support and resume functionality
 * @version 2.0 - Day 6 Enhanced
 */

(function() {
    'use strict';

    // ============================================================================
    // DOM Elements
    // ============================================================================
    const videoPlayer = document.getElementById('video-player');
    const videoWrapper = document.getElementById('video-wrapper');
    const videoTitle = document.getElementById('video-title');
    const loadingOverlay = document.getElementById('loading-overlay');
    const streamIndicator = document.getElementById('stream-indicator');
    const seekingIndicator = document.getElementById('seeking-indicator');

    // Resume modal
    const resumeModal = document.getElementById('resume-modal');
    const resumeTimeSpan = document.getElementById('resume-time');
    const resumePercentSpan = document.getElementById('resume-percent');
    const resumeBtn = document.getElementById('resume-btn');
    const restartBtn = document.getElementById('restart-btn');

    // Custom controls
    const customControls = document.getElementById('custom-controls');
    const progressContainer = document.getElementById('progress-container');
    const progressBar = document.getElementById('progress-bar');
    const bufferedBar = document.getElementById('buffered-bar');
    const timeTooltip = document.getElementById('time-tooltip');
    const playPauseBtn = document.getElementById('play-pause-btn');
    const playIcon = document.getElementById('play-icon');
    const pauseIcon = document.getElementById('pause-icon');
    const rewindBtn = document.getElementById('rewind-btn');
    const forwardBtn = document.getElementById('forward-btn');
    const volumeBtn = document.getElementById('volume-btn');
    const volumeHighIcon = document.getElementById('volume-high-icon');
    const volumeMuteIcon = document.getElementById('volume-mute-icon');
    const volumeSlider = document.getElementById('volume-slider');
    const currentTimeSpan = document.getElementById('current-time');
    const totalTimeSpan = document.getElementById('total-time');
    const fullscreenBtn = document.getElementById('fullscreen-btn');
    const fullscreenEnterIcon = document.getElementById('fullscreen-enter-icon');
    const fullscreenExitIcon = document.getElementById('fullscreen-exit-icon');

    // ============================================================================
    // Configuration
    // ============================================================================
    const API_BASE = '/api';
    /**
     * FIX: Dynamically determine QUIC server URL based on current host.
     * In production, the QUIC server runs on the same host but different port.
     * Using window.location.hostname allows this to work regardless of deployment.
     * FIX: Handle empty hostname (e.g., file:// protocol) by falling back to localhost.
     */
    const QUIC_HOSTNAME = window.location.hostname || 'localhost';
    const QUIC_SERVER = `https://${QUIC_HOSTNAME}:8443`;
    const SAVE_INTERVAL_MS = 30000; // 30 seconds auto-save
    const CONTROLS_HIDE_DELAY = 3000; // Hide controls after 3 seconds
    const SAVE_DEBOUNCE_MS = 2000; // Debounce for seek-triggered saves
    const API_TIMEOUT_MS = 10000; // 10 second timeout for API calls

    // ============================================================================
    // State
    // ============================================================================
    let currentVideo = null;
    let savedPosition = 0;
    let savePositionInterval = null;
    let useQuic = false;
    let webTransport = null;
    let controlsTimeout = null;
    let isSeeking = false;
    let seekingIndicatorTimeout = null;  // FIX: Track seeking indicator timeout
    let clickTimeout = null;  // FIX: Debounce click vs double-click
    let saveDebounceTimeout = null;  // FIX: Debounce savePosition on seek

    // ============================================================================
    // Initialization
    // ============================================================================

    /**
     * FIX: Validate that all required DOM elements exist
     * @returns {boolean} - True if all elements exist
     */
    function validateDomElements() {
        const requiredElements = {
            videoPlayer, videoWrapper, videoTitle, loadingOverlay,
            resumeModal, resumeTimeSpan, resumePercentSpan, resumeBtn, restartBtn,
            progressContainer, progressBar, bufferedBar, timeTooltip,
            playPauseBtn, playIcon, pauseIcon, rewindBtn, forwardBtn,
            volumeBtn, volumeHighIcon, volumeMuteIcon, volumeSlider,
            currentTimeSpan, totalTimeSpan, fullscreenBtn,
            fullscreenEnterIcon, fullscreenExitIcon
        };

        const missing = Object.entries(requiredElements)
            .filter(([name, element]) => !element)
            .map(([name]) => name);

        if (missing.length > 0) {
            console.error('Missing required DOM elements:', missing.join(', '));
            return false;
        }
        return true;
    }

    /**
     * Initialize the player page
     */
    async function init() {
        // FIX: Validate DOM elements before proceeding
        if (!validateDomElements()) {
            document.body.innerHTML = `
                <div style="display:flex;justify-content:center;align-items:center;height:100vh;color:#fff;background:#141414;">
                    <div style="text-align:center;">
                        <p style="color:#e50914;font-size:2rem;">⚠️</p>
                        <p>Player failed to initialize. Please refresh the page.</p>
                        <a href="/videos.html" style="color:#e50914;">Back to Videos</a>
                    </div>
                </div>`;
            return;
        }

        // Get video ID from URL
        const urlParams = new URLSearchParams(window.location.search);
        const videoId = urlParams.get('v');

        // Validate video ID exists and is a positive integer
        if (!videoId || !/^\d+$/.test(videoId) || parseInt(videoId, 10) <= 0) {
            showError('Invalid video ID');
            return;
        }

        // Check authentication first
        const isAuthenticated = await checkAuth();
        if (!isAuthenticated) {
            window.location.href = '/';
            return;
        }

        // Set up event listeners first (before video loads)
        setupEventListeners();
        setupCustomControls();

        // FIX: Check QUIC availability BEFORE loading video info
        // This ensures getStreamUrl() returns the correct URL
        await checkQuicAvailability();

        // Load video info (will use QUIC or HTTP based on availability)
        await loadVideoInfo(videoId);
    }

    /**
     * FIX: Fetch with timeout to prevent indefinite hangs
     * @param {string} url - URL to fetch
     * @param {Object} options - Fetch options
     * @param {number} timeout - Timeout in milliseconds
     * @returns {Promise<Response>} - Fetch response
     */
    async function fetchWithTimeout(url, options = {}, timeout = API_TIMEOUT_MS) {
        const controller = new AbortController();
        const timeoutId = setTimeout(() => controller.abort(), timeout);

        try {
            const response = await fetch(url, {
                ...options,
                signal: controller.signal
            });
            clearTimeout(timeoutId);
            return response;
        } catch (error) {
            clearTimeout(timeoutId);
            if (error.name === 'AbortError') {
                throw new Error('Request timed out');
            }
            throw error;
        }
    }

    /**
     * Check authentication status
     * @returns {Promise<boolean>} - Whether user is authenticated
     */
    async function checkAuth() {
        try {
            const response = await fetchWithTimeout(`${API_BASE}/videos`, {
                method: 'GET',
                credentials: 'include'
            });
            return response.ok;
        } catch (error) {
            console.error('Auth check failed:', error);
            return false;
        }
    }

    // ============================================================================
    // WebTransport / QUIC Support
    // ============================================================================

    /**
     * Check if WebTransport/QUIC server is available
     */
    async function checkQuicAvailability() {
        // Check if WebTransport API is available in this browser
        if (typeof WebTransport === 'undefined') {
            console.log('WebTransport not supported in this browser, using HTTP fallback');
            updateStreamIndicator(false);
            return;
        }

        try {
            // Try to establish WebTransport connection
            webTransport = new WebTransport(QUIC_SERVER);
            await webTransport.ready;

            useQuic = true;
            console.log('WebTransport/QUIC connection established');
            updateStreamIndicator(true);

            // Handle connection close
            webTransport.closed.then(() => {
                console.log('WebTransport connection closed');
                useQuic = false;
                webTransport = null;
                updateStreamIndicator(false);
            }).catch((error) => {
                console.warn('WebTransport connection error:', error);
                useQuic = false;
                webTransport = null;
                updateStreamIndicator(false);
            });

        } catch (error) {
            console.log('WebTransport connection failed, using HTTP fallback:', error.message);
            useQuic = false;
            webTransport = null;
            updateStreamIndicator(false);
        }
    }

    /**
     * Update stream indicator UI
     * @param {boolean} isQuic - Whether using QUIC/WebTransport
     */
    function updateStreamIndicator(isQuic) {
        if (streamIndicator) {
            streamIndicator.textContent = isQuic ? 'QUIC/HTTP3' : 'HTTP';
            streamIndicator.className = 'stream-indicator ' + (isQuic ? 'quic' : 'http');
        }
    }

    /**
     * Get video stream URL based on available transport
     * @returns {string|null} - Video stream URL, or null if no video loaded
     */
    function getStreamUrl() {
        // FIX: Guard against null currentVideo
        if (!currentVideo) {
            console.error('getStreamUrl called with no video loaded');
            return null;
        }

        if (useQuic && currentVideo.id) {
            // Use QUIC server for streaming
            return `${QUIC_SERVER}/stream/${currentVideo.id}`;
        }
        // Fallback to HTTP streaming via nginx
        return `/videos/${currentVideo.filename}`;
    }

    // ============================================================================
    // Video Loading
    // ============================================================================

    /**
     * Validate video object structure
     * @param {Object} video - Video object to validate
     * @returns {boolean} - True if valid
     */
    function isValidVideoObject(video) {
        if (!video || typeof video !== 'object') return false;
        if (typeof video.id !== 'number' || video.id <= 0) return false;
        if (typeof video.filename !== 'string' || !video.filename) return false;
        if (typeof video.title !== 'string') return false;
        // Duration should be a non-negative number
        if (typeof video.duration !== 'number' || video.duration < 0) return false;
        return true;
    }

    /**
     * Load video information
     * @param {string} videoId - Video ID
     */
    async function loadVideoInfo(videoId) {
        try {
            // Try to get from sessionStorage first
            const storedVideo = sessionStorage.getItem('currentVideo');
            if (storedVideo) {
                try {
                    const parsed = JSON.parse(storedVideo);
                    // FIX: Validate sessionStorage data to prevent manipulation attacks
                    // FIX: Use strict equality with parseInt to avoid type coercion issues
                    if (isValidVideoObject(parsed) && parsed.id === parseInt(videoId, 10)) {
                        currentVideo = parsed;
                        await setupVideo();
                        return;
                    }
                } catch (parseError) {
                    console.warn('Invalid sessionStorage data, fetching from API');
                    sessionStorage.removeItem('currentVideo');
                }
            }

            // Fetch from API (with timeout)
            const response = await fetchWithTimeout(`${API_BASE}/videos/${videoId}`, {
                method: 'GET',
                credentials: 'include'
            });

            if (!response.ok) {
                if (response.status === 404) {
                    showError('Video not found');
                } else {
                    showError('Failed to load video');
                }
                return;
            }

            const data = await response.json();

            // FIX: Validate API response before using
            if (!data || !data.video || !isValidVideoObject(data.video)) {
                console.error('Invalid video data from API:', data);
                showError('Invalid video data');
                return;
            }

            currentVideo = data.video;
            await setupVideo();

        } catch (error) {
            console.error('Failed to load video info:', error);
            showError('Connection error');
        }
    }

    /**
     * Validate filename to prevent path traversal
     * @param {string} filename - Filename to validate
     * @returns {boolean} - True if safe, false otherwise
     */
    function isFilenameSafe(filename) {
        if (!filename || typeof filename !== 'string') return false;
        // Block path traversal attempts
        if (filename.includes('..') || filename.includes('/') || filename.includes('\\')) {
            return false;
        }
        // Only allow alphanumeric, underscore, hyphen, and dot
        return /^[\w\-\.]+$/.test(filename);
    }

    /**
     * Set up video player with loaded video info
     */
    async function setupVideo() {
        // Set title
        videoTitle.textContent = currentVideo.title;
        document.title = `${currentVideo.title} - HOFLIX`;

        // Load watch history
        await loadWatchHistory();

        // Validate filename before using
        if (!isFilenameSafe(currentVideo.filename)) {
            showError('Invalid video file');
            return;
        }

        // Set video source
        const videoSrc = getStreamUrl();
        // FIX: Handle null return from getStreamUrl
        if (!videoSrc) {
            showError('Failed to determine video source');
            return;
        }
        videoPlayer.src = videoSrc;

        // FIX: Removed duplicate loadedmetadata listener - handled in setupEventListeners()

        // Check if we should show resume modal
        // FIX: Ensure savedPosition is a valid number before comparing
        const validPosition = typeof savedPosition === 'number' && !isNaN(savedPosition) && isFinite(savedPosition);
        const validDuration = typeof currentVideo.duration === 'number' && currentVideo.duration > 0;

        if (validPosition && validDuration && savedPosition > 0 && savedPosition < currentVideo.duration * 0.95) {
            showResumeModal();
        } else {
            startPlayback(0);
        }
    }

    /**
     * Load watch history for current video
     */
    async function loadWatchHistory() {
        try {
            const response = await fetchWithTimeout(`${API_BASE}/history/${currentVideo.id}`, {
                method: 'GET',
                credentials: 'include'
            });

            if (response.ok) {
                const data = await response.json();
                // API returns { video_id, position, updated_at }
                // FIX: Also check for NaN since typeof NaN === 'number'
                if (data && typeof data.position === 'number' && !isNaN(data.position) && data.position >= 0) {
                    savedPosition = data.position;
                }
            }
        } catch (error) {
            console.error('Failed to load watch history:', error);
        }
    }

    // ============================================================================
    // Resume Modal
    // ============================================================================

    /**
     * Show resume modal
     */
    function showResumeModal() {
        hideLoading();
        resumeTimeSpan.textContent = formatTime(savedPosition);

        // Calculate and show percentage
        if (currentVideo.duration > 0) {
            const percent = Math.round((savedPosition / currentVideo.duration) * 100);
            resumePercentSpan.textContent = percent + '%';
        }

        resumeModal.style.display = 'flex';
    }

    /**
     * Hide resume modal
     */
    function hideResumeModal() {
        resumeModal.style.display = 'none';
    }

    // ============================================================================
    // Playback Control
    // ============================================================================

    /**
     * Start video playback
     * @param {number} position - Start position in seconds
     */
    function startPlayback(position) {
        // FIX: Guard against null videoPlayer
        if (!videoPlayer) {
            console.error('Video player not found');
            return;
        }

        hideResumeModal();
        showLoading();

        // FIX: Clamp position to valid range to prevent browser errors
        const safePosition = (typeof position === 'number' && !isNaN(position) && position > 0)
            ? position
            : 0;
        videoPlayer.currentTime = safePosition;

        // Try to play
        const playPromise = videoPlayer.play();
        if (playPromise !== undefined) {
            playPromise
                .then(() => {
                    hideLoading();
                    startPositionTracking();
                    updatePlayPauseIcon(true);
                })
                .catch(error => {
                    console.log('Autoplay prevented:', error);
                    hideLoading();
                    updatePlayPauseIcon(false);
                    // Show play button or handle autoplay restriction
                });
        }
    }

    /**
     * Toggle play/pause
     */
    function togglePlay() {
        if (videoPlayer.paused) {
            videoPlayer.play();
        } else {
            videoPlayer.pause();
        }
    }

    /**
     * Update play/pause icon
     * @param {boolean} isPlaying - Whether video is playing
     */
    function updatePlayPauseIcon(isPlaying) {
        if (isPlaying) {
            playIcon.style.display = 'none';
            pauseIcon.style.display = 'block';
        } else {
            playIcon.style.display = 'block';
            pauseIcon.style.display = 'none';
        }
    }

    /**
     * Seek relative to current position
     * @param {number} seconds - Seconds to seek (positive or negative)
     */
    function seek(seconds) {
        // FIX: Check for valid duration before seeking
        if (!videoPlayer.duration || isNaN(videoPlayer.duration)) {
            return;
        }

        const newTime = Math.max(0, Math.min(
            videoPlayer.duration,
            videoPlayer.currentTime + seconds
        ));
        videoPlayer.currentTime = newTime;

        // Show seeking indicator
        showSeekingIndicator(seconds > 0 ? '+' + seconds + 's' : seconds + 's');
    }

    /**
     * Seek to percentage of video
     * @param {number} percent - Percentage (0-100)
     */
    function seekToPercent(percent) {
        // FIX: Check for valid duration before seeking
        if (!videoPlayer.duration || isNaN(videoPlayer.duration)) {
            return;
        }
        videoPlayer.currentTime = (videoPlayer.duration * percent) / 100;
    }

    /**
     * Show seeking indicator briefly
     * @param {string} text - Text to show
     */
    function showSeekingIndicator(text) {
        seekingIndicator.textContent = text;
        seekingIndicator.classList.add('show');

        // FIX: Clear previous timeout to prevent timer accumulation
        if (seekingIndicatorTimeout) {
            clearTimeout(seekingIndicatorTimeout);
        }
        seekingIndicatorTimeout = setTimeout(() => {
            seekingIndicator.classList.remove('show');
            seekingIndicatorTimeout = null;
        }, 500);
    }

    // ============================================================================
    // Volume Control
    // ============================================================================

    /**
     * Change volume
     * @param {number} delta - Volume change (-1 to 1)
     */
    function changeVolume(delta) {
        videoPlayer.volume = Math.max(0, Math.min(1, videoPlayer.volume + delta));
        volumeSlider.value = videoPlayer.volume;
        updateVolumeIcon();
    }

    /**
     * Toggle mute
     */
    function toggleMute() {
        videoPlayer.muted = !videoPlayer.muted;
        updateVolumeIcon();
    }

    /**
     * Update volume icon based on current state
     */
    function updateVolumeIcon() {
        if (videoPlayer.muted || videoPlayer.volume === 0) {
            volumeHighIcon.style.display = 'none';
            volumeMuteIcon.style.display = 'block';
        } else {
            volumeHighIcon.style.display = 'block';
            volumeMuteIcon.style.display = 'none';
        }
    }

    // ============================================================================
    // Fullscreen
    // ============================================================================

    /**
     * Toggle fullscreen
     * FIX: Added cross-browser compatibility and API support check
     */
    function toggleFullscreen() {
        // Check for fullscreen API support (with vendor prefixes)
        const requestFS = videoWrapper.requestFullscreen ||
                          videoWrapper.webkitRequestFullscreen ||
                          videoWrapper.mozRequestFullScreen ||
                          videoWrapper.msRequestFullscreen;

        const exitFS = document.exitFullscreen ||
                       document.webkitExitFullscreen ||
                       document.mozCancelFullScreen ||
                       document.msExitFullscreen;

        const fullscreenElement = document.fullscreenElement ||
                                  document.webkitFullscreenElement ||
                                  document.mozFullScreenElement ||
                                  document.msFullscreenElement;

        if (!requestFS) {
            console.warn('Fullscreen API not supported');
            return;
        }

        if (!fullscreenElement) {
            requestFS.call(videoWrapper).catch(err => {
                console.log('Fullscreen error:', err);
            });
        } else if (exitFS) {
            exitFS.call(document);
        }
    }

    /**
     * Update fullscreen icon
     * @param {boolean} isFullscreen - Whether in fullscreen mode
     */
    function updateFullscreenIcon(isFullscreen) {
        if (isFullscreen) {
            fullscreenEnterIcon.style.display = 'none';
            fullscreenExitIcon.style.display = 'block';
        } else {
            fullscreenEnterIcon.style.display = 'block';
            fullscreenExitIcon.style.display = 'none';
        }
    }

    // ============================================================================
    // Progress Bar
    // ============================================================================

    /**
     * Update progress bar
     */
    function updateProgressBar() {
        if (videoPlayer.duration && !isSeeking) {
            const percent = (videoPlayer.currentTime / videoPlayer.duration) * 100;
            progressBar.style.width = percent + '%';
            currentTimeSpan.textContent = formatTime(videoPlayer.currentTime);
        }
    }

    /**
     * Update buffered bar
     * FIX: Added try-catch because buffered.end() can throw if range is invalid
     */
    function updateBufferedBar() {
        try {
            if (videoPlayer.buffered.length > 0 && videoPlayer.duration && !isNaN(videoPlayer.duration)) {
                const bufferedEnd = videoPlayer.buffered.end(videoPlayer.buffered.length - 1);
                const percent = (bufferedEnd / videoPlayer.duration) * 100;
                bufferedBar.style.width = Math.min(100, percent) + '%';
            }
        } catch (e) {
            // Buffered range access can throw - silently ignore
            console.debug('Buffered bar update skipped:', e.message);
        }
    }

    /**
     * Handle progress bar click/drag
     * @param {MouseEvent} e - Mouse event
     */
    function handleProgressSeek(e) {
        // FIX: Check for valid duration before seeking
        if (!videoPlayer.duration || isNaN(videoPlayer.duration)) {
            return;
        }

        const rect = progressContainer.getBoundingClientRect();
        const percent = Math.max(0, Math.min(1, (e.clientX - rect.left) / rect.width));
        const seekTime = percent * videoPlayer.duration;
        videoPlayer.currentTime = seekTime;
        progressBar.style.width = (percent * 100) + '%';
    }

    /**
     * FIX: Handle progress bar touch events for mobile
     * @param {Touch} touch - Touch object
     */
    function handleProgressSeekFromTouch(touch) {
        if (!videoPlayer.duration || isNaN(videoPlayer.duration)) {
            return;
        }

        const rect = progressContainer.getBoundingClientRect();
        const percent = Math.max(0, Math.min(1, (touch.clientX - rect.left) / rect.width));
        const seekTime = percent * videoPlayer.duration;
        videoPlayer.currentTime = seekTime;
        progressBar.style.width = (percent * 100) + '%';
    }

    /**
     * Update time tooltip position and text
     * @param {MouseEvent} e - Mouse event
     */
    function updateTimeTooltip(e) {
        // FIX: Check for valid duration to prevent NaN display
        if (!videoPlayer.duration || isNaN(videoPlayer.duration)) {
            timeTooltip.textContent = '0:00';
            return;
        }

        const rect = progressContainer.getBoundingClientRect();
        const percent = Math.max(0, Math.min(1, (e.clientX - rect.left) / rect.width));
        const time = percent * videoPlayer.duration;

        timeTooltip.textContent = formatTime(time);

        /**
         * FIX: Bound tooltip position within progress container.
         * The tooltip has transform: translateX(-50%), so we need to
         * account for its half-width to prevent overflow.
         * Assume tooltip is ~50px wide.
         */
        const tooltipHalfWidth = 25;  // Approximate half-width
        const xPos = e.clientX - rect.left;
        const boundedX = Math.max(tooltipHalfWidth, Math.min(rect.width - tooltipHalfWidth, xPos));
        timeTooltip.style.left = boundedX + 'px';
    }

    // ============================================================================
    // Position Tracking & Auto-Save
    // ============================================================================

    /**
     * Start tracking position for saving (every 30 seconds)
     */
    function startPositionTracking() {
        stopPositionTracking();

        // Save position every 30 seconds
        savePositionInterval = setInterval(() => {
            if (!videoPlayer.paused && !videoPlayer.ended) {
                savePosition(videoPlayer.currentTime);
            }
        }, SAVE_INTERVAL_MS);
    }

    /**
     * Stop position tracking
     */
    function stopPositionTracking() {
        if (savePositionInterval) {
            clearInterval(savePositionInterval);
            savePositionInterval = null;
        }
    }

    /**
     * Save current position to server
     * @param {number} position - Current position in seconds
     */
    async function savePosition(position) {
        if (!currentVideo) return;

        try {
            // Try QUIC server first if available
            if (useQuic && webTransport) {
                await savePositionViaQuic(position);
            } else {
                await savePositionViaHttp(position);
            }
        } catch (error) {
            console.error('Failed to save position:', error);
        }
    }

    /**
     * FIX: Debounced save position for seek events
     * Prevents flooding the server when user scrubs through the video
     * @param {number} position - Current position in seconds
     */
    function savePositionDebounced(position) {
        if (saveDebounceTimeout) {
            clearTimeout(saveDebounceTimeout);
        }
        saveDebounceTimeout = setTimeout(() => {
            savePosition(position);
            saveDebounceTimeout = null;
        }, SAVE_DEBOUNCE_MS);
    }

    /**
     * Save position via HTTP API
     * @param {number} position - Current position in seconds
     */
    async function savePositionViaHttp(position) {
        // FIX: Validate duration before sending to prevent NaN
        const duration = (typeof currentVideo.duration === 'number' && !isNaN(currentVideo.duration))
            ? Math.floor(currentVideo.duration)
            : 0;

        await fetchWithTimeout(`${API_BASE}/history/${currentVideo.id}`, {
            method: 'POST',
            headers: {
                'Content-Type': 'application/json'
            },
            credentials: 'include',
            body: JSON.stringify({
                position: Math.floor(position) || 0,
                duration: duration
            })
        });
    }

    /**
     * Save position via QUIC/WebTransport
     * @param {number} position - Current position in seconds
     */
    async function savePositionViaQuic(position) {
        if (!currentVideo) return;

        /*
         * BUG FIX: If webTransport was closed between the check in savePosition()
         * and entering this function, fall back to HTTP instead of silently dropping.
         * This race condition can occur if the WebTransport connection closes
         * (network issue, server restart) during a save operation.
         */
        if (!webTransport) {
            console.warn('WebTransport closed during save, falling back to HTTP');
            await savePositionViaHttp(position);
            return;
        }

        try {
            // Create a unidirectional stream for progress update
            const stream = await webTransport.createUnidirectionalStream();
            const writer = stream.getWriter();

            // FIX: Validate position before sending
            const safePosition = (typeof position === 'number' && !isNaN(position))
                ? Math.floor(position)
                : 0;

            // Create progress message
            const message = JSON.stringify({
                type: 'progress',
                video_id: currentVideo.id,
                position: safePosition
            });

            const encoder = new TextEncoder();
            await writer.write(encoder.encode(message));
            await writer.close();

        } catch (error) {
            console.warn('QUIC progress save failed, falling back to HTTP:', error);
            await savePositionViaHttp(position);
        }
    }

    /**
     * Save position synchronously (for beforeunload)
     * @param {number} position - Current position in seconds
     *
     * NOTE: sendBeacon automatically includes cookies for same-origin requests.
     * The session cookie will be sent because API_BASE is same-origin.
     * This is the recommended way to send analytics on page unload as it's:
     * - Guaranteed to be sent even if page closes
     * - Non-blocking (doesn't delay page close)
     * - Automatically handled by the browser
     */
    function savePositionSync(position) {
        if (!currentVideo) return;

        // FIX: Validate duration before sending to prevent NaN
        const duration = (typeof currentVideo.duration === 'number' && !isNaN(currentVideo.duration))
            ? Math.floor(currentVideo.duration)
            : 0;

        const data = JSON.stringify({
            position: Math.floor(position) || 0,
            duration: duration
        });

        // Use sendBeacon for reliable delivery (cookies are sent automatically for same-origin)
        navigator.sendBeacon(
            `${API_BASE}/history/${currentVideo.id}`,
            new Blob([data], { type: 'application/json' })
        );
    }

    // ============================================================================
    // Controls Visibility
    // ============================================================================

    /**
     * Show controls and reset hide timer
     */
    function showControls() {
        videoWrapper.classList.add('controls-visible');
        resetControlsTimeout();
    }

    /**
     * Hide controls
     */
    function hideControls() {
        if (!videoPlayer.paused) {
            videoWrapper.classList.remove('controls-visible');
        }
    }

    /**
     * Reset controls hide timeout
     */
    function resetControlsTimeout() {
        if (controlsTimeout) {
            clearTimeout(controlsTimeout);
        }
        controlsTimeout = setTimeout(hideControls, CONTROLS_HIDE_DELAY);
    }

    // ============================================================================
    // Event Listeners
    // ============================================================================

    /**
     * Set up event listeners
     */
    function setupEventListeners() {
        // Resume modal buttons
        resumeBtn.addEventListener('click', () => {
            startPlayback(savedPosition);
        });

        restartBtn.addEventListener('click', () => {
            startPlayback(0);
        });

        // Video events
        videoPlayer.addEventListener('loadedmetadata', () => {
            console.log('Video loaded, duration:', videoPlayer.duration);
            totalTimeSpan.textContent = formatTime(videoPlayer.duration);

            // FIX: Sync volume slider with video's actual volume on load
            volumeSlider.value = videoPlayer.volume;
            updateVolumeIcon();
        });

        videoPlayer.addEventListener('canplay', () => {
            hideLoading();
        });

        videoPlayer.addEventListener('waiting', () => {
            showLoading();
        });

        videoPlayer.addEventListener('playing', () => {
            hideLoading();
            updatePlayPauseIcon(true);
            startPositionTracking();
        });

        videoPlayer.addEventListener('pause', () => {
            updatePlayPauseIcon(false);
        });

        videoPlayer.addEventListener('ended', () => {
            // Save completion - FIX: Validate duration before saving
            const finalPosition = (videoPlayer.duration && !isNaN(videoPlayer.duration))
                ? videoPlayer.duration
                : videoPlayer.currentTime;
            savePosition(finalPosition);
            stopPositionTracking();
            updatePlayPauseIcon(false);
        });

        videoPlayer.addEventListener('error', (e) => {
            // FIX: Provide more detailed error information
            const error = videoPlayer.error;
            let errorMessage = 'Failed to play video';

            if (error) {
                switch (error.code) {
                    case MediaError.MEDIA_ERR_ABORTED:
                        errorMessage = 'Video playback was aborted';
                        break;
                    case MediaError.MEDIA_ERR_NETWORK:
                        errorMessage = 'Network error while loading video';
                        break;
                    case MediaError.MEDIA_ERR_DECODE:
                        errorMessage = 'Video decoding error';
                        break;
                    case MediaError.MEDIA_ERR_SRC_NOT_SUPPORTED:
                        errorMessage = 'Video format not supported';
                        break;
                }
                console.error('Video error:', error.code, error.message);
            } else {
                console.error('Video error:', e);
            }

            hideLoading();
            showError(errorMessage);
        });

        // Time update for progress bar
        videoPlayer.addEventListener('timeupdate', updateProgressBar);

        // Buffer progress
        videoPlayer.addEventListener('progress', updateBufferedBar);

        // Save position when user seeks (debounced to prevent flooding)
        videoPlayer.addEventListener('seeked', () => {
            savePositionDebounced(videoPlayer.currentTime);
        });

        // Fullscreen change - FIX: Handle vendor prefixes
        const fullscreenChangeHandler = () => {
            const isFullscreen = !!(document.fullscreenElement ||
                                    document.webkitFullscreenElement ||
                                    document.mozFullScreenElement ||
                                    document.msFullscreenElement);
            updateFullscreenIcon(isFullscreen);
        };

        document.addEventListener('fullscreenchange', fullscreenChangeHandler);
        document.addEventListener('webkitfullscreenchange', fullscreenChangeHandler);
        document.addEventListener('mozfullscreenchange', fullscreenChangeHandler);
        document.addEventListener('MSFullscreenChange', fullscreenChangeHandler);

        // Save position when page unloads
        window.addEventListener('beforeunload', () => {
            if (videoPlayer && videoPlayer.currentTime > 0) {
                savePositionSync(videoPlayer.currentTime);
            }
            // Close WebTransport connection - FIX: Add try-catch to prevent unload errors
            if (webTransport) {
                try {
                    webTransport.close();
                } catch (e) {
                    // Ignore errors during unload - connection will be closed anyway
                }
            }
        });

        // Keyboard shortcuts
        document.addEventListener('keydown', handleKeyboard);

        // Mouse movement for controls visibility
        videoWrapper.addEventListener('mousemove', showControls);
        videoWrapper.addEventListener('mouseleave', () => {
            if (!videoPlayer.paused) {
                hideControls();
            }
        });
    }

    /**
     * Set up custom controls event listeners
     */
    function setupCustomControls() {
        // Play/Pause button
        playPauseBtn.addEventListener('click', togglePlay);

        // Rewind button
        rewindBtn.addEventListener('click', () => seek(-10));

        // Forward button
        forwardBtn.addEventListener('click', () => seek(10));

        // Volume button
        volumeBtn.addEventListener('click', toggleMute);

        // Volume slider
        volumeSlider.addEventListener('input', (e) => {
            videoPlayer.volume = parseFloat(e.target.value);
            updateVolumeIcon();
        });

        // Fullscreen button
        fullscreenBtn.addEventListener('click', toggleFullscreen);

        // Progress bar click
        progressContainer.addEventListener('click', handleProgressSeek);

        // Progress bar drag
        let isDragging = false;
        progressContainer.addEventListener('mousedown', (e) => {
            isDragging = true;
            isSeeking = true;
            handleProgressSeek(e);
        });

        document.addEventListener('mousemove', (e) => {
            if (isDragging) {
                handleProgressSeek(e);
            }
            // Update tooltip on progress bar hover
            if (e.target === progressContainer || progressContainer.contains(e.target)) {
                updateTimeTooltip(e);
            }
        });

        document.addEventListener('mouseup', () => {
            if (isDragging) {
                isDragging = false;
                isSeeking = false;
            }
        });

        // Progress bar hover for tooltip
        progressContainer.addEventListener('mousemove', updateTimeTooltip);

        // FIX: Touch events for mobile progress bar seeking
        progressContainer.addEventListener('touchstart', (e) => {
            isDragging = true;
            isSeeking = true;
            const touch = e.touches[0];
            handleProgressSeekFromTouch(touch);
        }, { passive: true });

        document.addEventListener('touchmove', (e) => {
            if (isDragging && e.touches.length > 0) {
                const touch = e.touches[0];
                handleProgressSeekFromTouch(touch);
            }
        }, { passive: true });

        document.addEventListener('touchend', () => {
            if (isDragging) {
                isDragging = false;
                isSeeking = false;
            }
        });

        // FIX: Handle click vs double-click conflict
        // Use a timeout to distinguish between single click (play/pause) and double click (fullscreen)
        videoPlayer.addEventListener('click', (e) => {
            // Prevent event if controls are being clicked
            if (e.target !== videoPlayer) return;

            if (clickTimeout) {
                // Double click detected - cancel single click action
                clearTimeout(clickTimeout);
                clickTimeout = null;
            } else {
                // Wait to see if it's a double click
                clickTimeout = setTimeout(() => {
                    togglePlay();
                    clickTimeout = null;
                }, 200);  // 200ms window for double-click
            }
        });

        // Double-click to toggle fullscreen
        videoPlayer.addEventListener('dblclick', (e) => {
            if (e.target !== videoPlayer) return;

            // Cancel pending single-click action
            if (clickTimeout) {
                clearTimeout(clickTimeout);
                clickTimeout = null;
            }
            toggleFullscreen();
        });
    }

    /**
     * Handle keyboard shortcuts
     * @param {KeyboardEvent} e - Keyboard event
     */
    function handleKeyboard(e) {
        if (!videoPlayer) return;

        // Don't handle if user is typing in an input or editable element
        // FIX: Also check for contenteditable elements
        if (e.target.tagName === 'INPUT' ||
            e.target.tagName === 'TEXTAREA' ||
            e.target.isContentEditable) {
            return;
        }

        switch (e.key) {
            case ' ':
            case 'k':
                e.preventDefault();
                togglePlay();
                break;
            case 'ArrowLeft':
            case 'j':
                e.preventDefault();
                seek(-10);
                break;
            case 'ArrowRight':
            case 'l':
                e.preventDefault();
                seek(10);
                break;
            case 'ArrowUp':
                e.preventDefault();
                changeVolume(0.1);
                break;
            case 'ArrowDown':
                e.preventDefault();
                changeVolume(-0.1);
                break;
            case 'm':
                e.preventDefault();
                toggleMute();
                break;
            case 'f':
                e.preventDefault();
                toggleFullscreen();
                break;
            case '0':
            case '1':
            case '2':
            case '3':
            case '4':
            case '5':
            case '6':
            case '7':
            case '8':
            case '9':
                e.preventDefault();
                seekToPercent(parseInt(e.key) * 10);
                break;
            case 'Home':
                e.preventDefault();
                videoPlayer.currentTime = 0;
                break;
            case 'End':
                e.preventDefault();
                /**
                 * FIX: When jumping to the end, set to slightly before duration
                 * to ensure the 'ended' event fires correctly. Some browsers
                 * may not fire 'ended' if currentTime is set exactly to duration.
                 */
                if (videoPlayer.duration && !isNaN(videoPlayer.duration)) {
                    const nearEnd = Math.max(0, videoPlayer.duration - 0.1);
                    videoPlayer.currentTime = nearEnd;
                }
                break;
        }

        // Show controls when using keyboard
        showControls();
    }

    // ============================================================================
    // UI Helpers
    // ============================================================================

    /**
     * Show loading overlay
     */
    function showLoading() {
        loadingOverlay.style.display = 'flex';
    }

    /**
     * Hide loading overlay
     */
    function hideLoading() {
        loadingOverlay.style.display = 'none';
    }

    /**
     * Show error message
     * FIX: Also stops position tracking and clears timers to prevent further errors
     * @param {string} message - Error message
     */
    function showError(message) {
        // FIX: Stop all tracking and timers to prevent further errors
        stopPositionTracking();
        if (saveDebounceTimeout) {
            clearTimeout(saveDebounceTimeout);
            saveDebounceTimeout = null;
        }
        if (controlsTimeout) {
            clearTimeout(controlsTimeout);
            controlsTimeout = null;
        }
        if (seekingIndicatorTimeout) {
            clearTimeout(seekingIndicatorTimeout);
            seekingIndicatorTimeout = null;
        }
        if (clickTimeout) {
            clearTimeout(clickTimeout);
            clickTimeout = null;
        }

        hideLoading();
        loadingOverlay.innerHTML = `
            <div style="color: #e50914; font-size: 2rem;">&#9888;</div>
            <p>${escapeHtml(message)}</p>
            <button onclick="window.location.href='/videos.html'"
                    style="margin-top: 1rem; padding: 0.5rem 1rem;
                           background: #e50914; color: white;
                           border: none; border-radius: 4px; cursor: pointer;">
                Back to Videos
            </button>
        `;
        loadingOverlay.style.display = 'flex';
    }

    /**
     * Escape HTML to prevent XSS attacks
     * @param {string} text - Text to escape
     * @returns {string} - Escaped text
     */
    function escapeHtml(text) {
        const div = document.createElement('div');
        div.textContent = text;
        return div.innerHTML;
    }

    /**
     * Format time in seconds to MM:SS or HH:MM:SS
     * @param {number} seconds - Time in seconds
     * @returns {string} - Formatted time
     */
    function formatTime(seconds) {
        // FIX: Handle NaN, Infinity, and invalid values
        if (!seconds || seconds <= 0 || isNaN(seconds) || !isFinite(seconds)) {
            return '0:00';
        }

        const hours = Math.floor(seconds / 3600);
        const minutes = Math.floor((seconds % 3600) / 60);
        const secs = Math.floor(seconds % 60);

        if (hours > 0) {
            return `${hours}:${minutes.toString().padStart(2, '0')}:${secs.toString().padStart(2, '0')}`;
        }
        return `${minutes}:${secs.toString().padStart(2, '0')}`;
    }

    // ============================================================================
    // Initialize on DOM ready
    // ============================================================================
    if (document.readyState === 'loading') {
        document.addEventListener('DOMContentLoaded', init);
    } else {
        init();
    }
})();
