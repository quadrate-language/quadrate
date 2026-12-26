#!/bin/bash

# Test runner for mTLS (mutual TLS) functionality
# Sets up a local TLS server requiring client certificates, and checks that it answers a
# client with a certificate from its CA and refuses one with none or with another CA's
# Usage: run_mtls_test.sh [valgrind]

set -eu

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

# Check if running with valgrind
USE_VALGRIND="${1:-no}"
VALGRIND_CMD=""
VALGRIND_QUADC_FLAGS=""
if [ "$USE_VALGRIND" = "valgrind" ]; then
    VALGRIND_CMD="valgrind --leak-check=full --show-leak-kinds=definite,indirect,possible --track-fds=yes --track-origins=yes --error-exitcode=1 --quiet"
    source "$SCRIPT_DIR/valgrind_target.sh"
    VALGRIND_QUADC_FLAGS=$(valgrind_quadc_flags)
fi

# Colors for output
RED='\033[0;31m'
GREEN='\033[0;32m'
NC='\033[0m'

# Temp directory for certificates
CERT_DIR=$(mktemp -d)
SERVER_PID=""

cleanup() {
    rm -rf "$CERT_DIR"
    if [ -n "$SERVER_PID" ]; then
        kill $SERVER_PID 2>/dev/null || true
    fi
}
trap cleanup EXIT

# Compiler path
QUADC="${QUADC:-$PROJECT_ROOT/build/debug/cmd/quadc/quadc}"
if [ ! -x "$QUADC" ]; then
    echo -e "${RED}FAIL${NC}: quadc not found at $QUADC"
    exit 1
fi

# Build include flags for modules (net is stdlib, tls is in-tree or external)
INCLUDE_FLAGS=""
if [ -n "${QUADRATE_EXTERNAL_MODULES:-}" ]; then
    INCLUDE_FLAGS="-I $QUADRATE_EXTERNAL_MODULES"
fi

# The tls module ships in dist/share/quadrate after `make`. This looked in lib/tls, which
# the module left when it moved to stdlib/, so the test skipped and still counted as a pass.
TLS_FOUND=0
if [ -f "$PROJECT_ROOT/dist/share/quadrate/tls/tls.qd" ]; then
    export QUADRATE_ROOT="$PROJECT_ROOT/dist/share/quadrate"
    TLS_FOUND=1
elif [ -n "${QUADRATE_EXTERNAL_MODULES:-}" ] && [ -f "$QUADRATE_EXTERNAL_MODULES/tls/tls.qd" ]; then
    TLS_FOUND=1
fi

if [ "$TLS_FOUND" -eq 0 ]; then
    echo -e "${RED}SKIP${NC}: tls module not found (not in dist/share/quadrate or QUADRATE_EXTERNAL_MODULES)"
    exit 0
fi

# Check for openssl
if ! command -v openssl &> /dev/null; then
    echo -e "${RED}SKIP${NC}: openssl not found, skipping mTLS test"
    exit 0
fi

echo "=== Running mTLS Test ==="
echo ""

# Step 1: Generate certificates
echo -n "Generating test certificates... "

# Create CA
openssl genrsa -out "$CERT_DIR/ca.key" 2048 2>/dev/null
openssl req -new -x509 -days 1 -key "$CERT_DIR/ca.key" -out "$CERT_DIR/ca.crt" \
    -subj "/CN=Test CA" 2>/dev/null

# Create server cert. The name goes in a subjectAltName: hostname checks match against
# that, and OpenSSL 4.0 no longer falls back to the subject CN by default.
openssl genrsa -out "$CERT_DIR/server.key" 2048 2>/dev/null
openssl req -new -key "$CERT_DIR/server.key" -out "$CERT_DIR/server.csr" \
    -subj "/CN=localhost" 2>/dev/null
openssl x509 -req -days 1 -in "$CERT_DIR/server.csr" -CA "$CERT_DIR/ca.crt" \
    -CAkey "$CERT_DIR/ca.key" -CAcreateserial -out "$CERT_DIR/server.crt" \
    -extfile <(printf "subjectAltName=DNS:localhost") 2>/dev/null

# Create client cert
openssl genrsa -out "$CERT_DIR/client.key" 2048 2>/dev/null
openssl req -new -key "$CERT_DIR/client.key" -out "$CERT_DIR/client.csr" \
    -subj "/CN=test-client" 2>/dev/null
openssl x509 -req -days 1 -in "$CERT_DIR/client.csr" -CA "$CERT_DIR/ca.crt" \
    -CAkey "$CERT_DIR/ca.key" -CAcreateserial -out "$CERT_DIR/client.crt" 2>/dev/null

# Create a client cert the server has no reason to trust: self-signed, so its own CA
openssl req -new -x509 -newkey rsa:2048 -nodes -days 1 -keyout "$CERT_DIR/rogue.key" \
    -out "$CERT_DIR/rogue.crt" -subj "/CN=rogue-client" 2>/dev/null

echo -e "${GREEN}done${NC}"

# Step 2: Start OpenSSL server
echo -n "Starting TLS server... "

# Start server in background, requiring client certificates. -Verify alone lets a certificate
# that does not verify through; -verify_return_error refuses it. -www answers a GET with a
# status page, and goes on to the next connection after a refused one.
# Usage: start_server PORT
start_server() {
    openssl s_server -accept "$1" \
        -cert "$CERT_DIR/server.crt" \
        -key "$CERT_DIR/server.key" \
        -CAfile "$CERT_DIR/ca.crt" \
        -Verify 1 \
        -verify_return_error \
        -www \
        > "$CERT_DIR/server.log" 2>&1 &
    SERVER_PID=$!
}

