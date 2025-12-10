#!/usr/bin/env python3
"""
HOFLIX - API Test Script
Version: 1.3
Description: Tests API endpoints for the HOFLIX streaming platform
Changes: v1.3 - Fixed fake health check test, narrowed exception handling
         v1.2 - Fixed logout to properly clear session cookies
"""

import json
import re
import sys
import time
import urllib3
from concurrent.futures import ThreadPoolExecutor, as_completed
from typing import Optional, Dict, Any, List, Tuple

# Disable SSL warnings for self-signed certificates
urllib3.disable_warnings(urllib3.exceptions.InsecureRequestWarning)

# Try to import requests, fall back to urllib3 if not available
try:
    import requests
    HAS_REQUESTS = True
except ImportError:
    HAS_REQUESTS = False
    print("[WARN] 'requests' library not available, using urllib3")

# Configuration
BASE_URL = "https://localhost"
QUIC_URL = "https://localhost:8443"

# Test accounts (must exist in database)
TEST_USERS = [
    {"username": "testuser", "password": "password123"},
    {"username": "admin", "password": "admin1234"},
]


class ApiTester:
    """API testing class for HOFLIX"""

    def __init__(self, base_url: str):
        self.base_url = base_url.rstrip('/')
        self.session_cookie = None
        self.user_info = None
        if HAS_REQUESTS:
            self.session = requests.Session()
            self.session.verify = False
        else:
            # Parse host and port from base_url for urllib3 fallback
            from urllib.parse import urlparse
            parsed = urlparse(self.base_url)
            host = parsed.hostname or 'localhost'
            port = parsed.port or (443 if parsed.scheme == 'https' else 80)
            self.http = urllib3.HTTPSConnectionPool(
                host, port,
                cert_reqs='CERT_NONE',
                assert_hostname=False
            )

    def _request(self, method: str, endpoint: str,
                 data: Optional[Dict] = None,
                 headers: Optional[Dict] = None) -> Tuple[int, Dict]:
        """Make HTTP request"""
        url = f"{self.base_url}{endpoint}"
        req_headers = headers.copy() if headers else {}

        if HAS_REQUESTS:
            # requests.Session automatically handles cookies, no manual Cookie header needed
            if method == 'GET':
                resp = self.session.get(url, headers=req_headers, verify=False)
            elif method == 'POST':
                req_headers['Content-Type'] = 'application/json'
                resp = self.session.post(
                    url,
                    json=data,
                    headers=req_headers,
                    verify=False
                )
            else:
                raise ValueError(f"Unsupported method: {method}")

            try:
                body = resp.json()
            except (json.JSONDecodeError, ValueError):
                body = {"raw": resp.text[:500]}

            # Track session cookie for logging/debugging (session handles it automatically)
            if 'session_id' in resp.cookies:
                self.session_cookie = resp.cookies['session_id']

            return resp.status_code, body
        else:
            # Fallback to urllib3 - requires manual cookie handling
            if self.session_cookie:
                req_headers['Cookie'] = f"session_id={self.session_cookie}"

            body = json.dumps(data).encode() if data else None
            if body:
                req_headers['Content-Type'] = 'application/json'

            resp = self.http.request(
                method, endpoint,
                body=body,
                headers=req_headers
            )

            # Extract session cookie from Set-Cookie header
            set_cookie = resp.headers.get('Set-Cookie', '')
            if 'session_id=' in set_cookie:
                match = re.search(r'session_id=([^;]+)', set_cookie)
                if match:
                    self.session_cookie = match.group(1)

            try:
                result = json.loads(resp.data.decode())
            except (json.JSONDecodeError, ValueError, UnicodeDecodeError):
                result = {"raw": resp.data.decode('utf-8', errors='replace')[:500]}

            return resp.status, result

    def login(self, username: str, password: str) -> Tuple[bool, str]:
        """Test login endpoint"""
        status, body = self._request('POST', '/api/login', {
            "username": username,
            "password": password
        })

        if status == 200:
            self.user_info = body.get('user')
            return True, f"Login successful: {username}"
        elif status == 429:
            lockout = body.get('lockout_remaining', 'unknown')
            return False, f"Account locked for {lockout}s"
        else:
            return False, f"Login failed: {body.get('error', 'Unknown error')}"

    def logout(self) -> Tuple[bool, str]:
        """Test logout endpoint"""
        status, body = self._request('POST', '/api/logout')

        if status == 200:
            self.session_cookie = None
            self.user_info = None
            # Clear session cookies for requests library
            if HAS_REQUESTS:
                self.session.cookies.clear()
            return True, "Logout successful"
        else:
            return False, f"Logout failed: {body.get('error', 'Unknown error')}"

    def verify_session(self) -> Tuple[bool, str]:
        """Test session verification"""
        status, body = self._request('GET', '/api/verify-session')

        if status == 200:
            return True, f"Session valid: user_id={body.get('user_id')}"
        else:
            return False, f"Session invalid: {body.get('error', 'Unknown error')}"

    def get_videos(self) -> Tuple[bool, str]:
        """Test video list endpoint"""
        status, body = self._request('GET', '/api/videos')

        if status == 200:
            videos = body.get('videos', [])
            return True, f"Retrieved {len(videos)} videos"
        elif status == 401:
            return False, "Unauthorized: Session required"
        else:
            return False, f"Failed: {body.get('error', 'Unknown error')}"

    def get_video(self, video_id: int) -> Tuple[bool, str]:
        """Test single video endpoint"""
        status, body = self._request('GET', f'/api/videos/{video_id}')

        if status == 200:
            title = body.get('video', {}).get('title', 'Unknown')
            return True, f"Video {video_id}: {title}"
        elif status == 404:
            return False, f"Video {video_id} not found"
        else:
            return False, f"Failed: {body.get('error', 'Unknown error')}"

    def get_history(self) -> Tuple[bool, str]:
        """Test watch history endpoint"""
        status, body = self._request('GET', '/api/history')

        if status == 200:
            history = body.get('history', [])
            return True, f"Retrieved {len(history)} history entries"
        elif status == 401:
            return False, "Unauthorized"
        else:
            return False, f"Failed: {body.get('error', 'Unknown error')}"

    def save_history(self, video_id: int, position: int) -> Tuple[bool, str]:
        """Test save watch position"""
        status, body = self._request('POST', f'/api/history/{video_id}', {
            "position": position,
            "duration": 3600
        })

        if status == 200:
            return True, f"Saved position {position}s for video {video_id}"
        elif status == 401:
            return False, "Unauthorized"
        else:
            return False, f"Failed: {body.get('error', 'Unknown error')}"

    def get_recommendations(self) -> Tuple[bool, str]:
        """Test recommendations endpoint"""
        status, body = self._request('GET', '/api/recommendations')

        if status == 200:
            recs = body.get('recommendations', [])
            return True, f"Retrieved {len(recs)} recommendations"
        elif status == 401:
            return False, "Unauthorized"
        else:
            return False, f"Failed: {body.get('error', 'Unknown error')}"


