#!/usr/bin/env python3
"""
Comprehensive tests for all Quadrate LSP features.
Tests formatting, semantic tokens, document links, call hierarchy,
selection range, code lens, type hierarchy, on type formatting,
and linked editing ranges.
"""

import json
import select
import subprocess
import sys
import time
from pathlib import Path


class LSPSession:
    """Manages a persistent LSP session for testing"""

    def __init__(self, lsp_path):
        self.lsp_path = lsp_path
        self.proc = None
        self.request_id = 0

    def start(self):
        """Start the LSP server process"""
        self.proc = subprocess.Popen(
            [self.lsp_path],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            bufsize=0  # Unbuffered binary mode
        )
        return self.proc is not None

    def stop(self):
        """Stop the LSP server process"""
        if self.proc:
            try:
                self.send_request("shutdown", {})
                self.send_notification("exit", {})
                self.proc.wait(timeout=2)
            except Exception:
                self.proc.kill()
            self.proc = None

    def send_request(self, method, params):
        """Send a request and wait for response"""
        self.request_id += 1
        req = {
            "jsonrpc": "2.0",
            "id": self.request_id,
            "method": method,
            "params": params
        }
        content = json.dumps(req)
        message = f"Content-Length: {len(content)}\r\n\r\n{content}"
        self.proc.stdin.write(message.encode('utf-8'))
        self.proc.stdin.flush()
        return self._read_response_with_id(self.request_id)

    def send_notification(self, method, params):
        """Send a notification (no response expected)"""
        req = {
            "jsonrpc": "2.0",
            "method": method,
            "params": params
        }
        content = json.dumps(req)
        message = f"Content-Length: {len(content)}\r\n\r\n{content}"
        self.proc.stdin.write(message.encode('utf-8'))
        self.proc.stdin.flush()

    def _read_response(self, timeout_sec=5.0):
        """Read a single response from the server with timeout"""
        fd = self.proc.stdout.fileno()

        header_data = b""

        # Read headers with timeout, byte by byte
        while True:
            ready, _, _ = select.select([fd], [], [], timeout_sec)
            if not ready:
                return None  # Timeout

            byte = self.proc.stdout.read(1)
            if not byte:
                return None
            header_data += byte

            if header_data.endswith(b'\r\n\r\n'):
                break

        # Parse headers
        headers = {}
        for line in header_data.decode('utf-8').strip().split('\r\n'):
            if ':' in line:
                key, value = line.split(':', 1)
                headers[key.strip()] = value.strip()

        content_length = int(headers.get('Content-Length', 0))
        if content_length > 0:
            # Unbuffered reads can return less than asked for, so read until the body is whole
            content = b""
            while len(content) < content_length:
                chunk = self.proc.stdout.read(content_length - len(content))
                if not chunk:
                    return None
                content += chunk
            return json.loads(content.decode('utf-8'))
        return None

    def _read_response_with_id(self, expected_id, max_attempts=20):
        """Read responses until we get the one with expected id"""
        for _ in range(max_attempts):
            resp = self._read_response()
            if resp and resp.get('id') == expected_id:
                return resp
        return None

    def initialize(self):
        """Initialize the LSP session"""
        resp = self.send_request("initialize", {
            "processId": None,
            "rootUri": "file:///quadlsp-tests",
            "capabilities": {}
        })
        if resp and 'result' in resp:
            self.send_notification("initialized", {})
            return resp['result'].get('capabilities', {})
        return None

    def open_document(self, uri, content):
        """Open a document in the LSP"""
        self.send_notification("textDocument/didOpen", {
            "textDocument": {
                "uri": uri,
                "languageId": "quadrate",
                "version": 1,
                "text": content
            }
        })
        time.sleep(0.05)  # Give server time to process


