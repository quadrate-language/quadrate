#!/bin/bash

# Test runner for the server side of the tls module: tls::accept, and tls::send and
# tls::receive on what it returns. A Quadrate server on the loopback talks to
# `openssl s_client`, which checks the server's certificate against a throwaway CA.
# Usage: run_tls_server_test.sh [valgrind]

set -eu

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

VALGRIND_CMD=""
VALGRIND_QUADC_FLAGS=""
if [ "${1:-no}" = "valgrind" ]; then
    VALGRIND_CMD="valgrind --leak-check=full --show-leak-kinds=definite,indirect,possible --track-fds=yes --track-origins=yes --error-exitcode=1 --quiet"
    source "$SCRIPT_DIR/valgrind_target.sh"
    VALGRIND_QUADC_FLAGS=$(valgrind_quadc_flags)
fi

RED='\033[0;31m'
GREEN='\033[0;32m'
NC='\033[0m'

WORK_DIR=$(mktemp -d)
SERVER_PID=""
CLIENT_PID=""

cleanup() {
    for pid in $CLIENT_PID $SERVER_PID; do
        kill "$pid" 2>/dev/null || true
        wait "$pid" 2>/dev/null || true
    done
    rm -rf "$WORK_DIR"
}
trap cleanup EXIT

# Print what happened and stop. Usage: fail REASON
fail() {
    echo -e "${RED}FAIL${NC}: $1"
    for log in build.log server.log server.err client.log; do
        if [ -s "$WORK_DIR/$log" ]; then
            echo "--- $log"
            cat "$WORK_DIR/$log"
        fi
    done
    exit 1
}

QUADC="${QUADC:-$PROJECT_ROOT/build/debug/cmd/quadc/quadc}"
[ -x "$QUADC" ] || fail "quadc not found at $QUADC"
[ -f "$PROJECT_ROOT/dist/share/quadrate/tls/tls.qd" ] || fail "tls module not found in dist/share/quadrate"
export QUADRATE_ROOT="$PROJECT_ROOT/dist/share/quadrate"

if ! command -v openssl > /dev/null 2>&1; then
    echo -e "${RED}SKIP${NC}: openssl not found, skipping the TLS server test"
    exit 0
fi

echo "=== Running TLS Server Test ==="

# The CA, the server's certificate, and a key that belongs to neither
make_certificates() {
    openssl req -x509 -newkey rsa:2048 -nodes -days 1 -subj "/CN=Test CA" \
        -keyout "$WORK_DIR/ca.key" -out "$WORK_DIR/ca.crt" &&
    openssl req -newkey rsa:2048 -nodes -subj "/CN=localhost" \
        -keyout "$WORK_DIR/server.key" -out "$WORK_DIR/server.csr" &&
    printf 'subjectAltName=DNS:localhost\n' > "$WORK_DIR/server.ext" &&
    openssl x509 -req -days 1 -in "$WORK_DIR/server.csr" -CA "$WORK_DIR/ca.crt" \
        -CAkey "$WORK_DIR/ca.key" -CAcreateserial -extfile "$WORK_DIR/server.ext" \
        -out "$WORK_DIR/server.crt" &&
    openssl genrsa -out "$WORK_DIR/other.key" 2048
}
make_certificates > "$WORK_DIR/build.log" 2>&1 || fail "could not generate the certificates"

cat > "$WORK_DIR/server.qd" << 'EOF'
use io
use net
use os
use strconv
use strings
use tls

// Print what tls::accept makes of `request` sent by a plain TCP client, with this identity
fn refuse(listener:i64 port:i64 request:str cert:str key:str label:str -- ) {
	-> label -> key -> cert -> request -> port -> listener
	"127.0.0.1" port net::connect! -> client
	listener net::accept! -> sock
	sock 20000 net::set_timeout!
	client request net::send! drop
	sock cert key tls::accept switch {
		Ok { tls::close label print ": accepted" print nl }
		_ { drop err -> code -> msg label print ": error " print code print nl }
	}
	sock net::close
	client net::close
}

// Receive once and send back what came. Prints the counts, or the error code
fn echo(conn:ptr max:i64 -- ) {
	-> max -> conn
	"receive " print max print ": " print
	conn max tls::receive switch {
		Ok {
			-> n -> data
			n print " bytes, string of " print data strings::byte_len print
			n 0 > if {
				", sent " print conn data tls::send! print
			}
			nl
		}
		_ { drop drop err -> code -> msg "error " print code print nl }
	}
	io::flush
}

fn accept(listener:i64 -- sock:i64 conn:ptr) {
	net::accept! -> sock
	sock 20000 net::set_timeout!
	sock sock "SERVER_CRT" os::getenv "SERVER_KEY" os::getenv tls::accept!
}

fn finish(sock:i64 conn:ptr -- ) {
	tls::close
	net::close
}

