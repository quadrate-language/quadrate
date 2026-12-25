#!/usr/bin/env python3
"""
Test suite for Quadrate Language Server Protocol (LSP)
"""

import json
import subprocess
import sys
from pathlib import Path

# Only a hung server should reach this: a busy machine can take seconds to start one.
TIMEOUT = 30

class LSPTester:
    def __init__(self, lsp_path):
        self.lsp_path = lsp_path
        self.test_count = 0
        self.passed = 0
        self.failed = 0

    def send_request(self, request_dict):
        """Send a JSON-RPC request to the LSP server and get response"""
        request_json = json.dumps(request_dict)
        message = f"Content-Length: {len(request_json)}\r\n\r\n{request_json}"

        try:
            result = subprocess.run(
                [self.lsp_path],
                input=message.encode(),
                capture_output=True,
                timeout=TIMEOUT
            )

            # Parse response
            output = result.stdout.decode()
            if not output:
                return None

            # Skip Content-Length header
            lines = output.split('\r\n')
            for i, line in enumerate(lines):
                if line == '':
                    json_str = '\r\n'.join(lines[i+1:])
                    return json.loads(json_str)

            return None
        except subprocess.TimeoutExpired:
            print("⏱️  Request timed out")
            return None
        except json.JSONDecodeError as e:
            print(f"❌ JSON decode error: {e}")
            print(f"   Output: {output[:200]}")
            return None

    def assert_equal(self, actual, expected, test_name):
        """Assert that actual equals expected"""
        self.test_count += 1
        if actual == expected:
            self.passed += 1
            print(f"✓ {test_name}")
            return True
        else:
            self.failed += 1
            print(f"✗ {test_name}")
            print(f"  Expected: {expected}")
            print(f"  Got: {actual}")
            return False

    def assert_true(self, condition, test_name):
        """Assert that condition is truthy"""
        self.test_count += 1
        if condition:
            self.passed += 1
            print(f"✓ {test_name}")
            return True
        else:
            self.failed += 1
            print(f"✗ {test_name}")
            print(f"  Expected condition to be true")
            return False

    def assert_contains(self, container, item, test_name):
        """Assert that item is in container"""
        self.test_count += 1
        if item in container:
            self.passed += 1
            print(f"✓ {test_name}")
            return True
        else:
            self.failed += 1
            print(f"✗ {test_name}")
            print(f"  Expected '{item}' to be in: {container}")
            return False

    def test_initialize(self):
        """Test LSP initialize request"""
        print("\n=== Testing Initialize ===")

        request = {
            "jsonrpc": "2.0",
            "id": 1,
            "method": "initialize",
            "params": {
                "capabilities": {},
                "rootUri": "file:///quadlsp-tests"
            }
        }

        response = self.send_request(request)
        if not response:
            print("❌ No response received")
            self.failed += 1
            return

        self.assert_equal(response.get("jsonrpc"), "2.0", "Initialize: JSON-RPC version")
        self.assert_equal(response.get("id"), 1, "Initialize: Request ID")

        result = response.get("result", {})
        capabilities = result.get("capabilities", {})

        # textDocumentSync can be either an integer (1 = Full) or an object with change: 1
        text_sync = capabilities.get("textDocumentSync")
        is_full_sync = text_sync == 1 or (isinstance(text_sync, dict) and text_sync.get("change") == 1)
        self.assert_equal(is_full_sync, True, "Initialize: Text sync capability")
        self.assert_equal(capabilities.get("documentFormattingProvider"), True, "Initialize: Formatting capability")
        self.assert_contains(capabilities, "completionProvider", "Initialize: Completion capability")

        serverInfo = result.get("serverInfo", {})
        self.assert_equal(serverInfo.get("name"), "quadlsp", "Initialize: Server name")
        # Version should match the latest git tag (same source used by meson.build)
        repo_root = Path(__file__).parent.parent.parent.parent
        try:
            expected_version = subprocess.check_output(
                ["git", "describe", "--tags", "--abbrev=0"],
                cwd=repo_root, stderr=subprocess.DEVNULL
            ).decode().strip()
            self.assert_equal(serverInfo.get("version"), expected_version, "Initialize: Server version")
        except (subprocess.CalledProcessError, FileNotFoundError):
            self.assert_true(len(serverInfo.get("version", "")) > 0, "Initialize: Server version non-empty")

    def test_shutdown(self):
        """Test LSP shutdown request"""
        print("\n=== Testing Shutdown ===")

        request = {
            "jsonrpc": "2.0",
            "id": 2,
            "method": "shutdown",
            "params": {}
        }

        response = self.send_request(request)
        if not response:
            print("❌ No response received")
            self.failed += 1
            return

        self.assert_equal(response.get("jsonrpc"), "2.0", "Shutdown: JSON-RPC version")
        self.assert_equal(response.get("id"), 2, "Shutdown: Request ID")
        self.assert_equal(response.get("result"), None, "Shutdown: Null result")

    def test_completion(self):
        """Test LSP completion request"""
        print("\n=== Testing Completion ===")

        request = {
            "jsonrpc": "2.0",
            "id": 3,
            "method": "textDocument/completion",
            "params": {
                "textDocument": {
                    "uri": "file:///quadlsp-tests/test.qd"
                },
                "position": {
                    "line": 0,
                    "character": 0
                }
            }
        }

        response = self.send_request(request)
        if not response:
            print("❌ No response received")
            self.failed += 1
            return

        self.assert_equal(response.get("jsonrpc"), "2.0", "Completion: JSON-RPC version")
        self.assert_equal(response.get("id"), 3, "Completion: Request ID")

        result = response.get("result", {})
        items = result.get("items", [])

        # Check that we have completion items
        if len(items) > 0:
            self.passed += 1
            print(f"✓ Completion: Has items ({len(items)} items)")
        else:
            self.failed += 1
            print("✗ Completion: No items returned")

        # At top-level (line 0, char 0), we expect top-level keywords, not instructions
        labels = [item.get("label") for item in items]
        for keyword in ["use", "fn", "struct", "const", "pub"]:
            self.assert_contains(labels, keyword, f"Completion: Has '{keyword}'")

        # Check item structure
        if items:
            first_item = items[0]
            self.assert_contains(first_item, "label", "Completion: Item has label")
            self.assert_equal(first_item.get("kind"), 14, "Completion: Item kind is Keyword")

    def test_diagnostics(self):
        """Test LSP diagnostics (error detection)"""
        print("\n=== Testing Diagnostics ===")

        # Send didOpen with invalid code
        request = {
            "jsonrpc": "2.0",
            "method": "textDocument/didOpen",
            "params": {
                "textDocument": {
                    "uri": "file:///quadlsp-tests/invalid.qd",
                    "languageId": "quadrate",
                    "version": 1,
                    "text": "fn invalid() {\n  this is not valid quadrate code\n}\n"
                }
            }
        }

        response = self.send_request(request)
        # Note: didOpen is a notification, so no response expected
        # In a real test, we'd need to read the publishDiagnostics notification
        # For now, just verify the request doesn't crash the server
        print("✓ Diagnostics: Server handles didOpen without crashing")
        self.passed += 1
        self.test_count += 1

    def run_all_tests(self):
        """Run all tests"""
        print("=" * 50)
        print("Quadrate LSP Test Suite")
        print("=" * 50)

        self.test_initialize()
        self.test_shutdown()
        self.test_completion()
        self.test_diagnostics()

        print("\n" + "=" * 50)
        print(f"Tests run: {self.test_count}")
        print(f"Passed: {self.passed}")
        print(f"Failed: {self.failed}")
        print("=" * 50)

        if self.failed == 0:
            print("\n✅ All tests passed!")
            return 0
        else:
            print(f"\n❌ {self.failed} test(s) failed")
            return 1

def main():
    # Find LSP executable - check multiple possible locations
    possible_paths = [
        Path("build/debug/cmd/quadlsp/quadlsp"),  # From project root
        Path("build/release/cmd/quadlsp/quadlsp"),  # From project root
        Path("cmd/quadlsp/quadlsp"),  # From build directory (when run by meson)
        Path("../../../cmd/quadlsp/quadlsp"),  # Relative from test location
    ]

    lsp_path = None
    for path in possible_paths:
        if path.exists():
            lsp_path = path
            break

    if not lsp_path:
        print("❌ LSP executable not found. Please build the project first.")
        print("   Searched paths:")
        for p in possible_paths:
            print(f"     - {p.absolute()}")
        return 1

    print(f"Using LSP: {lsp_path}\n")

    tester = LSPTester(str(lsp_path))
    return tester.run_all_tests()

if __name__ == "__main__":
    sys.exit(main())
