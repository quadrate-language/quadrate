#!/bin/bash

# Test runner for the HTTP server and SSE integration tests.
#
# tests/qd/http/{server_integration,sse_integration}.qd both end in a blocking
# `http::run!`, so the ordinary compile-run-diff harness in run_all.sh cannot
# drive them -- it would hang. They sat with no .out sibling and were silently
# skipped instead. This script compiles each one, starts it, drives the routes
# with curl and diffs the responses.
#
# Usage: run_http_test.sh

set -eu

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

. "$SCRIPT_DIR/timeout.sh"

RED='\033[0;31m'
GREEN='\033[0;32m'
NC='\033[0m'

WORK_DIR=$(mktemp -d)
SERVER_PID=""

cleanup() {
    if [ -n "$SERVER_PID" ]; then
        kill "$SERVER_PID" 2>/dev/null || true
        wait "$SERVER_PID" 2>/dev/null || true
    fi
    rm -rf "$WORK_DIR"
}
trap cleanup EXIT

QUADC="${QUADC:-$PROJECT_ROOT/build/debug/cmd/quadc/quadc}"
if [ ! -x "$QUADC" ]; then
    echo -e "${RED}FAIL${NC}: quadc not found at $QUADC"
    exit 1
fi

if ! command -v curl > /dev/null 2>&1; then
    echo -e "${RED}SKIP${NC}: curl not found, skipping HTTP integration tests"
    exit 0
fi

# The http module ships in dist/share/quadrate after `make`; fall back to the
# in-tree lib/ layout so the script also works from a bare build directory.
if [ -d "$PROJECT_ROOT/dist/share/quadrate/http" ]; then
    export QUADRATE_ROOT="$PROJECT_ROOT/dist/share/quadrate"
elif [ -d "$PROJECT_ROOT/stdlib/http/qd/http" ]; then
    export QUADRATE_ROOT="$PROJECT_ROOT/lib"
else
    echo -e "${RED}SKIP${NC}: http module not found, skipping HTTP integration tests"
    exit 0
fi

TESTS_RUN=0
TESTS_FAILED=0

# free_port: a random port nothing listens on. Fixed ports collided when two runs of
# this script overlapped (parallel worktrees or CI jobs): one run's checks reached the
# other's server and failed once that server stopped.
free_port() {
    local port i
    for i in $(seq 1 50); do
        port=$((20000 + RANDOM % 12000))
        if ! (exec 3<> "/dev/tcp/127.0.0.1/$port") 2>/dev/null; then
            echo "$port"
            return 0
        fi
    done
    echo "no free port found" >&2
    return 1
}

# server_ready <readiness>: whether the server answers at that url or, given "log:<text>",
# has logged a line that starts with the text
server_ready() {
    case "$1" in
        log:*) grep -q "^${1#log:}" "$WORK_DIR/server.log" ;;
        *) curl -sk -o /dev/null --max-time 2 "$1" 2>/dev/null ;;
    esac
}

# How many seconds a program may take to start. The first launch of a newly built one has
# taken over 13 on a loaded macOS machine, where the second took 2
LAUNCH_LIMIT=60

# start_server <readiness> <command...>
start_server() {
    local ready="$1" deadline=$((SECONDS + LAUNCH_LIMIT))
    shift
    "$@" > "$WORK_DIR/server.log" 2>&1 &
    SERVER_PID=$!

    while [ "$SECONDS" -lt "$deadline" ]; do
        if server_ready "$ready" && kill -0 "$SERVER_PID" 2>/dev/null; then
            return 0
        fi
        if ! kill -0 "$SERVER_PID" 2>/dev/null; then
            echo -e "${RED}FAIL${NC}: server exited during startup"
            cat "$WORK_DIR/server.log"
            exit 1
        fi
        sleep 0.1
    done

    echo -e "${RED}FAIL${NC}: server did not become ready in $LAUNCH_LIMIT seconds"
    cat "$WORK_DIR/server.log"
    exit 1
}

stop_server() {
    if [ -n "$SERVER_PID" ]; then
        kill "$SERVER_PID" 2>/dev/null || true
        wait "$SERVER_PID" 2>/dev/null || true
        SERVER_PID=""
    fi
}