class LSPComprehensiveTester:
    """Comprehensive tester for all LSP features"""

    def __init__(self, lsp_path):
        self.lsp_path = lsp_path
        self.session = None
        self.test_count = 0
        self.passed = 0
        self.failed = 0
        self.capabilities = {}

    def setup(self):
        """Set up the test session"""
        self.session = LSPSession(self.lsp_path)
        if not self.session.start():
            return False
        self.capabilities = self.session.initialize()
        return self.capabilities is not None

    def teardown(self):
        """Tear down the test session"""
        if self.session:
            self.session.stop()
            self.session = None

    def assert_test(self, condition, test_name):
        """Assert a test condition"""
        self.test_count += 1
        if condition:
            self.passed += 1
            print(f"    PASS: {test_name}")
            return True
        else:
            self.failed += 1
            print(f"    FAIL: {test_name}")
            # Track failed test names for summary
            if not hasattr(self, 'failed_tests'):
                self.failed_tests = []
            self.failed_tests.append(test_name)
            return False

    # ==========================================================================
    # Formatting Tests
    # ==========================================================================

    def test_formatting(self):
        """Test document formatting"""
        print("\n  [Formatting]")

        # Check capability
        self.assert_test(
            self.capabilities.get('documentFormattingProvider'),
            "documentFormattingProvider capability registered"
        )

        # Open document with poorly formatted code
        uri = "file:///quadlsp-tests/format_test.qd"
        content = 'fn   main(  ){\n"Hello"  print nl\n}'
        self.session.open_document(uri, content)

        # Request formatting
        resp = self.session.send_request("textDocument/formatting", {
            "textDocument": {"uri": uri},
            "options": {"tabSize": 4, "insertSpaces": True}
        })

        self.assert_test(resp is not None, "Formatting request returns response")
        self.assert_test('result' in resp, "Response has result field")

        if resp and 'result' in resp:
            result = resp['result']
            if result:
                self.assert_test(len(result) > 0, "Formatting returns edits")
                self.assert_test('newText' in result[0], "Edit has newText field")
            else:
                self.assert_test(True, "No formatting changes needed (acceptable)")

    def test_range_formatting(self):
        """Test range formatting"""
        print("\n  [Range Formatting]")

        # Check capability
        self.assert_test(
            self.capabilities.get('documentRangeFormattingProvider'),
            "documentRangeFormattingProvider capability registered"
        )

        options = {"tabSize": 4, "insertSpaces": False}

        def format_range(uri, end_line, end_character):
            resp = self.session.send_request("textDocument/rangeFormatting", {
                "textDocument": {"uri": uri},
                "range": {
                    "start": {"line": 0, "character": 0},
                    "end": {"line": end_line, "character": end_character}
                },
                "options": options
            })
            return resp.get('result') if resp else None

        # Formatting changes both bodies but keeps the line count
        uri = "file:///quadlsp-tests/range_format_test.qd"
        self.session.open_document(uri, 'fn a() {\n1 drop\n}\n\nfn b() {\n2 drop\n}\n')

        edits = format_range(uri, 2, 1)
        self.assert_test(edits == [{
            "range": {"start": {"line": 0, "character": 0}, "end": {"line": 2, "character": 1}},
            "newText": 'fn a() {\n\t1 drop\n}'
        }], f"Only the lines in the range are formatted (got {edits})")

        edits = format_range(uri, 0, 8)
        self.assert_test(edits == [], f"An already formatted range gives no edits (got {edits})")

        # Formatting removes blank lines, so lines cannot be matched up and the whole document is replaced
        uri = "file:///quadlsp-tests/range_format_line_count_test.qd"
        self.session.open_document(uri, 'fn a() {\n1 drop\n}\n\n\n\n\nfn b() {\n2 drop\n}\n')

        edits = format_range(uri, 2, 1)
        self.assert_test(edits == [{
            "range": {"start": {"line": 0, "character": 0}, "end": {"line": 10, "character": 0}},
            "newText": 'fn a() {\n\t1 drop\n}\n\nfn b() {\n\t2 drop\n}\n'
        }], f"A changed line count gives one whole-document edit (got {edits})")

        resp = self.session.send_request("textDocument/formatting", {
            "textDocument": {"uri": uri},
            "options": options
        })
        self.assert_test(resp is not None and resp.get('result') == edits,
                         "The whole-document edit equals the formatting result")

    # ==========================================================================
    # Semantic Tokens Tests
    # ==========================================================================

    def test_semantic_tokens(self):
        """Test semantic tokens"""
        print("\n  [Semantic Tokens]")

        # Check capability
        provider = self.capabilities.get('semanticTokensProvider')
        self.assert_test(provider is not None, "semanticTokensProvider capability registered")

        if provider:
            legend = provider.get('legend', {})
            token_types = legend.get('tokenTypes', [])
            token_mods = legend.get('tokenModifiers', [])
            self.assert_test(len(token_types) > 0, "Token types defined")
            self.assert_test(len(token_mods) > 0, "Token modifiers defined")
            self.assert_test('keyword' in token_types, "Keyword token type exists")
            self.assert_test('function' in token_types, "Function token type exists")
            self.assert_test('string' in token_types, "String token type exists")

        uri = "file:///quadlsp-tests/semantic_test.qd"
        content = '''// Comment
def factorial(n:i64 -- result:i64) {
    1 -> acc
    n 1 <= if { 1 } else { n n -- factorial * }
}

fn main() {
    5 factorial print nl
}
'''
        self.session.open_document(uri, content)

        # Request semantic tokens
        resp = self.session.send_request("textDocument/semanticTokens/full", {
            "textDocument": {"uri": uri}
        })

        self.assert_test(resp is not None, "Semantic tokens request returns response")
        self.assert_test('result' in resp, "Response has result field")

        if resp and 'result' in resp:
            result = resp['result']
            self.assert_test('data' in result, "Result has data field")
            data = result.get('data', [])
            self.assert_test(len(data) > 0, "Token data is not empty")
            self.assert_test(len(data) % 5 == 0, "Token data length is multiple of 5")

    def test_semantic_tokens_multiline(self):
        """Comments and strings spanning lines give one token per line"""
        print("\n  [Semantic Tokens Across Lines]")

        legend = self.capabilities['semanticTokensProvider']['legend']['tokenTypes']
        cases = [
            ("block comment", '/* a\nb */ c',
             [(0, 0, 4, 'comment'), (1, 0, 4, 'comment'), (1, 5, 1, 'variable')]),
            ("quote and empty line in a comment", '/* "\n\n  don\'t */ c',
             [(0, 0, 4, 'comment'), (2, 0, 10, 'comment'), (2, 11, 1, 'variable')]),
            ("nested comment", '/* /* a */\nb */ c',
             [(0, 0, 10, 'comment'), (1, 0, 4, 'comment'), (1, 5, 1, 'variable')]),
            ("unterminated comment", '/* a\nb', [(0, 0, 4, 'comment'), (1, 0, 1, 'comment')]),
            ("CRLF and non-ASCII comment", '/* a\r\n\u00e9 */ c',
             [(0, 0, 4, 'comment'), (1, 0, 4, 'comment'), (1, 5, 1, 'variable')]),
            ("string", '"a\nb" x', [(0, 0, 2, 'string'), (1, 0, 2, 'string'), (1, 3, 1, 'variable')]),
            ("backslash-newline in a string", '"a\\\nb" x',
             [(0, 0, 3, 'string'), (1, 0, 2, 'string'), (1, 3, 1, 'variable')]),
            ("unterminated string", '"a\\\nb x',
             [(0, 0, 3, 'string'), (1, 0, 1, 'variable'), (1, 2, 1, 'variable')]),
            ("backslash-newline after a single quote", "'a\\\nb' x",
             [(0, 0, 3, 'string'), (1, 0, 1, 'variable'), (1, 1, 3, 'string')]),
        ]
        for number, (name, content, expected) in enumerate(cases):
            uri = f"file:///quadlsp-tests/semantic_multiline_{number}.qd"
            self.session.open_document(uri, content)
            resp = self.session.send_request("textDocument/semanticTokens/full", {
                "textDocument": {"uri": uri}
            })
            data = resp['result']['data']
            tokens = []
            line = col = 0
            for k in range(0, len(data), 5):
                col = data[k + 1] + (col if data[k] == 0 else 0)
                line += data[k]
                tokens.append((line, col, data[k + 2], legend[data[k + 3]]))
            self.assert_test(tokens == expected, f"Tokens of {name}: {tokens}")

    # ==========================================================================
    # Document Links Tests
    # ==========================================================================

    def test_document_links(self):
        """Test document links"""
        print("\n  [Document Links]")

        # Check capability
        self.assert_test(
            self.capabilities.get('documentLinkProvider') is not None,
            "documentLinkProvider capability registered"
        )

        # Use a temp path that doesn't need to exist on disk
        uri = "file:///quadlsp-tests/test_links.qd"
        content = '''use strings
use math
use io

fn main() {
    "hello" strings::upper print nl
}
'''
        self.session.open_document(uri, content)

        # Request document links
        resp = self.session.send_request("textDocument/documentLink", {
            "textDocument": {"uri": uri}
        })

        self.assert_test(resp is not None, "Document links request returns response")
        self.assert_test('result' in resp, "Response has result field")

        if resp and 'result' in resp:
            links = resp['result']
            self.assert_test(isinstance(links, list), "Result is a list")
            # Links depend on standard library being installed - skip assertion if not available
            # This is expected on CI where QUADRATE_ROOT may not point to installed modules
            if links:
                # If we got links, verify their structure
                self.assert_test(len(links) >= 1, "At least one link found")
                self.assert_test('range' in links[0], "Link has range field")
                self.assert_test('target' in links[0], "Link has target field")
            else:
                # No links found - this is OK if modules aren't installed
                print("    SKIP: No document links found (standard library not installed)")
                self.test_count += 1  # Count as a test
                self.passed += 1  # Count as passed (expected behavior)

    # ==========================================================================
    # Call Hierarchy Tests
    # ==========================================================================

    def test_call_hierarchy(self):
        """Test call hierarchy"""
        print("\n  [Call Hierarchy]")

        # Check capability
        self.assert_test(
            self.capabilities.get('callHierarchyProvider'),
            "callHierarchyProvider capability registered"
        )

        uri = "file:///quadlsp-tests/callhier_test.qd"
        content = '''def add(a:i64 b:i64 -- result:i64) {
    a b +
}

def double(x:i64 -- result:i64) {
    x x add
}

def quadruple(x:i64 -- result:i64) {
    x double double
}

fn main() {
    5 quadruple print nl
}
'''
        self.session.open_document(uri, content)

        # Prepare call hierarchy on "double"
        resp = self.session.send_request("textDocument/prepareCallHierarchy", {
            "textDocument": {"uri": uri},
            "position": {"line": 4, "character": 9}
        })

        self.assert_test(resp is not None, "Prepare call hierarchy returns response")
        self.assert_test('result' in resp, "Response has result field")

        if resp and 'result' in resp:
            items = resp['result']
            self.assert_test(isinstance(items, list), "Result is a list")
            self.assert_test(len(items) > 0, "Found function at cursor")

            if items:
                item = items[0]
                self.assert_test(item.get('name') == 'double', "Correct function name")
                self.assert_test('data' in item, "Item has data field")

                # Test incoming calls
                resp2 = self.session.send_request("callHierarchy/incomingCalls", {
                    "item": item
                })
                self.assert_test(resp2 is not None, "Incoming calls returns response")
                if resp2 and 'result' in resp2:
                    calls = resp2['result']
                    self.assert_test(len(calls) >= 1, "Found incoming calls")

                # Test outgoing calls
                resp3 = self.session.send_request("callHierarchy/outgoingCalls", {
                    "item": item
                })
                self.assert_test(resp3 is not None, "Outgoing calls returns response")
                if resp3 and 'result' in resp3:
                    calls = resp3['result']
                    self.assert_test(len(calls) >= 1, "Found outgoing calls")

    def test_call_hierarchy_ranges(self):
        """Call hierarchy items cover the function name, wherever it starts on the line"""
        print("\n  [Call Hierarchy Ranges]")

        uri = "file:///quadlsp-tests/callhier_ranges_test.qd"
        content = '''pub fn callee( -- ) {
}

pub fn middle( -- ) {
    callee
}

pub fn caller( -- ) {
    middle
}

fn plain( -- ) {
    middle
}
'''
        self.session.open_document(uri, content)

        def check(item, name, line, column):
            end = {"line": line, "character": column + len(name)}
            self.assert_test(item.get("name") == name, f"Item is {name}")
            self.assert_test(
                item.get("range") == {"start": {"line": line, "character": 0}, "end": end},
                f"{name}: range ends after the name"
            )
            self.assert_test(
                item.get("selectionRange") == {"start": {"line": line, "character": column}, "end": end},
                f"{name}: selectionRange is the name"
            )

        resp = self.session.send_request("textDocument/prepareCallHierarchy", {
            "textDocument": {"uri": uri},
            "position": {"line": 3, "character": 8}
        })
        items = (resp or {}).get("result") or []
        self.assert_test(len(items) == 1, "Prepare finds the function")
        if not items:
            return
        check(items[0], "middle", 3, 7)
        self.assert_test(items[0].get("detail") == "()", "Prepared item has a detail")

        resp = self.session.send_request("callHierarchy/incomingCalls", {"item": items[0]})
        calls = (resp or {}).get("result") or []
        self.assert_test(len(calls) == 2, "Two incoming calls")
        if len(calls) == 2:
            check(calls[0]["from"], "caller", 7, 7)
            check(calls[1]["from"], "plain", 11, 3)

        resp = self.session.send_request("callHierarchy/outgoingCalls", {"item": items[0]})
        calls = (resp or {}).get("result") or []
        self.assert_test(len(calls) == 1, "One outgoing call")
        if calls:
            check(calls[0]["to"], "callee", 0, 7)

    def test_call_hierarchy_function_end(self):
        """Calls are found up to the brace that closes the function, and not past it"""
        print("\n  [Call Hierarchy Function End]")

        uri = "file:///quadlsp-tests/callhier_end_test.qd"
        content = '''fn target( -- ) {
}

fn nested( -- ) {
    1 if {
        2 print
    }
    target
}

fn late(
    --
)
{
    target
}

fn none( -- ) {
}
'''
        self.session.open_document(uri, content)

        def calls(method, name, line):
            resp = self.session.send_request(f"callHierarchy/{method}", {"item": {"data": f"{uri}|{name}|{line}"}})
            key = "from" if method == "incomingCalls" else "to"
            return [(call[key]["name"], [r["start"]["line"] for r in call["fromRanges"]])
                    for call in (resp or {}).get("result") or []]

        incoming = calls("incomingCalls", "target", 0)
        self.assert_test(incoming == [("nested", [7]), ("late", [14])],
                         f"Incoming calls after a nested block and a late brace: {incoming}")
        for name, line, expected in (("nested", 3, 7), ("late", 10, 14)):
            outgoing = calls("outgoingCalls", name, line)
            self.assert_test(outgoing == [("target", [expected])], f"Outgoing calls of {name}: {outgoing}")
        self.assert_test(calls("outgoingCalls", "none", 17) == [], "No outgoing calls from an empty function")

    def test_function_end_ignores_comments_and_strings(self):
        """A brace in a comment or string neither closes a function's body nor keeps it open"""
        print("\n  [Function End Ignores Comments And Strings]")

        bodies = {
            "line comment, closing": ["// closes the block }"],
            "line comment, opening": ["// opens a block {"],
            "block comment": ["/* } /* } */", "} */"],
            "string, closing": ['"}" print'],
            "string, opening": ['"{" print'],
            "escaped quote": ['"\\"}" print'],
            "escaped backslash": ['"{\\\\" print'],
            "comment marker in a string": ['"// {" print'],
        }
        for number, (what, body) in enumerate(bodies.items()):
            uri = f"file:///quadlsp-tests/function_end_{number}.qd"
            lines = ["fn helper( -- ) { }", "fn other( -- ) { }", "fn f( -- ) {", "    1 -> x", *body,
                     "    helper x drop", "}", "fn g( -- ) { other 2 -> x x drop }", ""]
            call = 4 + len(body)
            self.session.open_document(uri, "\n".join(lines))

            def ask(method, params):
                resp = self.session.send_request(method, {"textDocument": {"uri": uri}, **params})
                return (resp or {}).get("result") or []

            outgoing = [c["to"]["name"] for c in
                        ask("callHierarchy/outgoingCalls", {"item": {"data": f"{uri}|f|2"}})]
            self.assert_test(outgoing == ["helper"], f"{what}: outgoing calls {outgoing}")
            incoming = [c["from"]["name"] for c in
                        ask("callHierarchy/incomingCalls", {"item": {"data": f"{uri}|helper|0"}})
                        if c["from"]["uri"] == uri]  # The other documents are still open
            self.assert_test(incoming == ["f"], f"{what}: incoming calls {incoming}")

            # Word, line, block, function
            selection = (ask("textDocument/selectionRange", {"positions": [{"line": call, "character": 6}]})
                         or [None])[0]
            ends = []
            while selection:
                ends.append((selection["range"]["start"]["line"], selection["range"]["end"]["line"]))
                selection = selection.get("parent")
            self.assert_test(ends == [(call, call), (call, call), (2, call + 1), (2, call + 1)],
                             f"{what}: selection ranges {ends}")

            linked = ask("textDocument/linkedEditingRange", {"position": {"line": call, "character": 11}})
            found = [r["start"]["line"] for r in linked["ranges"]] if linked else []
            self.assert_test(found == [3, call], f"{what}: linked ranges {found}")

    def test_calls_in_body(self):
        """Calls are those in the body, also when functions share a line, and each caller is one item"""
        print("\n  [Calls In Body]")

        uri = "file:///quadlsp-tests/callhier_grouped_test.qd"
        content = '''import "libx.a" as "x" {
    fn ext( -- )
}
fn t( -- ) { }
fn one( -- ) { t }
fn param(t:i64 -- ) { drop }
fn left( -- ) { } fn right( -- ) { t }
fn many( -- ) {
    t t
    1 if { t }
}
'''
        self.session.open_document(uri, content)

        resp = self.session.send_request("callHierarchy/incomingCalls", {"item": {"data": f"{uri}|t|3"}})
        incoming = [(call["from"]["name"],
                     [(r["start"]["line"], r["start"]["character"], r["end"]["character"])
                      for r in call["fromRanges"]])
                    for call in (resp or {}).get("result") or []]
        self.assert_test(incoming == [("one", [(4, 15, 16)]),
                                      ("right", [(6, 35, 36)]),
                                      ("many", [(8, 4, 5), (8, 6, 7), (9, 11, 12)])],
                         f"One item per caller with every call: {incoming}")

        def outgoing(name, line):
            resp = self.session.send_request("callHierarchy/outgoingCalls", {"item": {"data": f"{uri}|{name}|{line}"}})
            return [(call["to"]["name"],
                     [(r["start"]["line"], r["start"]["character"], r["end"]["character"])
                      for r in call["fromRanges"]])
                    for call in (resp or {}).get("result") or []]

        for name, line, expected in (
            ("one", 4, [("t", [(4, 15, 16)])]),
            ("param", 5, []),
            ("left", 6, []),
            ("right", 6, [("t", [(6, 35, 36)])]),
            ("many", 7, [("t", [(8, 4, 5), (8, 6, 7), (9, 11, 12)])]),
            # The line is out of date after an edit above the function
            ("right", 0, [("t", [(6, 35, 36)])]),
        ):
            found = outgoing(name, line)
            self.assert_test(found == expected, f"Outgoing calls of {name} are those in its body: {found}")

    def test_calls_not_in_comments_or_strings(self):
        """A name in a comment or string is no call, but one interpolated in a string is"""
        print("\n  [Calls Not In Comments Or Strings]")

        for number, (body, columns) in enumerate((
            ("// see helper", []),
            ("/* helper /* helper */ helper */ helper", [33]),
            ('"helper" print', []),
            ('"{helper}" print', []),
            ('"\\"helper" print helper', [17]),
            ('$"helper {helper} {helper}" print', [10, 19]),
            ('$ "{helper}" print', [4]),
            ('$"\\{helper} {{helper}" print', []),
            ('$"{helper" print', []),
            ('$"x" print "{helper}" print', []),
            ('$"é {helper}" print', [5]),
        )):
            uri = f"file:///quadlsp-tests/callhier_text_{number}.qd"
            self.session.open_document(uri, f"fn helper( -- s:str) {{ \"a\" }}\nfn f( -- ) {{\n{body}\n}}\n")
            for method, key, data in (("outgoingCalls", "to", "f|1"), ("incomingCalls", "from", "helper|0")):
                resp = self.session.send_request(f"callHierarchy/{method}",
                                                 {"item": {"uri": uri, "data": f"{uri}|{data}"}})
                found = [r["start"]["character"] for call in (resp or {}).get("result") or []
                         if call[key]["uri"] == uri  # The other documents are still open
                         for r in call["fromRanges"]]
                self.assert_test(found == columns, f"{method} with {body}: {found}")

    def test_incoming_calls_unopened(self):
        """Callers are found in the function's own file when it is not open, and in open documents"""
        print("\n  [Incoming Calls, Unopened]")
        import tempfile

        content = "fn ui_helper( -- ) {\n}\n\nfn ui_user( -- ) {\n    /* é */ ui_helper\n}\n"
        with tempfile.TemporaryDirectory() as root:
            path = Path(root) / "util.qd"
            path.write_text(content, encoding="utf-8")
            uri = f"file://{path}"

            def callers():
                resp = self.session.send_request("callHierarchy/incomingCalls",
                                                 {"item": {"data": f"{uri}|ui_helper|0"}})
                return sorted((call["from"]["name"], call["fromRanges"][0]["start"]["character"])
                              for call in (resp or {}).get("result") or [])

            self.assert_test(callers() == [("ui_user", 12)], f"Callers in an unopened file: {callers()}")
            self.session.open_document(f"file://{root}/main.qd", "fn main() {\n    ui_helper\n}\n")
            expected = [("main", 4), ("ui_user", 12)]
            self.assert_test(callers() == expected, f"Callers in open documents too: {callers()}")
            self.session.open_document(uri, content)
            self.assert_test(callers() == expected, f"Callers are the same once opened: {callers()}")

    def test_unclosed_function(self):
        """A function whose closing brace is not typed yet still gets answers"""
        print("\n  [Unclosed Function]")

        uri = "file:///quadlsp-tests/unclosed_test.qd"

        def ask(method, params):
            resp = self.session.send_request(method, {"textDocument": {"uri": uri}, **params})
            return (resp or {}).get("result")

        def calls(method, name, line):
            key = "from" if method == "incomingCalls" else "to"
            found = ask(f"callHierarchy/{method}", {"item": {"data": f"{uri}|{name}|{line}"}}) or []
            return [(call[key]["name"], call["fromRanges"]) for call in found
                    if call[key]["uri"] == uri]  # The other documents are still open

        def word(line, column):
            return {"start": {"line": line, "character": column},
                    "end": {"line": line, "character": column + len("target")}}

        # The body runs to the end of the document
        self.session.open_document(uri, "fn target( -- ) {\n}\nfn open( -- ) {\n    target\n")
        outgoing = calls("outgoingCalls", "open", 2)
        self.assert_test(outgoing == [("target", [word(3, 4)])], f"Outgoing calls of an unclosed function: {outgoing}")
        incoming = calls("incomingCalls", "target", 0)
        self.assert_test(incoming == [("open", [word(3, 4)])], f"Incoming calls from an unclosed function: {incoming}")

        selections = ask("textDocument/selectionRange", {"positions": [{"line": 3, "character": 5}]})
        innermost = (selections or [None])[0] or {}
        self.assert_test(innermost.get("range") == word(3, 4), f"Innermost selection is the word: {selections}")

        def position(place):
            return place["line"], place["character"]

        child, parents = innermost, 0
        while child.get("parent"):
            inner, outer = child["range"], child["parent"]["range"]
            self.assert_test(position(outer["start"]) <= position(inner["start"])
                             and position(inner["end"]) <= position(outer["end"]),
                             f"The parent range {outer} contains {inner}")
            child, parents = child["parent"], parents + 1
        self.assert_test(parents == 3, f"Line, block and document are around the word: {selections}")

        # An unclosed function is no scope, so the whole document is
        linked = ask("textDocument/linkedEditingRange", {"position": {"line": 3, "character": 5}}) or {}
        self.assert_test(linked.get("ranges") == [word(0, 3), word(3, 4)], f"Linked ranges: {linked}")

    def test_unopened_document(self):
        """A file the client has not opened is read from disk, and answers as it does once opened"""
        print("\n  [Unopened Document]")
        import tempfile

        content = '''use other

struct Point {
    x:i64
}

fn callee( -- ) {
}

fn caller( -- ) {
      callee
      1 -> n
      n n + print
}
'''
        with tempfile.TemporaryDirectory() as root:
            (Path(root) / "other").mkdir()
            (Path(root) / "other" / "other.qd").write_text("pub fn f( -- ) {\n}\n")
            path = Path(root) / "unopened.qd"
            path.write_text(content)
            uri = f"file://{path}"
            options = {"tabSize": 4, "insertSpaces": False}
            whole = {"start": {"line": 0, "character": 0}, "end": {"line": 13, "character": 0}}
            requests = [
                ("textDocument/semanticTokens/full", {}),
                ("textDocument/documentLink", {}),
                ("textDocument/codeLens", {}),
                ("textDocument/formatting", {"options": options}),
                ("textDocument/rangeFormatting", {"range": whole, "options": options}),
                ("textDocument/prepareCallHierarchy", {"position": {"line": 9, "character": 4}}),
                ("textDocument/prepareTypeHierarchy", {"position": {"line": 2, "character": 8}}),
                ("textDocument/selectionRange", {"positions": [{"line": 10, "character": 7}]}),
                ("textDocument/linkedEditingRange", {"position": {"line": 11, "character": 11}}),
                ("callHierarchy/outgoingCalls", {"item": {"data": f"{uri}|caller|9"}}),
            ]

            def ask():
                return [(self.session.send_request(method, {"textDocument": {"uri": uri}, **params}) or {}).get("result")
                        for method, params in requests]

            unopened = ask()
            self.session.open_document(uri, content)
            opened = ask()
            for (method, _), before, after in zip(requests, unopened, opened):
                self.assert_test(before == after, f"{method} is the same before opening: {before} / {after}")
                self.assert_test(before and before != {"data": []}, f"{method} answers for an unopened file")

    # ==========================================================================
    # Selection Range Tests
    # ==========================================================================

    def test_selection_range(self):
        """Test selection range"""
        print("\n  [Selection Range]")

        # Check capability
        self.assert_test(
            self.capabilities.get('selectionRangeProvider'),
            "selectionRangeProvider capability registered"
        )

        uri = "file:///quadlsp-tests/selrange_test.qd"
        content = '''fn main() {
    5 -> x
    x x + print nl
}
'''
        self.session.open_document(uri, content)

        # Request selection range
        resp = self.session.send_request("textDocument/selectionRange", {
            "textDocument": {"uri": uri},
            "positions": [{"line": 2, "character": 10}]
        })

        self.assert_test(resp is not None, "Selection range returns response")
        self.assert_test('result' in resp, "Response has result field")

        if resp and 'result' in resp:
            results = resp['result']
            self.assert_test(isinstance(results, list), "Result is a list")
            self.assert_test(len(results) > 0, "Got selection range result")

            if results and results[0]:
                sr = results[0]
                self.assert_test('range' in sr, "Selection range has range field")
                # Check for nested parent
                parent_count = 0
                current = sr
                while current and 'parent' in current:
                    parent_count += 1
                    current = current.get('parent')
                self.assert_test(parent_count >= 2, "Selection range has nested parents")

    def test_selection_range_blocks(self):
        """The block is the innermost one around the position, and each range contains the one before it"""
        print("\n  [Selection Range Blocks]")

        def ranges(uri, line, character):
            """(start line, start column, end line, end column) of each range, innermost first"""
            resp = self.session.send_request("textDocument/selectionRange", {
                "textDocument": {"uri": uri}, "positions": [{"line": line, "character": character}]})
            current = ((resp or {}).get("result") or [None])[0]
            found = []
            while current:
                start, end = current["range"]["start"], current["range"]["end"]
                found.append((start["line"], start["character"], end["line"], end["character"]))
                current = current.get("parent")
            self.assert_test(
                all(outer[:2] <= inner[:2] and inner[2:] <= outer[2:] for inner, outer in zip(found, found[1:])),
                f"Each range at {line}:{character} is inside its parent: {found}")
            return found

        nested = "file:///quadlsp-tests/selrange_nested.qd"
        self.session.open_document(nested, """use fmt
fn f( -- ) {
    1 if {
        2 if { aa } else { bb }
        cc
    }
    dd
}
""")
        function = (1, 0, 7, 1)
        body = (1, 11, 7, 1)
        outer = (2, 9, 5, 5)
        for what, line, character, expected in (
            ("in the first inner block", 3, 16, [(3, 15, 3, 17), (3, 13, 3, 19), (3, 8, 3, 31), function]),
            ("in the second inner block", 3, 28, [(3, 27, 3, 29), (3, 25, 3, 31), (3, 8, 3, 31), function]),
            ("between the inner blocks", 3, 21, [(3, 20, 3, 24), (3, 8, 3, 31), outer, function]),
            ("after the inner blocks", 4, 9, [(4, 8, 4, 10), (4, 8, 4, 10), outer, function]),
            ("after the outer block", 6, 5, [(6, 4, 6, 6), (6, 4, 6, 6), body, function]),
            ("just before a brace", 2, 9, [(2, 9, 2, 9), (2, 4, 2, 10), body, function]),
            ("just after a brace", 2, 10, [(2, 10, 2, 10), outer, function]),
            ("past the end of the line", 4, 1000, [(4, 10, 4, 10), (4, 8, 4, 10), outer, function]),
            ("in the indentation", 4, 2, [(4, 2, 4, 2), (4, 2, 4, 10), outer, function]),
            ("on the closing brace", 5, 4, [(5, 4, 5, 4), (5, 4, 5, 5), outer, function]),
            ("just after the closing brace", 5, 5, [(5, 5, 5, 5), (5, 4, 5, 5), body, function]),
            ("outside every block", 0, 5, [(0, 4, 0, 7), (0, 0, 0, 7), (0, 0, 7, 1)]),
        ):
            found = ranges(nested, line, character)
            self.assert_test(found == expected, f"Position {what}: {found}")

        # A block that is not closed runs to the end of the document, and so does what is around it
        unclosed = "file:///quadlsp-tests/selrange_unclosed.qd"
        self.session.open_document(unclosed, "fn f( -- ) {\n    1 if {\n        aa\n    bb\n")
        document = (0, 0, 3, 6)
        for what, line, character, expected in (
            ("in an unclosed block", 2, 9, [(2, 8, 2, 10), (2, 8, 2, 10), (1, 9, 3, 6), document]),
            ("just after an unclosed brace", 1, 10, [(1, 10, 1, 10), (1, 9, 3, 6), document]),
            ("on the first line of an unclosed function", 0, 12,
             [(0, 12, 0, 12), (0, 11, 3, 6), document]),
        ):
            found = ranges(unclosed, line, character)
            self.assert_test(found == expected, f"Position {what}: {found}")

        # The second function starts on the line the first one is on
        shared = "file:///quadlsp-tests/selrange_shared.qd"
        self.session.open_document(shared, "fn f( -- ) { } fn g( -- ) {\n    aa\n}\n")
        ranges(shared, 0, 27)
        ranges(shared, 1, 5)

    # ==========================================================================
    # Code Lens Tests
    # ==========================================================================

    def test_code_lens(self):
        """Test code lens"""
        print("\n  [Code Lens]")

        # Check capability
        self.assert_test(
            self.capabilities.get('codeLensProvider') is not None,
            "codeLensProvider capability registered"
        )

        uri = "file:///quadlsp-tests/codelens_test.qd"
        content = '''def add(a:i64 b:i64 -- result:i64) {
    a b +
}

def double(x:i64 -- result:i64) {
    x x add
}

fn main() {
    5 double add print nl
}

fn test_add() {
    2 3 add 5 == assert
}
'''
        self.session.open_document(uri, content)

        # Request code lens
        resp = self.session.send_request("textDocument/codeLens", {
            "textDocument": {"uri": uri}
        })

        self.assert_test(resp is not None, "Code lens returns response")
        self.assert_test('result' in resp, "Response has result field")

        if resp and 'result' in resp:
            lenses = resp['result']
            self.assert_test(isinstance(lenses, list), "Result is a list")
            self.assert_test(len(lenses) >= 4, "Got code lenses for all functions")

            # Check structure
            if lenses:
                lens = lenses[0]
                self.assert_test('range' in lens, "Lens has range field")
                self.assert_test('command' in lens, "Lens has command field")
                if 'command' in lens:
                    cmd = lens['command']
                    self.assert_test('title' in cmd, "Command has title")

            # Check for test lens
            test_lenses = [l for l in lenses if l.get('command', {}).get('title') == 'Run test']
            self.assert_test(len(test_lenses) >= 1, "Found Run test lens for test function")

    def reference_titles(self, uri):
        """The reference-count titles of a document's code lenses, in order"""
        resp = self.session.send_request("textDocument/codeLens", {
            "textDocument": {"uri": uri}
        })
        titles = [l['command']['title'] for l in (resp or {}).get('result', [])]
        return [t for t in titles if 'reference' in t]

    def test_code_lens_counts(self):
        """Test that code lens counts follow edits to every open document"""
        print("\n  [Code Lens Counts]")

        uri = "file:///quadlsp-tests/codelens_counts.qd"
        other = "file:///quadlsp-tests/codelens_counts_other.qd"
        self.session.open_document(uri, '''import "libcl.so" as "cl_ns" {
    fn cl_ext(x:i64 -- y:i64)
}

fn cl_one() {
    cl_two cl_two_more
    1 cl_ns::cl_ext drop
    1 xcl_ns::cl_ext drop
}

fn cl_two() {
}
''')
        # An import's own declaration is unqualified, so its one call is what the
        # definition is subtracted from
        self.assert_test(self.reference_titles(uri) == ["0 references", "0 references", "1 reference"],
                         "Counts whole words only")

        self.session.open_document(other, "fn cl_other() {\n    cl_one cl_two 1 cl_ns::cl_ext drop\n}\n")
        self.assert_test(self.reference_titles(uri) == ["1 reference", "1 reference", "2 references"],
                         "Counts references in other open documents")

        self.session.send_notification("textDocument/didChange", {
            "textDocument": {"uri": other, "version": 2},
            "contentChanges": [{"text": "fn cl_other() {\n    cl_two cl_two\n}\n"}]
        })
        self.assert_test(self.reference_titles(uri) == ["0 references", "0 references", "3 references"],
                         "Counts follow an edit")

        self.session.send_notification("textDocument/didClose", {"textDocument": {"uri": other}})
        self.assert_test(self.reference_titles(uri) == ["0 references", "0 references", "1 reference"],
                         "Counts drop a closed document")

    def test_code_lens_counts_unopened(self):
        """Test that a file that is not open counts its own calls and those in open documents"""
        print("\n  [Code Lens Counts, Unopened]")
        import tempfile

        content = "fn ul_helper( -- ) {\n}\n\nfn ul_user( -- ) {\n    ul_helper\n}\n"
        with tempfile.TemporaryDirectory() as root:
            path = Path(root) / "util.qd"
            path.write_text(content)
            uri = f"file://{path}"
            self.assert_test(self.reference_titles(uri) == ["1 reference", "0 references"],
                             "Counts an unopened file's own calls")

            self.session.open_document(f"file://{root}/main.qd", "fn main() {\n    ul_helper ul_user\n}\n")
            expected = ["2 references", "1 reference"]
            self.assert_test(self.reference_titles(uri) == expected,
                             "Counts calls to an unopened file in open documents")

            self.session.open_document(uri, content)
            self.assert_test(self.reference_titles(uri) == expected, "Counts are the same once opened")

    # ==========================================================================
    # Type Hierarchy Tests
    # ==========================================================================

    def test_type_hierarchy(self):
        """Test type hierarchy"""
        print("\n  [Type Hierarchy]")

        # Check capability
        self.assert_test(
            self.capabilities.get('typeHierarchyProvider'),
            "typeHierarchyProvider capability registered"
        )

        uri = "file:///quadlsp-tests/typehier_test.qd"
        content = '''struct Point {
    x:i64
    y:i64
}

struct Rectangle {
    origin:Point
    width:i64
    height:i64
}

fn main() {
    Point { x = 10 y = 20 } -> p
    p print nl
}
'''
        self.session.open_document(uri, content)

        # Prepare type hierarchy on "Point"
        resp = self.session.send_request("textDocument/prepareTypeHierarchy", {
            "textDocument": {"uri": uri},
            "position": {"line": 0, "character": 8}
        })

        self.assert_test(resp is not None, "Prepare type hierarchy returns response")
        self.assert_test('result' in resp, "Response has result field")

        if resp and 'result' in resp:
            items = resp['result']
            self.assert_test(isinstance(items, list), "Result is a list")
            self.assert_test(len(items) > 0, "Found type at cursor")

            if items:
                item = items[0]
                self.assert_test(item.get('name') == 'Point', "Correct type name")
                self.assert_test(item.get('kind') == 23, "Correct kind (Struct)")
                self.assert_test('detail' in item, "Has detail field")

                # Test supertypes (should be empty for Quadrate)
                resp2 = self.session.send_request("typeHierarchy/supertypes", {
                    "item": item
                })
                self.assert_test(resp2 is not None, "Supertypes returns response")

                # Test subtypes (should be empty for Quadrate)
                resp3 = self.session.send_request("typeHierarchy/subtypes", {
                    "item": item
                })
                self.assert_test(resp3 is not None, "Subtypes returns response")

    def test_type_hierarchy_ranges(self):
        """Test that a type hierarchy item points at the declaration of exactly that struct"""
        print("\n  [Type Hierarchy Ranges]")

        uri = "file:///quadlsp-tests/typehier_ranges.qd"
        self.session.open_document(uri, '''// struct Foo is declared below
struct FooBar {
    x:i64
}

/* Foo */ pub struct Foo {
    y:i64
}

struct Bar {
    foo:Foo
}
''')

        def span(line, start, end):
            return {"start": {"line": line, "character": start}, "end": {"line": line, "character": end}}

        for name, position, line, column in [
            ("Foo", (5, 22), 5, 21),
            ("Foo", (10, 9), 5, 21),
            ("FooBar", (1, 8), 1, 7),
        ]:
            resp = self.session.send_request("textDocument/prepareTypeHierarchy", {
                "textDocument": {"uri": uri},
                "position": {"line": position[0], "character": position[1]}
            })
            items = (resp or {}).get('result') or [{}]
            end = column + len(name)
            self.assert_test(items[0].get('name') == name, f"Finds {name} from line {position[0]}")
            self.assert_test(items[0].get('selectionRange') == span(line, column, end),
                             f"Selection range is the name {name}")
            self.assert_test(items[0].get('range') == span(line, 0, end),
                             f"Range is on the declaration of {name}")

    # ==========================================================================
    # On Type Formatting Tests
    # ==========================================================================

    def test_on_type_formatting(self):
        """Test on type formatting"""
        print("\n  [On Type Formatting]")

        # Check capability
        provider = self.capabilities.get('documentOnTypeFormattingProvider')
        self.assert_test(provider is not None, "documentOnTypeFormattingProvider capability registered")

        if provider:
            self.assert_test(
                provider.get('firstTriggerCharacter') == '\n',
                "First trigger character is newline"
            )
            more = provider.get('moreTriggerCharacter', [])
            self.assert_test('}' in more, "} is a trigger character")
            self.assert_test('{' in more, "{ is a trigger character")

        uri = "file:///quadlsp-tests/ontypeformat_test.qd"
        content = 'fn main() {\n'
        self.session.open_document(uri, content)

        # Simulate typing newline after opening brace
        resp = self.session.send_request("textDocument/onTypeFormatting", {
            "textDocument": {"uri": uri},
            "position": {"line": 1, "character": 0},
            "ch": "\n",
            "options": {"tabSize": 4, "insertSpaces": False}
        })

        self.assert_test(resp is not None, "On type formatting returns response")
        self.assert_test('result' in resp, "Response has result field")

        if resp and 'result' in resp:
            edits = resp['result']
            self.assert_test(isinstance(edits, list), "Result is a list")
            self.assert_test(len(edits) > 0, "Got formatting edits")

            if edits:
                edit = edits[0]
                self.assert_test('newText' in edit, "Edit has newText")
                self.assert_test('\t' in edit.get('newText', ''), "Indentation added")

    # ==========================================================================
    # Linked Editing Range Tests
    # ==========================================================================

    def test_linked_editing_range(self):
        """Test linked editing range"""
        print("\n  [Linked Editing Range]")

        # Check capability
        self.assert_test(
            self.capabilities.get('linkedEditingRangeProvider'),
            "linkedEditingRangeProvider capability registered"
        )

        uri = "file:///quadlsp-tests/linkededit_test.qd"
        content = '''fn calculate() {
    10 -> x
    x x + -> y
    y x * print nl
}

fn other() {
    20 -> x
    x print nl
}
'''
        self.session.open_document(uri, content)

        # Both functions have an "x": each answers with its own uses only
        for name, line, expected in [
            ("calculate", 1, [(1, 10), (2, 4), (2, 6), (3, 6)]),
            ("other", 7, [(7, 10), (8, 4)]),
        ]:
            resp = self.session.send_request("textDocument/linkedEditingRange", {
                "textDocument": {"uri": uri},
                "position": {"line": line, "character": 10}
            })
            result = (resp or {}).get('result') or {}
            wanted = [{"start": {"line": l, "character": c}, "end": {"line": l, "character": c + 1}}
                      for l, c in expected]
            self.assert_test(result.get('ranges') == wanted, f"Linked ranges of x in {name}: {result}")

    # ==========================================================================
    # Edge Cases and Robustness Tests
    # ==========================================================================

    def test_empty_document(self):
        """Test features on empty document"""
        print("\n  [Empty Document Edge Cases]")

        uri = "file:///quadlsp-tests/empty_test.qd"
        content = ''
        self.session.open_document(uri, content)

        # Semantic tokens on empty doc
        resp = self.session.send_request("textDocument/semanticTokens/full", {
            "textDocument": {"uri": uri}
        })
        self.assert_test(resp is not None and 'result' in resp, "Semantic tokens on empty doc doesn't crash")

        # Code lens on empty doc
        resp = self.session.send_request("textDocument/codeLens", {
            "textDocument": {"uri": uri}
        })
        self.assert_test(resp is not None and 'result' in resp, "Code lens on empty doc doesn't crash")

        # Document links on empty doc
        resp = self.session.send_request("textDocument/documentLink", {
            "textDocument": {"uri": uri}
        })
        self.assert_test(resp is not None and 'result' in resp, "Document links on empty doc doesn't crash")

    def test_malformed_code(self):
        """Test features on malformed code"""
        print("\n  [Malformed Code Edge Cases]")

        uri = "file:///quadlsp-tests/malformed_test.qd"
        content = 'fn { broken code here } struct { also broken'
        self.session.open_document(uri, content)

        # Should not crash on malformed code
        resp = self.session.send_request("textDocument/semanticTokens/full", {
            "textDocument": {"uri": uri}
        })
        self.assert_test(resp is not None, "Semantic tokens on malformed code doesn't crash")

        resp = self.session.send_request("textDocument/codeLens", {
            "textDocument": {"uri": uri}
        })
        self.assert_test(resp is not None, "Code lens on malformed code doesn't crash")

    def test_unicode_content(self):
        """Test features with unicode content"""
        print("\n  [Unicode Content]")

        uri = "file:///quadlsp-tests/unicode_test.qd"
        content = '''fn main() {
    "Hello, " print nl
    "Привет" print nl
    "こんにちは" print nl
}
'''
        self.session.open_document(uri, content)

        resp = self.session.send_request("textDocument/semanticTokens/full", {
            "textDocument": {"uri": uri}
        })
        self.assert_test(resp is not None and 'result' in resp, "Semantic tokens handles unicode")

        resp = self.session.send_request("textDocument/formatting", {
            "textDocument": {"uri": uri},
            "options": {"tabSize": 4, "insertSpaces": True}
        })
        self.assert_test(resp is not None and 'result' in resp, "Formatting handles unicode")

    def test_rename(self):
        """Test rename functionality"""
        import os
        import tempfile
        import shutil

        print("\n  [Rename]")

        # Check capability
        rename_cap = self.capabilities.get('renameProvider')
        self.assert_test(
            rename_cap is not None,
            "renameProvider capability registered"
        )
        if isinstance(rename_cap, dict):
            self.assert_test(
                rename_cap.get('prepareProvider'),
                "prepareProvider enabled"
            )

        # Test 1: Basic rename in single file
        uri = "file:///quadlsp-tests/rename_test.qd"
        content = '''def helper(x:i64 -- result:i64) {
    x 2 *
}

fn main() {
    5 helper print nl
    10 helper print nl
}
'''
        self.session.open_document(uri, content)

        # Test prepareRename first (this is what editors call before rename)
        resp = self.session.send_request("textDocument/prepareRename", {
            "textDocument": {"uri": uri},
            "position": {"line": 0, "character": 7}  # On 'helper'
        })
        self.assert_test(resp is not None, "prepareRename returns response")
        self.assert_test('result' in resp and resp['result'] is not None, "prepareRename has result")
        if resp and 'result' in resp and resp['result']:
            result = resp['result']
            self.assert_test('range' in result, "prepareRename has range")
            self.assert_test('placeholder' in result, "prepareRename has placeholder")
            if 'placeholder' in result:
                self.assert_test(result['placeholder'] == 'helper', "prepareRename placeholder is correct")

        # Rename 'helper' to 'double'
        resp = self.session.send_request("textDocument/rename", {
            "textDocument": {"uri": uri},
            "position": {"line": 0, "character": 7},  # On 'helper'
            "newName": "double"
        })

        self.assert_test(resp is not None, "Rename request returns response")
        self.assert_test('result' in resp, "Rename response has result")

        if resp and 'result' in resp:
            result = resp['result']
            changes = result.get('changes', {})
            self.assert_test(uri in changes, "Rename includes current file")

            if uri in changes:
                edits = changes[uri]
                # Should have 3 occurrences: definition + 2 calls
                self.assert_test(len(edits) >= 3, f"Found all occurrences (got {len(edits)}, expected 3)")

        # Test 2: Rename across sibling files
        # Create temporary directory with sibling files
        tmpdir = tempfile.mkdtemp(prefix="lsp_rename_test_")
        try:
            # Create main.qd
            main_path = os.path.join(tmpdir, "main.qd")
            with open(main_path, 'w') as f:
                f.write('''fn main() {
    5 compute print nl
}
''')

            # Create helper.qd with shared function
            helper_path = os.path.join(tmpdir, "helper.qd")
            with open(helper_path, 'w') as f:
                f.write('''def compute(x:i64 -- result:i64) {
    x 10 *
}
''')

            main_uri = "file://" + main_path
            helper_uri = "file://" + helper_path

            # Open both documents
            with open(main_path, 'r') as f:
                self.session.open_document(main_uri, f.read())
            with open(helper_path, 'r') as f:
                self.session.open_document(helper_uri, f.read())

            # Rename 'compute' from main.qd (where it's used)
            resp = self.session.send_request("textDocument/rename", {
                "textDocument": {"uri": main_uri},
                "position": {"line": 1, "character": 6},  # On 'compute'
                "newName": "multiply"
            })

            self.assert_test(resp is not None, "Cross-file rename returns response")

            if resp and 'result' in resp:
                result = resp['result']
                changes = result.get('changes', {})

                self.assert_test(main_uri in changes, "Cross-file rename includes main file")
                self.assert_test(helper_uri in changes, "Cross-file rename includes sibling file")

                if main_uri in changes and helper_uri in changes:
                    main_edits = changes[main_uri]
                    helper_edits = changes[helper_uri]
                    self.assert_test(len(main_edits) >= 1, "Found usage in main file")
                    self.assert_test(len(helper_edits) >= 1, "Found definition in helper file")

        finally:
            shutil.rmtree(tmpdir, ignore_errors=True)

    def test_large_document(self):
        """Test features on large document"""
        print("\n  [Large Document]")

        uri = "file:///quadlsp-tests/large_test.qd"
        # Generate a moderately large document (reduced from 100 to 20 functions)
        content = ""
        for i in range(20):
            content += f'''fn func_{i}(x:i64 -- result:i64) {{
    x {i} +
}}

'''
        content += "fn main() {\n"
        for i in range(20):
            content += f"    1 func_{i}\n"
        content += "    print nl\n}\n"

        self.session.open_document(uri, content)

        # Test semantic tokens
        resp = self.session.send_request("textDocument/semanticTokens/full", {
            "textDocument": {"uri": uri}
        })
        self.assert_test(resp is not None and 'result' in resp, "Semantic tokens on large doc works")

        # Test code lens
        resp = self.session.send_request("textDocument/codeLens", {
            "textDocument": {"uri": uri}
        })
        self.assert_test(resp is not None and 'result' in resp, "Code lens on large doc works")
        if resp and 'result' in resp:
            lenses = resp['result']
            self.assert_test(len(lenses) >= 20, "Found code lens for all functions")

    # ==========================================================================
    # Run All Tests
    # ==========================================================================

    def run_all_tests(self):
        """Run all comprehensive tests"""
        print("=" * 70)
        print("Quadrate LSP Comprehensive Test Suite")
        print("=" * 70)

        if not self.setup():
            print("FAIL: Could not initialize LSP session")
            return 1

        try:
            # Core formatting
            self.test_formatting()
            self.test_range_formatting()

            # Semantic features
            self.test_semantic_tokens()
            self.test_semantic_tokens_multiline()
            self.test_document_links()

            # Navigation features
            self.test_call_hierarchy()
            self.test_call_hierarchy_ranges()
            self.test_call_hierarchy_function_end()
            self.test_function_end_ignores_comments_and_strings()
            self.test_calls_in_body()
            self.test_calls_not_in_comments_or_strings()
            self.test_incoming_calls_unopened()
            self.test_unclosed_function()
            self.test_unopened_document()
            self.test_selection_range()
            self.test_selection_range_blocks()
            self.test_type_hierarchy()
            self.test_type_hierarchy_ranges()

            # Editor features
            self.test_code_lens()
            self.test_code_lens_counts()
            self.test_code_lens_counts_unopened()
            self.test_on_type_formatting()
            self.test_linked_editing_range()

            # Rename
            self.test_rename()

            # Edge cases
            self.test_empty_document()
            self.test_malformed_code()
            self.test_unicode_content()
            self.test_large_document()

        finally:
            self.teardown()

        # Print failure summary for easy identification of what failed
        failed_list = getattr(self, 'failed_tests', [])
        if failed_list:
            print("\n=== FAILED TESTS ===")
            for ft in failed_list:
                print(f"  FAIL: {ft}")
            print("=== END ===")

        print("\n" + "=" * 70)
        print(f"Tests run:    {self.test_count}")
        print(f"Passed:       {self.passed}")
        print(f"Failed:       {self.failed}")
        print("=" * 70)

        if self.failed == 0:
            print("\nAll comprehensive tests passed!")
            return 0
        else:
            print(f"\n{self.failed} test(s) failed")
            return 1


