#!/bin/bash

# Behaviour tests for the command-line programs in examples/: what they read, what they
# refuse, and the status they exit with. `make examples` only shows that they compile.
# examples/links-api is a server, and is tested in run_http_test.sh.
#
# Usage: run_examples_test.sh

set -eu

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

. "$SCRIPT_DIR/timeout.sh"

RED='\033[0;31m'
GREEN='\033[0;32m'
NC='\033[0m'

WORK_DIR=$(mktemp -d)
DONUT_PID=""
cleanup() {
    [ -z "$DONUT_PID" ] || kill -9 "$DONUT_PID" 2>/dev/null || true
    rm -rf "$WORK_DIR"
}
trap cleanup EXIT

QUADC="${QUADC:-$PROJECT_ROOT/build/debug/cmd/quadc/quadc}"
export QUADRATE_LIBDIR="${QUADRATE_LIBDIR:-$PROJECT_ROOT/dist/lib}"
export QUADRATE_ROOT="${QUADRATE_ROOT:-$PROJECT_ROOT/dist/share/quadrate}"

if [ ! -x "$QUADC" ]; then
    echo -e "  ${RED}✗${NC} quadc not found at $QUADC"
    exit 1
fi

TESTS_RUN=0
TESTS_FAILED=0

# report <name> <expected> <actual>
report() {
    TESTS_RUN=$((TESTS_RUN + 1))
    if [ "$3" = "$2" ]; then
        echo -e "  ${GREEN}✓${NC} $1"
    else
        echo -e "  ${RED}✗${NC} $1"
        echo "      expected: $(printf '%q' "$2"), actual: $(printf '%q' "$3")"
        TESTS_FAILED=$((TESTS_FAILED + 1))
    fi
}

# check <name> <expected-status> <expected-output> <input> <command...>
check() {
    local name="$1" status="$2" expected="$3" input="$4" out rc=0
    shift 4
    out=$(printf '%s' "$input" | timeout 10 "$@" 2>&1) || rc=$?
    report "$name" "$status|$expected" "$rc|$out"
}

EXAMPLES="sha256sum wc csvcut dc donut"
PIDS=""
for example in $EXAMPLES; do
    "$QUADC" "$PROJECT_ROOT/examples/$example/$example.qd" -o "$WORK_DIR/$example" > "$WORK_DIR/$example.log" 2>&1 &
    PIDS="$PIDS $!"
done
for pid in $PIDS; do wait "$pid" || true; done
for example in $EXAMPLES; do
    if [ ! -x "$WORK_DIR/$example" ]; then
        echo -e "  ${RED}✗${NC} could not compile examples/$example: $(head -3 "$WORK_DIR/$example.log" | tr '\n' ' ')"
        exit 1
    fi
done
cd "$WORK_DIR"

# The first launch of a new executable can take longer than check() allows (macOS seems to scan
# it); later ones are quick. donut runs until it is stopped, so its own check waits for it
PIDS=""
for example in $EXAMPLES; do
    [ "$example" != donut ] || continue
    timeout 60 "./$example" --help < /dev/null > /dev/null 2>&1 &
    PIDS="$PIDS $!"
done
for pid in $PIDS; do wait "$pid" || true; done

echo "=== sha256sum ==="
ABC=ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad
printf 'abc' > abc
printf '%s  abc\n' "$ABC" > sums
check "a file"                      0 "$ABC  abc"  ""     ./sha256sum abc
check "no file is stdin"            0 "$ABC  -"    "abc"  ./sha256sum
check "- is stdin"                  0 "$ABC  -"    "abc"  ./sha256sum -
check "- among files"               0 "$ABC  abc
$ABC  -"                                           "abc"  ./sha256sum abc -
check "a missing file"              1 "sha256sum: gone: No such file or directory" "" ./sha256sum gone
check "-c, a file"                  0 "abc: OK"    ""     ./sha256sum -c sums
check "-c, stdin"                   0 "abc: OK"    "$(cat sums)" ./sha256sum -c
check "-c, no checksum in it"       1 ""           ""     ./sha256sum -c --status abc