class TestRunner:
    """Test runner with result tracking"""

    def __init__(self):
        self.total = 0
        self.passed = 0
        self.failed = 0
        self.results: List[Dict] = []

    def run_test(self, name: str, test_func, *args, **kwargs) -> bool:
        """Run a single test"""
        self.total += 1
        print(f"[TEST] {name}...", end=" ")

        try:
            success, message = test_func(*args, **kwargs)
            if success:
                self.passed += 1
                print(f"PASSED - {message}")
            else:
                self.failed += 1
                print(f"FAILED - {message}")

            self.results.append({
                "name": name,
                "success": success,
                "message": message
            })
            return success

        except Exception as e:
            self.failed += 1
            print(f"ERROR - {str(e)}")
            self.results.append({
                "name": name,
                "success": False,
                "message": f"Exception: {str(e)}"
            })
            return False

    def print_summary(self):
        """Print test summary"""
        print("\n" + "=" * 50)
        print("TEST SUMMARY")
        print("=" * 50)
        print(f"Total:  {self.total}")
        print(f"Passed: {self.passed}")
        print(f"Failed: {self.failed}")

        if self.failed == 0:
            print("\nALL TESTS PASSED!")
        else:
            print("\nSOME TESTS FAILED!")
            print("\nFailed tests:")
            for result in self.results:
                if not result['success']:
                    print(f"  - {result['name']}: {result['message']}")

        print("=" * 50)


def run_single_user_tests(base_url: str, user: Dict) -> Dict:
    """Run tests for a single user"""
    tester = ApiTester(base_url)
    runner = TestRunner()

    # Authentication tests
    runner.run_test(
        f"Login ({user['username']})",
        tester.login, user['username'], user['password']
    )

    runner.run_test(
        "Session verification",
        tester.verify_session
    )

    # Video API tests
    runner.run_test(
        "Get video list",
        tester.get_videos
    )

    runner.run_test(
        "Get video details (ID=1)",
        tester.get_video, 1
    )

    # History tests
    runner.run_test(
        "Save watch position",
        tester.save_history, 1, 120
    )

    runner.run_test(
        "Get watch history",
        tester.get_history
    )

    # Recommendations test
    runner.run_test(
        "Get recommendations",
        tester.get_recommendations
    )

    # Logout test
    runner.run_test(
        "Logout",
        tester.logout
    )

    # Post-logout tests (should fail - access denied is the expected behavior)
    def test_access_denied():
        success, msg = tester.get_videos()
        if not success:
            return True, "Correctly denied access after logout"
        else:
            return False, "Should have been denied access after logout"

    runner.run_test(
        "Access after logout (expect denial)",
        test_access_denied
    )

    return {
        "user": user['username'],
        "total": runner.total,
        "passed": runner.passed,
        "failed": runner.failed
    }