# check <name> <expected> <curl-args...>
check() {
    local name="$1" expected="$2"
    shift 2
    local actual
    TESTS_RUN=$((TESTS_RUN + 1))
    actual=$(timeout 10 curl -sN --max-time 8 "$@" 2>/dev/null || true)
    if [ "$actual" = "$expected" ]; then
        echo -e "  ${GREEN}✓${NC} $name"
    else
        echo -e "  ${RED}✗${NC} $name"
        echo "      expected: $(printf '%q' "$expected")"
        echo "      actual:   $(printf '%q' "$actual")"
        TESTS_FAILED=$((TESTS_FAILED + 1))
    fi
}

# report <name> <expected> <actual>
report() {
    TESTS_RUN=$((TESTS_RUN + 1))
    if [ "$3" = "$2" ]; then
        echo -e "  ${GREEN}✓${NC} $1"
    else
        echo -e "  ${RED}✗${NC} $1"
        echo "      expected: $(printf '%q' "$2")"
        echo "      actual:   $(printf '%q' "$3")"
        TESTS_FAILED=$((TESTS_FAILED + 1))
    fi
}

echo "=== HTTP server integration ==="
"$QUADC" "$PROJECT_ROOT/tests/qd/http/server_integration.qd" -o "$WORK_DIR/server" > "$WORK_DIR/build.log" 2>&1 || {
    echo -e "${RED}FAIL${NC}: could not compile server_integration.qd"
    cat "$WORK_DIR/build.log"
    exit 1
}

# What http::static serves, and what lies outside it. The sibling's name starts with the
# root's, so comparing the two paths as plain prefixes would let it through; the other's
# is as long as the root's, so checking only for a "/" at that length would
STATIC="$WORK_DIR/static"
mkdir -p "$STATIC/root/sub" "$STATIC/root-secret" "$STATIC/evil"
printf 'file a' > "$STATIC/root/a.txt"
printf 'index page' > "$STATIC/root/index.html"
printf 'sub index' > "$STATIC/root/sub/index.html"
printf 'secret' > "$STATIC/root-secret/s.txt"
printf 'secret' > "$STATIC/evil/s.txt"
touch -t 200102030405.06 "$STATIC/root/a.txt"
: > "$STATIC/root/empty.txt"
mkfifo "$STATIC/root/fifo"
# Many times the size of the buffer it is sent through, and not a multiple of it
head -c 3000001 /dev/urandom > "$STATIC/root/big.zip"
ln -s ../root-secret/s.txt "$STATIC/root/link.txt"
ln -s ../root-secret "$STATIC/root/linkdir"
ln -s a.txt "$STATIC/root/inside.txt"

PORT=$(free_port)
BASE="http://127.0.0.1:$PORT"
start_server "$BASE/" "$WORK_DIR/server" ":$PORT" "$STATIC/root"

check "GET /"                "Hello, World!"   "$BASE/"
check "GET /json"            "{}"              "$BASE/json"
check "GET /html"            "<h1>Hello</h1>"  "$BASE/html"
check "GET /users/:id"       "42"              "$BASE/users/42"
check "GET /search?q="       "hi"              "$BASE/search?q=hi"
check "GET /echo (header)"   "hdr"             -H "X-Test: hdr" "$BASE/echo"
check "GET, two parameters"  "7/9"             "$BASE/posts/7/comments/9"

# Clients that hold a connection without completing a request. The server gives them 10
# seconds (HTTP_HEAD_TIMEOUT_MS), so they run beside the checks below, which show that they
# hold up nobody else, and are checked after those.
(
    exec 3<> "/dev/tcp/127.0.0.1/$PORT"
    status=0
    read -r -t 20 _ <&3 || status=$?
    # Over 128 is read's own timeout
    if [ "$status" = 1 ]; then echo closed; else echo "read status $status"; fi
) > "$WORK_DIR/silent.out" 2>&1 &
SILENT_PID=$!
(
    trap '' PIPE
    exec 3<> "/dev/tcp/127.0.0.1/$PORT"
    printf 'GET / HTTP/1.1\r\nX-Slow: ' >&3
    # Each byte comes well within the deadline, which must not start again with it
    for _ in $(seq 1 40); do
        if read -r -t 1 _ status _ <&3; then
            echo "$status"
            exit 0
        fi
        printf 'x' >&3 || break
    done
    echo "no answer"
) > "$WORK_DIR/trickle.out" 2>/dev/null &
TRICKLE_PID=$!

