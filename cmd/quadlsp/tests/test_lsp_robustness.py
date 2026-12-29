#!/usr/bin/env python3
"""
Robustness tests for the Quadrate language server.

Every case here is a regression for a crash or a wedge found by fuzzing the
server the way a broken -- or merely unusual -- client would drive it. The
server must answer or ignore each one, and must never terminate on its own.

Covered:
  * request ids that are strings, floats or objects (JSON-RPC allows all of
    them; stoi() on the id aborted the process)
  * Content-Length headers that are not usable numbers
  * didClose evicting the document and retiring its diagnostics
  * didChange with empty text being honoured rather than skipped
  * out-of-range positions, unknown URIs and unknown methods
  * frames that are unusual but valid keep the server running, and every
    request gets an answer or a JSON-RPC error
  * formatting documents larger than any fixed output buffer
  * UTF-16 positions, percent-encoded URIs and incremental didChange
  * rename, references, highlight and definition land on the exact name
  * diagnostics wait for a pause in typing, and a hung quadlint blocks nothing
"""

import json
import os
import select
import subprocess
import sys
import tempfile
import time
import urllib.parse
from pathlib import Path

TIMEOUT = 30


def frame(obj):
    body = json.dumps(obj).encode()
    return b"Content-Length: " + str(len(body)).encode() + b"\r\n\r\n" + body


INIT = {"jsonrpc": "2.0", "id": 1, "method": "initialize",
        "params": {"processId": None, "rootUri": None, "capabilities": {}}}

DOC_URI = "file:///robustness.qd"
DOC_TEXT = "fn helper() { }\nfn main() { helper }\n"


def launch_once(command):
    """Runs a linter to completion before quadlsp does. The first launch of a new executable can
    take longer than quadlsp waits for a linter (macOS seems to scan it); later ones are quick."""
    subprocess.run(command, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, check=True)


def did_open(uri=DOC_URI, text=DOC_TEXT, version=1):
    return {"jsonrpc": "2.0", "method": "textDocument/didOpen",
            "params": {"textDocument": {"uri": uri, "languageId": "quadrate",
                                        "version": version, "text": text}}}


def did_change(text, version):
    return {"jsonrpc": "2.0", "method": "textDocument/didChange",
            "params": {"textDocument": {"uri": DOC_URI, "version": version},
                       "contentChanges": [{"text": text}]}}


class Session:
    """A server that stays up, for tests where the time between messages matters."""

    def __init__(self, lsp, lint, env=None, cwd=None):
        self.proc = subprocess.Popen([lsp], stdin=subprocess.PIPE, stdout=subprocess.PIPE, env=env, cwd=cwd)
        self.data = b""
        self.send({**INIT, "params": {**INIT["params"], "initializationOptions": {"lint": lint}}})
        self.until(lambda m: m.get("id") == 1)

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.proc.kill()
        self.proc.communicate()

    def send(self, *messages):
        self.proc.stdin.write(b"".join(frame(m) for m in messages))
        self.proc.stdin.flush()

    def receive(self, timeout):
        """The next message, or None if none arrives in time"""
        deadline = time.monotonic() + timeout
        while True:
            header, separator, rest = self.data.partition(b"\r\n\r\n")
            if separator:
                length = int(header.split(b":")[1])
                if len(rest) >= length:
                    self.data = rest[length:]
                    return json.loads(rest[:length])
            left = deadline - time.monotonic()
            if left <= 0 or not select.select([self.proc.stdout], [], [], left)[0]:
                return None
            chunk = os.read(self.proc.stdout.fileno(), 65536)
            if not chunk:
                return None
            self.data += chunk

    def until(self, wanted, timeout=TIMEOUT):
        """Every message up to the first wanted one; the last is None if it never came"""
        messages = []
        deadline = time.monotonic() + timeout
        while not messages or (messages[-1] is not None and not wanted(messages[-1])):
            messages.append(self.receive(max(0, deadline - time.monotonic())))
        return messages

    def diagnostics(self, timeout=TIMEOUT):
        """The messages of the next diagnostics published, or None"""
        last = self.until(lambda m: m.get("method") == "textDocument/publishDiagnostics", timeout)[-1]
        return last and [d["message"] for d in last["params"]["diagnostics"]]