fn main( -- ) {
	"PORT" os::getenv strconv::atoi! -> port
	"SERVER_CRT" os::getenv -> cert
	"SERVER_KEY" os::getenv -> key
	port net::listen! -> listener

	listener port "" cert "OTHER_KEY" os::getenv "mismatched key" refuse
	listener port "" cert "/nonexistent/server.key" "missing key" refuse
	listener port "" "/nonexistent/server.crt" key "missing certificate" refuse
	listener port "GET / HTTP/1.0\r\n\r\n" cert key "client without TLS" refuse
	"READY" print nl
	io::flush

	// ping
	listener accept -> conn -> sock
	conn 0 echo
	conn -1 echo
	conn 1048577 echo
	conn 1048576 echo
	conn 1048576 echo
	sock conn finish

	// binary
	listener accept -> conn -> sock
	conn 3 echo
	conn 4096 echo
	conn "0123456789" 100000 strings::repeat tls::send! "sent " print print nl
	sock conn finish

	// killed
	listener accept -> conn -> sock
	conn 4096 echo
	conn 4096 echo
	sock conn finish

	listener net::close
	"DONE" print nl
}
EOF
"$QUADC" $VALGRIND_QUADC_FLAGS -o "$WORK_DIR/server" "$WORK_DIR/server.qd" > "$WORK_DIR/build.log" 2>&1 ||
    fail "could not compile the server"

# Wait up to 20 seconds for a command to succeed. Usage: wait_for WHAT COMMAND...
wait_for() {
    local what="$1" i
    shift
    for i in $(seq 1 200); do
        if "$@" 2>/dev/null; then
            return 0
        fi
        sleep 0.1
    done
    fail "timed out waiting for $what"
}

exited() { ! kill -0 "$1"; }

# Connect, send the contents of a file, and wait for the answer in another. The client's
# input is a FIFO held open on descriptor 3, so the client stays until that is closed.
# Usage: start_client NAME SENT EXPECTED
start_client() {
    echo -n "$1... "
    rm -f "$WORK_DIR/input"
    mkfifo "$WORK_DIR/input"
    # -quiet leaves only the data on stdout; -no_ign_eof undoes its staying after the input ends
    openssl s_client -connect "127.0.0.1:$PORT" -servername localhost -verify_hostname localhost \
        -CAfile "$WORK_DIR/ca.crt" -verify_return_error -quiet -no_ign_eof \
        < "$WORK_DIR/input" > "$WORK_DIR/received" 2> "$WORK_DIR/client.log" &
    CLIENT_PID=$!
    exec 3> "$WORK_DIR/input"
    cat "$2" >&3
    wait_for "the answer to '$1'" cmp -s "$3" "$WORK_DIR/received"
}

# A random port nothing listens on, as in run_http_test.sh
PORT=""
for _ in $(seq 1 50); do
    candidate=$((20000 + RANDOM % 12000))
    if ! (exec 3<> "/dev/tcp/127.0.0.1/$candidate") 2>/dev/null; then
        PORT=$candidate
        break
    fi
done
[ -n "$PORT" ] || fail "no free port found"

PORT="$PORT" SERVER_CRT="$WORK_DIR/server.crt" SERVER_KEY="$WORK_DIR/server.key" \
    OTHER_KEY="$WORK_DIR/other.key" $VALGRIND_CMD "$WORK_DIR/server" > "$WORK_DIR/server.log" 2> "$WORK_DIR/server.err" &
SERVER_PID=$!
server_ready() { grep -q '^READY' "$WORK_DIR/server.log" || exited "$SERVER_PID"; }
wait_for "the server to start" server_ready
grep -q '^READY' "$WORK_DIR/server.log" || fail "the server exited during startup"

# The client closes first, and cleanly
printf 'ping' > "$WORK_DIR/ping"
start_client "ping comes back" "$WORK_DIR/ping" "$WORK_DIR/ping"
exec 3>&-
wait_for "the client to close" exited "$CLIENT_PID"
wait "$CLIENT_PID" || fail "s_client failed"
echo -e "${GREEN}PASS${NC}"

# Seven bytes with NULs among them, read in two parts, then a megabyte. The server closes first
printf 'a\0bcd\0e' > "$WORK_DIR/binary"
{ cat "$WORK_DIR/binary"; printf '0123456789%.0s' $(seq 1 100000); } > "$WORK_DIR/binary_answer"
start_client "NUL bytes and a long send come back whole" "$WORK_DIR/binary" "$WORK_DIR/binary_answer"
exec 3>&-
wait_for "the client to close" exited "$CLIENT_PID"
wait "$CLIENT_PID" || fail "s_client failed"
echo -e "${GREEN}PASS${NC}"

# The client goes without a TLS close, which must not read as the end of the data
start_client "a killed client" "$WORK_DIR/ping" "$WORK_DIR/ping"
kill -9 "$CLIENT_PID"
wait "$CLIENT_PID" 2>/dev/null || true
CLIENT_PID=""
exec 3>&-
echo -e "${GREEN}PASS${NC}"

echo -n "what the server saw... "
wait_for "the server to finish" exited "$SERVER_PID"
wait "$SERVER_PID" || fail "the server failed"
SERVER_PID=""

# Codes: 4 is tls::ErrAccept, 5 ErrCertificate, 6 ErrRead, 10 ErrInvalidArg
cat > "$WORK_DIR/expected.log" << 'EOF'
mismatched key: error 5
missing key: error 5
missing certificate: error 5
client without TLS: error 4
READY
receive 0: error 10
receive -1: error 10
receive 1048577: error 10
receive 1048576: 4 bytes, string of 4, sent 4
receive 1048576: 0 bytes, string of 0
receive 3: 3 bytes, string of 3, sent 3
receive 4096: 4 bytes, string of 4, sent 4
sent 1000000
receive 4096: 4 bytes, string of 4, sent 4
receive 4096: error 6
DONE
EOF
diff -u "$WORK_DIR/expected.log" "$WORK_DIR/server.log" || fail "unexpected server output"
echo -e "${GREEN}PASS${NC}"