unrecognized() { echo "$1: unrecognized option '$2'
Try '$1 --help' for more information."; }
for option in --chekc -bz -x; do
    check "refuses $option"         1 "$(unrecognized sha256sum "$option")" "" ./sha256sum "$option" sums
done
check "an unknown option after a file" 1 "$(unrecognized sha256sum --chekc)" "" ./sha256sum sums --chekc
for option in -b --binary -t --text --tag -z --zero -c --check -q --quiet --status -w --warn \
    --ignore-missing --strict -h --help --version --; do
    status=0
    ./sha256sum "$option" sums > /dev/null || status=$?
    report "takes $option"          0 "$status"
done

echo "=== wc ==="
printf 'one two\nthree\n' > words
check "a file"                      0 "      2       3      14 words" "" ./wc words
check "no file is stdin"            0 "      1       2       3 " "$(printf 'a\nx')" ./wc -l -w -c
check "- is stdin"                  0 "      3 -"  "abc"  ./wc -c -
check "- among files"               0 "     14 words
      3 -
     17 total"                                     "abc"  ./wc -c words -
for option in --lnies -lw -x; do
    check "refuses $option"         1 "$(unrecognized wc "$option")" "" ./wc "$option" words
done
for option in -l --lines -w --words -c --bytes -h --help --version --; do
    status=0
    ./wc "$option" words > /dev/null || status=$?
    report "takes $option"          0 "$status"
done

echo "=== csvcut ==="
printf 'id,name,city\n1,Alice,\n2,"Bob, Jr",Oslo\n' > data.csv
bad_spec() { echo "csvcut: invalid column spec: $1
COLUMNS is a comma-separated list of column numbers, from 1; ranges are not supported"; }
check "columns"                     0 "id,city
1,
2,Oslo"                                            ""     ./csvcut 1,3 data.csv
check "a trailing empty field"      0 "name,city
Alice,
Bob, Jr,Oslo"                                      ""     ./csvcut 2,3 data.csv
check "a row of empty fields"       0 ";;"         ";;"   ./csvcut -d ';' 1,2,3
for spec in 1-3 0 1,0 1,,2 1, x 1x 99999999999999999999; do
    check "refuses the spec $spec"  1 "$(bad_spec "$spec")" "" ./csvcut "$spec" data.csv
done
check "no COLUMNS"                  1 "csvcut: missing required COLUMNS argument
Try 'csvcut --help' for more information."         ""     ./csvcut
check "an unknown option"           1 "csvcut: unknown option: -x" "" ./csvcut -x 1 data.csv

echo "=== dc ==="
printf '2 3 + p\n' > sum.dc
printf '4 5*p\n' > product.dc
check "tokens apart"                0 "5"          "2 3 + p"     ./dc
check "tokens together"             0 "5"          "2 3+ p"      ./dc
check "- after a number subtracts"  0 "1"          "3 2-p"       ./dc
check "- between numbers subtracts" 0 "2"          "5 3-2p"      ./dc
check "- where a word starts"       0 "-2"         "-2p"         ./dc
check "_ is a negative sign"        0 "12"         "_3_4*p"      ./dc
check "points"                      0 "2"          "1.5.5+p"     ./dc
check "a number too large"          0 "dc: number out of range" "$(printf '9%.0s' $(seq 400))" ./dc
check "an unknown operator"         0 "dc: 'x' (0170) unimplemented" "2x" ./dc
check "files"                       0 "5
20"                                                "9p"          ./dc sum.dc product.dc
check "a missing file"              1 "dc: could not open file: gone" "" ./dc gone
check "- is stdin, among files"     0 "5
9
20"                                                "9p"          ./dc sum.dc - product.dc
for option in "-e:2 3+p" "--expression:2 3+p" "--expression=2 3+p" -f:sum.dc --file:sum.dc --file=sum.dc; do
    case "$option" in
        *=*) check "$option"        0 "5"          "9p"          ./dc "$option" ;;
        *)   check "${option%%:*} VALUE" 0 "5"     "9p"          ./dc "${option%%:*}" "${option#*:}" ;;
    esac
done
check "an = in the value"           0 "dc: '=' (075) unimplemented" "" ./dc --expression==
check "a comment ends with its line" 0 "2"         ""            ./dc -e "1 # one
1+p"
check "options run in order, then files" 0 "5
7
20
5"                                                 "9p"          ./dc sum.dc -e "5p" --expression="2+p" -f product.dc
check "a file after --"             1 "dc: could not open file: -e" "" ./dc -- -e
TRY="Try 'dc --help' for more information."
check "-e without a value"          1 "dc: option -e, --expression requires an expression
$TRY"                                              "9p"          ./dc -e
check "--file without a value"      1 "dc: option -f, --file requires a file
$TRY"                                              "9p"          ./dc --file
check "an unknown option"           1 "dc: unknown option: --expr=1p
$TRY"                                              "9p"          ./dc --expr=1p

echo "=== donut ==="
# Ctrl+C must end it through the code that shows the cursor again. The wait for the first
# frame is what shows that the signal is trapped by then. It is long because this is the
# first launch of donut
./donut > donut.out &
DONUT_PID=$!
for _ in $(seq 1 600); do
    [ ! -s donut.out ] || break
    sleep 0.1
done
kill -INT "$DONUT_PID"
for _ in $(seq 1 100); do
    kill -0 "$DONUT_PID" 2>/dev/null || break
    sleep 0.1
done
if kill -0 "$DONUT_PID" 2>/dev/null; then
    status="still running"
else
    status=0
    wait "$DONUT_PID" || status=$?
    DONUT_PID=""
fi
report "SIGINT ends it"             0 "$status"
report "SIGINT shows the cursor"    "$(printf '\033[?25h')" "$(tail -c 6 donut.out)"

echo ""
if [ "$TESTS_FAILED" -gt 0 ]; then
    echo -e "${RED}FAILED${NC}: $TESTS_FAILED of $TESTS_RUN checks failed"
    exit 1
fi
echo -e "${GREEN}PASSED${NC}: all $TESTS_RUN checks passed"
exit 0
