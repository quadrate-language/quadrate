#!/usr/bin/env python3
"""
Extended test suite for Quadrate Language Server Protocol (LSP)
Covers edge cases, document notifications and published diagnostics.
Bad framing, unknown methods and huge documents are in test_lsp_robustness.py.
"""

import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

# Only a hung server should reach this: a busy machine can take seconds to start one.
TIMEOUT = 30


def frame(message):
    body = json.dumps(message).encode()
    return b"Content-Length: %d\r\n\r\n" % len(body) + body


def notification(method, params):
    return {"jsonrpc": "2.0", "method": method, "params": params}


def did_open(uri, text):
    return notification("textDocument/didOpen", {
        "textDocument": {"uri": uri, "languageId": "quadrate", "version": 1, "text": text}})


# quadlint is a separate program that may not be on PATH, so its warnings are
# switched off: what these tests check is the server's own diagnostics.
INIT = {"jsonrpc": "2.0", "id": 1, "method": "initialize",
        "params": {"processId": None, "rootUri": None, "capabilities": {},
                   "initializationOptions": {"lint": {"enabled": False}}}}


class ExtendedLSPTester:
    def __init__(self, lsp_path):
        self.lsp_path = lsp_path
        self.test_count = 0
        self.passed = 0
        self.failed = 0

    def send_request(self, request_dict, timeout=TIMEOUT):
        """Send a JSON-RPC request to the LSP server and get response"""
        request_json = json.dumps(request_dict)
        message = f"Content-Length: {len(request_json)}\r\n\r\n{request_json}"

        try:
            result = subprocess.run(
                [self.lsp_path],
                input=message.encode(),
                capture_output=True,
                timeout=timeout
            )

            output = result.stdout.decode()
            if not output:
                return None

            # Parse response
            lines = output.split('\r\n')
            for i, line in enumerate(lines):
                if line == '':
                    json_str = '\r\n'.join(lines[i+1:])
                    return json.loads(json_str)

            return None
        except subprocess.TimeoutExpired:
            return {"error": "timeout"}
        except json.JSONDecodeError as e:
            return {"error": f"json_decode: {e}"}

    def assert_test(self, condition, test_name):
        """Assert a test condition"""
        self.test_count += 1
        if condition:
            self.passed += 1
            print(f"  ✓ {test_name}")
            return True
        else:
            self.failed += 1
            print(f"  ✗ {test_name}")
            return False

    def survives(self, messages, test_name):
        """Send messages to one server, which must exit by itself and not on a
        signal. Returns everything it sent back, or [] if it did not survive."""
        data = b"".join(frame(m) for m in [INIT] + messages)
        try:
            result = subprocess.run([self.lsp_path], input=data, capture_output=True, timeout=TIMEOUT)
        except subprocess.TimeoutExpired:
            self.assert_test(False, f"{test_name} (server hung)")
            return []
        if result.returncode < 0:
            self.assert_test(False, f"{test_name} (server died on signal {-result.returncode})")
            return []
        self.assert_test(True, test_name)

        responses = []
        rest = result.stdout
        while rest:
            header, _, rest = rest.partition(b"\r\n\r\n")
            length = int(header.split(b":")[1])
            responses.append(json.loads(rest[:length]))
            rest = rest[length:]
        return responses

    @staticmethod
    def published(responses, uri):
        """The diagnostics list of each publishDiagnostics sent for uri, in order"""
        return [r["params"]["diagnostics"] for r in responses
                if r.get("method") == "textDocument/publishDiagnostics" and r["params"]["uri"] == uri]

    def test_unset_env_constant(self):
        """env() of an unset variable is no error, in the document, a sibling or a module"""
        print("\n=== Testing env() Of An Unset Variable ===")

        with tempfile.TemporaryDirectory() as root:
            os.makedirs(os.path.join(root, "envmod"))
            for name, constant in (("envmod/module.qd", "KEY"), ("sibling.qd", "SIB")):
                with open(os.path.join(root, name), "w") as f:
                    f.write(f'pub const {constant} = env("QD_TEST_UNSET")\n')
            uri = f"file://{root}/main.qd"
            text = ('use envmod\n\nconst A = env("QD_TEST_UNSET")\n\nfn main() {\n'
                    '\tA print\n\tSIB print\n\tenvmod::KEY print\n}\n')
            with open(os.path.join(root, "main.qd"), "w") as f:
                f.write(text)
            responses = self.survives([
                did_open(uri, text),
                {"jsonrpc": "2.0", "id": 2, "method": "textDocument/hover", "params": {
                    "textDocument": {"uri": uri}, "position": {"line": 7, "character": 10}}},
                {"jsonrpc": "2.0", "id": 3, "method": "shutdown"},
                {"jsonrpc": "2.0", "method": "exit"}], "Server handles the document")
            published = self.published(responses, uri)
            self.assert_test(bool(published) and not any(published), f"No diagnostics: {published}")
            hover = next((r.get("result") for r in responses if r.get("id") == 2), None)
            self.assert_test('env("QD_TEST_UNSET")' in str(hover), f"Hover finds the module's constant: {hover}")

    def test_other_files_errors(self):
        """An error in a sibling or a module is not shown in the open document; its own is"""
        print("\n=== Testing Errors In Other Files ===")

        others = {
            "type error in a sibling": ("lib.qd", '\n\n\n\n\nfn f( -- x:i64) { "a" 1.0 - }\n'),
            "unknown type in a sibling's signature": ("lib.qd", "\n\n\nfn f(x:Nope -- ) { drop }\n"),
            "duplicate field in a sibling": ("lib.qd", "\n\n\nstruct S { a:i64 a:i64 }\n"),
            "unknown type in a module's signature": ("m/module.qd", "\n\n\npub fn f(x:Nope -- ) { drop }\n"),
        }
        for what, (name, source) in others.items():
            with tempfile.TemporaryDirectory() as root:
                os.makedirs(os.path.join(root, "m"))
                with open(os.path.join(root, name), "w") as f:
                    f.write(source)
                use = "use m\n" if name.startswith("m/") else ""
                uri = f"file://{root}/main.qd"
                for body, expected in (("1 print", []), ("nosuch", [len(use.splitlines())])):
                    text = f"{use}fn main() {{ {body} }}\n"
                    with open(os.path.join(root, "main.qd"), "w") as f:
                        f.write(text)
                    published = self.published(self.survives([
                        did_open(uri, text),
                        {"jsonrpc": "2.0", "id": 2, "method": "shutdown"},
                        {"jsonrpc": "2.0", "method": "exit"}], f"Server handles {what}"), uri)
                    lines = [d["range"]["start"]["line"] for d in published[-1]
                             if d["severity"] == 1] if published else None
                    self.assert_test(lines == expected, f"{what}, '{body}': errors at {expected}: {published}")

    def test_initialize_twice(self):
        """Test calling initialize twice"""
        print("\n=== Testing Duplicate Initialize ===")

        request = {
            "jsonrpc": "2.0",
            "id": 1,
            "method": "initialize",
            "params": {
                "capabilities": {},
                "rootUri": "file:///quadlsp-tests"
            }
        }

        # First initialize
        response1 = self.send_request(request)
        self.assert_test(response1 is not None, "First initialize succeeds")

        # Second initialize (should also work in our stateless implementation)
        request["id"] = 2
        response2 = self.send_request(request)
        self.assert_test(response2 is not None, "Second initialize doesn't crash")

    def test_request_without_id(self):
        """Test notification (request without ID)"""
        print("\n=== Testing Notification (No ID) ===")

        responses = self.survives([did_open("file:///quadlsp-tests/test.qd", "fn main() { 5 10 + print }")],
                                  "Notification doesn't crash server")
        replies = [r for r in responses if "method" not in r]
        self.assert_test([r.get("id") for r in replies] == [1], "Only initialize gets a response")

    def test_completion_with_invalid_position(self):
        """Test completion with out-of-bounds position"""
        print("\n=== Testing Completion with Invalid Position ===")

        request = {
            "jsonrpc": "2.0",
            "id": 3,
            "method": "textDocument/completion",
            "params": {
                "textDocument": {
                    "uri": "file:///quadlsp-tests/test.qd"
                },
                "position": {
                    "line": 99999,
                    "character": 99999
                }
            }
        }

        response = self.send_request(request)
        # Should still return completions
        self.assert_test(response is not None, "Completion with invalid position doesn't crash")
        if response and "result" in response:
            self.assert_test(True, "Returns result despite invalid position")

    def test_multiple_sequential_requests(self):
        """Test multiple requests in sequence"""
        print("\n=== Testing Sequential Requests ===")

        success = True
        for i in range(5):
            request = {
                "jsonrpc": "2.0",
                "id": i + 100,
                "method": "textDocument/completion",
                "params": {
                    "textDocument": {"uri": f"file:///quadlsp-tests/test{i}.qd"},
                    "position": {"line": 0, "character": 0}
                }
            }

            response = self.send_request(request)
            if response is None or "result" not in response:
                success = False
                break

        self.assert_test(success, "All sequential requests succeed")

    def test_text_document_lifecycle(self):
        """Test document open, change, save sequence"""
        print("\n=== Testing Document Lifecycle ===")

        uri = "file:///quadlsp-tests/lifecycle.qd"
        responses = self.survives([
            did_open(uri, "fn before() {}"),
            notification("textDocument/didChange", {
                "textDocument": {"uri": uri, "version": 2},
                "contentChanges": [{"text": "fn after() {}"}]}),
            notification("textDocument/didSave", {"textDocument": {"uri": uri}}),
            {"jsonrpc": "2.0", "id": 2, "method": "textDocument/documentSymbol",
             "params": {"textDocument": {"uri": uri}}},
        ], "Open, change and save don't crash server")
        symbols = next((r.get("result") for r in responses if r.get("id") == 2), None) or []
        names = [symbol["name"] for symbol in symbols]
        self.assert_test(names == ["after"], f"Changed text is kept after save (symbols: {names})")

    def test_completion_items_structure(self):
        """Test detailed completion items structure"""
        print("\n=== Testing Completion Items Structure ===")

        # At top-level (line 0, char 0), we expect top-level keywords
        request = {
            "jsonrpc": "2.0",
            "id": 10,
            "method": "textDocument/completion",
            "params": {
                "textDocument": {"uri": "file:///quadlsp-tests/test.qd"},
                "position": {"line": 0, "character": 0}
            }
        }

        response = self.send_request(request)
        if response and "result" in response:
            result = response["result"]
            items = result.get("items", [])

            # At top-level, we expect 6 keywords: use, fn, test, struct, const, pub
            self.assert_test(len(items) >= 6, f"Has sufficient completions ({len(items)})")
            self.assert_test(result.get("isIncomplete") == False, "Completion list is complete")

            # Check each item has required fields
            all_valid = all(
                "label" in item and "kind" in item
                for item in items
            )
            self.assert_test(all_valid, "All items have required fields")

            # Check for top-level keywords
            labels = [item["label"] for item in items]
            top_level = ["use", "fn", "struct", "const", "pub"]
            found = sum(1 for kw in top_level if kw in labels)
            self.assert_test(found >= 5, f"Contains top-level keywords ({found}/5)")

            # Check for test keyword
            self.assert_test("test" in labels, "Contains 'test' keyword")

            # Item kind should be Keyword (14) for top-level completions
            keyword_items = [item for item in items if item.get("kind") == 14]
            self.assert_test(len(keyword_items) >= 5, f"Items have Keyword kind ({len(keyword_items)})")

    def test_formatting_request(self):
        """Test document formatting"""
        print("\n=== Testing Formatting ===")

        request = {
            "jsonrpc": "2.0",
            "id": 20,
            "method": "textDocument/formatting",
            "params": {
                "textDocument": {"uri": "file:///quadlsp-tests/format.qd"},
                "options": {
                    "tabSize": 4,
                    "insertSpaces": False
                }
            }
        }

        response = self.send_request(request)
        self.assert_test(response is not None, "Formatting request returns response")
        if response:
            self.assert_test("result" in response, "Response has result field")
            # Result might be empty array (stub implementation)
            self.assert_test(isinstance(response.get("result", []), list), "Result is an array")

    def test_diagnostics_with_valid_code(self):
        """Test diagnostics with valid Quadrate code"""
        print("\n=== Testing Diagnostics (Valid Code) ===")

        valid_code = """fn main() {
    5 10 +
    print
}"""

        uri = "file:///quadlsp-tests/valid.qd"
        published = self.published(self.survives([did_open(uri, valid_code)], "Valid code doesn't crash server"), uri)
        self.assert_test(published == [[]], f"Valid code publishes an empty diagnostics list (got {published})")

    def test_diagnostics_with_invalid_code(self):
        """Test diagnostics with invalid Quadrate code"""
        print("\n=== Testing Diagnostics (Invalid Code) ===")

        invalid_code = """fn broken() {
    this is not valid syntax at all
    random words here
}"""

        uri = "file:///quadlsp-tests/invalid.qd"
        published = self.published(self.survives([did_open(uri, invalid_code)], "Invalid code doesn't crash server"), uri)
        self.assert_test(len(published) == 1 and len(published[0]) > 0, "Invalid code publishes diagnostics")
        line = published[0][0]["range"]["start"]["line"] if published and published[0] else None
        self.assert_test(line == 1, f"First diagnostic is on the first bad line (got {line}, 0-based)")

    def test_empty_document(self):
        """Test with empty document"""
        print("\n=== Testing Empty Document ===")

        uri = "file:///quadlsp-tests/empty.qd"
        responses = self.survives([
            did_open(uri, ""),
            {"jsonrpc": "2.0", "id": 30, "method": "textDocument/completion",
             "params": {"textDocument": {"uri": uri}, "position": {"line": 0, "character": 0}}},
        ], "Empty document doesn't crash server")
        self.assert_test(any(r.get("id") == 30 and "result" in r for r in responses),
                         "Completion works on empty document")

    def test_special_characters_in_uri(self):
        """Test URIs with special characters"""
        print("\n=== Testing Special Characters in URI ===")

        special_uris = [
            "file:///quadlsp-tests/test%20file.qd",  # Space encoded
            "file:///quadlsp-tests/test-file.qd",    # Hyphen
            "file:///quadlsp-tests/test_file.qd",    # Underscore
            "file:///quadlsp-tests/test.test.qd",    # Multiple dots
        ]

        success = 0
        for uri in special_uris:
            request = {
                "jsonrpc": "2.0",
                "id": 40 + success,
                "method": "textDocument/completion",
                "params": {
                    "textDocument": {"uri": uri},
                    "position": {"line": 0, "character": 0}
                }
            }

            response = self.send_request(request)
            if response is not None:
                success += 1

        self.assert_test(success >= 3, f"Handles special URI characters ({success}/4)")

    def test_initialize_capabilities_detailed(self):
        """Test detailed initialize response capabilities"""
        print("\n=== Testing Detailed Capabilities ===")

        request = {
            "jsonrpc": "2.0",
            "id": 1,
            "method": "initialize",
            "params": {
                "processId": 12345,
                "rootUri": "file:///home/user/project",
                "capabilities": {
                    "textDocument": {
                        "completion": {
                            "completionItem": {
                                "snippetSupport": True
                            }
                        }
                    }
                }
            }
        }

        response = self.send_request(request)
        if response and "result" in response:
            caps = response["result"].get("capabilities", {})

            self.assert_test("textDocumentSync" in caps, "Has textDocumentSync capability")
            # textDocumentSync can be either an integer (1 = Full) or an object with change: 1
            text_sync = caps.get("textDocumentSync")
            is_full_sync = text_sync == 1 or (isinstance(text_sync, dict) and text_sync.get("change") == 1)
            self.assert_test(is_full_sync, "Text sync is Full (1)")
            self.assert_test("documentFormattingProvider" in caps, "Has formatting capability")
            self.assert_test("completionProvider" in caps, "Has completion capability")

            server_info = response["result"].get("serverInfo", {})
            self.assert_test(server_info.get("name") == "quadlsp", "Server name correct")
            self.assert_test("version" in server_info, "Has version")

    def test_utf8_in_documents(self):
        """Test UTF-8 characters in documents"""
        print("\n=== Testing UTF-8 Support ===")

        utf8_code = """fn main() {
    // Комментарий по-русски
    // コメント in 日本語
    // Commentaire en français
    5 10 + print
}"""

        uri = "file:///quadlsp-tests/utf8.qd"
        published = self.published(self.survives([did_open(uri, utf8_code)], "UTF-8 content doesn't crash server"), uri)
        self.assert_test(published == [[]], f"UTF-8 comments publish no diagnostics (got {published})")

    def run_all_tests(self):
        """Run all extended tests"""
        print("=" * 60)
        print("Quadrate LSP Extended Test Suite")
        print("=" * 60)

        # Protocol tests
        self.test_initialize_twice()
        self.test_unset_env_constant()
        self.test_other_files_errors()
        self.test_request_without_id()

        # Completion tests
        self.test_completion_with_invalid_position()
        self.test_completion_items_structure()

        # Document tests
        self.test_text_document_lifecycle()
        self.test_empty_document()
        self.test_utf8_in_documents()

        # Diagnostics tests
        self.test_diagnostics_with_valid_code()
        self.test_diagnostics_with_invalid_code()

        # Formatting tests
        self.test_formatting_request()

        # Edge cases
        self.test_multiple_sequential_requests()
        self.test_special_characters_in_uri()
        self.test_initialize_capabilities_detailed()

        print("\n" + "=" * 60)
        print(f"Tests run:    {self.test_count}")
        print(f"Passed:       {self.passed}")
        print(f"Failed:       {self.failed}")
        print("=" * 60)

        if self.failed == 0:
            print("\n✅ All extended tests passed!")
            return 0
        else:
            print(f"\n❌ {self.failed} test(s) failed")
            return 1

def main():
    # Find LSP executable
    possible_paths = [
        Path("build/debug/cmd/quadlsp/quadlsp"),
        Path("build/release/cmd/quadlsp/quadlsp"),
        Path("cmd/quadlsp/quadlsp"),
        Path("../../../cmd/quadlsp/quadlsp"),
    ]

    lsp_path = None
    for path in possible_paths:
        if path.exists():
            lsp_path = path
            break

    if not lsp_path:
        print("❌ LSP executable not found. Please build the project first.")
        return 1

    print(f"Using LSP: {lsp_path}\n")

    tester = ExtendedLSPTester(str(lsp_path))
    return tester.run_all_tests()

if __name__ == "__main__":
    sys.exit(main())