# Each method reaches its own handler, and a method without a route gets none
STATUS=(-o /dev/null -w '%{http_code}')
check "PUT /items"           "put item"        -X PUT "$BASE/items"
check "DELETE /items"        "delete item"     -X DELETE "$BASE/items"
check "404, GET /items"      "404"             "${STATUS[@]}" "$BASE/items"
check "404, POST /items"     "404"             "${STATUS[@]}" -X POST "$BASE/items"
check "ANY, GET"             "any"             "$BASE/any"
check "ANY, PATCH"           "any"             -X PATCH "$BASE/any"

# A group's routes answer under its prefix only
check "GET /v1/users"        "v1 users"        "$BASE/v1/users"
check "GET /v2/users"        "v2 users"        "$BASE/v2/users"
check "404, group path without prefix"  "404"  "${STATUS[@]}" "$BASE/users"
check "group POST"           "group post"      -X POST "$BASE/v1/items"
check "group PUT"            "group put"       -X PUT "$BASE/v1/items"
check "group DELETE"         "group delete"    -X DELETE "$BASE/v1/items"
check "404, group GET"       "404"             "${STATUS[@]}" "$BASE/v1/items"

# Global middleware runs for every route, group middleware for its own group only
MIDDLEWARE=(-o /dev/null -w '%header{x-global},%header{x-group}')
check "middleware, no group"     "yes,"        "${MIDDLEWARE[@]}" "$BASE/"
check "middleware, group"        "yes,v1"      "${MIDDLEWARE[@]}" "$BASE/v1/users"
check "middleware, other group"  "yes,"        "${MIDDLEWARE[@]}" "$BASE/v2/users"

# http::abort in a middleware answers the request. X-Trace has the server log each step the
# request reaches; that log is checked once the server has stopped, as its output is buffered
ANSWER=(-w '|%{http_code}|%header{x-global}')
check "401, no token"            "denied|401|yes"   "${ANSWER[@]}" -H "X-Trace: no-token" "$BASE/admin/x"
check "401, wrong token"         "denied|401|yes"   "${ANSWER[@]}" -H "X-Trace: wrong-token" -H "X-Token: guess" "$BASE/admin/x"
check "group, right token"       "admin|200|yes"    "${ANSWER[@]}" -H "X-Trace: token" -H "X-Token: secret" "$BASE/admin/x"
check "403, global middleware"   "blocked|403|yes"  "${ANSWER[@]}" -H "X-Trace: blocked" -H "X-Block: yes" -H "X-Token: secret" "$BASE/admin/x"

# curl sends the body only once the server answers "100 Continue"; the server read once
# and saw none of it
check "POST, body after 100"  "payload"        -H "Expect: 100-continue" --data-binary "payload" "$BASE/body"
# A chunked body is decoded; curl sends it as such when told to
check "POST, chunked"         "payload"        -H "Transfer-Encoding: chunked" --data-binary "payload" "$BASE/body"
# A response head over 4 KB overran the buffer it was formatted into
check "6000-byte header"      "$(head -c 6000 /dev/zero | tr '\0' x)" -o /dev/null -w '%header{x-big}' "$BASE/big-header"

# http::static serves what is under its root and nothing else. --path-as-is keeps curl from
# resolving the ".." itself
TYPED=(-w '|%{http_code}|%{content_type}' --path-as-is)
FORBIDDEN="Forbidden|403|text/plain"
NOT_FOUND="Not Found|404|text/plain"
check "static, file"              "file a|200|text/plain; charset=utf-8"     "${TYPED[@]}" "$BASE/files/a.txt"
check "static, index.html"        "index page|200|text/html; charset=utf-8"  "${TYPED[@]}" "$BASE/files/"
check "static, index.html below"  "sub index|200|text/html; charset=utf-8"   "${TYPED[@]}" "$BASE/files/sub/"
check "static, .. inside root"    "file a|200|text/plain; charset=utf-8"     "${TYPED[@]}" "$BASE/files/sub/../a.txt"
check "static, link inside root"  "file a|200|text/plain; charset=utf-8"     "${TYPED[@]}" "$BASE/files/inside.txt"
# Each refusal follows a 404, whose errno must not turn it into another 404
for escape in "../root-secret/s.txt" "../evil/s.txt" "/etc/passwd" "link.txt" "linkdir/s.txt"; do
    check "404, static, missing"      "$NOT_FOUND"  "${TYPED[@]}" "$BASE/files/missing"
    check "403, static, /files/$escape"  "$FORBIDDEN"  "${TYPED[@]}" "$BASE/files/$escape"
done
check "404, static, below a file"     "$NOT_FOUND"  "${TYPED[@]}" "$BASE/files/a.txt/x"
check "404, static, encoded .."       "$NOT_FOUND"  "${TYPED[@]}" "$BASE/files/%2e%2e/root-secret/s.txt"