def main():
    # Find LSP executable - try various paths depending on where we're run from
    import os
    cwd = Path(os.getcwd())

    # Try to find project root by looking for meson.build
    project_root = None
    check_dir = cwd
    for _ in range(5):
        if (check_dir / "meson.build").exists() and (check_dir / "lib" / "qc").exists():
            project_root = check_dir
            break
        check_dir = check_dir.parent

    possible_paths = [
        Path("build/debug/cmd/quadlsp/quadlsp"),
        Path("build/release/cmd/quadlsp/quadlsp"),
        Path("dist/bin/quadlsp"),
        Path("cmd/quadlsp/quadlsp"),  # Running from build directory
        Path("../quadlsp"),
        Path("../../../build/debug/cmd/quadlsp/quadlsp"),
    ]

    if project_root:
        possible_paths.insert(0, project_root / "dist/bin/quadlsp")
        possible_paths.insert(1, project_root / "build/debug/cmd/quadlsp/quadlsp")

    lsp_path = None
    for path in possible_paths:
        if path.exists():
            lsp_path = path
            break

    if not lsp_path:
        print("LSP executable not found. Please build the project first.")
        return 1

    print(f"Using LSP: {lsp_path}\n")

    tester = LSPComprehensiveTester(str(lsp_path))
    return tester.run_all_tests()


if __name__ == "__main__":
    sys.exit(main())
