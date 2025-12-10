/**
 * HOFLIX - Login Page JavaScript
 * Handles user authentication via the backend API
 */

(function() {
    'use strict';

    // DOM Elements
    const loginForm = document.getElementById('login-form');
    const usernameInput = document.getElementById('username');
    const passwordInput = document.getElementById('password');
    const errorMessage = document.getElementById('error-message');
    /*
     * BUG FIX: Add null check before accessing loginForm.querySelector.
     * If loginForm is null (e.g., page structure changed), this would throw.
     */
    const submitBtn = loginForm ? loginForm.querySelector('button[type="submit"]') : null;

    // API Configuration
    const API_BASE = '/api';

    /**
     * Initialize the login page
     */
    function init() {
        /*
         * BUG FIX: Validate required DOM elements before initializing.
         * Prevents cryptic errors if the HTML structure is modified.
         */
        if (!loginForm || !usernameInput || !passwordInput || !errorMessage || !submitBtn) {
            console.error('Login page: Required DOM elements not found');
            return;
        }

        // Check if already logged in
        checkExistingSession();

        // Set up event listeners
        loginForm.addEventListener('submit', handleLogin);
        usernameInput.addEventListener('input', clearError);
        passwordInput.addEventListener('input', clearError);
    }

    /**
     * Check if user already has a valid session
     */
    async function checkExistingSession() {
        try {
            const response = await fetch(`${API_BASE}/videos`, {
                method: 'GET',
                credentials: 'include'
            });

            if (response.ok) {
                // Already logged in, redirect to videos
                window.location.href = '/videos';
            }
        } catch (error) {
            // Not logged in, stay on login page
            console.log('No existing session');
        }
    }

    /**
     * Handle login form submission
     * @param {Event} event - Form submit event
     */
    async function handleLogin(event) {
        event.preventDefault();

        const username = usernameInput.value.trim();
        const password = passwordInput.value;

        // Basic validation
        if (!username || !password) {
            showError('Please enter both username and password');
            return;
        }

        if (username.length < 4) {
            showError('Username must be at least 4 characters');
            return;
        }

        if (password.length < 8) {
            showError('Password must be at least 8 characters');
            return;
        }

        // Disable submit button
        setLoading(true);

        try {
            const response = await fetch(`${API_BASE}/login`, {
                method: 'POST',
                headers: {
                    'Content-Type': 'application/json'
                },
                credentials: 'include',
                body: JSON.stringify({ username, password })
            });

            /*
             * BUG FIX: Wrap response.json() in try-catch.
             * If the server returns non-JSON (e.g., nginx error page, proxy timeout),
             * response.json() will throw an exception that crashes the login handler.
             */
            let data;
            try {
                data = await response.json();
            } catch (jsonError) {
                console.error('Failed to parse response as JSON:', jsonError);
                showError('Server returned invalid response. Please try again.');
                return;
            }

            if (response.ok) {
                // Login successful
                console.log('Login successful:', data.message);

                // Store user info in sessionStorage for display
                if (data.user) {
                    sessionStorage.setItem('user', JSON.stringify(data.user));
                }

                // Redirect to videos page
                window.location.href = '/videos';
            } else {
                // Login failed
                handleLoginError(response.status, data);
            }
        } catch (error) {
            console.error('Login error:', error);
            showError('Connection error. Please try again.');
        } finally {
            setLoading(false);
        }
    }

    /**
     * Handle login error responses
     * @param {number} status - HTTP status code
     * @param {Object} data - Response data
     */
    function handleLoginError(status, data) {
        switch (status) {
            case 401:
                showError(data.error || 'Invalid username or password');
                break;
            case 400:
                showError(data.error || 'Invalid request. Please check your input.');
                break;
            case 429:
                // Account locked (backend returns 429 with lockout_remaining)
                if (data.lockout_remaining) {
                    const minutes = Math.ceil(data.lockout_remaining / 60);
                    showError(`Account locked. Try again in ${minutes} minute(s).`);
                } else {
                    showError(data.error || 'Too many attempts. Please wait before trying again.');
                }
                break;
            case 500:
                showError('Server error. Please try again later.');
                break;
            default:
                showError(data.error || 'Login failed. Please try again.');
        }
    }

    /**
     * Show error message
     * @param {string} message - Error message to display
     */
    function showError(message) {
        errorMessage.textContent = message;
        errorMessage.style.display = 'block';

        // Shake animation
        errorMessage.style.animation = 'none';
        errorMessage.offsetHeight; // Trigger reflow
        errorMessage.style.animation = 'shake 0.5s ease';
    }

    /**
     * Clear error message
     */
    function clearError() {
        errorMessage.style.display = 'none';
        errorMessage.textContent = '';
    }

    /**
     * Set loading state
     * @param {boolean} loading - Whether to show loading state
     */
    function setLoading(loading) {
        submitBtn.disabled = loading;
        submitBtn.textContent = loading ? 'Signing in...' : 'Login';
    }

    // Add shake animation for error
    const style = document.createElement('style');
    style.textContent = `
        @keyframes shake {
            0%, 100% { transform: translateX(0); }
            10%, 30%, 50%, 70%, 90% { transform: translateX(-5px); }
            20%, 40%, 60%, 80% { transform: translateX(5px); }
        }
    `;
    document.head.appendChild(style);

    // Initialize on DOM ready
    if (document.readyState === 'loading') {
        document.addEventListener('DOMContentLoaded', init);
    } else {
        init();
    }
})();
