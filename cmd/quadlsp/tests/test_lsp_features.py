#!/usr/bin/env python3
"""
Feature-specific tests for Quadrate LSP
Tests hover, go-to-definition, find references, document symbols,
code actions, workspace symbols, and inlay hints
"""

import json
import re
import subprocess
import sys
import tempfile
from pathlib import Path

# Only a hung server should reach this: a busy machine can take seconds to start one.
TIMEOUT = 30

class LSPFeatureTester:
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

    # ============================================================================
    # Hover tests
    # ============================================================================

    def test_hover_on_instruction(self):
        """Test hover over a built-in instruction"""
        print("\n=== Testing Hover on Instruction ===")

        request = {
            "jsonrpc": "2.0",
            "id": 1,
            "method": "textDocument/hover",
            "params": {
                "textDocument": {"uri": "file:///quadlsp-tests/test.qd"},
                "position": {"line": 0, "character": 5}  # Should be over some content
            }
        }

        response = self.send_request(request)
        self.assert_test(response is not None, "Hover request returns response")
        if response:
            self.assert_test("result" in response, "Response has result field")
            # Result might be null if no hover info available at position
            self.assert_test(True, "Hover request handled without crash")

    def test_hover_on_keyword(self):
        """Test hover over a language keyword"""
        print("\n=== Testing Hover on Keyword ===")

        request = {
            "jsonrpc": "2.0",
            "id": 2,
            "method": "textDocument/hover",
            "params": {
                "textDocument": {"uri": "file:///quadlsp-tests/test.qd"},
                "position": {"line": 0, "character": 0}
            }
        }

        response = self.send_request(request)
        self.assert_test(response is not None, "Hover on keyword returns response")

    def test_hover_empty_position(self):
        """Test hover on position with no content"""
        print("\n=== Testing Hover on Empty Position ===")

        request = {
            "jsonrpc": "2.0",
            "id": 3,
            "method": "textDocument/hover",
            "params": {
                "textDocument": {"uri": "file:///quadlsp-tests/test.qd"},
                "position": {"line": 100, "character": 100}
            }
        }

        response = self.send_request(request)
        self.assert_test(response is not None, "Hover on empty position doesn't crash")

    # ============================================================================
    # Go to definition tests
    # ============================================================================

    def test_definition_basic(self):
        """Test go-to-definition request"""
        print("\n=== Testing Go To Definition ===")

        request = {
            "jsonrpc": "2.0",
            "id": 10,
            "method": "textDocument/definition",
            "params": {
                "textDocument": {"uri": "file:///quadlsp-tests/test.qd"},
                "position": {"line": 0, "character": 5}
            }
        }

        response = self.send_request(request)
        self.assert_test(response is not None, "Definition request returns response")
        if response:
            self.assert_test("result" in response, "Response has result field")

    def test_definition_out_of_bounds(self):
        """Test definition request with out-of-bounds position"""
        print("\n=== Testing Definition Out of Bounds ===")

        request = {
            "jsonrpc": "2.0",
            "id": 11,
            "method": "textDocument/definition",
            "params": {
                "textDocument": {"uri": "file:///quadlsp-tests/test.qd"},
                "position": {"line": 9999, "character": 9999}
            }
        }

        response = self.send_request(request)
        self.assert_test(response is not None, "Out-of-bounds definition doesn't crash")

    # ============================================================================
    # Find references tests
    # ============================================================================

    def test_references_basic(self):
        """Test find references request"""
        print("\n=== Testing Find References ===")

        request = {
            "jsonrpc": "2.0",
            "id": 20,
            "method": "textDocument/references",
            "params": {
                "textDocument": {"uri": "file:///quadlsp-tests/test.qd"},
                "position": {"line": 0, "character": 5},
                "context": {"includeDeclaration": True}
            }
        }

        response = self.send_request(request)
        self.assert_test(response is not None, "References request returns response")
        if response:
            self.assert_test("result" in response, "Response has result field")

    def test_references_include_declaration(self):
        """Test references with includeDeclaration option"""
        print("\n=== Testing References includeDeclaration ===")

        request = {
            "jsonrpc": "2.0",
            "id": 21,
            "method": "textDocument/references",
            "params": {
                "textDocument": {"uri": "file:///quadlsp-tests/test.qd"},
                "position": {"line": 0, "character": 0},
                "context": {"includeDeclaration": False}
            }
        }

        response = self.send_request(request)
        self.assert_test(response is not None, "References with includeDeclaration=false works")

    # ============================================================================
    # Document symbols tests
    # ============================================================================

    def test_document_symbols_basic(self):
        """Test document symbols request"""
        print("\n=== Testing Document Symbols ===")

        request = {
            "jsonrpc": "2.0",
            "id": 30,
            "method": "textDocument/documentSymbol",
            "params": {
                "textDocument": {"uri": "file:///quadlsp-tests/test.qd"}
            }
        }

        response = self.send_request(request)
        self.assert_test(response is not None, "Document symbols request returns response")
        if response:
            self.assert_test("result" in response, "Response has result field")
            result = response.get("result", [])
            self.assert_test(isinstance(result, list), "Result is a list")

    def test_document_symbols_nonexistent_file(self):
        """Test document symbols for non-existent file"""
        print("\n=== Testing Document Symbols Non-Existent File ===")

        request = {
            "jsonrpc": "2.0",
            "id": 31,
            "method": "textDocument/documentSymbol",
            "params": {
                "textDocument": {"uri": "file:///nonexistent/path.qd"}
            }
        }

        response = self.send_request(request)
        self.assert_test(response is not None, "Non-existent file doesn't crash")

    # ============================================================================
    # Document highlight tests
    # ============================================================================

    def test_document_highlight_basic(self):
        """Test document highlight request"""
        print("\n=== Testing Document Highlight ===")

        request = {
            "jsonrpc": "2.0",
            "id": 40,
            "method": "textDocument/documentHighlight",
            "params": {
                "textDocument": {"uri": "file:///quadlsp-tests/test.qd"},
                "position": {"line": 0, "character": 5}
            }
        }

        response = self.send_request(request)
        self.assert_test(response is not None, "Document highlight returns response")
        if response:
            self.assert_test("result" in response, "Response has result field")

    def test_globals_of_other_files(self):
        """Whether a `->` stores to a neighbouring file's global follows every change to that file"""
        print("\n=== Testing Globals of Other Files ===")

        import os
        import tempfile

        with tempfile.TemporaryDirectory() as tmpdir:
            root = Path(os.path.realpath(tmpdir))
            proc = subprocess.Popen([self.lsp_path], stdin=subprocess.PIPE, stdout=subprocess.PIPE)

            def send(method, params, request_id=None):
                message = {"jsonrpc": "2.0", "method": method, "params": params}
                if request_id is not None:
                    message["id"] = request_id
                body = json.dumps(message).encode()
                proc.stdin.write(b"Content-Length: %d\r\n\r\n" % len(body) + body)
                proc.stdin.flush()
                while request_id is not None:
                    length = 0
                    while True:
                        line = proc.stdout.readline()
                        if not line:
                            raise RuntimeError("server closed its output")
                        if line == b"\r\n":
                            break
                        if line.lower().startswith(b"content-length:"):
                            length = int(line.split(b":")[1])
                    response = json.loads(proc.stdout.read(length))
                    if response.get("id") == request_id:
                        return response["result"]
                return None

            next_id = iter(range(2, 1000))
            main = root / "main.qd"
            lib = root / "lib.qd"

            def at_foo(method, **more):
                return send("textDocument/" + method, {"textDocument": {"uri": main.as_uri()},
                                                       "position": {"line": 0, "character": 18}, **more}, next(next_id))

            def is_global():
                """A global's uses in both functions of main.qd are highlighted, a local's in one"""
                return len(at_foo("documentHighlight")) == 3

            try:
                text = "fn main() { 2 -> foo foo drop }\nfn f() { 3 -> foo }\n"
                main.write_text(text)
                lib.write_text("var foo = 1\n")
                send("initialize", {"capabilities": {}, "rootUri": root.as_uri()}, 1)
                send("textDocument/didOpen", {"textDocument": {"uri": main.as_uri(), "languageId": "quadrate",
                                                               "version": 1, "text": text}})
                self.assert_test(is_global() and is_global(), "A neighbouring file's global is found, also again")
                found = at_foo("definition")
                self.assert_test(found and found["uri"] == lib.as_uri() and
                                 found["range"]["start"] == {"line": 0, "character": 4},
                                 "Definition goes to the `var` in the other file")

                # Same size and time: read again only once the notification tells
                stat = lib.stat()
                lib.write_text("var bar = 1\n")
                os.utime(lib, ns=(stat.st_atime_ns, stat.st_mtime_ns))
                self.assert_test(is_global(), "An unchanged file is not read again")
                send("workspace/didChangeWatchedFiles", {"changes": [{"uri": lib.as_uri(), "type": 2}]})
                self.assert_test(not is_global(), "didChangeWatchedFiles drops what is kept of a file")

                lib.write_text("\nvar foo = 10\n")
                self.assert_test(is_global(), "A file changed on disk is read again")

                doc = {"uri": lib.as_uri(), "languageId": "quadrate", "version": 1}
                send("textDocument/didOpen", {"textDocument": {**doc, "text": "var baz = 1\n"}})
                self.assert_test(not is_global(), "An open document replaces the file")
                send("textDocument/didChange", {"textDocument": {"uri": lib.as_uri(), "version": 2},
                                                "contentChanges": [{"text": "var foo = 1\n"}]})
                self.assert_test(is_global(), "A document change is seen")
                send("textDocument/didChange", {"textDocument": {"uri": lib.as_uri(), "version": 3},
                                                "contentChanges": [{"text": "var foo = 1\nfn main() { }\n"}]})
                self.assert_test(not is_global(), "A file that became a program of its own is left out")
                send("textDocument/didClose", {"textDocument": {"uri": lib.as_uri()}})
                self.assert_test(is_global(), "A closed document falls back to the file")

                lib.unlink()
                self.assert_test(not is_global(), "A deleted file is dropped")
                (root / "new.qd").write_text("var foo = 1\n")
                self.assert_test(is_global(), "A new file is found")
                changes = at_foo("rename", newName="zz")["changes"]
                self.assert_test({uri: len(edits) for uri, edits in changes.items()} ==
                                 {main.as_uri(): 3, (root / "new.qd").as_uri(): 1}, "Rename edits both files")
            finally:
                proc.kill()
                proc.communicate()

    # ============================================================================
    # Signature help tests
    # ============================================================================

    def test_signature_help_basic(self):
        """Test signature help request"""
        print("\n=== Testing Signature Help ===")

        request = {
            "jsonrpc": "2.0",
            "id": 50,
            "method": "textDocument/signatureHelp",
            "params": {
                "textDocument": {"uri": "file:///quadlsp-tests/test.qd"},
                "position": {"line": 0, "character": 5}
            }
        }

        response = self.send_request(request)
        self.assert_test(response is not None, "Signature help returns response")
        if response:
            self.assert_test("result" in response, "Response has result field")

    # ============================================================================
    # Folding range tests
    # ============================================================================

    def test_folding_range_basic(self):
        """Test folding range request"""
        print("\n=== Testing Folding Range ===")

        request = {
            "jsonrpc": "2.0",
            "id": 60,
            "method": "textDocument/foldingRange",
            "params": {
                "textDocument": {"uri": "file:///quadlsp-tests/test.qd"}
            }
        }

        response = self.send_request(request)
        self.assert_test(response is not None, "Folding range returns response")
        if response:
            self.assert_test("result" in response, "Response has result field")

    # ============================================================================
    # Code action tests
    # ============================================================================

    def test_code_action_basic(self):
        """Test code action request"""
        print("\n=== Testing Code Action Basic ===")

        request = {
            "jsonrpc": "2.0",
            "id": 70,
            "method": "textDocument/codeAction",
            "params": {
                "textDocument": {"uri": "file:///quadlsp-tests/test.qd"},
                "range": {
                    "start": {"line": 0, "character": 0},
                    "end": {"line": 0, "character": 10}
                },
                "context": {
                    "diagnostics": []
                }
            }
        }

        response = self.send_request(request)
        self.assert_test(response is not None, "Code action request returns response")
        if response:
            self.assert_test("result" in response, "Response has result field")
            result = response.get("result", [])
            self.assert_test(isinstance(result, list), "Result is a list")

    def test_code_action_with_diagnostic(self):
        """Test code action with diagnostic for unknown module"""
        print("\n=== Testing Code Action with Diagnostic ===")

        request = {
            "jsonrpc": "2.0",
            "id": 71,
            "method": "textDocument/codeAction",
            "params": {
                "textDocument": {"uri": "file:///quadlsp-tests/test.qd"},
                "range": {
                    "start": {"line": 0, "character": 0},
                    "end": {"line": 0, "character": 10}
                },
                "context": {
                    "diagnostics": [
                        {
                            "range": {
                                "start": {"line": 0, "character": 0},
                                "end": {"line": 0, "character": 10}
                            },
                            "message": "Unknown module 'math'",
                            "severity": 1
                        }
                    ]
                }
            }
        }

        response = self.send_request(request)
        self.assert_test(response is not None, "Code action with diagnostic returns response")
        if response:
            self.assert_test("result" in response, "Response has result field")

    def rename_edits(self, text, message, line, character):
        """Open `text`, ask for the fixes of a diagnostic at a position, and return
        [(title, text with the fix applied)]"""
        uri = "file:///quadlsp-tests/unused.qd"
        position = {"line": line, "character": character}
        diagnostic_range = {"start": position, "end": {"line": line, "character": character + 1}}
        messages = [
            {"jsonrpc": "2.0", "id": 1, "method": "initialize",
             "params": {"capabilities": {}, "initializationOptions": {"lint": {"enabled": False}}}},
            {"jsonrpc": "2.0", "method": "textDocument/didOpen",
             "params": {"textDocument": {"uri": uri, "languageId": "quadrate", "version": 1, "text": text}}},
            {"jsonrpc": "2.0", "id": 72, "method": "textDocument/codeAction",
             "params": {"textDocument": {"uri": uri}, "range": diagnostic_range,
                        "context": {"diagnostics": [
                            {"range": diagnostic_range, "message": message, "severity": 2}]}}},
        ]
        data = b""
        for request in messages:
            body = json.dumps(request).encode()
            data += b"Content-Length: %d\r\n\r\n" % len(body) + body
        rest = subprocess.run([self.lsp_path], input=data, capture_output=True, timeout=TIMEOUT).stdout
        actions = None
        while rest:
            header, _, rest = rest.partition(b"\r\n\r\n")
            length = int(header.split(b":")[1])
            response = json.loads(rest[:length])
            rest = rest[length:]
            if response.get("id") == 72:
                actions = response["result"]
        fixes = []
        for action in actions:
            [edit] = action["edit"]["changes"][uri]
            start, end = edit["range"]["start"], edit["range"]["end"]
            lines = text.split("\n")
            assert start["line"] == end["line"]
            # Columns are UTF-16 code units
            units = lines[start["line"]].encode("utf-16-le")
            units = (units[:start["character"] * 2] + edit["newText"].encode("utf-16-le") +
                     units[end["character"] * 2:])
            lines[start["line"]] = units.decode("utf-16-le")
            fixes.append((action["title"], "\n".join(lines)))
        return fixes

    def test_code_action_unused_variable(self):
        """Test the rename offered for an unused local or parameter"""
        print("\n=== Testing Code Action Unused Variable ===")

        # (what, text, message, line, character of the diagnostic, text after the fix or None)
        local = "Unused local variable 'foo'"
        cases = [
            ("local", "fn main() {\n\t5 -> foo\n}\n", local, 1, 3, "fn main() {\n\t5 -> _foo\n}\n"),
            ("local with no space", "fn main() { 5 ->foo }", local, 0, 14, "fn main() { 5 ->_foo }"),
            ("local on the next line", "fn main() { 5 ->\n\tfoo }", local, 0, 14, "fn main() { 5 ->\n\t_foo }"),
            ("local after wide characters", 'fn main() { "é😀" -> foo }', local, 0, 18, 'fn main() { "é😀" -> _foo }'),
            ("parameter", "def f(a:i64 foo:i64 -- ) { }", local, 0, 16, "def f(a:i64 _foo:i64 -- ) { }"),
            ("parameter named by its own message", "def f(foo:i64 -- ) { }", "Unused parameter 'foo'", 0, 10,
             "def f(_foo:i64 -- ) { }"),
            ("array parameter", "def f(foo:[]i64 -- ) { }", local, 0, 12, "def f(_foo:[]i64 -- ) { }"),
            ("function parameter", "def f(foo:fn(foo:i64 -- i64) -- ) { }", local, 0, 27,
             "def f(_foo:fn(foo:i64 -- i64) -- ) { }"),
            ("text that has changed", "fn main() { 5 -> food }", local, 0, 14, None),
            ("position past the end", "fn main() { 5 -> foo }", local, 7, 3, None),
        ]
        for what, text, message, line, character, expected in cases:
            fixes = self.rename_edits(text, message, line, character)
            wanted = [] if expected is None else [("Rename to '_foo' to suppress warning", expected)]
            if not self.assert_test(fixes == wanted, f"Unused {what}"):
                print(f"    got {fixes!r}")

    def test_code_action_unused_variable_from_quadlint(self):
        """Test that the fix is offered for what quadlint reports, and settles it"""
        print("\n=== Testing Code Action on quadlint's Unused Variable ===")

        beside = Path(self.lsp_path).resolve().parent
        quadlint = next((p for p in (beside / "quadlint", beside.parent / "quadlint" / "quadlint") if p.exists()), None)
        if quadlint is None:
            print("  (skipped: no quadlint beside quadlsp)")
            return

        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "main.qd"

            def lint(text):
                """[(line, column, message)] of the unused variables, 0-based"""
                path.write_text(text)
                result = subprocess.run([str(quadlint), str(path)], capture_output=True, text=True, timeout=TIMEOUT)
                found = re.findall(r":(\d+):(\d+): warning: (Unused (?:local|param).*)", result.stdout + result.stderr)
                return [(int(line) - 1, int(column) - 1, message) for line, column, message in found]

            text = ("def f(a:i64 bs:[]i64 g:fn(i64 -- i64) -- r:i64) {\n\ta\n}\n\n"
                    "fn main() {\n\t5 -> foo\n\t1 []i64 fn(x:i64 -- r:i64) { x } f print\n}\n")
            found = lint(text)
            self.assert_test(len(found) == 3, "quadlint reports the local and both parameters")
            for _ in range(len(found)):
                if not found:
                    break
                line, column, message = found[0]
                fixes = self.rename_edits(text, message, line, column)
                if not self.assert_test(len(fixes) == 1, f"A fix is offered for: {message}"):
                    break
                text = fixes[0][1]
                found = lint(text)
            self.assert_test(found == [], "No unused variable is left after the fixes")

    def test_code_action_empty_diagnostics(self):
        """Test code action with empty diagnostics"""
        print("\n=== Testing Code Action Empty Diagnostics ===")

        request = {
            "jsonrpc": "2.0",
            "id": 73,
            "method": "textDocument/codeAction",
            "params": {
                "textDocument": {"uri": "file:///quadlsp-tests/test.qd"},
                "range": {
                    "start": {"line": 5, "character": 0},
                    "end": {"line": 5, "character": 20}
                },
                "context": {
                    "diagnostics": []
                }
            }
        }

        response = self.send_request(request)
        self.assert_test(response is not None, "Empty diagnostics doesn't crash")

    # ============================================================================
    # Workspace symbols tests
    # ============================================================================

    def test_workspace_symbols_basic(self):
        """Test workspace symbols request"""
        print("\n=== Testing Workspace Symbols Basic ===")

        request = {
            "jsonrpc": "2.0",
            "id": 80,
            "method": "workspace/symbol",
            "params": {
                "query": ""
            }
        }

        response = self.send_request(request)
        self.assert_test(response is not None, "Workspace symbols request returns response")
        if response:
            self.assert_test("result" in response, "Response has result field")
            result = response.get("result", [])
            self.assert_test(isinstance(result, list), "Result is a list")

    def test_workspace_symbols_with_query(self):
        """Test workspace symbols with search query"""
        print("\n=== Testing Workspace Symbols with Query ===")

        request = {
            "jsonrpc": "2.0",
            "id": 81,
            "method": "workspace/symbol",
            "params": {
                "query": "test"
            }
        }

        response = self.send_request(request)
        self.assert_test(response is not None, "Workspace symbols with query returns response")
        if response:
            self.assert_test("result" in response, "Response has result field")

    def test_workspace_symbols_no_match(self):
        """Test workspace symbols with non-matching query"""
        print("\n=== Testing Workspace Symbols No Match ===")

        request = {
            "jsonrpc": "2.0",
            "id": 82,
            "method": "workspace/symbol",
            "params": {
                "query": "xyznonexistent123"
            }
        }

        response = self.send_request(request)
        self.assert_test(response is not None, "Non-matching query doesn't crash")
        if response:
            result = response.get("result", [])
            self.assert_test(isinstance(result, list), "Result is still a list")

    def test_workspace_symbols_special_chars(self):
        """Test workspace symbols with special characters in query"""
        print("\n=== Testing Workspace Symbols Special Chars ===")

        request = {
            "jsonrpc": "2.0",
            "id": 83,
            "method": "workspace/symbol",
            "params": {
                "query": "!@#$%"
            }
        }

        response = self.send_request(request)
        self.assert_test(response is not None, "Special characters don't crash")

    def test_workspace_symbols_with_root_uri(self):
        """Test workspace symbols with rootUri set during initialization"""
        print("\n=== Testing Workspace Symbols with Root URI ===")

        import tempfile
        import os

        # Create a temp directory with some .qd files
        with tempfile.TemporaryDirectory() as tmpdir:
            # Create a test file
            test_file = os.path.join(tmpdir, "test_module.qd")
            with open(test_file, "w") as f:
                f.write("def workspace_test_func(x:i64 -- y:i64) { x 2 * }\n")
                f.write("struct WorkspaceTestStruct { field:i64 }\n")

            # Initialize with rootUri - this tests that the server accepts rootUri
            init_request = {
                "jsonrpc": "2.0",
                "id": 1,
                "method": "initialize",
                "params": {
                    "capabilities": {},
                    "rootUri": f"file://{tmpdir}"
                }
            }

            response = self.send_request(init_request)
            self.assert_test(response is not None, "Initialize with rootUri succeeds")
            if response:
                self.assert_test("result" in response, "Response has result field")
                result = response.get("result", {})
                self.assert_test("capabilities" in result, "Server returns capabilities")

    def test_workspace_symbols_empty_query_response_format(self):
        """Test that workspace symbols response has correct format"""
        print("\n=== Testing Workspace Symbols Response Format ===")

        request = {
            "jsonrpc": "2.0",
            "id": 84,
            "method": "workspace/symbol",
            "params": {
                "query": ""
            }
        }

        response = self.send_request(request)
        self.assert_test(response is not None, "Empty query returns response")
        if response:
            self.assert_test("result" in response, "Response has result field")
            result = response.get("result", [])
            self.assert_test(isinstance(result, list), "Result is a list")
            # With no open documents in fresh process, result should be empty
            self.assert_test(len(result) == 0, "Empty result with no documents open")

    def test_workspace_symbols_partial_match(self):
        """Test that workspace symbols supports partial matching"""
        print("\n=== Testing Workspace Symbols Partial Match ===")

        # Test partial query - server should handle it gracefully
        request = {
            "jsonrpc": "2.0",
            "id": 85,
            "method": "workspace/symbol",
            "params": {
                "query": "ma"  # Partial match for "main" etc
            }
        }

        response = self.send_request(request)
        self.assert_test(response is not None, "Partial query returns response")
        if response:
            self.assert_test("result" in response, "Response has result field")
            # Result should be valid (empty list since no docs open)
            self.assert_test("error" not in response, "No error in response")

    def test_workspace_symbols_unicode_query(self):
        """Test workspace symbols with unicode characters in query"""
        print("\n=== Testing Workspace Symbols Unicode Query ===")

        request = {
            "jsonrpc": "2.0",
            "id": 86,
            "method": "workspace/symbol",
            "params": {
                "query": "test_日本語"
            }
        }

        response = self.send_request(request)
        self.assert_test(response is not None, "Unicode query doesn't crash")
        if response:
            self.assert_test("result" in response or "error" not in response, "Server handles unicode gracefully")

    def test_workspace_symbols_index(self):
        """Repeated queries see edits, new and deleted files, and are ranked and capped"""
        print("\n=== Testing Workspace Symbols Index ===")

        import os
        import tempfile

        with tempfile.TemporaryDirectory() as tmpdir:
            root = Path(os.path.realpath(tmpdir))
            proc = subprocess.Popen([self.lsp_path], stdin=subprocess.PIPE, stdout=subprocess.PIPE)

            def send(method, params, request_id=None):
                message = {"jsonrpc": "2.0", "method": method, "params": params}
                if request_id is not None:
                    message["id"] = request_id
                body = json.dumps(message).encode()
                proc.stdin.write(b"Content-Length: %d\r\n\r\n" % len(body) + body)
                proc.stdin.flush()
                while request_id is not None:
                    length = 0
                    while True:
                        line = proc.stdout.readline()
                        if not line:
                            raise RuntimeError("server closed its output")
                        if line == b"\r\n":
                            break
                        if line.lower().startswith(b"content-length:"):
                            length = int(line.split(b":")[1])
                    response = json.loads(proc.stdout.read(length))
                    if response.get("id") == request_id:
                        return response["result"]
                return None

            next_id = iter(range(2, 1000))

            def query(text):
                return send("workspace/symbol", {"query": text}, next(next_id))

            def names(text):
                return [s["name"] for s in query(text)]

            try:
                a = root / "a.qd"
                a.write_text("fn alpha_one( -- ) { }\nstruct AlphaBox { x:i64 }\n")
                send("initialize", {"capabilities": {}, "rootUri": root.as_uri()}, 1)

                found = query("alpha")
                self.assert_test([(s["name"], s["kind"]) for s in found] == [("alpha_one", 12), ("AlphaBox", 23)],
                                 "Functions and structs of unopened files are found")
                self.assert_test([s["location"]["range"]["start"]["line"] for s in found] == [0, 1],
                                 "Functions and structs are reported on their declaration line")
                self.assert_test(query("alpha") == found, "Repeated query gives the same result")

                a.write_text("fn alpha_changed( -- ) { }\n")
                self.assert_test(names("alpha") == ["alpha_changed"], "File changed on disk is read again")

                # Same size and time: only the notification tells
                stat = a.stat()
                a.write_text("fn alpha_altered( -- ) { }\n")
                os.utime(a, ns=(stat.st_atime_ns, stat.st_mtime_ns))
                send("workspace/didChangeWatchedFiles", {"changes": [{"uri": a.as_uri(), "type": 2}]})
                self.assert_test(names("alpha") == ["alpha_altered"], "didChangeWatchedFiles drops the indexed file")

                doc = {"uri": a.as_uri(), "languageId": "quadrate", "version": 1}
                send("textDocument/didOpen", {"textDocument": {**doc, "text": "fn alpha_open( -- ) { }\n"}})
                self.assert_test(names("alpha") == ["alpha_open"], "Open document replaces the file")
                send("textDocument/didChange", {"textDocument": {"uri": a.as_uri(), "version": 2},
                                                "contentChanges": [{"text": "fn alpha_typed( -- ) { }\n"}]})
                self.assert_test(names("alpha") == ["alpha_typed"], "Document change is seen")
                send("textDocument/didClose", {"textDocument": {"uri": a.as_uri()}})
                self.assert_test(names("alpha") == ["alpha_altered"], "Closed document falls back to the file")

                b = root / "b.qd"
                b.write_text("fn alpha_new( -- ) { }\n")
                self.assert_test(names("alpha") == ["alpha_altered", "alpha_new"], "New file is found")
                b.unlink()
                self.assert_test(names("alpha") == ["alpha_altered"], "Deleted file is dropped")

                (root / "many.qd").write_text("".join(f"fn my_item_{i}( -- ) {{ }}\n" for i in range(400)))
                (root / "z.qd").write_text("fn item_z( -- ) { }\nfn Item( -- ) { }\n")
                found = names("item")
                self.assert_test(len(found) == 300, "Results are capped")
                self.assert_test(found[:2] == ["Item", "item_z"], "Exact and prefix matches come first")
                self.assert_test(len(names("")) == 300, "Empty query is capped")
            finally:
                proc.kill()
                proc.communicate()

    # ============================================================================
    # Inlay hints tests
    # ============================================================================

    def test_inlay_hints_basic(self):
        """Test inlay hints request"""
        print("\n=== Testing Inlay Hints Basic ===")

        request = {
            "jsonrpc": "2.0",
            "id": 90,
            "method": "textDocument/inlayHint",
            "params": {
                "textDocument": {"uri": "file:///quadlsp-tests/test.qd"},
                "range": {
                    "start": {"line": 0, "character": 0},
                    "end": {"line": 100, "character": 0}
                }
            }
        }

        response = self.send_request(request)
        self.assert_test(response is not None, "Inlay hints request returns response")
        if response:
            self.assert_test("result" in response, "Response has result field")
            result = response.get("result", [])
            self.assert_test(isinstance(result, list), "Result is a list")

    def test_inlay_hints_small_range(self):
        """Test inlay hints for a small range"""
        print("\n=== Testing Inlay Hints Small Range ===")

        request = {
            "jsonrpc": "2.0",
            "id": 91,
            "method": "textDocument/inlayHint",
            "params": {
                "textDocument": {"uri": "file:///quadlsp-tests/test.qd"},
                "range": {
                    "start": {"line": 0, "character": 0},
                    "end": {"line": 5, "character": 0}
                }
            }
        }

        response = self.send_request(request)
        self.assert_test(response is not None, "Small range inlay hints works")
        if response:
            self.assert_test("result" in response, "Response has result field")

    def test_inlay_hints_empty_range(self):
        """Test inlay hints for empty range"""
        print("\n=== Testing Inlay Hints Empty Range ===")

        request = {
            "jsonrpc": "2.0",
            "id": 92,
            "method": "textDocument/inlayHint",
            "params": {
                "textDocument": {"uri": "file:///quadlsp-tests/test.qd"},
                "range": {
                    "start": {"line": 0, "character": 0},
                    "end": {"line": 0, "character": 0}
                }
            }
        }

        response = self.send_request(request)
        self.assert_test(response is not None, "Empty range doesn't crash")

    def test_inlay_hints_nonexistent_file(self):
        """Test inlay hints for non-existent file"""
        print("\n=== Testing Inlay Hints Non-Existent File ===")

        request = {
            "jsonrpc": "2.0",
            "id": 93,
            "method": "textDocument/inlayHint",
            "params": {
                "textDocument": {"uri": "file:///nonexistent/path.qd"},
                "range": {
                    "start": {"line": 0, "character": 0},
                    "end": {"line": 10, "character": 0}
                }
            }
        }

        response = self.send_request(request)
        self.assert_test(response is not None, "Non-existent file doesn't crash")

    def test_inlay_hints_content(self):
        """Test the position, label and kind of each sort of hint"""
        print("\n=== Testing Inlay Hints Content ===")

        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp).resolve() / "hints.qd"

            def hints(text, start, end):
                path.write_text(text)
                response = self.send_request({
                    "jsonrpc": "2.0",
                    "id": 94,
                    "method": "textDocument/inlayHint",
                    "params": {
                        "textDocument": {"uri": path.as_uri()},
                        "range": {
                            "start": {"line": start, "character": 0},
                            "end": {"line": end, "character": 0}
                        }
                    }
                })
                return [(h["position"]["line"], h["position"]["character"], h["label"], h["kind"])
                        for h in (response or {}).get("result", [])]

            text = ("fn add(a:i64 b:i64 -- r:i64) { + }\n"
                    "fn none( -- ) { }\n"
                    "fn main( -- ) {\n"
                    "\t1 2 m::add 3 m::add -> x\n"
                    "\tm::none\n"
                    "\tfn { 1 + } -> f\n"
                    "}\n")
            call_line = [(3, 21, ": local", 1), (3, 11, "(a, b)", 2), (3, 20, "(a, b)", 2)]
            fn_line = [(5, 12, ": local", 1), (5, 3, "(_ -- _)", 1)]
            self.assert_test(hints(text, 0, 100) == call_line + fn_line, "Local, parameter and effect hints are given")
            self.assert_test(hints(text, 3, 3) == call_line, "Lines after the range get no hints")
            self.assert_test(hints(text, 4, 5) == fn_line, "Lines before the range get no hints")
            self.assert_test(hints("fn main( -- ) { 1 -> x\n", 0, 100) == [], "A file that does not parse gets no hints")

    def run_all_tests(self):
        """Run all feature tests"""
        print("=" * 60)
        print("Quadrate LSP Feature Test Suite")
        print("=" * 60)

        # Hover tests
        self.test_hover_on_instruction()
        self.test_hover_on_keyword()
        self.test_hover_empty_position()

        # Definition tests
        self.test_definition_basic()
        self.test_definition_out_of_bounds()

        # References tests
        self.test_references_basic()
        self.test_references_include_declaration()

        # Document symbols tests
        self.test_document_symbols_basic()
        self.test_document_symbols_nonexistent_file()

        # Document highlight tests
        self.test_document_highlight_basic()
        self.test_globals_of_other_files()

        # Signature help tests
        self.test_signature_help_basic()

        # Folding range tests
        self.test_folding_range_basic()

        # Code action tests
        self.test_code_action_basic()
        self.test_code_action_with_diagnostic()
        self.test_code_action_unused_variable()
        self.test_code_action_unused_variable_from_quadlint()
        self.test_code_action_empty_diagnostics()

        # Workspace symbols tests
        self.test_workspace_symbols_basic()
        self.test_workspace_symbols_with_query()
        self.test_workspace_symbols_no_match()
        self.test_workspace_symbols_special_chars()
        self.test_workspace_symbols_with_root_uri()
        self.test_workspace_symbols_empty_query_response_format()
        self.test_workspace_symbols_partial_match()
        self.test_workspace_symbols_unicode_query()
        self.test_workspace_symbols_index()

        # Inlay hints tests
        self.test_inlay_hints_basic()
        self.test_inlay_hints_small_range()
        self.test_inlay_hints_empty_range()
        self.test_inlay_hints_nonexistent_file()
        self.test_inlay_hints_content()

        print("\n" + "=" * 60)
        print(f"Tests run:    {self.test_count}")
        print(f"Passed:       {self.passed}")
        print(f"Failed:       {self.failed}")
        print("=" * 60)

        if self.failed == 0:
            print("\n✅ All feature tests passed!")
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

    tester = LSPFeatureTester(str(lsp_path))
    return tester.run_all_tests()

if __name__ == "__main__":
    sys.exit(main())