check "static_file"               "file a|200|text/plain; charset=utf-8"     "${TYPED[@]}" "$BASE/file"
check "404, static_file, missing"     "$NOT_FOUND"  "${TYPED[@]}" "$BASE/file-missing"
check "403, static_file, .."          "$FORBIDDEN"  "${TYPED[@]}" "$BASE/file-dotdot"

check "404, static, a directory"      "$NOT_FOUND"  "${TYPED[@]}" "$BASE/files/sub"
check "404, static, a FIFO"           "$NOT_FOUND"  "${TYPED[@]}" "$BASE/files/fifo"
check "static, empty file"            "|200|0"      -w '|%{http_code}|%header{content-length}' "$BASE/files/empty.txt"
check "static, large file, length"    "200|3000001|3000001"  -o "$WORK_DIR/big.out" \
    -w '%{http_code}|%header{content-length}|%{size_download}' "$BASE/files/big.zip"
check "static, large file, content"   "same"        -o /dev/null -w "$(cmp -s "$STATIC/root/big.zip" "$WORK_DIR/big.out" && echo same || echo differs)" "$BASE/"

# A client that has the file, by its ETag or else its Last-Modified, gets 304 and no body
ETAG=$(curl -s --max-time 8 -o /dev/null -w '%header{etag}' "$BASE/files/a.txt")
MODIFIED=$(curl -s --max-time 8 -o /dev/null -w '%header{last-modified}' "$BASE/files/a.txt")
CACHED=(-w '|%{http_code}|%header{etag}|%header{cache-control}')
UNCHANGED="|304|$ETAG|no-cache"
FRESH="file a|200|$ETAG|no-cache"
check "static, Last-Modified"         "$(TZ=UTC0 LC_ALL=C date -u -r "$STATIC/root/a.txt" '+%a, %d %b %Y %H:%M:%S GMT')" \
    -o /dev/null -w '%header{last-modified}' "$BASE/files/a.txt"
check "static, ETag, cache headers"   "$FRESH"      "${CACHED[@]}" "$BASE/files/a.txt"
check "304, If-None-Match"            "$UNCHANGED"  "${CACHED[@]}" -H "If-None-Match: $ETAG" "$BASE/files/a.txt"
check "304, If-None-Match, a list"    "$UNCHANGED"  "${CACHED[@]}" -H "If-None-Match: \"x,y\", W/$ETAG" "$BASE/files/a.txt"
check "304, If-None-Match *"          "$UNCHANGED"  "${CACHED[@]}" -H "If-None-Match: *" "$BASE/files/a.txt"
check "200, another ETag"             "$FRESH"      "${CACHED[@]}" -H 'If-None-Match: "other"' "$BASE/files/a.txt"
check "200, malformed If-None-Match"  "$FRESH"      "${CACHED[@]}" -H 'If-None-Match: "open' "$BASE/files/a.txt"
check "304, If-Modified-Since"        "$UNCHANGED"  "${CACHED[@]}" -H "If-Modified-Since: $MODIFIED" "$BASE/files/a.txt"
check "200, modified since"           "$FRESH"      "${CACHED[@]}" -H "If-Modified-Since: Thu, 01 Jan 1998 00:00:00 GMT" "$BASE/files/a.txt"
check "200, ETag before the date"     "$FRESH"      "${CACHED[@]}" -H 'If-None-Match: "other"' -H "If-Modified-Since: $MODIFIED" "$BASE/files/a.txt"
check "static_file, handler's own"    'file a|200|"mine"|max-age=60'  "${CACHED[@]}" "$BASE/file-tagged"
check "304, handler's own ETag"       '|304|"mine"|max-age=60'  "${CACHED[@]}" -H 'If-None-Match: "mine"' "$BASE/file-tagged"
check "200, conditional POST"         'file a|200|"mine"|max-age=60'  "${CACHED[@]}" -X POST -H 'If-None-Match: "mine"' "$BASE/file-tagged"
printf 'file b' > "$STATIC/root/a.txt"
check "200, file changed"             "file b|200"  -w '|%{http_code}' -H "If-None-Match: $ETAG" "$BASE/files/a.txt"
printf 'file a' > "$STATIC/root/a.txt"