class Runner:
    def __init__(self, lsp_path):
        self.lsp = str(lsp_path)
        self.passed = 0
        self.failures = []

    def drive(self, data):
        """Feed raw bytes to a fresh server; return (returncode, responses)."""
        try:
            proc = subprocess.run([self.lsp], input=data, capture_output=True, timeout=TIMEOUT)
        except subprocess.TimeoutExpired:
            return None, []
        responses = []
        for chunk in proc.stdout.split(b"Content-Length:"):
            _, _, body = chunk.partition(b"\r\n\r\n")
            body = body.strip()
            if not body:
                continue
            try:
                responses.append(json.loads(body))
            except json.JSONDecodeError:
                pass
        return proc.returncode, responses

    def check(self, name, condition, detail=""):
        if condition:
            self.passed += 1
            print("✓ %s" % name)
        else:
            self.failures.append("✗ %s%s" % (name, (" -- " + detail) if detail else ""))
            print(self.failures[-1])

    def survives(self, name, data):
        """The server must exit cleanly (never on a signal) and never hang."""
        rc, responses = self.drive(data)
        if rc is None:
            self.check(name, False, "server hung")
            return []
        if rc < 0:
            self.check(name, False, "server died on signal %d" % -rc)
            return []
        self.check(name, True)
        return responses

    # -- request ids ----------------------------------------------------
    def test_ids(self):
        print("\n-- request ids --")
        cases = {
            "string id": "abc-123",
            "numeric string id": "5",
            "empty string id": "",
            "unicode id": "id-åäö",
        }
        for name, value in cases.items():
            data = frame(INIT) + frame({"jsonrpc": "2.0", "id": value,
                                        "method": "textDocument/documentSymbol",
                                        "params": {"textDocument": {"uri": DOC_URI}}})
            self.survives("survives a %s" % name, data)

        # A string id must come back as a string, not coerced to a number.
        rc, responses = self.drive(
            frame(INIT) + frame(did_open())
            + frame({"jsonrpc": "2.0", "id": "5", "method": "textDocument/documentSymbol",
                     "params": {"textDocument": {"uri": DOC_URI}}}))
        echoed = [r.get("id") for r in responses if r.get("id") is not None]
        self.check("a string id is echoed back as a string", "5" in echoed,
                   "ids seen: %r" % (echoed,))

        # An integer id must stay an integer.
        rc, responses = self.drive(
            frame(INIT) + frame(did_open())
            + frame({"jsonrpc": "2.0", "id": 7, "method": "textDocument/documentSymbol",
                     "params": {"textDocument": {"uri": DOC_URI}}}))
        echoed = [r.get("id") for r in responses if r.get("id") is not None]
        self.check("an integer id is echoed back as an integer", 7 in echoed,
                   "ids seen: %r" % (echoed,))

        for name, value in {"float id": 1.5, "object id": {"a": 1}, "array id": [1]}.items():
            self.survives("survives a %s" % name,
                          frame(INIT) + frame({"jsonrpc": "2.0", "id": value,
                                               "method": "shutdown", "params": {}}))

    # -- framing --------------------------------------------------------
    def test_framing(self):
        print("\n-- message framing --")
        raw = {
            "non-numeric Content-Length": b"Content-Length: abc\r\n\r\n{}",
            "negative Content-Length": b"Content-Length: -1\r\n\r\n{}",
            "overflowing Content-Length": b"Content-Length: 999999999999\r\n\r\n{}",
            "Content-Length beyond the cap": b"Content-Length: 99999999\r\n\r\n{}",
            "zero Content-Length": b"Content-Length: 0\r\n\r\n",
            "header without a body": b"Content-Length: 500\r\n\r\n{\"jsonrpc\"",
            "no header at all": b'{"jsonrpc":"2.0","id":1,"method":"initialize","params":{}}',
            "body that is not JSON": frame({}) [:-2] + b"xx",
            "JSON that is not an object": b"Content-Length: 7\r\n\r\n[1,2,3]",
        }
        for name, data in raw.items():
            self.survives("survives %s" % name, data)

    # -- document lifecycle ---------------------------------------------
    def test_lifecycle(self):
        print("\n-- document lifecycle --")

        def symbols_after(*messages):
            data = frame(INIT) + b"".join(frame(m) for m in messages) + frame(
                {"jsonrpc": "2.0", "id": 99, "method": "textDocument/documentSymbol",
                 "params": {"textDocument": {"uri": DOC_URI}}})
            _, responses = self.drive(data)
            for r in responses:
                if r.get("id") == 99:
                    return r.get("result") or []
            return None

        base = symbols_after(did_open())
        self.check("an open document reports its symbols", bool(base),
                   "got %r" % (base,))

        text = ("import \"libm.so\" as \"m\" {\n\tfn sqrt(x:f64 -- r:f64)\n}\n"
                "struct Point { x:f64 y:f64 }\n"
                "fn add(a:i64 b:i64 -- sum:i64) { + }\n"
                "fn noop() { }\n"
                "test \"adds\" { }\n")
        symbols = symbols_after(did_open(text=text)) or []
        got = [(s["name"], s["kind"], s.get("detail"), s["range"]["start"]["line"],
                s["range"]["end"]["character"]) for s in symbols]
        expected = [("m", 3, None, 0, 1),
                    ("Point", 23, "{ x:f64 y:f64 }", 3, 5),
                    ("add", 12, "(a:i64 b:i64 -- sum:i64)", 4, 3),
                    ("noop", 12, "()", 5, 4),
                    ("adds", 12, 'test "adds"', 6, 4)]
        self.check("symbols have a name, kind, detail and range", got == expected, "got %r" % (got,))
        self.check("a symbol's selectionRange equals its range",
                   all(s["selectionRange"] == s["range"] for s in symbols), "got %r" % (symbols,))

        cleared = symbols_after(did_open(), {
            "jsonrpc": "2.0", "method": "textDocument/didChange",
            "params": {"textDocument": {"uri": DOC_URI, "version": 2},
                       "contentChanges": [{"text": ""}]}})
        self.check("didChange to empty text clears the document", cleared == [],
                   "expected no symbols, got %r" % (cleared,))

        closed = symbols_after(did_open(), {
            "jsonrpc": "2.0", "method": "textDocument/didClose",
            "params": {"textDocument": {"uri": DOC_URI}}})
        self.check("didClose evicts the document", closed == [],
                   "expected no symbols, got %r" % (closed,))

        # Closing must retire the squiggles the client is still showing.
        data = (frame(INIT)
                + frame(did_open(text="fn main( { oh no\n"))
                + frame({"jsonrpc": "2.0", "method": "textDocument/didClose",
                         "params": {"textDocument": {"uri": DOC_URI}}}))
        _, responses = self.drive(data)
        published = [r["params"]["diagnostics"] for r in responses
                     if r.get("method") == "textDocument/publishDiagnostics"]
        self.check("a broken document publishes diagnostics",
                   any(len(d) > 0 for d in published), "published: %r" % (published,))
        self.check("didClose publishes an empty diagnostics list",
                   bool(published) and published[-1] == [],
                   "last publish was %r" % (published[-1] if published else None,))

        self.survives("survives didClose for a document never opened",
                      frame(INIT) + frame({"jsonrpc": "2.0", "method": "textDocument/didClose",
                                           "params": {"textDocument": {"uri": "file:///nope.qd"}}}))
        self.survives("survives a repeated didClose",
                      frame(INIT) + frame(did_open())
                      + frame({"jsonrpc": "2.0", "method": "textDocument/didClose",
                               "params": {"textDocument": {"uri": DOC_URI}}}) * 3)
        self.survives("survives didChange with no text member",
                      frame(INIT) + frame(did_open())
                      + frame({"jsonrpc": "2.0", "method": "textDocument/didChange",
                               "params": {"textDocument": {"uri": DOC_URI},
                                          "contentChanges": [{}]}}))

    # -- hostile parameters ---------------------------------------------
    def test_params(self):
        print("\n-- request parameters --")
        pos = lambda line, ch: {"textDocument": {"uri": DOC_URI},
                                "position": {"line": line, "character": ch}}
        cases = {
            "negative positions": pos(-5, -5),
            "positions past the end": pos(10 ** 9, 10 ** 9),
            "int64-max positions": pos(2 ** 63 - 1, 2 ** 63 - 1),
            "fractional positions": pos(0.5, 0.5),
        }
        for name, params in cases.items():
            self.survives("survives %s" % name,
                          frame(INIT) + frame(did_open())
                          + frame({"jsonrpc": "2.0", "id": 2, "method": "textDocument/hover",
                                   "params": params}))

        self.survives("survives a request for an unopened document",
                      frame(INIT) + frame({"jsonrpc": "2.0", "id": 2,
                                           "method": "textDocument/hover", "params": pos(0, 0)}))
        self.survives("survives an unknown method",
                      frame(INIT) + frame({"jsonrpc": "2.0", "id": 2,
                                           "method": "nonsense/method", "params": {}}))
        self.survives("survives params of the wrong type",
                      frame(INIT) + frame({"jsonrpc": "2.0", "id": 2,
                                           "method": "textDocument/hover", "params": "a string"}))
        self.survives("survives a rename to an empty name",
                      frame(INIT) + frame(did_open())
                      + frame({"jsonrpc": "2.0", "id": 2, "method": "textDocument/rename",
                               "params": {**pos(0, 3), "newName": ""}}))
        self.survives("survives a rename to control characters",
                      frame(INIT) + frame(did_open())
                      + frame({"jsonrpc": "2.0", "id": 2, "method": "textDocument/rename",
                               "params": {**pos(0, 3), "newName": "[2J"}}))
        self.survives("survives call-hierarchy data with a non-numeric line",
                      frame(INIT) + frame(did_open())
                      + frame({"jsonrpc": "2.0", "id": 2, "method": "callHierarchy/incomingCalls",
                               "params": {"item": {"name": "main", "kind": 12, "uri": DOC_URI,
                                                   "data": "%s|main|not-a-number" % DOC_URI,
                                                   "range": {"start": {"line": 0, "character": 0},
                                                             "end": {"line": 0, "character": 1}},
                                                   "selectionRange": {
                                                       "start": {"line": 0, "character": 0},
                                                       "end": {"line": 0, "character": 1}}}}}))

    # -- size -----------------------------------------------------------
    def test_size(self):
        print("\n-- large input --")
        self.survives("survives a 1 MB document",
                      frame(INIT) + frame(did_open(uri="file:///big.qd",
                                                   text="fn main() { " + "1 drop " * 100000 + "}\n")))
        self.survives("survives a deeply nested document",
                      frame(INIT) + frame(did_open(uri="file:///deep.qd",
                                                   text="fn main() {" + "{" * 20000 + "}" * 20000 + "}\n")))
        self.survives("survives a document that is all parse errors",
                      frame(INIT) + frame(did_open(uri="file:///bad.qd", text="}" * 50000)))
        self.survives("survives a flood of requests",
                      frame(INIT) + frame(did_open()) + b"".join(
                          frame({"jsonrpc": "2.0", "id": i, "method": "textDocument/documentSymbol",
                                 "params": {"textDocument": {"uri": DOC_URI}}})
                          for i in range(3, 503)))

    # -- helpers for request/response tests ----------------------------
    @staticmethod
    def request(req_id, method, params):
        return {"jsonrpc": "2.0", "id": req_id, "method": method, "params": params}

    @staticmethod
    def at(uri, line, character, **extra):
        params = {"textDocument": {"uri": uri}, "position": {"line": line, "character": character}}
        params.update(extra)
        return params

    def answer(self, messages, req_id, init=INIT):
        data = frame(init) + b"".join(m if isinstance(m, bytes) else frame(m) for m in messages)
        _, responses = self.drive(data)
        for r in responses:
            if r.get("id") == req_id and "method" not in r:
                return r
        return None

    @staticmethod
    def ranges(response):
        result = (response or {}).get("result") or []
        if isinstance(result, dict):
            result = [e for edits in (result.get("changes") or {}).values() for e in edits]
        return sorted((r["range"]["start"]["line"], r["range"]["start"]["character"],
                       r["range"]["end"]["character"]) for r in result)

    # -- framing and protocol errors ------------------------------------
    def test_protocol(self):
        print("\n-- protocol --")
        hover = self.request(5, "textDocument/hover", self.at(DOC_URI, 1, 13))
        body = json.dumps(hover).encode()
        frames = {
            "a lowercase content-length header": b"content-length: %d\r\n\r\n" % len(body) + body,
            "a header with no space after the colon": b"Content-Length:%d\r\n\r\n" % len(body) + body,
            "Content-Type after Content-Length":
                b"Content-Length: %d\r\nContent-Type: application/vscode-jsonrpc; charset=utf-8\r\n\r\n"
                % len(body) + body,
            "a Content-Length: 0 frame before it": b"Content-Length: 0\r\n\r\n" + frame(hover),
            "a frame without Content-Length before it": b"Content-Type: text/plain\r\n\r\n" + frame(hover),
            "an oversized frame before it":
                b"Content-Length: 20000000\r\n\r\n" + b"x" * 20000000 + frame(hover),
        }
        for name, data in frames.items():
            response = self.answer([did_open(), data], 5)
            self.check("answers a request after %s" % name,
                       response is not None and "result" in response, "got %r" % (response,))

        response = self.answer([self.request(2, "nonsense/method", {})], 2)
        self.check("an unknown request gets MethodNotFound",
                   (response or {}).get("error", {}).get("code") == -32601, "got %r" % (response,))
        _, responses = self.drive(frame(INIT) + frame({"jsonrpc": "2.0", "method": "nonsense/notify"}))
        self.check("an unknown notification gets no response",
                   all(r.get("id") == 1 or "method" in r for r in responses), "got %r" % (responses,))
        for method, params in {"textDocument/hover": "a string",
                               "textDocument/definition": {"textDocument": {"uri": DOC_URI}},
                               "textDocument/rename": self.at(DOC_URI, 0, 3)}.items():
            response = self.answer([did_open(), self.request(2, method, params)], 2)
            self.check("%s with bad params gets InvalidParams" % method,
                       (response or {}).get("error", {}).get("code") == -32602, "got %r" % (response,))

        shutdown = self.request(2, "shutdown", None)
        response = self.answer([shutdown, self.request(3, "textDocument/documentSymbol",
                                                       {"textDocument": {"uri": DOC_URI}})], 3)
        self.check("a request after shutdown gets InvalidRequest",
                   (response or {}).get("error", {}).get("code") == -32600, "got %r" % (response,))
        exit_msg = {"jsonrpc": "2.0", "method": "exit"}
        rc, _ = self.drive(frame(INIT) + frame(shutdown) + frame(exit_msg))
        self.check("exit after shutdown exits 0", rc == 0, "rc %r" % (rc,))
        rc, _ = self.drive(frame(INIT) + frame(exit_msg))
        self.check("exit without shutdown exits 1", rc == 1, "rc %r" % (rc,))

    # -- formatting -----------------------------------------------------
    def test_formatting(self):
        print("\n-- formatting --")
        uri = "file:///big_format.qd"
        text = "".join("fn f%d( -- x:i64) {\n1\n}\n" % i for i in range(12000)) + "fn main() {\n f0 print\n}\n"
        response = self.answer([did_open(uri=uri, text=text),
                                self.request(2, "textDocument/formatting",
                                             {"textDocument": {"uri": uri},
                                              "options": {"tabSize": 4, "insertSpaces": False}})], 2)
        edits = (response or {}).get("result") or []
        new_text = edits[0]["newText"] if len(edits) == 1 else ""
        self.check("formats a document larger than 256 KiB in full",
                   len(text) > 262144 and new_text.endswith("fn main() {\n\tf0 print\n}\n")
                   and new_text.count("fn f") == 12000, "got %d edits, %d bytes" % (len(edits), len(new_text)))

        response = self.answer([did_open(text="fn main( { oh no\n"),
                                self.request(2, "textDocument/formatting",
                                             {"textDocument": {"uri": DOC_URI},
                                              "options": {"tabSize": 4, "insertSpaces": False}})], 2)
        self.check("does not format a document that does not parse",
                   response is not None and response.get("result") == [], "got %r" % (response,))

    # -- positions, URIs and document sync ------------------------------
    def test_positions(self):
        print("\n-- positions --")
        uri = "file:///utf16.qd"
        text = 'fn helper( -- x:i64) { 1 }\nfn main() {\n  "åäö😀" helper print\n}\n'
        line = '  "åäö😀" helper print'
        col16 = len(line[:line.index("helper")].encode("utf-16-le")) // 2

        response = self.answer([did_open(uri=uri, text=text),
                                self.request(2, "textDocument/definition", self.at(uri, 2, col16 + 1))], 2)
        location = (response or {}).get("result") or {}
        self.check("a UTF-16 position after non-ASCII text resolves the word under it",
                   location.get("range", {}).get("start") == {"line": 0, "character": 3},
                   "got %r" % (response,))

        response = self.answer([did_open(uri=uri, text=text),
                                self.request(2, "textDocument/references",
                                             self.at(uri, 0, 4, context={"includeDeclaration": True}))], 2)
        self.check("reference ranges are reported in UTF-16 code units",
                   self.ranges(response) == [(0, 3, 9), (2, col16, col16 + 6)], "got %r" % (response,))

        response = self.answer([did_open(uri=uri, text=text),
                                self.request(2, "textDocument/semanticTokens/full",
                                             {"textDocument": {"uri": uri}})], 2)
        data = ((response or {}).get("result") or {}).get("data") or []
        tokens, line_no, col = [], 0, 0
        for i in range(0, len(data) - 4, 5):
            line_no += data[i]
            col = data[i + 1] if data[i] else col + data[i + 1]
            tokens.append((line_no, col, data[i + 2]))
        self.check("semantic tokens use UTF-16 columns and lengths",
                   (2, 2, 7) in tokens and (2, col16, 6) in tokens, "got %r" % (tokens,))

        utf8_init = json.loads(json.dumps(INIT))
        utf8_init["params"]["capabilities"] = {"general": {"positionEncodings": ["utf-8", "utf-16"]}}
        data = frame(utf8_init) + frame(did_open(uri=uri, text=text)) + frame(
            self.request(2, "textDocument/references", self.at(uri, 0, 4, context={"includeDeclaration": True})))
        _, responses = self.drive(data)
        init_reply = next((r for r in responses if r.get("id") == 1), {})
        refs = next((r for r in responses if r.get("id") == 2), None)
        col8 = len(line[:line.index("helper")].encode())
        self.check("a client offering utf-8 gets byte columns",
                   init_reply.get("result", {}).get("capabilities", {}).get("positionEncoding") == "utf-8"
                   and self.ranges(refs) == [(0, 3, 9), (2, col8, col8 + 6)], "got %r" % (refs,))

        change = {"jsonrpc": "2.0", "method": "textDocument/didChange",
                  "params": {"textDocument": {"uri": DOC_URI, "version": 2}, "contentChanges": [
                      {"text": "fn one() { }\nfn main() { one }\n"},
                      {"range": {"start": {"line": 0, "character": 3}, "end": {"line": 0, "character": 6}},
                       "text": "two"},
                      {"range": {"start": {"line": 1, "character": 12}, "end": {"line": 1, "character": 15}},
                       "text": "two"}]}}
        response = self.answer([did_open(), change, self.request(2, "textDocument/documentSymbol",
                                                                  {"textDocument": {"uri": DOC_URI}})], 2)
        names = [s.get("name") for s in (response or {}).get("result") or []]
        self.check("didChange applies every content change in order", "two" in names and "helper" not in names,
                   "symbols %r" % (names,))

        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp) / "my dir"
            folder.mkdir()
            (folder / "lib.qd").write_text("fn helper( -- x:i64) { 1 }\n")
            main_text = "fn main() {\n  helper print\n}\n"
            (folder / "main.qd").write_text(main_text)
            main_uri = "file://" + urllib.parse.quote(str(folder / "main.qd"))
            response = self.answer([did_open(uri=main_uri, text=main_text),
                                    self.request(2, "textDocument/definition", self.at(main_uri, 1, 3))], 2)
            target = ((response or {}).get("result") or {}).get("uri")
            self.check("percent-encoded URIs resolve sibling files",
                       target == "file://" + urllib.parse.quote(str(folder / "lib.qd")), "got %r" % (response,))

        # A field whose struct is declared in the file beside the document
        with tempfile.TemporaryDirectory() as tmp:
            (Path(tmp) / "types.qd").write_text("struct P {\n  foo:i64\n}\n")
            main_uri = "file://" + os.path.join(tmp, "main.qd")
            expected = {"uri": "file://" + os.path.join(tmp, "types.qd"),
                        "range": {"start": {"line": 1, "character": 2}, "end": {"line": 1, "character": 5}}}
            for what, access in (("access", "p <<foo drop"), ("store", "p 1 >>foo drop"),
                                 ("store of a variable", "2 -> n p n >>foo drop")):
                main_text = "def f(p:P -- ) {\n  %s\n}\nfn main() { }\n" % access
                (Path(tmp) / "main.qd").write_text(main_text)
                character = main_text.splitlines()[1].index("foo")
                response = self.answer([did_open(uri=main_uri, text=main_text),
                                        self.request(2, "textDocument/definition",
                                                     self.at(main_uri, 1, character))], 2)
                self.check("definition on a field %s finds the struct in a sibling file" % what,
                           (response or {}).get("result") == expected, "got %r" % (response,))

        # The calls between the operand and the field, some to one function with and without its error
        # handled, are declared in sibling and module files. What a function of a missing module does is
        # not known, nor which of the methods of one name is called where their effects differ
        with tempfile.TemporaryDirectory() as tmp:
            for name, text in (("types.qd", "struct P {\n  foo:i64\n}\nstruct Q {\n  foo:i64\n}\n"),
                               ("calls.qd", "fn inc(a:i64 -- b:i64) { 1 + }\nfn risky( -- a:i64)! { 1 }\n"
                                           "fn run<..a, ..b>(..a f:fn(..a -- ..b) -- ..b) { call }\n"
                                           "fn unchanged<..a>(..a f:fn(..a -- ..a) -- ..a) { call }\n"
                                           "def (v:P) same( -- a:i64) { 1 }\ndef (v:Q) same( -- a:i64) { 1 }\n"
                                           "def (v:P) get( -- a:i64) { 1 }\ndef (v:Q) get( -- a:i64 b:i64) { 1 2 }\n"
                                           "def (v:P) try( -- a:i64) { 1 }\ndef (v:Q) try( -- a:i64)! { 1 }\n"),
                               ("lib/lib.qd", "pub struct R {\n  bar:i64\n}\npub fn two( -- a:i64 b:i64) { 1 2 }\n"
                                              "pub fn (r:R) take(a:i64 -- ) { drop }\n")):
                (Path(tmp) / name).parent.mkdir(exist_ok=True)
                (Path(tmp) / name).write_text(text)
            main_uri = "file://" + os.path.join(tmp, "main.qd")
            for calls, line in (("1 inc inc inc drop", 1), ("lib::two drop inc drop lib::two drop drop", 1),
                                ("risky! drop risky drop drop risky! drop", 1), ("risky drop risky! drop", None),
                                ("r 1 take r 2 inc take", 1), ("drop lib::two inc drop drop", 4),
                                ("fn ( -- ) { } unchanged", 1), ("q fn (a:Q -- ) { drop } run", None),
                                ("gone::f drop", None), ("same drop", 4), ("get drop", None),
                                ("get drop drop", None), ("try drop", None)):
                main_text = ("use lib use gone\ndef f(q:Q p:P r:lib::R -- ) {\n  q p %s <<foo drop\n}\n"
                             "fn main() { }\n" % calls)
                (Path(tmp) / "main.qd").write_text(main_text)
                response = self.answer([did_open(uri=main_uri, text=main_text),
                                        self.request(2, "textDocument/definition", self.at(
                                            main_uri, 2, main_text.splitlines()[2].index("foo")))], 2)
                expected = None if line is None else {
                    "uri": "file://" + os.path.join(tmp, "types.qd"),
                    "range": {"start": {"line": line, "character": 2}, "end": {"line": line, "character": 5}}}
                self.check("definition on a field after `%s` finds its struct" % calls if expected else
                           "definition on a field of what `%s` leaves finds nothing" % calls,
                           response is not None and response.get("result") == expected, "got %r" % (response,))

        # The location is in the text the editor has open for the other file, not in the file on disk
        with tempfile.TemporaryDirectory() as tmp:
            for name, text in (("types.qd", "struct P {\n  foo:i64\n}\nfn helper( -- ) { }\n"),
                               ("lib/lib.qd", "pub struct Q {\n  bar:i64\n}\npub fn assist( -- ) { }\n")):
                (Path(tmp) / name).parent.mkdir(exist_ok=True)
                (Path(tmp) / name).write_text(text)
                main_uri = "file://" + os.path.join(tmp, "main.qd")
                other_uri = "file://" + os.path.join(tmp, name)
                main_text = ("use lib\ndef f(p:P q:lib::Q -- ) {\n  p <<foo drop\n  q <<bar drop\n"
                             "  helper\n  lib::assist\n}\nfn main() { }\n")
                for word, line, start in ((("foo", 3, 2), ("helper", 5, 3)) if name == "types.qd" else
                                          (("bar", 3, 2), ("assist", 5, 7))):
                    at = main_text[:main_text.index(word)]
                    for what, opened in (("moved", "\n\n" + text), ("half-written", "\n\n" + text + "fn g( -- ) {")):
                        response = self.answer([did_open(uri=main_uri, text=main_text),
                                                did_open(uri=other_uri, text=opened),
                                                self.request(2, "textDocument/definition", self.at(
                                                    main_uri, at.count("\n"), len(at) - at.rfind("\n") - 1))], 2)
                        expected = {"uri": other_uri, "range": {
                            "start": {"line": line, "character": start},
                            "end": {"line": line, "character": start + len(word)}}}
                        self.check("definition of %s is where the open, %s %s has it" % (word, what, name),
                                   (response or {}).get("result") == expected, "got %r" % (response,))

        # A workspace opened through a symlink: siblings keep the opened path, and the text the
        # editor has open for one is used rather than the file on disk
        with tempfile.TemporaryDirectory() as tmp:
            real = Path(tmp) / "real"
            real.mkdir()
            link = Path(tmp) / "link"
            link.symlink_to(real)
            (real / "lib.qd").write_text("fn helper( -- x:i64) { 1 }\n")
            main_text = "fn main() {\n  helper print\n}\n"
            (real / "main.qd").write_text(main_text)
            main_uri = "file://" + urllib.parse.quote(str(link / "main.qd"))
            lib_uri = "file://" + urllib.parse.quote(str(link / "lib.qd"))
            response = self.answer([did_open(uri=main_uri, text=main_text),
                                    self.request(2, "textDocument/definition", self.at(main_uri, 1, 3))], 2)
            target = ((response or {}).get("result") or {}).get("uri")
            self.check("definition in a symlinked workspace keeps the opened path", target == lib_uri,
                       "got %r" % (response,))
            response = self.answer([did_open(uri=main_uri, text=main_text),
                                    did_open(uri=lib_uri, text="\nfn helper( -- x:i64) { 1 }\n"),
                                    self.request(2, "textDocument/rename",
                                                 dict(self.at(main_uri, 1, 3), newName="renamed"))], 2)
            changes = ((response or {}).get("result") or {}).get("changes") or {}
            lines = [e["range"]["start"]["line"] for e in changes.get(lib_uri, [])]
            self.check("rename in a symlinked workspace edits the open sibling",
                       set(changes) == {main_uri, lib_uri} and lines == [1], "got %r" % (response,))

        # A local path dependency keeps the opened path too, unless its `..` leaves through a
        # symlink: then only the resolved path names the right directory
        with tempfile.TemporaryDirectory() as tmp:
            real = Path(tmp) / "real"
            link = Path(tmp) / "link"
            link.symlink_to(real)
            app_link = Path(tmp) / "app_link"
            app_link.symlink_to(real / "app")
            (real / "app").mkdir(parents=True)
            (real / "helper").mkdir()
            (real / "helper" / "qd.json").write_text(json.dumps({"name": "helper"}))
            (real / "helper" / "helper.qd").write_text("pub fn assist( -- x:i64) { 1 }\n")
            main_text = "use helper\n\nfn main() {\n  helper::assist print\n}\n"
            (real / "app" / "main.qd").write_text(main_text)
            resolved = Path(os.path.realpath(real))
            for name, app, written, expected in [
                    ("keeps the opened path", link / "app", "../helper", link),
                    ("with a trailing slash keeps the opened path", link / "app", "../helper/", link),
                    ("above a symlinked directory is found", app_link, "../helper", resolved)]:
                (real / "app" / "qd.json").write_text(json.dumps({"name": "app", "dependencies": {"helper": written}}))
                main_uri = "file://" + urllib.parse.quote(str(app / "main.qd"))
                helper_uri = "file://" + urllib.parse.quote(str(expected / "helper" / "helper.qd"))
                for what, line, character in [("use", 0, 5), ("call", 3, 11)]:
                    response = self.answer([did_open(uri=main_uri, text=main_text),
                                            self.request(2, "textDocument/definition",
                                                         self.at(main_uri, line, character))], 2)
                    target = ((response or {}).get("result") or {}).get("uri")
                    self.check("definition on a %s of a path dependency %s" % (what, name), target == helper_uri,
                               "got %r" % (response,))

    def test_unsaved(self):
        """A document that is open but not on disk yet sees the files beside it, by its open text"""
        print("\n-- unsaved documents --")

        def write(directory, files):
            for name, text in files.items():
                (Path(directory) / name).write_text(text)
            return "file://" + os.path.join(directory, "main.qd")

        lib = {"lib.qd": "pub const SIB = 42\npub fn helper( -- x:i64) { 1 }\n"}
        for what, files, text, expected in (
                ("sees a sibling's symbols", lib, "fn main() { SIB print helper print }\n", []),
                ("still reports an unknown name", lib, "fn main() { missing }\n", ["missing"]),
                ("does not see another program's symbols", {"tool.qd": "const SIB = 42\nfn main() { }\n"},
                 "fn main() { SIB print }\n", ["SIB"]),
                ("may `use` a sibling", lib, "use \"lib.qd\"\nfn main() { lib::SIB print }\n", [])):
            for saved in (False, True):
                with tempfile.TemporaryDirectory() as directory, Session(self.lsp, {"enabled": False}) as session:
                    uri = write(directory, {**files, **({"main.qd": text} if saved else {})})
                    session.send(did_open(uri=uri, text=text))
                    found = session.diagnostics()
                    self.check("%s document %s" % ("a saved" if saved else "an unsaved", what),
                               found is not None and len(found) == len(expected)
                               and all(name in message for name, message in zip(expected, found)), "got %r" % (found,))

        # Its main() makes it a program of its own, so a rename leaves the one beside it alone
        with tempfile.TemporaryDirectory() as directory:
            uri = write(directory, {"tool.qd": "fn main() { foo drop }\n"})
            response = self.answer([did_open(uri=uri, text="var foo = 1\nfn main() { foo drop }\n"),
                                    self.request(2, "textDocument/rename", dict(self.at(uri, 0, 5), newName="zz"))], 2)
            changes = ((response or {}).get("result") or {}).get("changes") or {}
            self.check("renaming a global of an unsaved program leaves another program alone",
                       set(changes) == {uri}, "got %r" % (response,))

        # Its `use` keeps the global of the file it names out of its own `->`
        with tempfile.TemporaryDirectory() as directory:
            uri = write(directory, {"lib.qd": "var foo = 1\n"})
            response = self.answer([did_open(uri=uri, text="use \"lib.qd\"\nfn main() { 2 -> foo foo drop }\n"),
                                    self.request(2, "textDocument/rename", dict(self.at(uri, 1, 18), newName="zz"))], 2)
            changes = ((response or {}).get("result") or {}).get("changes") or {}
            self.check("renaming a local of an unsaved document leaves a `use`d file's global alone",
                       set(changes) == {uri}, "got %r" % (response,))

        # An untitled document is in no directory, least of all the server's own
        with tempfile.TemporaryDirectory() as directory:
            write(directory, lib)
            with Session(str(Path(self.lsp).resolve()), {"enabled": False}, cwd=directory) as session:
                session.send(did_open(uri="untitled:Untitled-1", text="fn main() { SIB print }\n"))
                found = session.diagnostics()
                self.check("an untitled document does not see the files in the working directory",
                           bool(found) and "SIB" in found[0], "got %r" % (found,))

    # -- rename, references, highlight, definition ----------------------
    def test_names(self):
        print("\n-- names --")
        uri = "file:///names.qd"

        def rename(text, line, character, new_name="zz"):
            return self.answer([did_open(uri=uri, text=text),
                                self.request(2, "textDocument/rename",
                                             dict(self.at(uri, line, character), newName=new_name))], 2)

        text = "fn a() { } fn bb() { a }\nfn main() { bb }\n"
        self.check("renaming a function declared second on a line edits its name",
                   self.ranges(rename(text, 1, 12)) == [(0, 14, 16), (1, 12, 14)])
        response = self.answer([did_open(uri=uri, text=text),
                                self.request(2, "textDocument/documentHighlight", self.at(uri, 1, 12))], 2)
        self.check("highlight finds a function declared second on a line",
                   self.ranges(response) == [(0, 14, 16), (1, 12, 14)], "got %r" % (response,))
        response = self.answer([did_open(uri=uri, text=text),
                                self.request(2, "textDocument/definition", self.at(uri, 1, 12))], 2)
        self.check("definition covers exactly the function name",
                   ((response or {}).get("result") or {}).get("range") ==
                   {"start": {"line": 0, "character": 14}, "end": {"line": 0, "character": 16}},
                   "got %r" % (response,))

        text = "fn main() {\n  1 -> ab 2 -> b\n  ab b + print\n}\n"
        self.check("renaming local b leaves ab alone",
                   self.ranges(rename(text, 2, 5)) == [(1, 15, 16), (2, 5, 6)])
        text = "fn main() {\n  1 ->ab\n  ab print\n}\n"
        self.check("renaming a local bound without a space after the arrow",
                   self.ranges(rename(text, 2, 2)) == [(1, 6, 8), (2, 2, 4)])
        text = "fn first() {\n  1 -> x x print\n}\nfn second() {\n  2 -> x x print\n}\n"
        self.check("renaming a local stays inside its own function",
                   self.ranges(rename(text, 4, 9)) == [(4, 7, 8), (4, 9, 10)])

        text = "def f(count:i64 -- ) {\n  count print\n}\nfn main() { 1 f }\n"
        self.check("renaming a parameter renames its declaration",
                   self.ranges(rename(text, 1, 3)) == [(0, 6, 11), (1, 2, 7)])
        for include, expected in ((True, [(0, 6, 11), (1, 2, 7)]), (False, [(1, 2, 7)])):
            response = self.answer([did_open(uri=uri, text=text),
                                    self.request(2, "textDocument/references",
                                                 self.at(uri, 1, 3, context={"includeDeclaration": include}))], 2)
            self.check("parameter references honour includeDeclaration=%s" % include,
                       self.ranges(response) == expected, "got %r" % (response,))

        # A parameter or field is recorded at the last token of its type
        for kind in ("[]i64", "[][]i64", "fn(i64 -- i64)", "fn(foo:i64 -- foo:i64)", "fn(fn(i64 -- ) -- )",
                     "[]fn(foo:i64 -- )", "ct::Vec<i64>", "ct::Vec<[]i64>", "?i64"):
            for before in ("", "a:fn(foo:i64 -- ) "):
                text = "def f(%sfoo:%s -- ) {\n  foo drop\n}\n" % (before, kind)
                start = 6 + len(before)
                expected = [(0, start, start + 3), (1, 2, 5)]
                what = "%sfoo:%s" % (before, kind)
                for line, character in ((1, 3), (0, start + 1)):
                    response = rename(text, line, character)
                    self.check("renaming %s from line %d edits its declaration and use" % (what, line),
                               self.ranges(response) == expected, "got %r" % (response,))
                response = self.answer([did_open(uri=uri, text=text),
                                        self.request(2, "textDocument/references",
                                                     self.at(uri, 1, 3, context={"includeDeclaration": True}))], 2)
                self.check("references of %s include its declaration" % what,
                           self.ranges(response) == expected, "got %r" % (response,))
                response = self.answer([did_open(uri=uri, text=text),
                                        self.request(2, "textDocument/definition", self.at(uri, 1, 3))], 2)
                self.check("definition of %s covers exactly its name" % what,
                           ((response or {}).get("result") or {}).get("range") ==
                           {"start": {"line": 0, "character": start}, "end": {"line": 0, "character": start + 3}},
                           "got %r" % (response,))

            text = "struct P {\n  foo:%s\n}\ndef f(p:P -- ) {\n  p <<foo drop\n}\n" % kind
            response = rename(text, 4, 7)
            self.check("renaming field foo:%s edits its declaration and use" % kind,
                       self.ranges(response) == [(1, 2, 5), (4, 6, 9)], "got %r" % (response,))

        text = "def f(foo:i64 -- foo:[]i64) {\n  foo drop\n}\n"
        self.check("renaming an input and an output of one name edits both",
                   self.ranges(rename(text, 1, 3)) == [(0, 6, 9), (0, 17, 20), (1, 2, 5)])

        # A method's receiver is a local of it, declared before the method's name
        for receiver in ("v:P", "v : P", "v:P<T>", "v:m::P", "\n  v:P", "v /* v:P */ :P"):
            for name in ("g", "v"):
                first = "struct P {\n  x:i64\n}\ndef (v:P) f( -- ) {\n  v drop\n}\n"
                text = first + "def (%s) %s( -- ) {\n  v <<x drop\n  v drop\n}\n" % (receiver, name)
                line, start = (7, 2) if "\n" in receiver else (6, 5)
                expected = [(line, start, start + 1), (line + 1, 2, 3), (line + 2, 2, 3)]
                what = "receiver (%s) of %s" % (receiver, name)
                for at_line, character in ((line, start), (line + 1, 2), (line + 2, 2)):
                    response = rename(text, at_line, character)
                    self.check("renaming %s from line %d edits its declaration and uses" % (what, at_line),
                               self.ranges(response) == expected, "got %r" % (response,))
                for include in (True, False):
                    response = self.answer([did_open(uri=uri, text=text),
                                            self.request(2, "textDocument/references",
                                                         self.at(uri, line + 1, 2,
                                                                 context={"includeDeclaration": include}))], 2)
                    self.check("references of %s honour includeDeclaration=%s" % (what, include),
                               self.ranges(response) == expected[0 if include else 1:], "got %r" % (response,))
                if name == "g":
                    response = self.answer([did_open(uri=uri, text=text),
                                            self.request(2, "textDocument/definition", self.at(uri, line + 1, 2))], 2)
                    self.check("definition of %s covers exactly its name" % what,
                               ((response or {}).get("result") or {}).get("range") ==
                               {"start": {"line": line, "character": start},
                                "end": {"line": line, "character": start + 1}}, "got %r" % (response,))
        # A comment in a signature is stepped over, whatever it holds
        text = "def f(foo /* foo: ) */ :fn(i64 /* ( */ -- ) -- ) {\n  foo drop\n}\n"
        self.check("renaming a parameter with a comment before its type edits its declaration and use",
                   self.ranges(rename(text, 1, 3)) == [(0, 6, 9), (1, 2, 5)])
        # ... and so is one in another declaration
        for declaration, use, start in (("struct /* foo */ foo /* foo */ { x:i64 }", "def f(a:foo -- ) { a drop }", 17),
                                        ("type /* foo */ foo /* foo */ = i64", "def f(a:foo -- ) { a drop }", 15),
                                        ("const /* foo */ foo /* foo */ = 1", "fn f() { foo drop }", 16),
                                        ("var /* foo */ foo /* foo */ = 1", "fn f() { foo drop }", 14),
                                        ("pub /* foo */ const foo = 1", "fn f() { foo drop }", 20),
                                        ("struct P { foo /* foo: */ :i64 }", "fn f() { P { foo = 1 } drop }", 11)):
            at = use.index("foo")
            response = rename("%s\n%s\n" % (declaration, use), 1, at)
            self.check("renaming the name in '%s' leaves its comments" % declaration,
                       self.ranges(response) == [(0, start, start + 3), (1, at, at + 3)], "got %r" % (response,))
        with tempfile.TemporaryDirectory() as directory:
            os.mkdir(os.path.join(directory, "other"))
            with open(os.path.join(directory, "other", "other.qd"), "w") as f:
                f.write("pub fn g( -- ) { }\n")
            uri = "file://" + os.path.join(directory, "main.qd")
            text = "use /* other /* */ */ other\nfn main() { }\n"
            response = self.answer([did_open(uri=uri, text=text),
                                    self.request(2, "textDocument/definition", self.at(uri, 0, 24))], 2)
            self.check("definition of a module with a comment after its 'use' opens it",
                       str(((response or {}).get("result") or {}).get("uri")).endswith("/other/other.qd"),
                       "got %r" % (response,))
        text = "struct P {\n  x:i64\n}\ndef (v:P) g( -- ) {\n  v drop\n}\nfn main() { P { x = 1 } g }\n"
        self.check("renaming a method leaves its receiver",
                   self.ranges(rename(text, 3, 10)) == [(3, 10, 11), (6, 24, 25)])
        with tempfile.TemporaryDirectory() as directory:
            for name in ("main.qd", "other.qd"):
                with open(os.path.join(directory, name), "w") as f:
                    f.write("def (v:P) %s( -- ) {\n  v drop\n}\n" % name[0])
            main_uri = "file://" + os.path.join(directory, "main.qd")
            response = self.answer([did_open(uri=main_uri, text="def (v:P) m( -- ) {\n  v drop\n}\n"),
                                    self.request(2, "textDocument/rename",
                                                 dict(self.at(main_uri, 1, 2), newName="zz"))], 2)
            changes = ((response or {}).get("result") or {}).get("changes") or {}
            self.check("renaming a receiver leaves sibling files alone", list(changes) == [main_uri],
                       "got %r" % (response,))

        # A variable is renamed where it is in scope, an anonymous function's own and a captured one
        # included: from each `@` exactly the `@`s are edited, and every plain `foo` is something else
        for marked in (
                "fn main() { 1 def(@:i64 -- ) { @ drop } call }\n",
                "fn main() { [1] def(@:[]i64 -- ) { @ drop } call }\n",
                "fn main() { &g def(a:i64 @:fn(foo:i64 -- ) -- ) { a @ call } call }\n",
                "fn main() { 1 fn(@:i64 -- ) { drop } call }\n",
                "fn main() { 1 def(@:i64 -- @:i64) { @ } call drop }\n",
                # Captures, also through a function in between and one that assigns the name
                "def f(@:i64 -- ) {\n  fn { @ drop } call @ drop\n}\n",
                "fn main() {\n  1 -> @\n  fn { fn { @ drop } call } call\n}\n",
                "fn main() { 1 def(@:i64 -- ) { fn { @ drop } call } call }\n",
                "fn main() {\n  1 -> @\n  fn { @ 1 + -> @ } call @ drop\n}\n",
                "fn main() {\n  1 -> @\n  fn { 1 if { 2 -> @ } @ drop } call\n}\n",
                # Shadowing, seen from the inner variable and from the outer one
                "fn main() {\n  1 -> foo foo def(@:i64 -- ) { @ drop } call foo drop\n}\n",
                "fn main() {\n  1 -> @ @ def(foo:i64 -- ) { foo drop } call @ drop\n}\n",
                "def f(@:i64 -- ) {\n  @ def(foo:[]i64 -- ) { fn { foo drop } call } call @ drop\n}\n",
                "fn main() {\n  1 -> foo\n  fn { 2 -> @ @ drop } call foo drop\n}\n",
                "fn main() {\n  1 -> @\n  fn { 2 -> foo foo drop } call @ drop\n}\n",
                "fn main() {\n  1 def(@:i64 -- ) { @ drop } call\n  1 def(foo:i64 -- ) { foo drop } call\n}\n",
                # Against a function of the name
                "fn foo() { }\nfn main() { foo 1 def(@:i64 -- ) { @ drop } call foo }\n",
                "fn @() { }\nfn main() { @ 1 def(foo:i64 -- ) { foo drop } call fn { @ } call }\n",
                "fn @() { }\ndef f(foo:i64 -- ) { foo drop }\nfn main() { 1 f @ }\n",
                "test \"t\" { 1 def(@:i64 -- ) { @ drop } call }\n",
                # Against a field of the name, read, set and initialised, and a module's function
                "struct P { foo:i64 }\ndef g(@:P -- ) { @ <<foo drop }\n",
                "struct P { foo:i64 }\ndef (@:P) g( -- ) { @ <<foo drop }\n",
                "struct P { foo:i64 }\nfn main() { P { foo = 1 } -> @ @ <<foo drop }\n",
                "struct P { foo:i64 }\ndef g(@:P -- ) { @ 1 >>foo drop }\n",
                "struct P { foo:i64 }\ndef g(@:i64 -- P) { P { foo = @ } }\n",
                "struct P { foo:i64 }\ndef (@:P) g( -- P) { P { foo = @ <<foo } }\n",
                "def g(@:i64 -- ) { @ m::foo }\n",
                "def (@:P) g( -- ) { @ m::foo }\n",
                "struct P { @:i64 }\ndef g(foo:P -- P) { foo <<@ drop P { @ = 1 } }\n",
                "struct P { @:i64 }\ndef g(foo:P -- P) { foo 1 >>@ <<@ drop P { @ = 1 } }\n",
                # A pointer to a function, which no variable of the name hides
                "fn @() { }\nfn main() { &@ call @ }\n",
                "fn @() { }\nvar f:fn( -- ) = &@\nfn main() { 1 -> foo foo drop & @ call }\n",
                "fn foo() { }\nfn main() { &foo -> @ @ call }\n",
                # Constants and globals
                "const @ = 1\nfn main() { @ drop }\n",
                "pub const @ = \"foo\"\nvar a = @\nvar b:str = @ fn main() { @ drop }\n",
                "const @ =\n  1 const b = 2\nstruct P { v:i64 = @ }\nfn main() { 1 switch { @ { } _ { } } }\n",
                "var @ = 1\nfn main() { 2 -> @ @ drop }\n",
                "pub var @:str = \"foo\" var b = \"foo\"\nfn main() { @ drop }\n",
                "var @:[]i64 =\n  [1]i64\nfn main() { @ drop }\n",
                "var @ = 1\ndef f(foo:i64 -- ) { foo -> @ foo drop }\nfn main() { @ f }\n",
                "var foo = 1\ndef f(@:i64 -- ) { @ -> foo @ drop }\nfn main() { foo f }\n",
                # A type alias, wherever a type names it
                "type @ = i64\ndef f(a:@ -- ) { a drop }\n",
                "pub type @ =\n  []i64 type b = fn(@ -- []@)\nstruct P { v:@ }\nvar g:@ = [1]i64\n",
                "// \u00e5 foo\n/* foo */ type @ = ct::Vec<m::foo>\ndef f(foo:@ -- a:@) { foo }\n",
                "type foo = i64\ndef f(@:foo -- ) { @ drop }\n",
                # The iterator of a `for` hides what is outside the loop
                "fn main() { 0 3 1 for @ { @ drop } }\n",
                "fn main() { 0 3 1 for\n  @\n  { @ if { @ drop } fn { @ drop } call } }\n",
                "fn main() { 1 -> @ 0 3 1 for foo { foo drop } @ drop }\n",
                "fn main() { 1 -> foo 0 3 1 for @ { @ drop 2 -> @ @ drop } foo drop }\n",
                "fn main() { 0 3 1 for foo { foo drop } 0 3 1 for @ { @ drop } }\n",
                "fn main() { 0 3 1 for @ { 0 3 1 for foo { foo drop } @ drop } }\n",
                "fn main() { 0 3 1 for foo { 0 3 1 for @ { @ drop } foo drop } }\n",
                "fn @() { }\nfn main() { 0 3 1 for foo { foo drop } @ }\n",
                "var @ = 1\nfn main() { 0 3 1 for foo { foo -> @ } @ drop }\n",
                # In an interpolated string only the names in braces are uses
                "fn main() { 1 -> @ $\"foo {@} \\\"{@} \\{foo} {m::foo} {a} {@}\" drop $\"{@}\" drop }\n",
                "fn main() { 1 -> @\n  $\"{a}\n  {@}\" drop @ drop }\n",
                "const @ = 1\nfn main() { $\"{@}{@}\" drop 0 3 1 for foo { $\"{foo}{foo}\" drop } }\n",
                "fn main() { 0 3 1 for @ { $\"{@} {@}\" drop } }\n"):
            expected = []
            for number, line in enumerate(marked.split("\n")):
                column = 0
                for part in line.split("@")[:-1]:
                    column += len(part)
                    expected.append((number, column, column + 3))
                    column += 3
            text = marked.replace("@", "foo")
            for line, start, _ in expected:
                response = rename(text, line, start + 1)
                self.check("renaming foo at %d:%d edits only its variable in %r" % (line, start, marked),
                           self.ranges(response) == expected, "got %r" % (response,))
            for method in ("documentHighlight", "references"):
                response = self.answer([did_open(uri=uri, text=text),
                                        self.request(2, "textDocument/" + method,
                                                     self.at(uri, expected[-1][0], expected[-1][1] + 1,
                                                             context={"includeDeclaration": True}))], 2)
                self.check("%s of foo finds only its variable in %r" % (method, marked),
                           self.ranges(response) == expected, "got %r" % (response,))

        # A `->` stores to a global of any file of the program: from each `@` every `@` is edited
        for files in (
                {"lib.qd": "var @ = 1\n", "main.qd": "fn main() { 2 -> @ @ drop }\n"},
                {"lib.qd": "fn f() { 2 -> @ @ drop }\n", "main.qd": "var @ = 1\nfn main() { f @ drop }\n"},
                {"lib.qd": "var @ = 1\n", "b.qd": "def g(foo:i64 -- ) { foo -> @ foo drop }\n",
                 "main.qd": "fn main() { 1 g fn { 3 -> @ } call }\n", "tool.qd": "fn main() { @ drop }\n",
                 "lib_test.qd": "test \"t\" { 2 -> @ }\n"},
                # Each a local: no global, a constant, another program's global, one of a `use`d file
                {"lib.qd": "fn f() { 1 -> foo foo drop }\n", "main.qd": "fn main() { 2 -> @ @ drop }\n"},
                {"lib.qd": "const foo = 1\n", "main.qd": "fn main() { 2 -> @ @ drop }\n"},
                {"tool.qd": "var foo = 1\nfn main() { foo drop }\n", "main.qd": "fn main() { 2 -> @ @ drop }\n"},
                {"lib.qd": "var foo = 1\n", "main.qd": "use \"lib.qd\"\nfn main() { 2 -> @ @ drop }\n"}):
            with tempfile.TemporaryDirectory() as directory:
                expected = set()
                for name, marked in files.items():
                    (Path(directory) / name).write_text(marked.replace("@", "foo"))
                    for number, line in enumerate(marked.split("\n")):
                        parts = line.split("@")[:-1]
                        for i in range(len(parts)):
                            expected.add((name, number, len("foo".join(parts[:i + 1]))))
                for name, line, character in sorted(expected):
                    file_uri = "file://" + os.path.join(directory, name)
                    response = self.answer([did_open(uri=file_uri, text=files[name].replace("@", "foo")),
                                            self.request(2, "textDocument/rename",
                                                         dict(self.at(file_uri, line, character + 1), newName="zz"))], 2)
                    changes = ((response or {}).get("result") or {}).get("changes") or {}
                    edited = {(os.path.basename(u), e["range"]["start"]["line"], e["range"]["start"]["character"])
                              for u, edits in changes.items() for e in edits}
                    self.check("renaming foo at %s:%d:%d edits its uses in every file of %r"
                               % (name, line, character, files), edited == expected, "got %r" % (response,))

        # Definition follows the same scoping: from the `foo` after `^` to the one after `@`
        for marked in (
                "fn main() { 5 -> foo 1 def(@foo:i64 -- ) { ^foo drop } call foo drop }\n",
                "fn main() { 5 -> @foo 1 def(foo:i64 -- ) { foo drop } call ^foo drop }\n",
                "fn main() {\n  1 def(@foo:i64 -- ) {\n    ^foo drop\n  } call\n}\n",
                "fn foo() { }\nfn main() { 1 def(@foo:i64 -- ) { ^foo drop } call }\n",
                "fn foo() { }\nfn main() { 1 -> @foo ^foo drop }\n",
                "fn @foo() { }\nfn main() { 1 def(foo:i64 -- ) { foo drop } call ^foo }\n",
                "struct foo { x:i64 }\ndef f(@foo:i64 -- ) { ^foo drop }\n",
                "def f(@foo:i64 -- ) { fn { ^foo drop } call }\n",
                "def f(@foo:i64 -- foo:i64) { ^foo }\n",
                "def f(@foo:i64 -- ) { 1 fn(foo:i64 -- ) { drop ^foo drop } call }\n",
                "fn main() { 1 -> @foo ^foo drop 2 -> foo foo drop }\n",
                "fn main() { 1 -> foo foo drop 2 -> @foo ^foo drop }\n",
                "fn main() { 1 -> foo 0 3 1 for @foo { ^foo drop } }\n",
                "test \"t\" { 1 def(@foo:i64 -- ) { ^foo drop } call }\n",
                "struct P { x:i64 }\ndef f(p:P -- ) { p def(@foo:P -- ) { ^foo <<x drop } call }\n",
                "struct P { @foo:i64 }\ndef f(foo:P -- ) { foo <<^foo drop }\n",
                "struct P { foo:i64 }\nstruct Q { @foo:i64 }\ndef f(p:P q:Q -- ) { p <<foo q <<^foo drop drop }\n",
                "struct P { x:i64 @foo:i64 }\nstruct Q { foo:i64 }\ndef f(p:P q:Q -- ) { p <<^foo q <<foo drop drop }\n",
                "struct P { x:i64 @foo:i64 }\nstruct Q { foo:i64 }\ndef f(p:P q:Q -- ) { q <<foo drop p 1 >>^foo drop }\n",
                "struct P { x:i64 @foo:i64 }\nstruct Q { foo:i64 }\ndef f(p:P q:Q -- ) { q p 1 2 + >>^foo drop drop }\n",
                "struct P { x:i64 @foo:i64 }\nstruct Q { foo:i64 }\ndef f(p:P q:Q -- ) { p 1 >>x q <<foo >>^foo drop }\n",
                "struct P { x:i64 @foo:i64 }\nstruct Q { foo:i64 }\ndef f(p:P q:Q -- ) { q p dup <<x 1 + >>^foo drop drop }\n",
                "struct P { x:i64 @foo:i64 }\nstruct Q { foo:i64 }\ndef f(p:P q:Q -- ) { p q swap 1 >>^foo drop drop }\n",
                "struct P { x:i64 @foo:i64 }\nstruct Q { foo:i64 }\nfn add(a:i64 b:i64 -- c:i64) { + }\ndef f(p:P q:Q -- ) { p q <<foo 2 add >>^foo drop }\n",
                "struct P { x:i64 @foo:i64 }\nstruct Q { foo:i64 }\nfn g( -- c:i64)! { 1 }\ndef f(p:P q:Q -- ) { q p g! >>^foo drop drop }\n",
                "struct P { x:i64 @foo:i64 }\nstruct Q { foo:i64 }\ndef (q:Q) get( -- c:i64) { 1 }\ndef f(p:P q:Q -- ) { p q get >>^foo drop }\n",
                "struct P { x:i64 @foo:i64 }\nstruct Q { foo:i64 }\ndef f(p:P len:i64 -- ) { p len >>^foo drop }\n",
                "struct P { x:i64 @foo:i64 }\nstruct Q { foo:i64 }\ndef f(p:P s:str -- ) { p $\"a {s} b\" len >>^foo drop }\n",
                "struct P { x:i64 @foo:i64 }\nstruct Q { foo:i64 }\ndef f(p:P -- ) { p 1 >>x 2 >>^foo drop }\n",
                "struct P { x:i64 @foo:i64 }\nstruct Q { foo:i64 }\ndef f(p:P -- ) {\n  p\n    1 >>x // one\n    2 3 * >>^foo\n  drop\n}\n",
                "struct P { x:i64 @foo:i64 }\nstruct Q { foo:i64 }\nfn main() { P { x = 1 foo = 2 } 3 >>^foo drop }\n",
                # A combinator that leaves the stack under its operands as it was
                "struct P { x:i64 @foo:i64 }\nstruct Q { foo:i64 }\ndef f(p:P q:Q -- ) { q p 5 1 fn { } when >>^foo drop drop }\n",
                "struct P { x:i64 @foo:i64 }\nstruct Q { foo:i64 }\ndef f(p:P q:Q -- ) { q p 5 1 fn { } unless >>^foo drop drop }\n",
                "struct P { x:i64 @foo:i64 }\nstruct Q { foo:i64 }\ndef f(p:P q:Q -- ) { q p 5 3 fn { } times >>^foo drop drop }\n",
                "struct P { x:i64 @foo:i64 }\nstruct Q { foo:i64 }\ndef f(p:P q:Q -- ) { q p 5 [1 2] fn { drop } each >>^foo drop drop }\n"):
            def position(mark, other):
                before = marked.replace(other, "").split(mark)[0]
                return before.count("\n"), len(before) - before.rfind("\n") - 1
            (line, character), (to_line, start) = position("^", "@"), position("@", "^")
            text = marked.replace("@", "").replace("^", "")
            response = self.answer([did_open(uri=uri, text=text),
                                    self.request(2, "textDocument/definition", self.at(uri, line, character + 1))], 2)
            self.check("definition of foo is the declaration in scope in %r" % marked,
                       ((response or {}).get("result") or {}).get("range") ==
                       {"start": {"line": to_line, "character": start},
                        "end": {"line": to_line, "character": start + 3}}, "got %r" % (response,))

        # What these combinators leave depends on the function they run, so no struct is guessed
        for body in ("p fn { } dip <<^foo drop", "q p fn { drop 1 } dip <<^foo drop drop",
                     "p fn { drop } keep <<^foo drop", "p fn { } fn { } bi <<^foo drop drop"):
            marked = "struct P { x:i64 foo:i64 }\nstruct Q { foo:i64 }\ndef f(p:P q:Q -- ) { %s }\n" % body
            response = self.answer([did_open(uri=uri, text=marked.replace("^", "")),
                                    self.request(2, "textDocument/definition",
                                                 self.at(uri, 2, marked.split("\n")[2].index("^") + 1))], 2)
            self.check("definition of a field finds nothing past the combinator in %r" % body,
                       response is not None and "error" not in response and response.get("result") is None,
                       "got %r" % (response,))

        # A `->` to a global is a store: from each `^` definition goes to the `@`, in any file of the program
        for files in (
                {"main.qd": "var @foo = 1\nfn main() { 2 -> ^foo ^foo drop }\n"},
                {"main.qd": "fn main() { 2 -> ^foo\n ^foo drop fn { ^foo drop } call }\nvar @foo = 1\n"},
                {"main.qd": "var @foo = 1\ndef g(foo:i64 -- ) { foo -> ^foo foo drop }\nfn main() { 1 g }\n"},
                {"main.qd": "struct P { x:i64 }\nvar @foo = P { x = 1 }\n"
                            "fn main() { P { x = 2 } -> ^foo ^foo <<x drop }\n"},
                {"lib.qd": "var @foo = 1\n", "main.qd": "fn main() { 2 -> ^foo ^foo drop }\n"},
                {"lib.qd": "fn f() { 2 -> ^foo ^foo drop }\n", "main.qd": "var @foo = 1\nfn main() { f ^foo drop }\n"},
                # No global of the program: the `->` declares a local
                {"lib.qd": "const foo = 1\n", "main.qd": "fn main() { 2 -> @foo ^foo drop }\n"},
                {"tool.qd": "var foo = 1\nfn main() { }\n", "main.qd": "fn main() { 2 -> @foo ^foo drop }\n"}):
            with tempfile.TemporaryDirectory() as directory:
                target, uses = None, []
                for name, marked in files.items():
                    (Path(directory) / name).write_text(marked.replace("@", "").replace("^", ""))
                    for number, line in enumerate(marked.split("\n")):
                        column = 0
                        for char in line:
                            if char == "@":
                                target = (name, number, column)
                            elif char == "^":
                                uses.append((name, number, column))
                            else:
                                column += 1
                for name, line, character in uses:
                    file_uri = "file://" + os.path.join(directory, name)
                    text = files[name].replace("@", "").replace("^", "")
                    response = self.answer([did_open(uri=file_uri, text=text),
                                            self.request(2, "textDocument/definition",
                                                         self.at(file_uri, line, character + 1))], 2)
                    location = (response or {}).get("result") or {}
                    start = (location.get("range") or {}).get("start") or {}
                    self.check("definition of foo at %s:%d:%d is its declaration in %r" % (name, line, character, files),
                               (os.path.basename(location.get("uri", "")), start.get("line"),
                                start.get("character")) == target, "got %r" % (response,))

        with tempfile.TemporaryDirectory() as directory:
            text = "fn %s() { 1 def(foo:i64 -- ) { foo drop } call }\n"
            for name in ("main.qd", "other.qd"):
                with open(os.path.join(directory, name), "w") as f:
                    f.write(text % name[0])
            main_uri = "file://" + os.path.join(directory, "main.qd")
            response = self.answer([did_open(uri=main_uri, text=text % "m"),
                                    self.request(2, "textDocument/rename",
                                                 dict(self.at(main_uri, 0, 32), newName="zz"))], 2)
            changes = ((response or {}).get("result") or {}).get("changes") or {}
            self.check("renaming an anonymous function's parameter leaves sibling files alone",
                       list(changes) == [main_uri], "got %r" % (response,))

        # A struct is renamed wherever a type names it, `@` marking each place
        for kind in ("@", "[]@", "[][]@", "[ ] @", "?@", "[]?@", "ct::Vec<@>", "ct::Vec<[]@>", "Two< @ , []@ >",
                     "Two<Two<@,PP>,@>", "fn(@ -- )", "fn(P:@, b:[]@ -- @)", "[]fn(fn(@ -- P:i64) -- @)",
                     "fn(..P @ -- ..P)", "fn(m::P -- @)", "fn(\n  @\n  -- @)"):
            for form in ("struct @ {\n  x:i64\n}\ndef f(a:%s b:@ -- ) {\n  a drop b drop\n}\n",
                         "struct @ {\n  x:i64\n}\ndef f(b:@ -- a:%s) {\n  b drop\n}\n",
                         "struct @ {\n  x:i64\n}\nstruct Q {\n  P:%s\n  b:@\n}\n"):
                marked = form % kind
                expected = []
                for number, line in enumerate(marked.split("\n")):
                    parts = line.split("@")
                    column = 0
                    for part in parts[:-1]:
                        column += len(part)
                        expected.append((number, column, column + 1))
                        column += 1
                if "  P:" in form:  # a field of the struct's name is renamed with it
                    expected = sorted(expected + [(4, 2, 3)])
                text = marked.replace("@", "P")
                response = rename(text, 0, 7)
                self.check("renaming a struct edits it in %r" % text, self.ranges(response) == expected,
                           "got %r" % (response,))
        text = "struct P {\n  x:i64\n}\ndef f(a:[]P -- ) {\n  a drop\n}\n"
        self.check("renaming a struct from inside an array type",
                   self.ranges(rename(text, 3, 10)) == [(0, 7, 8), (3, 10, 11)])
        text = "struct P {\n  x:i64\n}\ndef f([]P -- P) {\n  0 nth\n}\n"
        self.check("renaming a struct edits unnamed parameters",
                   self.ranges(rename(text, 0, 7)) == [(0, 7, 8), (3, 8, 9), (3, 13, 14)])
        for form in ("type Ps = []@", "type Fs = fn(P:@, b:[]@ -- ..P)", "type P2 = Two< @ , []@ >",
                     "var g:[]@ = [1]@", "pub var g:[] @ = [1]@", "var g = [2]@", "var P2:[]P2 = []\nvar h:?@ = null",
                     "var g:@ = @ { x = 1 }", "var g:B<@> = null // P\nvar h:i64 = 1",
                     "fn f() {\n  [3]@ drop [] @ { x = 1 } drop drop\n}", "fn f() {\n  [ [1 2] len ][]@ drop\n}",
                     "fn f() {\n  [1 /* ]P */]m::Two<@,m::P> drop\n}", "fn f() {\n  [@ { x = 1 }] drop\n}",
                     "struct Q {\n  v:[]@ = [1]@\n}",
                     "struct Q {\n  v:?@ = null\n  w: ?m::P\n  x:[]?@ y:B<?@>\n}",
                     "fn f() {\n  B<@> { v = @ { x = 1 } } drop\n}",
                     "fn f() {\n  m::Two< []@ , B<@>> { v = [1]@ w = m::B<fn(P:@ -- @)> { } } drop\n}",
                     "fn f() {\n  @<@> { } drop B<m::P> { } drop\n}",
                     "def (v:@) g( -- ) {\n  v <<x drop\n}", "def (v : @<T>) g(a:@ -- b:[]@) {\n  a drop [1]@\n}",
                     "pub def (P:@) g( -- ) {\n  P <<x drop\n}", "def (v :\n  @) g( -- ) {\n  v drop\n}",
                     "def (v:m::P) g(a:@ -- ) {\n  a drop\n}", "def (v:@) f( -- ) { v drop } def (w:@) g( -- ) { w drop }",
                     "import \"l.so\" as \"l\" {\n  fn q(a:[]@ @ -- P:B<@>)\n  pub fn r( -- ?@)!\n}"):
            marked = "// \u00e5\nstruct @ {\n  x:i64\n}\n%s\n" % form
            expected = []
            for number, line in enumerate(marked.split("\n")):
                parts = line.split("@")
                column = 0
                for part in parts[:-1]:
                    column += len(part)
                    expected.append((number, column, column + 1))
                    column += 1
            text = marked.replace("@", "P")
            response = rename(text, 1, 7)
            self.check("renaming a struct edits it in %r" % text, self.ranges(response) == expected,
                       "got %r" % (response,))
            line, character = expected[-1][:2]
            response = self.answer([did_open(uri=uri, text=text),
                                    self.request(2, "textDocument/references",
                                                 self.at(uri, line, character, context={"includeDeclaration": True}))], 2)
            self.check("references from the last use in %r" % text, self.ranges(response) == expected,
                       "got %r" % (response,))
        text = "struct P {\n  x:i64\n}\ndef (P:P) g( -- ) {\n  P drop\n}\n"
        self.check("renaming a receiver leaves the struct of its name in its type",
                   self.ranges(rename(text, 4, 2)) == [(3, 5, 6), (4, 2, 3)])
        text = "struct P {\n  x:i64\n}\ndef f(P:[]P -- ) {\n  P drop\n}\n"
        self.check("renaming a parameter leaves the struct of its name in its type",
                   self.ranges(rename(text, 4, 2)) == [(3, 6, 7), (4, 2, 3)])

        text = "fn helper() { }\nfn main() { helper }\n"
        for bad in ("not valid!", "1abc", "print", "fn", "i64"):
            response = rename(text, 1, 13, bad)
            self.check("rename to %r is rejected" % bad,
                       (response or {}).get("error", {}).get("code") == -32602, "got %r" % (response,))
        response = rename(text, 1, 13, "zz")
        self.check("rename to a valid name succeeds", self.ranges(response) == [(0, 3, 9), (1, 12, 18)],
                   "got %r" % (response,))
        response = self.answer([did_open(uri=uri, text="fn main() { 1 print }\n"),
                                self.request(2, "textDocument/rename",
                                             dict(self.at(uri, 0, 15), newName="zz"))], 2)
        self.check("renaming a built-in is refused", "error" in (response or {}), "got %r" % (response,))
        response = self.answer([did_open(uri=uri, text=text),
                                self.request(2, "textDocument/prepareRename", self.at(uri, 1, 14))], 2)
        self.check("prepareRename returns the exact name range",
                   ((response or {}).get("result") or {}).get("range") ==
                   {"start": {"line": 1, "character": 12}, "end": {"line": 1, "character": 18}},
                   "got %r" % (response,))

    # -- scheduling of diagnostics --------------------------------------
    def test_diagnostics(self):
        print("\n-- diagnostics while typing --")
        symbols = {"jsonrpc": "2.0", "id": 2, "method": "textDocument/documentSymbol",
                   "params": {"textDocument": {"uri": DOC_URI}}}

        with Session(self.lsp, {"enabled": False}) as session:
            session.send(did_open())
            self.check("opening a document validates it", session.diagnostics() == [])
            changes = [did_change("fn main() { unknown_%d }\n" % i, i) for i in range(2, 22)]
            session.send(*changes, symbols)
            before = session.until(lambda m: m.get("id") == 2)
            self.check("a request is answered before the changes are validated",
                       len(before) == 1 and before[0] is not None, "got %r" % (before,))
            found = session.diagnostics()
            self.check("only the newest text is validated",
                       bool(found) and "unknown_21" in found[0], "got %r" % (found,))
            self.check("queued changes are validated once", session.diagnostics(1) is None)

            session.send(did_change("fn main() { gone }\n", 22),
                         {"jsonrpc": "2.0", "method": "textDocument/didClose",
                          "params": {"textDocument": {"uri": DOC_URI}}})
            self.check("closing a document clears its diagnostics", session.diagnostics() == [])
            self.check("a closed document is not validated later", session.diagnostics(1) is None)

        # The validator warns about these too, for quadc; here only quadlint's warning is shown
        quadlint = next((p for p in (Path(self.lsp).parent / "quadlint",
                                     Path(self.lsp).parent.parent / "quadlint" / "quadlint") if p.exists()), None)
        if quadlint is None:
            print("  (skipped: no quadlint beside quadlsp)")
        else:
            launch_once([str(quadlint.resolve()), "--version"])
            with Session(self.lsp, {"enabled": True, "path": str(quadlint.resolve())}) as session:
                session.send(did_open(text="fn main() {\n\t0 -> counter\n\t5 -> countr\n\tcounter print\n}\n"))
                got = [session.diagnostics(), session.diagnostics()]
                self.check("an unused local is reported once",
                           got == [[], ["Unused local variable 'countr'"]], "got %r" % (got,))

        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            (tmp / "tmp").mkdir()
            env = {**os.environ, "TMPDIR": str(tmp / "tmp")}
            linter = tmp / "it's a linter"
            behaviour = tmp / "behaviour"

            # The executable stays the same; what it does is read from a file, so that a new
            # behaviour isn't a new executable with a slow first launch
            linter.write_text("#!/bin/sh\necho $$ >> '%s/pids'\n. '%s'\n" % (tmp, behaviour))
            linter.chmod(0o755)
            behaviour.write_text(":\n")
            launch_once([str(linter)])
            (tmp / "pids").unlink()

            def running():
                """The started linters that are still alive"""
                alive = []
                pids = tmp / "pids"
                for pid in pids.read_text().split() if pids.exists() else []:
                    try:
                        os.kill(int(pid), 0)
                        alive.append(pid)
                    except ProcessLookupError:
                        pass
                return alive

            def eventually(condition, timeout=TIMEOUT):
                deadline = time.monotonic() + timeout
                while not condition() and time.monotonic() < deadline:
                    time.sleep(0.02)
                return condition()

            lint = {"enabled": True, "path": str(linter)}
            # Warns with the first line of the file it is given last
            behaviour.write_text('for f; do :; done\necho "$f:1:1: warning: $(head -n 1 "$f")"\n')
            with Session(self.lsp, lint, env) as session:
                session.send(did_open(text="fn one() { }\n"))
                got = [session.diagnostics(), session.diagnostics()]
                self.check("quadlint warnings follow the server's own diagnostics",
                           got == [[], ["fn one() { }"]], "got %r" % (got,))
                session.send(did_change("fn two() { }\n", 2))
                got = [session.diagnostics(), session.diagnostics()]
                self.check("earlier warnings stay until quadlint is done",
                           got == [["fn one() { }"], ["fn two() { }"]], "got %r" % (got,))
                self.check("the linted copy is removed", eventually(lambda: not any((tmp / "tmp").iterdir())))

            behaviour.write_text("sleep 60\n")
            # Less than the 10 s after which quadlsp gives up on a linter: a wait that outlasts it
            # would also accept a server that is held back until then
            before_giving_up = 5
            with Session(self.lsp, lint, env) as session:
                session.send(did_open(text="fn main() { missing }\n"))
                found = session.diagnostics(before_giving_up)
                self.check("a hung quadlint doesn't hold back errors",
                           bool(found) and "missing" in found[0], "got %r" % (found,))
                self.check("quadlint was started", eventually(lambda: len(running()) == 1))
                session.send(symbols)
                self.check("a hung quadlint doesn't hold back requests",
                           session.until(lambda m: m.get("id") == 2, before_giving_up)[-1] is not None)

                first = running()
                session.send(did_change(DOC_TEXT, 2))
                self.check("a change stops the quadlint of the old text",
                           eventually(lambda: running() != first and len(running()) == 1, before_giving_up),
                           "running: %r, first: %r" % (running(), first))
                self.check("a hung quadlint is given up on", eventually(lambda: not running()))
                self.check("its copy is removed", eventually(lambda: not any((tmp / "tmp").iterdir())))

                session.send(did_open())
                self.check("quadlint is started again", eventually(lambda: len(running()) == 1))
                session.send({"jsonrpc": "2.0", "method": "exit"})
                session.proc.wait(timeout=TIMEOUT)
                self.check("exit stops quadlint", eventually(lambda: not running()))
                self.check("exit removes its copy", not any((tmp / "tmp").iterdir()))

    def run(self):
        print("Quadrate LSP robustness tests\n" + "=" * 40)
        self.test_ids()
        self.test_framing()
        self.test_lifecycle()
        self.test_params()
        self.test_size()
        self.test_protocol()
        self.test_formatting()
        self.test_positions()
        self.test_unsaved()
        self.test_names()
        self.test_diagnostics()
        print("\n" + "=" * 40)
        # Again at the end: tests/run_all.sh only shows the last lines of a failed test
        for failure in self.failures:
            print(failure)
        print("passed: %d  failed: %d" % (self.passed, len(self.failures)))
        return 1 if self.failures else 0


def main():
    # A test killed at meson's timeout doesn't flush, and would leave nothing to say how far it got
    sys.stdout.reconfigure(line_buffering=True)
    candidates = [
        Path("dist/bin/quadlsp"),
        Path("build/release/cmd/quadlsp/quadlsp"),
        Path("build/debug/cmd/quadlsp/quadlsp"),
        Path("cmd/quadlsp/quadlsp"),
        Path("../../../cmd/quadlsp/quadlsp"),
    ]
    lsp = next((p for p in candidates if p.exists()), None)
    if lsp is None:
        print("❌ quadlsp not found; build the project first.")
        return 1
    print("Using LSP: %s\n" % lsp)
    return Runner(lsp).run()


if __name__ == "__main__":
    sys.exit(main())