def run_concurrent_tests(base_url: str, users: List[Dict], num_concurrent: int = 2):
    """Run concurrent tests with multiple users"""
    print(f"\n{'=' * 50}")
    print(f"CONCURRENT ACCESS TEST ({num_concurrent} users)")
    print("=" * 50)

    with ThreadPoolExecutor(max_workers=num_concurrent) as executor:
        futures = {
            executor.submit(run_single_user_tests, base_url, users[i % len(users)]): i
            for i in range(num_concurrent)
        }

        results = []
        for future in as_completed(futures):
            try:
                result = future.result()
                results.append(result)
                print(f"User {result['user']}: {result['passed']}/{result['total']} passed")
            except Exception as e:
                print(f"Concurrent test error: {e}")

    return results


def run_stress_test(base_url: str, user: Dict, num_requests: int = 50):
    """Run stress test with rapid API calls"""
    print(f"\n{'=' * 50}")
    print(f"STRESS TEST ({num_requests} requests)")
    print("=" * 50)

    tester = ApiTester(base_url)

    # Login first
    success, msg = tester.login(user['username'], user['password'])
    if not success:
        print(f"Login failed: {msg}")
        return

    start_time = time.time()
    successes = 0
    failures = 0

    for i in range(num_requests):
        try:
            success, _ = tester.get_videos()
            if success:
                successes += 1
            else:
                failures += 1
        except (ConnectionError, TimeoutError, OSError) as e:
            # Network-related errors only - don't catch KeyboardInterrupt/SystemExit
            failures += 1

        if (i + 1) % 10 == 0:
            print(f"  Progress: {i + 1}/{num_requests}")

    elapsed = time.time() - start_time
    rps = num_requests / elapsed

    print(f"\nResults:")
    print(f"  Total requests: {num_requests}")
    print(f"  Successes: {successes}")
    print(f"  Failures: {failures}")
    print(f"  Time: {elapsed:.2f}s")
    print(f"  Requests/sec: {rps:.2f}")

    tester.logout()


def main():
    """Main entry point"""
    import argparse

    parser = argparse.ArgumentParser(description='HOFLIX API Test Suite')
    parser.add_argument('--url', default=BASE_URL, help='Base URL')
    parser.add_argument('--quick', action='store_true', help='Quick smoke test')
    parser.add_argument('--full', action='store_true', help='Full test suite')
    parser.add_argument('--concurrent', type=int, default=0,
                        help='Number of concurrent users')
    parser.add_argument('--stress', type=int, default=0,
                        help='Number of stress test requests')

    args = parser.parse_args()

    print("=" * 50)
    print("HOFLIX API Test Suite")
    print("=" * 50)
    print(f"Base URL: {args.url}")
    print()

    # Quick smoke test
    if args.quick or not (args.full or args.concurrent or args.stress):
        print("Running quick smoke test...")
        tester = ApiTester(args.url)
        runner = TestRunner()

        # Real health check - verify server is accessible
        def health_check():
            try:
                status, body = tester._request('GET', '/')
                if status == 200:
                    return True, f"Server accessible (HTTP {status})"
                else:
                    return False, f"Server returned HTTP {status}"
            except Exception as e:
                return False, f"Server unreachable: {e}"

        runner.run_test("Health check (home page)", health_check)
        runner.run_test(
            "Login",
            tester.login, TEST_USERS[0]['username'], TEST_USERS[0]['password']
        )
        runner.run_test("Get videos", tester.get_videos)
        runner.run_test("Logout", tester.logout)

        runner.print_summary()

    # Full test suite
    if args.full:
        print("\nRunning full test suite...")
        for user in TEST_USERS:
            print(f"\n--- Testing with user: {user['username']} ---")
            result = run_single_user_tests(args.url, user)
            print(f"Result: {result['passed']}/{result['total']} passed")

    # Concurrent test
    if args.concurrent > 0:
        run_concurrent_tests(args.url, TEST_USERS, args.concurrent)

    # Stress test
    if args.stress > 0:
        run_stress_test(args.url, TEST_USERS[0], args.stress)

    print("\nTest completed.")


if __name__ == "__main__":
    main()