# raw_check <name> <expected-status> <request>: send bytes curl would not, and check the
# status of the answer. The request is a printf format, so \r\n is written as such. The
# connection stays open after it: a server that waits for more instead of refusing fails
# the check when the read times out.
raw_check() {
    local name="$1" expected="$2" request="$3"
    local actual
    TESTS_RUN=$((TESTS_RUN + 1))
    # shellcheck disable=SC2059
    actual=$(
        exec 3<> "/dev/tcp/127.0.0.1/$PORT" || exit 0
        printf "$request" >&3
        read -r -t 8 _ status _ <&3 || true
        echo "${status:-no answer}"
    ) || true
    if [ "$actual" = "$expected" ]; then
        echo -e "  ${GREEN}✓${NC} $name"
    else
        echo -e "  ${RED}✗${NC} $name"
        echo "      expected: $(printf '%q' "$expected")"
        echo "      actual:   $(printf '%q' "$actual")"
        TESTS_FAILED=$((TESTS_FAILED + 1))
    fi
}

# Requests the server must refuse: HTTP_MAX_HEADERS is 8192 and HTTP_MAX_BODY 1048576
BIG=$(head -c 9000 /dev/zero | tr '\0' x)
check "431, head too large"             "431"  -o /dev/null -w '%{http_code}' -H "X-Big: $BIG" "$BASE/"
# No blank line ever ends this head, so only the limit stops the server buffering it
raw_check "431, head never ends"        "431"  "GET / HTTP/1.1\r\nX-Big: $BIG"
raw_check "413, body too large"         "413"  "POST /body HTTP/1.1\r\nContent-Length: 1048577\r\n\r\n"
raw_check "400, bad Content-Length"     "400"  "POST /body HTTP/1.1\r\nContent-Length: 12abc\r\n\r\n"
raw_check "413, chunk too large"        "413"  "POST /body HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n100001\r\n"
raw_check "400, bad chunk size"         "400"  "POST /body HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n0x5\r\n"
raw_check "501, unknown encoding"       "501"  "POST /body HTTP/1.1\r\nTransfer-Encoding: gzip, chunked\r\n\r\n"
raw_check "400, bad request line"       "400"  "GARBAGE\r\n\r\n"
check "404, no such route"              "404"  -o /dev/null -w '%{http_code}' "$BASE/no-such-route"
check "GET / after the refusals"        "Hello, World!"  "$BASE/"

# The slow clients started above. A silent one is just disconnected.
wait "$SILENT_PID" "$TRICKLE_PID" || true
report "silent client is dropped"       "closed"  "$(cat "$WORK_DIR/silent.out")"
report "408, head sent byte by byte"    "408"     "$(cat "$WORK_DIR/trickle.out")"

echo ""
echo "=== HTTP client integration ==="
"$QUADC" "$PROJECT_ROOT/tests/qd/http/client_integration.qd" -o "$WORK_DIR/client" > "$WORK_DIR/build.log" 2>&1 || {
    echo -e "${RED}FAIL${NC}: could not compile client_integration.qd"
    cat "$WORK_DIR/build.log"
    exit 1
}

# The client's first launch, which can be slow, so that the checks' shorter limit covers the
# request only. It refuses this URL without connecting anywhere
timeout "$LAUNCH_LIMIT" "$WORK_DIR/client" "ftp://127.0.0.1/" > /dev/null 2>&1 || true

# client_check <name> <expected> <client-args...>
client_check() {
    local name="$1" expected="$2"
    shift 2
    local actual
    TESTS_RUN=$((TESTS_RUN + 1))
    actual=$(timeout 10 "$WORK_DIR/client" "$@" 2>&1 || true)
    if [ "$actual" = "$expected" ]; then
        echo -e "  ${GREEN}✓${NC} $name"
    else
        echo -e "  ${RED}✗${NC} $name"
        echo "      expected: $(printf '%q' "$expected")"
        echo "      actual:   $(printf '%q' "$actual")"
        TESTS_FAILED=$((TESTS_FAILED + 1))
    fi
}

client_check "GET"                 "$(printf '200\nHello, World!')"  "$BASE/"
client_check "GET with a header"   "$(printf '200\nfrom-client')"    "$BASE/echo"
client_check "POST with a body"    "$(printf '200\npayload')"        "$BASE/body" "payload"
client_check "POST an empty body"  "200"                              "$BASE/body" ""
client_check "GET with a fragment" "$(printf '200\nHello, World!')"  "$BASE#top"
client_check "nothing listening"   "error 2"                          "http://127.0.0.1:1/"
client_check "not an http URL"     "error 6"                          "ftp://127.0.0.1/"