# Wait up to 20 seconds for the server to print ACCEPT, which it does once it listens.
# Fails if it exits or never gets there
server_ready() {
    for _ in $(seq 1 200); do
        if grep -q '^ACCEPT' "$CERT_DIR/server.log"; then
            return 0
        fi
        kill -0 "$SERVER_PID" 2>/dev/null || return 1
        sleep 0.1
    done
    return 1
}

# A random port nothing listens on, as in run_http_test.sh: on a fixed one, two runs at the
# same time (parallel worktrees or CI jobs) collided. Another process can still take the port
# before the server does, so a failed bind tries the next one.
PORT=""
for _ in $(seq 1 50); do
    candidate=$((20000 + RANDOM % 12000))
    if (exec 3<> "/dev/tcp/127.0.0.1/$candidate") 2>/dev/null; then
        continue
    fi
    start_server "$candidate"
    if server_ready; then
        PORT=$candidate
        break
    fi
    kill "$SERVER_PID" 2>/dev/null || true
    wait "$SERVER_PID" 2>/dev/null || true
    SERVER_PID=""
    if ! grep -qi "address already in use" "$CERT_DIR/server.log"; then
        echo -e "${RED}FAIL${NC}"
        echo "Server failed to start. Log:"
        cat "$CERT_DIR/server.log"
        exit 1
    fi
done

if [ -z "$PORT" ]; then
    echo -e "${RED}FAIL${NC}: no free port found"
    exit 1
fi

echo -e "${GREEN}done${NC} (port $PORT, PID: $SERVER_PID)"

# Step 3: Create test programs
echo -n "Creating test programs... "

# Write a program that connects with the given words, sends a request and reads the answer.
# The exchange is the test: in TLS 1.3 the client's handshake is over before the server has
# looked at the client certificate, so a refusal only shows on a later read.
# Usage: write_program NAME CONNECT_WORDS
write_program() {
    cat > "$CERT_DIR/$1.qd" << EOF
use net
use strings
use tls

fn exchange(sock:i64 -- response:str)! {
    -> sock
    sock "localhost" $2? -> conn
    defer { conn tls::close }
    "MTLS_CONNECTED" print nl
    conn "GET / HTTP/1.0\r\n\r\n" tls::send? drop
    conn 4096 tls::receive? drop
}

fn main( -- ) {
    "127.0.0.1" $PORT net::connect! -> sock
    // Fail rather than hang if the server never answers
    sock 10000 net::set_timeout!
    // The test runs with SSL_CERT_FILE set to the test CA
    sock exchange switch {
        Ok {
            -> response
            response "HTTP/1.0 200" strings::starts_with if {
                "MTLS_ANSWERED" print nl
            } else {
                "MTLS_UNEXPECTED " print response print nl
            }
        }
        _ {
            drop
            err -> code -> msg
            "MTLS_REFUSED " print msg print nl
        }
    }
    sock net::close
    "MTLS_DONE" print nl
}
EOF
}

write_program accepted "\"$CERT_DIR/client.crt\" \"$CERT_DIR/client.key\" tls::connect_mtls"
write_program no_cert "tls::connect"
write_program rogue_cert "\"$CERT_DIR/rogue.crt\" \"$CERT_DIR/rogue.key\" tls::connect_mtls"

echo -e "${GREEN}done${NC}"

# Step 4: Compile and run
echo -n "Compiling test programs... "
for name in accepted no_cert rogue_cert; do
    if ! "$QUADC" $INCLUDE_FLAGS $VALGRIND_QUADC_FLAGS -o "$CERT_DIR/$name" "$CERT_DIR/$name.qd" 2>"$CERT_DIR/compile.log"; then
        echo -e "${RED}FAIL${NC} (compile error in $name.qd)"
        cat "$CERT_DIR/compile.log"
        exit 1
    fi
done
echo -e "${GREEN}done${NC}"

# Print what happened and stop. Usage: fail REASON
fail() {
    echo -e "${RED}FAIL${NC} ($1)"
    echo "Output:"
    echo "$output"
    echo ""
    echo "Server log:"
    cat "$CERT_DIR/server.log"
    exit 1
}

# Run a program, trusting the test CA, and require a line of its output to start with the
# given marker. Usage: run_program NAME MARKER
run_program() {
    output=$(SSL_CERT_FILE="$CERT_DIR/ca.crt" $VALGRIND_CMD "$CERT_DIR/$1" 2>&1) || fail "execution error"
    grep -q "^$2" <<< "$output" || fail "expected $2"
    grep -q "^MTLS_DONE" <<< "$output" || fail "did not finish"
}

# Require the server to have logged why it refused a client, so that a connection that broke
# for some other reason does not pass. The client can see the refusal before the server has
# written it down, hence the retries. Usage: expect_server_log REASON
expect_server_log() {
    for _ in 1 2 3 4 5 6 7 8 9 10; do
        if grep -q "$1" "$CERT_DIR/server.log"; then
            return
        fi
        sleep 0.2
    done
    fail "the server did not log '$1'"
}

echo -n "Client without a certificate is refused... "
run_program no_cert MTLS_REFUSED
expect_server_log "peer did not return a certificate"
echo -e "${GREEN}PASS${NC}"

echo -n "Client with another CA's certificate is refused... "
run_program rogue_cert MTLS_REFUSED
expect_server_log "certificate verify failed"
echo -e "${GREEN}PASS${NC}"

# Last, so it also shows that the server was still serving when it refused the others
echo -n "Client with a trusted certificate is answered... "
run_program accepted MTLS_ANSWERED
echo -e "${GREEN}PASS${NC}"
