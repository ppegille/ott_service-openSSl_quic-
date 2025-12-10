/**
 * HOFLIX - Videos Page JavaScript
 * Handles video list display and recommendations
 */

(function() {
    'use strict';

    // DOM Elements
    const userInfo = document.getElementById('user-info');
    const logoutBtn = document.getElementById('logout-btn');
    const recommendationsSection = document.getElementById('recommendations');
    const videosGrid = document.getElementById('videos-grid');

    // API Configuration
    const API_BASE = '/api';

    // State
    let currentUser = null;
    let videos = [];

    /**
     * Initialize the videos page
     */
    async function init() {
        // Check authentication
        const isAuthenticated = await checkAuth();
        if (!isAuthenticated) {
            window.location.href = '/';
            return;
        }

        // Set up event listeners
        logoutBtn.addEventListener('click', handleLogout);

        // Handle navbar scroll effect
        window.addEventListener('scroll', handleScroll);

        // Load content
        await Promise.all([
            loadRecommendations(),
            loadAllVideos()
        ]);
    }

    /**
     * Check authentication status
     * @returns {Promise<boolean>} - Whether user is authenticated
     */
    async function checkAuth() {
        try {
            const response = await fetch(`${API_BASE}/videos`, {
                method: 'GET',
                credentials: 'include'
            });

            if (response.ok) {
                // Try to get user info from sessionStorage
                const storedUser = sessionStorage.getItem('user');
                if (storedUser) {
                    try {
                        currentUser = JSON.parse(storedUser);
                        /*
                         * BUG FIX: Validate parsed user object before using.
                         * If sessionStorage is corrupted or tampered with,
                         * username could be missing or not a string.
                         */
                        if (currentUser && typeof currentUser.username === 'string') {
                            userInfo.textContent = `Welcome, ${currentUser.username}`;
                        }
                    } catch (parseError) {
                        console.warn('Invalid user data in sessionStorage, clearing');
                        sessionStorage.removeItem('user');
                        currentUser = null;
                    }
                }
                return true;
            }
            return false;
        } catch (error) {
            console.error('Auth check failed:', error);
            return false;
        }
    }

    /**
     * Handle logout
     */
    async function handleLogout() {
        try {
            await fetch(`${API_BASE}/logout`, {
                method: 'POST',
                credentials: 'include'
            });
        } catch (error) {
            console.error('Logout error:', error);
        }

        // Clear stored user data
        sessionStorage.removeItem('user');

        // Redirect to login
        window.location.href = '/';
    }

    /**
     * Handle scroll for navbar effect
     */
    function handleScroll() {
        const navbar = document.querySelector('.navbar');
        if (window.scrollY > 50) {
            navbar.classList.add('scrolled');
        } else {
            navbar.classList.remove('scrolled');
        }
    }

    /**
     * Load recommendations
     */
    async function loadRecommendations() {
        try {
            const response = await fetch(`${API_BASE}/recommendations`, {
                method: 'GET',
                credentials: 'include'
            });

            if (!response.ok) {
                throw new Error('Failed to load recommendations');
            }

            const data = await response.json();

            // Clear section
            recommendationsSection.innerHTML = '';

            // Render "Continue Watching" section
            const watching = data.watching || [];
            if (watching.length > 0) {
                const watchingRow = createRecommendationRow('Continue Watching', watching);
                recommendationsSection.appendChild(watchingRow);
            }

            // Render "Recently Added" section
            const recent = data.recent || [];
            if (recent.length > 0) {
                const recentRow = createRecommendationRow('Recently Added', recent);
                recommendationsSection.appendChild(recentRow);
            }

        } catch (error) {
            console.error('Failed to load recommendations:', error);
        }
    }

    /**
     * Create a recommendation row
     * @param {string} title - Section title
     * @param {Array} videos - Array of video objects
     * @returns {HTMLElement} - Recommendation row element
     */
    function createRecommendationRow(title, videos) {
        const row = document.createElement('div');
        row.className = 'recommendation-row';

        row.innerHTML = `
            <h2 class="section-title">${title}</h2>
            <div class="recommendation-scroll">
                ${videos.map(video => createVideoCard(video, true)).join('')}
            </div>
        `;

        // Add click handlers
        row.querySelectorAll('.video-card').forEach((card, index) => {
            card.addEventListener('click', () => handleVideoClick(videos[index]));
        });

        return row;
    }

    /**
     * Load all videos
     */
    async function loadAllVideos() {
        try {
            // Show loading skeletons
            videosGrid.innerHTML = Array(8).fill(0).map(() => `
                <div class="video-card">
                    <div class="video-thumbnail skeleton skeleton-card"></div>
                    <div class="video-info">
                        <div class="skeleton" style="height: 1rem; width: 80%; margin-bottom: 0.5rem;"></div>
                        <div class="skeleton" style="height: 0.75rem; width: 50%;"></div>
                    </div>
                </div>
            `).join('');

            const response = await fetch(`${API_BASE}/videos`, {
                method: 'GET',
                credentials: 'include'
            });

            if (!response.ok) {
                throw new Error('Failed to load videos');
            }

            const data = await response.json();
            videos = data.videos || [];

            // Render videos
            if (videos.length === 0) {
                videosGrid.innerHTML = `
                    <div class="empty-state">
                        <div class="empty-state-icon">🎬</div>
                        <p class="empty-state-text">No videos available</p>
                    </div>
                `;
            } else {
                videosGrid.innerHTML = videos.map(video => createVideoCard(video)).join('');

                // Add click handlers
                videosGrid.querySelectorAll('.video-card').forEach((card, index) => {
                    card.addEventListener('click', () => handleVideoClick(videos[index]));
                });
            }

        } catch (error) {
            console.error('Failed to load videos:', error);
            videosGrid.innerHTML = `
                <div class="empty-state">
                    <div class="empty-state-icon">⚠️</div>
                    <p class="empty-state-text">Failed to load videos. Please try again.</p>
                </div>
            `;
        }
    }

    /**
     * Create a video card HTML
     * @param {Object} video - Video object
     * @param {boolean} showProgress - Whether to show progress bar
     * @returns {string} - Video card HTML
     */
    function createVideoCard(video, showProgress = false) {
        const duration = formatDuration(video.duration);
        const progress = video.progress || 0;
        const progressPercent = video.duration > 0 ? (progress / video.duration) * 100 : 0;

        const thumbnailHtml = video.thumbnail_path
            ? `<img src="${video.thumbnail_path}" alt="${escapeHtml(video.title)}" loading="lazy">`
            : `<div class="thumbnail-placeholder">🎬</div>`;

        const progressHtml = showProgress && progressPercent > 0
            ? `<div class="video-progress"><div class="video-progress-bar" style="width: ${progressPercent}%"></div></div>`
            : '';

        return `
            <div class="video-card" data-video-id="${video.id}">
                <div class="video-thumbnail">
                    ${thumbnailHtml}
                    <span class="video-duration">${duration}</span>
                    ${progressHtml}
                    <div class="play-overlay">
                        <div class="play-icon"></div>
                    </div>
                </div>
                <div class="video-info">
                    <h3 class="video-card-title">${escapeHtml(video.title)}</h3>
                    <div class="video-meta">
                        <span>${formatFileSize(video.file_size)}</span>
                    </div>
                </div>
            </div>
        `;
    }

    /**
     * Handle video card click
     * @param {Object} video - Video object
     */
    function handleVideoClick(video) {
        // Validate video object and id
        if (!video || typeof video.id !== 'number' || video.id <= 0) {
            console.error('Invalid video object');
            return;
        }

        // Store video info for player page
        sessionStorage.setItem('currentVideo', JSON.stringify(video));

        // Navigate to player
        window.location.href = `/player?v=${encodeURIComponent(video.id)}`;
    }

    /**
     * Format duration in seconds to HH:MM:SS or MM:SS
     * @param {number} seconds - Duration in seconds
     * @returns {string} - Formatted duration
     */
    function formatDuration(seconds) {
        if (!seconds || seconds <= 0) return '0:00';

        const hours = Math.floor(seconds / 3600);
        const minutes = Math.floor((seconds % 3600) / 60);
        const secs = Math.floor(seconds % 60);

        if (hours > 0) {
            return `${hours}:${minutes.toString().padStart(2, '0')}:${secs.toString().padStart(2, '0')}`;
        }
        return `${minutes}:${secs.toString().padStart(2, '0')}`;
    }

    /**
     * Format file size to human readable format
     * @param {number} bytes - File size in bytes
     * @returns {string} - Formatted file size
     */
    function formatFileSize(bytes) {
        if (!bytes || bytes <= 0) return '0 B';

        const units = ['B', 'KB', 'MB', 'GB'];
        let size = bytes;
        let unitIndex = 0;

        while (size >= 1024 && unitIndex < units.length - 1) {
            size /= 1024;
            unitIndex++;
        }

        return `${size.toFixed(1)} ${units[unitIndex]}`;
    }

    /**
     * Escape HTML to prevent XSS
     * @param {string} str - String to escape
     * @returns {string} - Escaped string
     */
    function escapeHtml(str) {
        if (!str) return '';
        const div = document.createElement('div');
        div.textContent = str;
        return div.innerHTML;
    }

    // Initialize on DOM ready
    if (document.readyState === 'loading') {
        document.addEventListener('DOMContentLoaded', init);
    } else {
        init();
    }
})();