# Last, as it ends the server: http::stop, called from a handler, makes http::run return
check "GET /stop"                  "stopping"                         "$BASE/stop"
TESTS_RUN=$((TESTS_RUN + 1))
for _ in $(seq 1 50); do
    kill -0 "$SERVER_PID" 2>/dev/null || break
    sleep 0.1
done
if kill -0 "$SERVER_PID" 2>/dev/null; then
    stop_status="still running after 5 seconds"
    stop_server
else
    stop_status=0
    wait "$SERVER_PID" || stop_status=$?
    SERVER_PID=""
fi
if [ "$stop_status" = 0 ] && grep -qx "stopped" "$WORK_DIR/server.log"; then
    echo -e "  ${GREEN}✓${NC} http::stop ends http::run"
else
    echo -e "  ${RED}✗${NC} http::stop ends http::run"
    echo "      exit status: $stop_status"
    echo "      server log:  $(cat "$WORK_DIR/server.log")"
    TESTS_FAILED=$((TESTS_FAILED + 1))
fi

# trace_check <name> <request> <expected>: the steps the server logged for that X-Trace
trace_check() {
    local name="$1" request="$2" expected="$3" actual
    TESTS_RUN=$((TESTS_RUN + 1))
    actual=$(sed -n "s/^$request: //p" "$WORK_DIR/server.log" | tr '\n' ' ')
    actual="${actual% }"
    if [ "$actual" = "$expected" ]; then
        echo -e "  ${GREEN}✓${NC} $name"
    else
        echo -e "  ${RED}✗${NC} $name"
        echo "      expected: $expected"
        echo "      actual:   $actual"
        TESTS_FAILED=$((TESTS_FAILED + 1))
    fi
}

# Global middleware, then the group's, then the handler; nothing after an abort
trace_check "order of middleware and handler"   "token"        "global auth group handler"
trace_check "nothing runs after 401, no token"  "no-token"     "global auth"
trace_check "nothing runs after 401, wrong token"  "wrong-token"  "global auth"
trace_check "nothing runs after a global abort"  "blocked"     ""

# The server handles as many connections as half its descriptor limit, here 32
PORT=$(free_port)
# shellcheck disable=SC2016
start_server "http://127.0.0.1:$PORT/" \
    bash -c 'ulimit -n 64 && exec "$@"' _ "$WORK_DIR/server" ":$PORT" "$STATIC/root"
(
    for fd in $(seq 20 51); do
        eval "exec $fd<> /dev/tcp/127.0.0.1/$PORT"
    done
    # The next one sends nothing: its answer must not wait for a request
    exec 3<> "/dev/tcp/127.0.0.1/$PORT"
    read -r -t 5 _ status _ <&3 || true
    echo "${status:-no answer}"
) > "$WORK_DIR/full.out" 2>&1 || true
report "503, too many connections"  "503"  "$(cat "$WORK_DIR/full.out")"
# Those clients are gone, and their threads are about to find out
sleep 0.5
check "GET / after the 503"  "Hello, World!"  "http://127.0.0.1:$PORT/"
stop_server

# A chunked response, which the client must decode
if command -v python3 > /dev/null 2>&1; then
    cat > "$WORK_DIR/chunked.py" << 'ENDOFPY'
import http.server
class Chunked(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    def do_GET(self):
        self.send_response(200)
        self.send_header("Transfer-Encoding", "chunked")
        self.end_headers()
        for part in (b"hello ", b"chunked ", b"world"):
            self.wfile.write(b"%x\r\n%s\r\n" % (len(part), part))
        self.wfile.write(b"0\r\n\r\n")
        self.close_connection = True
    def log_message(self, *args):
        pass
import sys
http.server.HTTPServer(("127.0.0.1", int(sys.argv[1])), Chunked).serve_forever()
ENDOFPY
    PORT=$(free_port)
    start_server "http://127.0.0.1:$PORT/" python3 -I "$WORK_DIR/chunked.py" "$PORT"
    client_check "chunked response" "$(printf '200\nhello chunked world')" "http://127.0.0.1:$PORT/"
    stop_server
fi

# https, against a certificate from a throwaway CA the client is told to trust
if command -v openssl > /dev/null 2>&1; then
    # trusted_check <name> <expected-first-line> <client-args...>: the client, trusting the
    # throwaway CA
    trusted_check() {
        local name="$1" expected="$2" actual
        shift 2
        TESTS_RUN=$((TESTS_RUN + 1))
        actual=$(SSL_CERT_FILE="$WORK_DIR/ca.crt" timeout 10 "$WORK_DIR/client" "$@" 2>&1 | head -n 1 || true)
        if [ "$actual" = "$expected" ]; then
            echo -e "  ${GREEN}✓${NC} $name"
        else
            echo -e "  ${RED}✗${NC} $name"
            echo "      expected: $expected"
            echo "      actual:   $(printf '%q' "$actual")"
            TESTS_FAILED=$((TESTS_FAILED + 1))
        fi
    }

    openssl req -x509 -newkey rsa:2048 -nodes -keyout "$WORK_DIR/ca.key" -out "$WORK_DIR/ca.crt" \
        -days 1 -subj "/CN=Test CA" > /dev/null 2>&1
    openssl req -newkey rsa:2048 -nodes -keyout "$WORK_DIR/srv.key" -out "$WORK_DIR/srv.csr" \
        -subj "/CN=localhost" > /dev/null 2>&1
    printf 'subjectAltName=DNS:localhost\n' > "$WORK_DIR/srv.ext"
    openssl x509 -req -in "$WORK_DIR/srv.csr" -CA "$WORK_DIR/ca.crt" -CAkey "$WORK_DIR/ca.key" \
        -CAcreateserial -out "$WORK_DIR/srv.crt" -days 1 -extfile "$WORK_DIR/srv.ext" > /dev/null 2>&1
    PORT=$(free_port)
    start_server "https://localhost:$PORT/" \
        openssl s_server -accept "$PORT" -cert "$WORK_DIR/srv.crt" -key "$WORK_DIR/srv.key" -www -quiet
    trusted_check "https" "200" "https://localhost:$PORT/"
    # The CA is trusted, but the certificate names localhost only
    trusted_check "https, wrong address" "error 3" "https://127.0.0.1:$PORT/"
    client_check "https, untrusted"  "error 3"  "https://localhost:$PORT/"
    stop_server

    # The same for a host name, which OpenSSL 4.0 sets through another call than an address
    printf 'subjectAltName=DNS:other.test\n' > "$WORK_DIR/other.ext"
    openssl x509 -req -in "$WORK_DIR/srv.csr" -CA "$WORK_DIR/ca.crt" -CAkey "$WORK_DIR/ca.key" \
        -CAcreateserial -out "$WORK_DIR/other.crt" -days 1 -extfile "$WORK_DIR/other.ext" > /dev/null 2>&1
    PORT=$(free_port)
    start_server "https://localhost:$PORT/" \
        openssl s_server -accept "$PORT" -cert "$WORK_DIR/other.crt" -key "$WORK_DIR/srv.key" -www -quiet
    trusted_check "https, wrong name" "error 3" "https://localhost:$PORT/"
    stop_server

    # A server that requires a client certificate from the CA: http::cert must hand it over.
    # -Verify alone lets a certificate that does not verify through; -verify_return_error
    # refuses it.
    openssl req -newkey rsa:2048 -nodes -keyout "$WORK_DIR/client.key" -out "$WORK_DIR/client.csr" \
        -subj "/CN=test-client" > /dev/null 2>&1
    openssl x509 -req -in "$WORK_DIR/client.csr" -CA "$WORK_DIR/ca.crt" -CAkey "$WORK_DIR/ca.key" \
        -CAcreateserial -out "$WORK_DIR/client.crt" -days 1 > /dev/null 2>&1
    # Self-signed, so from another CA
    openssl req -x509 -newkey rsa:2048 -nodes -keyout "$WORK_DIR/rogue.key" -out "$WORK_DIR/rogue.crt" \
        -days 1 -subj "/CN=rogue-client" > /dev/null 2>&1

    # refused_check <name> <reason> <client-args...>: the request fails, and the server logs
    # <reason> for it, so that a connection that broke for another reason does not pass. In
    # TLS 1.3 the client's handshake ends before the server has looked at the certificate, so
    # the refusal can show in the handshake (error 3), the send (9) or the receive (10).
    refused_check() {
        local name="$1" reason="$2" actual
        shift 2
        actual=$(SSL_CERT_FILE="$WORK_DIR/ca.crt" timeout 10 "$WORK_DIR/client" "$@" 2>&1 || true)
        case "$actual" in
            "error 3" | "error 9" | "error 10") actual="refused" ;;
        esac
        report "$name" "refused" "$actual"
        # The client can see the refusal before the server has logged it
        actual="not logged"
        for _ in $(seq 1 20); do
            if grep -q "$reason" "$WORK_DIR/server.log"; then
                actual="logged"
                break
            fi
            sleep 0.1
        done
        report "$name, server's reason" "logged" "$actual"
    }

    PORT=$(free_port)
    # Not polled with curl: macOS's, built on LibreSSL, fails on OpenSSL 4's certificate
    # request even when it has a certificate. Without -quiet the server logs ACCEPT once it
    # listens.
    start_server "log:ACCEPT" \
        openssl s_server -accept "$PORT" -cert "$WORK_DIR/srv.crt" -key "$WORK_DIR/srv.key" \
        -CAfile "$WORK_DIR/ca.crt" -Verify 1 -verify_return_error -www
    refused_check "https, no client certificate" "peer did not return a certificate" \
        "https://localhost:$PORT/"
    refused_check "https, another CA's client certificate" "certificate verify failed" \
        "https://localhost:$PORT/" "$WORK_DIR/rogue.crt" "$WORK_DIR/rogue.key"
    # Last, so it also shows that the server was still serving when it refused the others
    trusted_check "https, client certificate" "200" \
        "https://localhost:$PORT/" "$WORK_DIR/client.crt" "$WORK_DIR/client.key"
    stop_server
fi

echo ""
echo "=== SSE integration ==="
"$QUADC" "$PROJECT_ROOT/tests/qd/http/sse_integration.qd" -o "$WORK_DIR/sse" > "$WORK_DIR/build.log" 2>&1 || {
    echo -e "${RED}FAIL${NC}: could not compile sse_integration.qd"
    cat "$WORK_DIR/build.log"
    exit 1
}

PORT=$(free_port)
SSE="http://127.0.0.1:$PORT/test"
start_server "$SSE/single" "$WORK_DIR/sse" ":$PORT"

check "SSE single"    "data: hello world"                                             "$SSE/single"
check "SSE multiple"  "$(printf 'data: first\n\ndata: second\n\ndata: third')"        "$SSE/multiple"
check "SSE named"     "$(printf 'event: greeting\ndata: hello\n\nevent: farewell\ndata: goodbye')" "$SSE/named"
check "SSE empty"     ""                                                              "$SSE/empty"
check "SSE special"   "$(printf 'data: hello:world\n\ndata: key=value\n\ndata: spaces   and\ttabs')" "$SSE/special"
check "SSE long"      "data: This is a longer message that contains more data than a typical short event. It tests that the SSE implementation handles larger payloads correctly without truncation or corruption." "$SSE/long"
check "SSE loop"      "$(printf 'data: 1\n\ndata: 2\n\ndata: 3\n\ndata: 4\n\ndata: 5')"           "$SSE/loop"

stop_server

echo ""
echo "=== examples/links-api ==="
# It listens on a fixed port, so a copy of it with a free one is what runs
PORT=$(free_port)
sed "s/\":8080\"/\":$PORT\"/" "$PROJECT_ROOT/examples/links-api/links-api.qd" > "$WORK_DIR/links-api.qd"
"$QUADC" "$WORK_DIR/links-api.qd" -o "$WORK_DIR/links-api" > "$WORK_DIR/build.log" 2>&1 || {
    echo -e "${RED}FAIL${NC}: could not compile links-api.qd"
    cat "$WORK_DIR/build.log"
    exit 1
}

LINKS="http://127.0.0.1:$PORT"
start_server "$LINKS/" "$WORK_DIR/links-api"

# An id that is not a number aborted the whole server
for id in abc 1x 99999999999999999999 -1 4; do
    check "404, GET /links/$id"  '{"error":"not found"}|404'  -w '|%{http_code}' "$LINKS/links/$id"
done
check "GET /links/:id after those"  '{"id":1,"url":"https://sr.ht","title":"Sourcehut"}|200'  -w '|%{http_code}' "$LINKS/links/1"
check "400, search without q"       '{"error":"missing q parameter"}|400'  -w '|%{http_code}' "$LINKS/search"
check "400, echo without a body"    '{"error":"empty body"}|400'  -w '|%{http_code}' -X POST "$LINKS/echo"

stop_server

echo ""
if [ "$TESTS_FAILED" -gt 0 ]; then
    echo -e "${RED}FAILED${NC}: $TESTS_FAILED of $TESTS_RUN checks failed"
    exit 1
fi
echo -e "${GREEN}PASSED${NC}: all $TESTS_RUN checks passed"
exit 0
