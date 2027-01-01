#!/bin/bash

# Smoke and behaviour tests for quadfmt --uses, quaddoc and quadrepl.
#
# These three tools had no tests and no suite at all -- ~2700 LOC between them.
# Both bugs found in the 2026-09-10 review lived here: quaddoc aborting with an
# uncaught filesystem_error on a bad path, and tools exiting 0 on input they
# never read. The regressions for those are at the bottom of each section.
#
# Usage: run_tools_test.sh

set -eu

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

. "$SCRIPT_DIR/timeout.sh"

RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[0;33m'
NC='\033[0m'

WORK_DIR=$(mktemp -d)
cleanup() { rm -rf "$WORK_DIR"; }
trap cleanup EXIT

BUILD_DIR="${BUILD_DIR:-build/debug}"
QUADDOC="${QUADDOC:-$PROJECT_ROOT/$BUILD_DIR/cmd/quaddoc/quaddoc}"
QUADREPL="${QUADREPL:-$PROJECT_ROOT/$BUILD_DIR/cmd/quadrepl/quadrepl}"
QUADFMT="${QUADFMT:-$PROJECT_ROOT/$BUILD_DIR/cmd/quadfmt/quadfmt}"
QUADLINT="${QUADLINT:-$PROJECT_ROOT/$BUILD_DIR/cmd/quadlint/quadlint}"
QUADC="${QUADC:-$PROJECT_ROOT/$BUILD_DIR/cmd/quadc/quadc}"

# The tools resolve the runtime and the stdlib relative to their own location. Run from the
# build tree there is nothing beside them, and they fall through to ~/.local/lib and
# /usr/share/quadrate -- an installed copy that may be any age -- so point them at the tree.
export QUADRATE_LIBDIR="${QUADRATE_LIBDIR:-$PROJECT_ROOT/dist/lib}"
export QUADRATE_ROOT="${QUADRATE_ROOT:-$PROJECT_ROOT/dist/share/quadrate}"

# Marked with the same U+2717 as a failing check: run_all.sh extracts the message
# it reports by grepping for that character, so a bare "FAIL" here surfaced as
# "0 passed, 1 failed" with no reason attached. A tool is missing rather than
# broken when its meson.build skipped it -- quadrepl needs readline.
for tool in "$QUADDOC" "$QUADREPL" "$QUADFMT" "$QUADLINT"; do
    if [ ! -x "$tool" ]; then
        echo -e "  ${RED}\u2717${NC} $tool not found (not built? check meson output for a skip warning)"
        exit 1
    fi
done

TESTS_RUN=0
TESTS_FAILED=0
TESTS_SKIPPED=0

pass() { echo -e "  ${GREEN}✓${NC} $1"; TESTS_RUN=$((TESTS_RUN + 1)); }
fail() {
    echo -e "  ${RED}✗${NC} $1"
    [ -n "${2:-}" ] && echo "      $2"
    TESTS_RUN=$((TESTS_RUN + 1))
    TESTS_FAILED=$((TESTS_FAILED + 1))
}
# run_all.sh repeats the lines marked SKIP, so that a check that did not run is seen there too
skip() { echo -e "  ${YELLOW}SKIP${NC}  $1 ($2)"; TESTS_SKIPPED=$((TESTS_SKIPPED + 1)); }

# expect_rc <name> <expected-rc> <command...>
expect_rc() {
    local name="$1" want="$2"; shift 2
    local got
    "$@" > "$WORK_DIR/out" 2>&1 && got=0 || got=$?
    if [ "$got" = "$want" ]; then pass "$name"; else
        fail "$name" "expected rc=$want, got rc=$got: $(head -2 "$WORK_DIR/out" | tr '\n' ' ')"
    fi
}

# expect_contains <name> <needle> <command...>
expect_contains() {
    local name="$1" needle="$2"; shift 2
    local out
    out=$("$@" 2>&1 || true)
    if echo "$out" | grep -qF -- "$needle"; then pass "$name"; else
        fail "$name" "missing '$needle' in: $(echo "$out" | head -2 | tr '\n' ' ')"
    fi
}

# expect_not_contains <name> <needle> <command...>
expect_not_contains() {
    local name="$1" needle="$2"; shift 2
    local out
    out=$("$@" 2>&1 || true)
    if echo "$out" | grep -qF -- "$needle"; then
        fail "$name" "unexpectedly found '$needle'"
    else pass "$name"; fi
}

echo "=== quadfmt --uses ==="

printf 'fn main() {\n\t"a,b" "," strings::split -> _ -> parts\n\tparts print nl\n}\n' > "$WORK_DIR/missing.qd"
printf 'use math\n\nfn main() {\n\t1 print nl\n}\n' > "$WORK_DIR/unused.qd"
printf 'use strings\n\nfn main() {\n\t"a" "b" strings::concat print nl\n}\n' > "$WORK_DIR/clean.qd"

expect_contains     "adds a missing use"        "use strings"  "$QUADFMT" --uses "$WORK_DIR/missing.qd"
expect_not_contains "removes an unused use"     "use math"     "$QUADFMT" --uses "$WORK_DIR/unused.qd"
expect_rc           "--check flags a file needing changes" 1    "$QUADFMT" --uses -c "$WORK_DIR/missing.qd"
expect_rc           "--check passes a clean file"          0    "$QUADFMT" --uses -c "$WORK_DIR/clean.qd"

cp "$WORK_DIR/missing.qd" "$WORK_DIR/inplace.qd"
"$QUADFMT" --uses -w "$WORK_DIR/inplace.qd" > /dev/null 2>&1 || true
if grep -q "use strings" "$WORK_DIR/inplace.qd"; then pass "--write updates in place"; else
    fail "--write updates in place" "file unchanged"; fi

expect_rc "missing file exits non-zero" 1 "$QUADFMT" --uses "$WORK_DIR/does-not-exist.qd"

printf '/*\nuse os\n*/\nuse math\n\nfn main() {\n\t"text\nuse io\nmore" print nl\n}\n' > "$WORK_DIR/hidden_use.qd"
"$QUADFMT" --uses -w "$WORK_DIR/hidden_use.qd" > /dev/null 2>&1 || true
if grep -qx "use os" "$WORK_DIR/hidden_use.qd" && grep -qx "use io" "$WORK_DIR/hidden_use.qd"; then
    pass "--write keeps use lines inside comments and strings"; else
    fail "--write keeps use lines inside comments and strings" "$(tr '\n' '|' < "$WORK_DIR/hidden_use.qd")"; fi
if grep -qx "use math" "$WORK_DIR/hidden_use.qd"; then
    fail "--write still removes a real unused use" "use math survived"; else
    pass "--write still removes a real unused use"; fi

printf 'use ct\n\nfn main() {\n\tVec<i64> { data = null len = 0 cap = 0 } -> v\n\tv 1 push! -> v\n\tv release\n}\n' > "$WORK_DIR/generic_type.qd"
expect_contains "keeps a use whose types are referenced unqualified" "use ct" "$QUADFMT" --uses "$WORK_DIR/generic_type.qd"

# The use statements are fixed first, so the formatter sorts what was added.
printf 'use math\n\nfn  main() {\n\t1   2 +   print nl\n\t"a" "," strings::split -> _ -> p\n}\n' > "$WORK_DIR/unformatted.qd"
printf 'use strings\n\nfn main() {\n\t1   2 +   print nl\n\t"a" "," strings::split -> _ -> p\n}\n' > "$WORK_DIR/unformatted.want"
"$QUADFMT" --uses -w "$WORK_DIR/unformatted.qd" > /dev/null 2>&1 || true
if cmp -s "$WORK_DIR/unformatted.qd" "$WORK_DIR/unformatted.want"; then pass "--uses -w fixes uses and formats"; else
    fail "--uses -w fixes uses and formats" "$(diff "$WORK_DIR/unformatted.want" "$WORK_DIR/unformatted.qd" | tr '\n' '|')"; fi

printf 'pub fn hi() {\n\t"hi" print nl\n}\n' > "$WORK_DIR/helper.qd"
printf 'use "helper.qd"\n\nfn main() {\n\thelper::hi\n}\n' > "$WORK_DIR/quoted_use.qd"
expect_contains "keeps a quoted file use" "use helper.qd" "$QUADFMT" --uses "$WORK_DIR/quoted_use.qd"

printf 'fn main() {\n\t$"x {1}" print nl\n}\n' > "$WORK_DIR/interp.qd"
expect_not_contains "no use sb for string interpolation" "use sb" "$QUADFMT" --uses "$WORK_DIR/interp.qd"

# Interpolation lowers to sb:: calls, so --uses searches the source text to tell a real sb:: call from those.
SB_BODY='fn main() {\n\tsb::new -> b\n\tb sb::release\n}\n'
printf "use sb\n\n$SB_BODY" > "$WORK_DIR/sb_kept.qd"
printf "$SB_BODY" > "$WORK_DIR/sb_missing.qd"
printf 'fn main() {\n\t// sb::new\n\t"sb::new" print nl\n\t$"x {1}" print nl\n}\n' > "$WORK_DIR/sb_hidden.qd"
printf 'fn main() {\n\tusb::f\n\t$"x {1}" print nl\n}\n' > "$WORK_DIR/sb_suffix.qd"
printf 'fn main() {\n\tusb::f\n\tsb::new -> b\n\tb sb::release\n}\n' > "$WORK_DIR/sb_after_suffix.qd"
expect_contains     "keeps use sb for a real sb:: call"            "use sb" "$QUADFMT" --uses "$WORK_DIR/sb_kept.qd"
expect_contains     "adds use sb for a real sb:: call"             "use sb" "$QUADFMT" --uses "$WORK_DIR/sb_missing.qd"
expect_not_contains "no use sb for sb:: in a comment or string"    "use sb" "$QUADFMT" --uses "$WORK_DIR/sb_hidden.qd"
expect_not_contains "no use sb for a scope that only ends in sb"   "use sb" "$QUADFMT" --uses "$WORK_DIR/sb_suffix.qd"
expect_contains     "adds use sb for a real call after usb::"      "use sb" "$QUADFMT" --uses "$WORK_DIR/sb_after_suffix.qd"

printf 'use os // exits\nuse zeta\n\nfn main() {\n\t"a" "," strings::split -> _ -> p\n\t0 os::exit\n}\n' > "$WORK_DIR/trailing.qd"
expect_contains "keeps a kept use's trailing comment" "use os // exits" "$QUADFMT" --uses "$WORK_DIR/trailing.qd"

expect_contains "--uses reads stdin" "use strings" sh -c "\"$QUADFMT\" --uses - < \"$WORK_DIR/missing.qd\""
expect_rc "--uses and --migrate are refused together" 1 "$QUADFMT" --uses --migrate "$WORK_DIR/clean.qd"

# Each input, fixed and formatted, must be its expected file byte for byte.
for input in "$PROJECT_ROOT"/tests/fmt_uses/input/*.qd; do
    name=$(basename "$input")
    want="$PROJECT_ROOT/tests/fmt_uses/expected/$name"
    got=$("$QUADFMT" --uses "$input" 2>&1) || true
    if [ "$got" = "$(cat "$want")" ]; then pass "fmt_uses/$name"; else
        fail "fmt_uses/$name" "$(diff <(echo "$got") "$want" | head -5 | tr '\n' '|')"; fi
done

echo ""
echo "=== quaddoc ==="

mkdir -p "$WORK_DIR/src/greet"
cat > "$WORK_DIR/src/greet/greet.qd" <<'EOF'
/// Greeting helpers.

/// Return a greeting for a name.
pub def hello(name:str -- msg:str) {
	"Hello, " name strings::concat
}
EOF

"$QUADDOC" -q -o "$WORK_DIR/docs" "$WORK_DIR/src" > /dev/null 2>&1 || true
for f in index.html greet.html style.css; do
    if [ -f "$WORK_DIR/docs/$f" ]; then pass "generates $f"; else fail "generates $f" "not created"; fi
done
if grep -q "hello" "$WORK_DIR/docs/greet.html" 2>/dev/null; then pass "module page documents the function"; else
    fail "module page documents the function" "'hello' absent from greet.html"; fi

# Regression: these aborted with an uncaught std::filesystem_error (rc=134).
expect_rc       "missing path exits 1, does not abort"      1 "$QUADDOC" -q "$WORK_DIR/no-such-dir"
expect_contains "missing path reports it as quaddoc"        "quaddoc: " \
                "$QUADDOC" -q "$WORK_DIR/no-such-dir"
expect_not_contains "missing path does not throw"           "terminate called" \
                "$QUADDOC" -q "$WORK_DIR/no-such-dir"
expect_rc       "file argument exits 1, does not abort"     1 "$QUADDOC" -q "$WORK_DIR/src/greet/greet.qd"
expect_contains "file argument reports it as quaddoc"       "quaddoc: " \
                "$QUADDOC" -q "$WORK_DIR/src/greet/greet.qd"
expect_not_contains "file argument does not throw"          "terminate called" \
                "$QUADDOC" -q "$WORK_DIR/src/greet/greet.qd"

# quaddoc reads declarations off the compiler's AST. It used to match them with
# hand-written regular expressions, which silently dropped every form the
# patterns had not anticipated -- the whole `sys` module and the whole `ct`
# container library were missing from the published documentation. Each check
# below is one of those forms.
mkdir -p "$WORK_DIR/src/shapes"
cat > "$WORK_DIR/src/shapes/shapes.qd" <<'QDEOF'
/// Shapes.

pub struct Box { w: i64 }

/// Inline functions are still functions.
/// @param p i64 A port
pub inline def emit(p:i64 -- ) {
	p drop
}

/// A generic function.
pub def (b:Box) scaled<T>(k:T -- out:Box) {
	b
}

/// Takes a function.
/// @param f fn(i64 -- i64) The callback
pub def apply(x:i64 f:fn(i64 -- i64) -- y:i64) {
	x f call
}

/// A method on a struct.
pub fn (b:Box) width( -- n:i64) {
	b <<w
}

/// Mentions width only in a comment.
pub fn describe( -- n:i64) {
	// returns the width of the box
	7
}
QDEOF

"$QUADDOC" -q -o "$WORK_DIR/docs2" "$WORK_DIR/src/shapes" > /dev/null 2>&1 || true
SHAPES="$WORK_DIR/docs2/shapes.html"

if grep -q 'id="emit"' "$SHAPES" 2>/dev/null; then pass "documents 'pub inline fn'"; else
    fail "documents 'pub inline fn'" "the whole sys module went missing this way"; fi
if grep -q 'id="Box.scaled"' "$SHAPES" 2>/dev/null; then pass "documents a generic function"; else
    fail "documents a generic function" "the whole ct container library went missing this way"; fi

# The old pattern ended the parameter list at the first ')', truncating the
# signature mid-type and losing everything after it.
expect_contains "function-pointer parameter type is not truncated" \
                "f:fn(i64 -- i64) -- y:i64)" cat "$SHAPES"
# `fn b:Box width()` is not syntax anyone can paste back into a file.
expect_contains "receiver is parenthesised in the signature" \
                "fn (b:Box) width( -- n:i64)" cat "$SHAPES"
# A word in a comment is not a call: the old scanner regexed body *text*.
expect_not_contains "a name mentioned in a comment is not a call" \
                "#width" grep -A6 'id="describe"' "$SHAPES"

# A constant is shown as written, never as what env() resolved to.
mkdir -p "$WORK_DIR/src/envconst"
printf '/// Key\npub const Key = env("QD_DOC_SECRET", "d")\n\n/// Limit\npub const Limit = 42\n' \
    > "$WORK_DIR/src/envconst/module.qd"
QD_DOC_SECRET=hunter2 "$QUADDOC" -q -o "$WORK_DIR/docsenv" "$WORK_DIR/src/envconst" > /dev/null 2>&1 || true
expect_contains "an env() constant is documented as written" \
                "<code>Key</code> = <code>env(&quot;QD_DOC_SECRET&quot;, &quot;d&quot;)</code>" \
                cat "$WORK_DIR/docsenv/envconst.html"
expect_contains "a literal constant keeps its value" \
                "<code>Limit</code> = <code>42</code>" cat "$WORK_DIR/docsenv/envconst.html"
expect_not_contains "an env() value is not published" "hunter2" cat "$WORK_DIR/docsenv/envconst.html"

# Nor does the page depend on the variable being set.
mkdir -p "$WORK_DIR/src/envunset"
printf '/// Key\npub const Key = env("QD_TEST_UNSET")\n' > "$WORK_DIR/src/envunset/module.qd"
expect_not_contains "env() of an unset variable is no parse warning" "warning" \
                "$QUADDOC" -o "$WORK_DIR/docsenv" "$WORK_DIR/src/envunset"
expect_contains "env() of an unset variable is documented" \
                "<code>Key</code> = <code>env(&quot;QD_TEST_UNSET&quot;)</code>" \
                cat "$WORK_DIR/docsenv/envunset.html"

# A file that does not parse is reported rather than published half-empty.
mkdir -p "$WORK_DIR/src/broken"
printf '/// Broken.\n\npub def ok(x:i64 -- y:i64) {\n\tx\n}\n\npub fn bad(  {\n' \
    > "$WORK_DIR/src/broken/broken.qd"
expect_contains "reports a parse error as a located warning" \
                ": warning: " "$QUADDOC" -o "$WORK_DIR/docs3" "$WORK_DIR/src/broken"
expect_not_contains "-q silences the parse warning" \
                ": warning: " "$QUADDOC" -q -o "$WORK_DIR/docs3" "$WORK_DIR/src/broken"

echo ""
echo "=== quaddoc includes, pages and tags ==="

quaddoc_regressions() {
    local src="$WORK_DIR/docsrc" out="$WORK_DIR/docsout"
    mkdir -p "$src/cyc" "$src/one/util" "$src/two/util" "$src/pkg"
    printf '/// Cycle.\n\nuse cyc.qd\nuse part.qd\n\n/// c\npub fn c() {\n}\n' > "$src/cyc/cyc.qd"
    printf 'use cyc.qd\n\n/// p\npub fn p() {\n}\n' > "$src/cyc/part.qd"
    printf '/// First util.\n\n/// ua\npub fn ua() {\n}\n' > "$src/one/util/util.qd"
    printf '/// Second util.\n\n/// ub\npub fn ub() {\n}\n' > "$src/two/util/util.qd"
    cat > "$src/pkg/pkg.qd" <<'QDEOF'
/// Package docs.
///
/// @example
/// 1 2 +
///     print
/// doccheck: page-context

use helper.qd

/// A kind.
pub enum Kind { A B = 5 }

/// A transform.
pub type Transform = fn(i64 -- i64)

pub struct Foo { x:i64 }
pub struct Bar { x:i64 }

/// Foo length.
pub fn (f:Foo) len( -- n:i64) {
	f <<x
}

/// Bar length.
pub fn (b:Bar) len( -- n:i64) {
	b <<x
}

/// Apply.
/// @param f fn(i64 i64 -- i64) Binary function
/// doccheck: page-setup 1 -> x
pub def apply(f:fn(i64 i64 -- i64) x:i64 -- r:i64) {
	x x f call assist
}
QDEOF
    printf '/// Helper file.\n\n/// assist\npub def assist(x:i64 -- y:i64) {\n\tx\n}\n' > "$src/pkg/helper.qd"

    expect_rc "an include cycle does not crash" 0 timeout 20 "$QUADDOC" -q -o "$out" "$src"
    if [ -f "$out/cyc.html" ] && [ ! -f "$out/part.html" ] && [ ! -f "$out/helper.html" ]; then
        pass "an included file gets no page of its own"
    else
        fail "an included file gets no page of its own" "$(ls "$out" | tr '\n' ' ')"
    fi
    if grep -q 'id="assist"' "$out/pkg.html" 2>/dev/null; then pass "an included file is documented by its includer"; else
        fail "an included file is documented by its includer" "assist missing from pkg.html"; fi
    if [ -f "$out/one.util.util.html" ] && [ -f "$out/two.util.util.html" ]; then
        pass "same-named modules get separate pages"
    else
        fail "same-named modules get separate pages" "$(ls "$out" | tr '\n' ' ')"
    fi
    expect_contains "a bare @example keeps its following lines" "<pre><code>1 2 add"$'\n'"    print</code></pre>" \
                    cat "$out/pkg.html"
    expect_not_contains "a bare @example is not folded into the description" "Package docs. 1 2 add" \
                        cat "$out/pkg.html"
    expect_not_contains "doccheck directives are not published" "doccheck" cat "$out/pkg.html"
    expect_contains "a receiver method's anchor names the receiver" 'id="Foo.len"' cat "$out/pkg.html"
    expect_contains "a same-named method on another receiver has its own anchor" 'id="Bar.len"' \
                    cat "$out/pkg.html"
    expect_contains "a call links to the callee's anchor" 'href="pkg.html#assist"' cat "$out/pkg.html"
    expect_contains "an enum is documented" '<code>B</code> = <code>5</code>' cat "$out/pkg.html"
    expect_contains "a type alias is documented" 'type Transform = fn(i64 -- i64)' cat "$out/pkg.html"
    expect_contains "a tag type with spaces is kept whole" '<dd>Binary function</dd>' cat "$out/pkg.html"

    expect_rc "an output path that cannot be created exits 1" 1 "$QUADDOC" -q -o /dev/null/x "$src"
    expect_not_contains "an output path that cannot be created does not throw" "terminate called" \
                        "$QUADDOC" -q -o /dev/null/x "$src"
    mkdir -p "$WORK_DIR/fulldocs"
    if [ -e /dev/full ]; then
        ln -sf /dev/full "$WORK_DIR/fulldocs/index.html"
        quaddoc_full() { "$QUADDOC" "$@"; }
    else
        # macOS has no /dev/full; a file size limit of 0 makes every write to a file fail
        quaddoc_full() { (trap '' XFSZ; ulimit -f 0; exec "$QUADDOC" "$@"); }
    fi
    expect_rc "a failed write exits 1" 1 quaddoc_full -q -o "$WORK_DIR/fulldocs" "$src"
    expect_contains "a failed write is reported" "write failed" quaddoc_full -q -o "$WORK_DIR/fulldocs" "$src"
}
quaddoc_regressions

echo ""
echo "=== quadrepl ==="

# run_repl <input> [args...]: what quadrepl prints for the input. Every line is compiled
# and linked, two seconds for a short session on an idle machine and many times that beside
# other test runs, so the limit only has to end a hang. A run that times out or crashes
# loses the output it had buffered, so how it ended is added as the last line, and kept in
# REPL_DEATHS for a check that would pass on the output it did get.
REPL_TIMEOUT=60
REPL_DEATHS="$WORK_DIR/repl_deaths"
run_repl() {
    local input="$1" rc=0 how; shift
    printf '%b' "$input" | timeout "$REPL_TIMEOUT" "$QUADREPL" "$@" 2>&1 || rc=$?
    if [ "$rc" -eq 0 ]; then return 0; fi
    how="exit status $rc"
    if [ "$rc" -eq 124 ]; then
        how="timed out after $REPL_TIMEOUT s"
    elif [ "$rc" -gt 128 ]; then
        how="killed by signal $((rc - 128))"
    fi
    printf '\n[quadrepl: %s]\n' "$how"
    printf '%s, input: %s\n' "$how" "$input" >> "$REPL_DEATHS"
}

# The REPL's answer is the last line it writes, but the check keeps the whole
# output to report. It JITs each line, which means compiling and linking against
# librt: when that fails -- a rebuild rewriting the archive underneath the suite
# will do it -- the reason is in the lines above, and reporting only the last
# one reduced every test here to "expected 5, got ''".
repl_last() {
    local name="$1" want="$2"; shift 2
    local all last
    all=$(run_repl "$@")
    last=$(printf '%s' "$all" | tail -1)
    if [ "$last" = "$want" ]; then pass "$name"; else
        fail "$name" "expected $want, got '$last'; full output: $(printf '%s' "$all" | tr '\n' ' ')"; fi
}

repl_last "evaluates piped input" 5 '2 3 +\n'
repl_last "runs instructions from a pipe" hi '"hi" print\n'
repl_last "--print reports the stack" 3 '1 2 +\n' -p

repl() { run_repl "$1"; }

out=$(repl '5\n3\n+\nstack\n')
if echo "$out" | grep -q '^  \[0\] 8$'; then pass "values stay on the stack between lines"; else
    fail "values stay on the stack between lines" "$(echo "$out" | tr '\n' ' ')"; fi

out=$(repl '5 3\nstack\n')
if [ "$(echo "$out" | grep -c '^  \[')" = "2" ]; then pass "one line can leave several values"; else
    fail "one line can leave several values" "$(echo "$out" | tr '\n' ' ')"; fi

out=$(repl '"a" 2.5\nstack\n')
if echo "$out" | grep -q '\[1\] 2.5$'; then pass "floats print without trailing zeros"; else
    fail "floats print without trailing zeros" "$(echo "$out" | tr '\n' ' ')"; fi

out=$(repl '"hello print world" print\n')
if echo "$out" | grep -q 'hello print world'; then pass "a string literal containing 'print' is untouched"; else
    fail "a string literal containing 'print' is untouched" "$(echo "$out" | tr '\n' ' ')"; fi
if echo "$out" | grep -q 'print nl'; then
    fail "no 'nl' is spliced into a string literal" "$(echo "$out" | tr '\n' ' ')"
else
    pass "no 'nl' is spliced into a string literal"; fi

out=$(repl '5 3 +\nreset\nstack\n')
if echo "$out" | grep -q 'Stack is empty'; then pass "reset clears the stack"; else
    fail "reset clears the stack" "$(echo "$out" | tr '\n' ' ')"; fi

out=$(repl '1 2 +\n:quit\n3 4 +\n')
if [ "$(echo "$out" | tail -1)" = "3" ]; then pass ":quit ends the session"; else
    fail ":quit ends the session" "$(echo "$out" | tr '\n' ' ')"; fi

out=$(repl '1 2 3\ndepth\nclear\nstack\n')
if echo "$out" | grep -qx '3' && echo "$out" | grep -q 'Stack is empty'; then pass "depth counts and clear empties the stack"; else
    fail "depth counts and clear empties the stack" "$(echo "$out" | tr '\n' ' ')"; fi

out_dir="$WORK_DIR/replay"; mkdir -p "$out_dir"
(cd "$out_dir" && printf 'use io\n"log.txt" "line\\n" io::append_file!\n1 print\n2 print\n3 print\n' \
    | timeout "$REPL_TIMEOUT" "$QUADREPL" > /dev/null 2>&1) || true
written=$(wc -l < "$out_dir/log.txt" 2>/dev/null || echo 0)
if [ "$written" -eq 1 ]; then pass "a side effect runs once, not once per later line"; else
    fail "a side effect runs once, not once per later line" "wrote $written lines, expected 1"; fi

echo ""
echo "=== quadrepl session locals ==="

out=$(repl '5 -> x\nx print\n')
if [ "$(echo "$out" | tail -1)" = "5" ]; then pass "a local outlives the line that bound it"; else
    fail "a local outlives the line that bound it" "$(echo "$out" | tr '\n' ' ')"; fi

out=$(repl '5 -> x\n99 -> x\nx print\n')
if [ "$(echo "$out" | tail -1)" = "99" ]; then pass "a local can be rebound"; else
    fail "a local can be rebound" "$(echo "$out" | tr '\n' ' ')"; fi

out=$(repl '1 -> a\n2 -> b\na print\nb print\n')
if [ "$(echo "$out" | tr '\n' ' ')" = "1 2 " ]; then pass "several locals coexist"; else
    fail "several locals coexist" "$(echo "$out" | tr '\n' ' ')"; fi

out=$(repl '1 2\n10 -> x\nstack\n')
if [ "$(echo "$out" | grep -c '^  \[')" = "2" ]; then pass "a local is not part of the visible stack"; else
    fail "a local is not part of the visible stack" "$(echo "$out" | tr '\n' ' ')"; fi

out=$(repl '1 2\n10 -> x\nx +\nstack\n')
if echo "$out" | grep -q '^  \[1\] 12$'; then pass "a local can be pushed back and used"; else
    fail "a local can be pushed back and used" "$(echo "$out" | tr '\n' ' ')"; fi

out=$(repl '1 if { 42 -> inner }\ninner print\n')
if echo "$out" | grep -q "Undefined identifier 'inner'"; then pass "a binding inside a block does not leak"; else
    fail "a binding inside a block does not leak" "$(echo "$out" | tr '\n' ' ')"; fi

out=$(repl '5 -> x\nreset\nx print\n')
if echo "$out" | grep -q "Undefined identifier 'x'"; then pass "reset forgets the session's locals"; else
    fail "reset forgets the session's locals" "$(echo "$out" | tr '\n' ' ')"; fi

out=$(repl '1 2\n9 -> x\nclear\nx print\n')
if [ "$(echo "$out" | tail -1)" = "9" ]; then pass "clear empties the stack but keeps locals"; else
    fail "clear empties the stack but keeps locals" "$(echo "$out" | tr '\n' ' ')"; fi

echo ""
echo "=== quadrepl declarations ==="

out=$(repl 'const K = 7\nK print\n')
if [ "$(echo "$out" | tail -1)" = "7" ]; then pass "a const declaration is kept"; else
    fail "a const declaration is kept" "$(echo "$out" | tr '\n' ' ')"; fi

out=$(repl 'struct Point { x:i64 y:i64 }\nPoint { x = 3 y = 4 }\n<<x print\n')
if [ "$(echo "$out" | tail -1)" = "3" ]; then pass "a struct declaration is kept"; else
    fail "a struct declaration is kept" "$(echo "$out" | tr '\n' ' ')"; fi

out=$(repl 'struct Point { x:i64 y:i64 }\nPoint { x = 3 y = 4 } -> p\np <<x print\np <<y print\n')
if [ "$(echo "$out" | tr '\n' ' ' | grep -c '3 4')" = "1" ]; then pass "a struct local keeps its type across lines"; else
    fail "a struct local keeps its type across lines" "$(echo "$out" | tr '\n' ' ')"; fi

out=$(repl 'fn { 3 * } -> t\n5 t call print\n')
if [ "$(echo "$out" | tail -1)" = "15" ]; then pass "a line can start with an anonymous fn { }"; else
    fail "a line can start with an anonymous fn { }" "$(echo "$out" | tr '\n' ' ')"; fi

out=$(repl 'def (x:i64 -- r:i64) { x 3 * } -> t\n5 t call print\n')
if [ "$(echo "$out" | tail -1)" = "15" ]; then pass "a line can start with an anonymous def with a signature"; else
    fail "a line can start with an anonymous def with a signature" "$(echo "$out" | tr '\n' ' ')"; fi

out=$(repl 'struct Point { x:i64 y:i64 }\nfn (p:Point) sum( -- r:i64) { p <<x p <<y + }\nPoint { x = 3 y = 4 } sum print\n')
if [ "$(echo "$out" | tail -1)" = "7" ]; then pass "a method declaration is kept"; else
    fail "a method declaration is kept" "$(echo "$out" | tr '\n' ' ')"; fi

# The braces that keep the REPL reading are the code's own. Each input is followed by a line that
# is only run if the function before it was taken as complete.
repl_last "a // in a string does not hide the closing brace" 7 'fn f() { "http://x" print }\n7 print\n'
repl_last "an escaped backslash ends a string" 7 'fn f() { "\\\\" print }\n7 print\n'
repl_last "a brace in a nested block comment is not counted" 7 '/* a /* b */ { */ fn f() { }\n7 print\n'

echo ""
echo "=== quadrepl :doc ==="

out=$(repl ':doc dup\n')
if echo "$out" | grep -q '( x -- x x )'; then pass ":doc shows a builtin's stack effect"; else
    fail ":doc shows a builtin's stack effect" "$(echo "$out" | tr '\n' ' ')"; fi

out=$(repl ':doc defer\n')
if echo "$out" | grep -q 'keyword'; then pass ":doc describes a keyword"; else
    fail ":doc describes a keyword" "$(echo "$out" | tr '\n' ' ')"; fi

out=$(repl ':doc math::sqrt\n')
if echo "$out" | grep -q 'pub fn sqrt'; then pass ":doc reads a stdlib signature"; else
    fail ":doc reads a stdlib signature" "$(echo "$out" | tr '\n' ' ')"; fi

out=$(repl ':doc trim\n')
if echo "$out" | grep -q 'strings::trim_left'; then pass ":doc searches when there is no exact match"; else
    fail ":doc searches when there is no exact match" "$(echo "$out" | tr '\n' ' ')"; fi

out=$(repl 'def double(x:i64 -- y:i64) { x x + }\n:doc double\n')
if echo "$out" | grep -q 'this session'; then pass ":doc finds a function defined in the session"; else
    fail ":doc finds a function defined in the session" "$(echo "$out" | tr '\n' ' ')"; fi

echo ""
echo "=== quadrepl standard library ==="

out=$(repl 'use math\n2.0 math::sqrt dump\n')
if echo "$out" | grep -q '1.41421'; then pass "a stdlib module links and runs"; else
    fail "a stdlib module links and runs" "$(echo "$out" | tr '\n' ' ')"; fi

out=$(repl 'use strings\n"  padded  " strings::trim print\n')
if echo "$out" | grep -q '^padded$'; then pass "a second stdlib module links and runs"; else
    fail "a second stdlib module links and runs" "$(echo "$out" | tr '\n' ' ')"; fi

echo ""
echo "=== quadrepl errors and definitions ==="

quadrepl_regressions() {
    local out
    out=$(repl '1 2\n0 -> z 1 z /\n7\nstack\n' || true)
    if echo "$out" | grep -q 'Division by zero' && [ "$(echo "$out" | tail -1)" = "1 2 7" ]; then
        pass "a runtime error is reported and the session goes on"
    else
        fail "a runtime error is reported and the session goes on" "$(echo "$out" | tr '\n' ' ')"
    fi

    out=$(repl 'def d(a:i64 b:i64 -- c:i64) { a b / }\n1 2\n1 0 d\n7\nstack\n' || true)
    if echo "$out" | grep -q 'Division by zero' && [ "$(echo "$out" | tail -1)" = "1 2 7" ]; then
        pass "a runtime error in a typed function is recovered"
    else
        fail "a runtime error in a typed function is recovered" "$(echo "$out" | tr '\n' ' ')"
    fi

    out=$(repl 'use strconv\n"zz" 10 strconv::parse_int!\n5\nstack\n' || true)
    if echo "$out" | grep -q 'not a number' && [ "$(echo "$out" | tail -1)" = "5" ]; then
        pass "an aborting fallible call is recovered"
    else
        fail "an aborting fallible call is recovered" "$(echo "$out" | tr '\n' ' ')"
    fi

    out=$(repl '"a" 5 -> x\n0 -> z "b" 1 z /\nx print\nstack\n' || true)
    if [ "$(echo "$out" | tail -1)" = "a" ] && echo "$out" | grep -q '^5$'; then
        pass "a failed line leaves the stack and locals as they were"
    else
        fail "a failed line leaves the stack and locals as they were" "$(echo "$out" | tr '\n' ' ')"
    fi

    out=$(repl 'fn g( -- y:i64) { "a" }\n1 2 +\n' || true)
    if ! echo "$out" | grep -q 'Function defined' && [ "$(echo "$out" | tail -1)" = "3" ]; then
        pass "an ill-typed definition is rejected and does not poison later lines"
    else
        fail "an ill-typed definition is rejected and does not poison later lines" "$(echo "$out" | tr '\n' ' ')"
    fi

    out=$(repl 'fn h() { nosuch }\n1 2 +\n' || true)
    if echo "$out" | grep -q "Undefined identifier 'nosuch'" && [ "$(echo "$out" | tail -1)" = "3" ]; then
        pass "a definition naming something undefined is rejected"
    else
        fail "a definition naming something undefined is rejected" "$(echo "$out" | tr '\n' ' ')"
    fi

    out=$(repl 'def f(x:i64 -- y:i64) { x x + }\ndef f(x:i64 -- y:i64) { x }\n5 f print\n' || true)
    if echo "$out" | grep -q 'Function redefined' && [ "$(echo "$out" | tail -1)" = "5" ]; then
        pass "redefining a function replaces it"
    else
        fail "redefining a function replaces it" "$(echo "$out" | tr '\n' ' ')"
    fi

    # Of f and g, only the redefined f is warned about again, and no later line repeats any
    out=$(repl 'def f(a:i64 -- y:i64) {\n1 -> q 2\n}\ndef g(b:i64 -- y:i64) { 3 }\n1 2 +\n3 +\ndef f(c:i64 -- y:i64) { 4 }\n5 f\n' || true)
    if [ "$(echo "$out" | grep -o "Unused .*'" | tr '\n' ' ')" = \
            "Unused parameter 'a' Unused local variable 'q' Unused parameter 'b' Unused parameter 'c' " ]; then
        pass "a definition's warnings are reported once, when it is defined"
    else
        fail "a definition's warnings are reported once, when it is defined" "$(echo "$out" | tr '\n' ' ')"
    fi

    out=$(repl 'const K = 7\nconst K = 8\nK print\n' || true)
    if [ "$(echo "$out" | tail -1)" = "8" ]; then pass "redefining a constant replaces it"; else
        fail "redefining a constant replaces it" "$(echo "$out" | tr '\n' ' ')"; fi

    out=$(repl 'def f(x:i64 -- y:i64) { x x + }\ndef g(x:i64 -- y:i64) { x f }\ndef f(x:str -- y:str) { x }\n3 g print\n' || true)
    if [ "$(echo "$out" | tail -1)" = "6" ]; then pass "a redefinition that breaks a caller is rejected"; else
        fail "a redefinition that breaks a caller is rejected" "$(echo "$out" | tr '\n' ' ')"; fi

    printf 'def sq(x:i64 -- y:i64) {\n\tx x *\n}\n4 sq\n' > "$WORK_DIR/session.qd"
    out=$(repl ":load $WORK_DIR/session.qd\n" || true)
    if [ "$(echo "$out" | tail -1)" = "16" ]; then pass ":load reads a multi-line definition"; else
        fail ":load reads a multi-line definition" "$(echo "$out" | tr '\n' ' ')"; fi

    out=$(repl "def cube(x:i64 -- y:i64) {\n\tx x x * *\n}\n:save $WORK_DIR/saved.qd\n" || true)
    out=$(repl ":load $WORK_DIR/saved.qd\n2 cube print\n" || true)
    if [ "$(echo "$out" | tail -1)" = "8" ]; then pass ":load reads back what :save wrote"; else
        fail ":load reads back what :save wrote" "$(echo "$out" | tr '\n' ' ')"; fi

    out=$(repl 'def doubled(x:i64 -- y:i64) { x x + }\n:doc double\n' || true)
    if echo "$out" | grep -q 'No exact match' && ! echo "$out" | grep -q '(this session)'; then
        pass ":doc does not count a substring of a session name as exact"
    else
        fail ":doc does not count a substring of a session name as exact" "$(echo "$out" | tr '\n' ' ')"
    fi

    out=$(repl '1 2\nfn f() {\n' || true)
    if echo "$out" | grep -q 'unterminated input' && ! echo "$out" | grep -q 'Function declarations not allowed'; then
        pass "input left open at EOF is reported, not compiled"
    else
        fail "input left open at EOF is reported, not compiled" "$(echo "$out" | tr '\n' ' ')"
    fi
}
quadrepl_regressions

if [ ! -s "$REPL_DEATHS" ]; then pass "every quadrepl session above exited cleanly"; else
    fail "every quadrepl session above exited cleanly" "$(tr '\n' ' ' < "$REPL_DEATHS")"; fi

echo ""
echo "=== quadfmt stdin ==="

printf 'fn  main( ) {\n1 if {\n2 print nl\n}\n}\n' > "$WORK_DIR/fmt.qd"

if diff -q <("$QUADFMT" "$WORK_DIR/fmt.qd") <("$QUADFMT" - < "$WORK_DIR/fmt.qd") > /dev/null 2>&1; then
    pass "stdin and file produce identical output"
else
    fail "stdin and file produce identical output" "outputs differ"
fi

expect_rc "stdin formatting exits 0" 0 sh -c "'$QUADFMT' - < '$WORK_DIR/fmt.qd'"

# env() of an unset variable is an error to compile, not to format
printf 'const A=env("QUADFMT_TEST_UNSET")\n\nfn main() {\n\tA "b" strings::concat print\n}\n' > "$WORK_DIR/env.qd"
out=$("$QUADFMT" --uses "$WORK_DIR/env.qd" 2>&1 || true)
if [[ "$out" == *'use strings'* && "$out" == *'const A = env("QUADFMT_TEST_UNSET")'* ]]; then
    pass "--uses formats env() of an unset variable"; else
    fail "--uses formats env() of an unset variable" "got '$out'"; fi
out=$("$QUADC" "$WORK_DIR/env.qd" -o "$WORK_DIR/env" 2>&1 || true)
if [[ "$out" == *"'QUADFMT_TEST_UNSET' is not set and no default"* ]]; then
    pass "quadc reports env() of an unset variable"; else
    fail "quadc reports env() of an unset variable" "got '$out'"; fi

# quadlint lints such a file, and reads the calls in a sibling that has one
mkdir -p "$WORK_DIR/lintenv"
printf 'const A = env("QD_TEST_UNSET")\n\nfn unused() {\n}\n\nfn helper() {\n}\n' > "$WORK_DIR/lintenv/a.qd"
printf 'const B = env("QD_TEST_UNSET")\n\nfn main() {\n\thelper\n}\n' > "$WORK_DIR/lintenv/b.qd"
out=$("$QUADLINT" "$WORK_DIR/lintenv/a.qd" 2>&1 || true)
if [[ "$out" == *"'unused'"* && "$out" != *"QD_TEST_UNSET"* && "$out" != *"'helper'"* ]]; then
    pass "quadlint lints a file with env() of an unset variable"; else
    fail "quadlint lints a file with env() of an unset variable" "got '$out'"; fi

# An editor replaces its buffer with our stdout, so unparseable input must come
# back unchanged rather than as nothing.
out=$(printf 'fn main() { @@@ }\n' | "$QUADFMT" - 2>/dev/null || true)
if [ "$out" = "fn main() { @@@ }" ]; then pass "unparseable stdin is echoed back unchanged"; else
    fail "unparseable stdin is echoed back unchanged" "got '$out'"; fi

expect_rc "unparseable stdin exits 1" 1 sh -c "printf 'fn main() { @@@ }\n' | '$QUADFMT' -"

# --migrate renames builtins that changed name, and leaves a module's own function alone
printf 'fn main() {\n\t42 printv\n\t1 dbg::printv\n}\n' > "$WORK_DIR/migrate.qd"
expect_contains     "migrate renames printv to dump"   "42 dump"     "$QUADFMT" --migrate "$WORK_DIR/migrate.qd"
expect_contains     "migrate leaves dbg::printv"       "dbg::printv" "$QUADFMT" --migrate "$WORK_DIR/migrate.qd"

# The operators' word forms become symbols, but a local or a field of the same name stays, and the
# shifts bring in the bits module. Code already written for today's language is left as it is.
printf 'fn main() {\n\t1 2 add 3 mul 1 4 shl -> eq\n\teq 5 gt p <<add drop2\n}\n' > "$WORK_DIR/ops.qd"
expect_contains     "migrate writes add as +"           "1 2 + 3 * 1 4 bits::shl -> eq" "$QUADFMT" --migrate "$WORK_DIR/ops.qd"
expect_contains     "migrate keeps a local named eq"    "eq 5 > p <<add" "$QUADFMT" --migrate "$WORK_DIR/ops.qd"
expect_contains     "migrate adds use bits"             "use bits"    "$QUADFMT" --migrate "$WORK_DIR/ops.qd"
printf 'use strings\n\nfn main() {\n\t"abc" strings::len print nl\n}\n' > "$WORK_DIR/slen.qd"
expect_contains     "migrate writes strings::len as len" '"abc" len print' "$QUADFMT" --migrate "$WORK_DIR/slen.qd"
printf 'use sort\n\nfn main() {\n\t[2 1] -> a\n\ta sort::ints\n\ta sort::strings_desc\n\ta sort::min print nl\n\ta math::min\n}\n' > "$WORK_DIR/sorts.qd"
expect_contains     "migrate writes sort::ints as asc"  "a sort::asc" "$QUADFMT" --migrate "$WORK_DIR/sorts.qd"
expect_contains     "migrate writes strings_desc as desc" "a sort::desc" "$QUADFMT" --migrate "$WORK_DIR/sorts.qd"
expect_contains     "migrate writes sort::min as smallest" "a sort::smallest print" "$QUADFMT" --migrate "$WORK_DIR/sorts.qd"
expect_contains     "migrate leaves math::min"          "a math::min" "$QUADFMT" --migrate "$WORK_DIR/sorts.qd"
printf 'struct Node<T> {\n\tv: i64 = 3\n\tnext: *Node<T> = null\n}\n\nfn main() {\n\t2 3 * print nl\n}\n' > "$WORK_DIR/nullable.qd"
expect_contains     "migrate writes a *T field as ?T"   "next: ?Node<T> = null" "$QUADFMT" --migrate "$WORK_DIR/nullable.qd"
expect_contains     "migrate leaves a multiplication"   "2 3 * print" "$QUADFMT" --migrate "$WORK_DIR/nullable.qd"
printf 'fn sq(x:i64 -- r:i64) {\n\tdup *\n}\n' > "$WORK_DIR/current.qd"
expect_contains     "migrate leaves a stack fn alone"   "fn sq(x:i64" "$QUADFMT" --migrate "$WORK_DIR/current.qd"
printf 'fn sq(x:i64 -- r:i64) {\n\tx x *\n}\n' > "$WORK_DIR/old.qd"
expect_contains     "migrate makes a binding fn def"    "def sq(x:i64" "$QUADFMT" --migrate "$WORK_DIR/old.qd"

echo ""
echo "=== quadc output naming ==="

mkdir -p "$WORK_DIR/nameA" "$WORK_DIR/nameB"
printf 'fn main() { "A" print nl }\n' > "$WORK_DIR/nameA/alpha.qd"
printf 'fn main() { "B" print nl }\n' > "$WORK_DIR/nameB/beta.qd"

# The default used to be a hardcoded "main" -- the entry function's name -- so
# two sources in one directory silently overwrote each other's binary.
(cd "$WORK_DIR/nameA" && "$QUADC" alpha.qd > /dev/null 2>&1) || true
(cd "$WORK_DIR/nameB" && "$QUADC" beta.qd  > /dev/null 2>&1) || true

if [ -x "$WORK_DIR/nameA/alpha" ]; then pass "quadc names the binary after the source"; else
    fail "quadc names the binary after the source" "expected alpha, got: $(ls "$WORK_DIR/nameA")"; fi
if [ ! -e "$WORK_DIR/nameA/main" ]; then pass "quadc no longer produces 'main'"; else
    fail "quadc no longer produces 'main'" "'main' was created"; fi
if [ -x "$WORK_DIR/nameB/beta" ]; then pass "a second source gets its own name"; else
    fail "a second source gets its own name" "expected beta, got: $(ls "$WORK_DIR/nameB")"; fi

(cd "$WORK_DIR/nameA" && "$QUADC" alpha.qd -o chosen > /dev/null 2>&1) || true
if [ -x "$WORK_DIR/nameA/chosen" ]; then pass "-o still overrides the default"; else
    fail "-o still overrides the default" "no 'chosen' produced"; fi

echo ""
echo "=== quad dispatcher ==="

QUAD="${QUAD:-$PROJECT_ROOT/$BUILD_DIR/cmd/quad/quad}"
mkdir -p "$WORK_DIR/quadcli"
mkdir -p "$WORK_DIR/quadargs"
printf 'use os\n\nfn main() {\n\tos::args -> a\n\ta len print nl\n}\n' > "$WORK_DIR/quadargs/args.qd"
printf 'fn  main( ) {\n1 print nl\n}\n' > "$WORK_DIR/quadcli/other.qd"
cp "$WORK_DIR/quadcli/other.qd" "$WORK_DIR/quadcli/other.orig"

out=$(cd "$WORK_DIR/quadcli" && printf 'fn  main( ) {\n2 print nl\n}\n' | "$QUAD" fmt - 2>&1 || true)
if [ "$out" = "$(printf 'fn main() {\n\t2 print nl\n}')" ]; then pass "quad fmt - formats stdin to stdout"; else
    fail "quad fmt - formats stdin to stdout" "got '$(echo "$out" | head -3 | tr '\n' '|')'"; fi
if cmp -s "$WORK_DIR/quadcli/other.qd" "$WORK_DIR/quadcli/other.orig"; then
    pass "quad fmt - leaves files in the directory alone"; else
    fail "quad fmt - leaves files in the directory alone" "other.qd was rewritten"; fi

out=$(cd "$WORK_DIR/quadargs" && "$QUAD" args.qd one two 2>&1 || true)
if [ "$out" = "2" ]; then pass "quad file.qd passes its arguments to the program"; else
    fail "quad file.qd passes its arguments to the program" "got '$out'"; fi

out=$(cd "$WORK_DIR/quadargs" && "$QUAD" run args.qd -- --no-color 2>&1 || true)
if [ "$out" = "1" ]; then pass "--no-color after -- reaches the program"; else
    fail "--no-color after -- reaches the program" "got '$out'"; fi

mkdir -p "$WORK_DIR/quadbuild"
printf 'fn main() {\n\t7 print nl\n}\n' > "$WORK_DIR/quadbuild/main.qd"
expect_rc "quad build with only a flag discovers main.qd" 0 \
    sh -c "cd '$WORK_DIR/quadbuild' && '$QUAD' build --verbose < /dev/null"
if [ -x "$WORK_DIR/quadbuild/main" ]; then pass "quad build --verbose builds main"; else
    fail "quad build --verbose builds main" "no binary produced"; fi
rm -f "$WORK_DIR/quadbuild/main"
expect_rc "quad build -o takes its value" 0 sh -c "cd '$WORK_DIR/quadbuild' && '$QUAD' build -o prog < /dev/null"
if [ -x "$WORK_DIR/quadbuild/prog" ]; then pass "quad build -o prog names the binary"; else
    fail "quad build -o prog names the binary" "no prog produced"; fi

mkdir -p "$WORK_DIR/quadtest"
printf 'test "one" {\n\t1 1 testing::assert_eq\n}\n' > "$WORK_DIR/quadtest/one_test.qd"
printf 'use testing\n\n' | cat - "$WORK_DIR/quadtest/one_test.qd" > "$WORK_DIR/quadtest/t" && mv "$WORK_DIR/quadtest/t" "$WORK_DIR/quadtest/one_test.qd"
expect_rc "quad test -s <size> discovers test files" 0 sh -c "cd '$WORK_DIR/quadtest' && '$QUAD' test -s 4096 < /dev/null"

# An unreadable directory used to end the walk, silently dropping the test files not yet
# visited. Directory order is up to the filesystem, so several of each are mixed.
for i in 1 2 3 4; do
    mkdir -p "$WORK_DIR/quadwalk/open$i" "$WORK_DIR/quadwalk/locked$i"
    printf 'use testing\n\ntest "walk%s" {\n\t1 1 testing::assert_eq\n}\n' "$i" > "$WORK_DIR/quadwalk/open$i/w${i}_test.qd"
done
mkdir -p "$WORK_DIR/quadwalk/build"
printf 'use testing\n\ntest "skipped" {\n\t1 1 testing::assert_eq\n}\n' > "$WORK_DIR/quadwalk/build/skipped_test.qd"
# Root reads a directory whatever its mode, and the CI containers run as root, so there the
# walk runs as an unprivileged user. python3 because su and setpriv differ between the images.
walk_as() { "$@"; }
if [ "$(id -u)" = 0 ]; then
    walk_as() {
        HOME="$WORK_DIR/quadwalk_home" XDG_CACHE_HOME="$WORK_DIR/quadwalk_home" TMPDIR="$WORK_DIR/quadwalk_home" \
            python3 -c 'import os, sys
os.setgroups([])
os.setgid(65534)
os.setuid(65534)
os.execvp(sys.argv[1], sys.argv[1:])' "$@"
    }
    mkdir "$WORK_DIR/quadwalk_home"
    chown 65534:65534 "$WORK_DIR/quadwalk_home"
    chmod 711 "$WORK_DIR"
    chmod -R a+rX "$WORK_DIR/quadwalk"
fi
chmod 000 "$WORK_DIR"/quadwalk/locked*
walk_skip=""
if ! walk_as ls "$WORK_DIR/quadwalk/open1" > /dev/null 2>&1 || ! walk_as test -x "$QUAD"; then
    walk_skip="an unprivileged user cannot run quad here"
    walk_as() { "$@"; }
elif walk_as ls "$WORK_DIR/quadwalk/locked1" > /dev/null 2>&1; then
    walk_skip="chmod 000 does not make a directory unreadable here"
fi
rc=0
out=$(cd "$WORK_DIR/quadwalk" && walk_as "$QUAD" test ./... 2>&1 < /dev/null) || rc=$?
chmod 755 "$WORK_DIR"/quadwalk/locked*
walked=$(echo "$out" | grep -o 'walk[1-4]' | sort -u | wc -l | tr -d ' ')
if [ "$rc" = "0" ] && [ "$walked" = "4" ]; then
    if [ -n "$walk_skip" ]; then skip "quad test ./... walks past unreadable directories" "$walk_skip"; else
        pass "quad test ./... walks past unreadable directories"; fi
else
    fail "quad test ./... walks past unreadable directories" "rc=$rc, ran $walked of 4: $(echo "$out" | head -5)"; fi
if echo "$out" | grep -q 'skipped'; then
    fail "quad test ./... does not enter build/" "$(echo "$out" | grep skipped | head -1)"; else
    pass "quad test ./... does not enter build/"; fi

mkdir -p "$WORK_DIR/quadclean"
printf 'fn main() {\n\t1 print nl\n}\n' > "$WORK_DIR/quadclean/app.qd"
printf 'notes\n' > "$WORK_DIR/quadclean/README"
printf '// notes\n' > "$WORK_DIR/quadclean/notes.qd"
printf 'keep me\n' > "$WORK_DIR/quadclean/notes"
printf '.global _start\n' > "$WORK_DIR/quadclean/boot.s"
printf '.global _start\n' > "$WORK_DIR/quadclean/app.s"
(cd "$WORK_DIR/quadclean" && "$QUADC" app.qd > /dev/null 2>&1) || true
printf 'fn _start() {\n\tloop { }\n}\n' > "$WORK_DIR/quadclean/kernel.qd"
(cd "$WORK_DIR/quadclean" && "$QUADC" --freestanding kernel.qd -o kernel.o > /dev/null 2>&1) || true
# What was never built is not there afterwards either, which must not count as removed
clean_app=missing; clean_obj=missing
if [ -e "$WORK_DIR/quadclean/app" ]; then clean_app=built; fi
if [ -e "$WORK_DIR/quadclean/kernel.o" ]; then clean_obj=built; fi
if [ "$clean_app" = built ] && [ "$clean_obj" = built ]; then
    pass "quadc builds what quad clean is to remove"; else
    fail "quadc builds what quad clean is to remove" "$(ls "$WORK_DIR/quadclean" | tr '\n' ' ')"; fi
(cd "$WORK_DIR/quadclean" && "$QUAD" clean > /dev/null 2>&1) || true
if [ "$clean_app" = built ] && [ ! -e "$WORK_DIR/quadclean/app" ]; then
    pass "quad clean removes a built executable"; else
    fail "quad clean removes a built executable" "app was $clean_app before, and is it there now: $([ -e "$WORK_DIR/quadclean/app" ] && echo yes || echo no)"; fi
if [ "$clean_obj" = built ] && [ ! -e "$WORK_DIR/quadclean/kernel.o" ]; then
    pass "quad clean removes a built object file"; else
    fail "quad clean removes a built object file" "kernel.o was $clean_obj before, and is it there now: $([ -e "$WORK_DIR/quadclean/kernel.o" ] && echo yes || echo no)"; fi
if [ -e "$WORK_DIR/quadclean/notes" ] && [ -e "$WORK_DIR/quadclean/boot.s" ] && [ -e "$WORK_DIR/quadclean/app.s" ]; then
    pass "quad clean leaves files it did not build"; else
    fail "quad clean leaves files it did not build" "$(ls "$WORK_DIR/quadclean" | tr '\n' ' ')"; fi

printf '#!/bin/sh\nkill -TERM $$\n' > "$WORK_DIR/quadcli/quadlint"
chmod +x "$WORK_DIR/quadcli/quadlint"
cp "$QUAD" "$WORK_DIR/quadcli/quad"
rc=0
out=$(cd "$WORK_DIR/quadcli" && ./quad lint x.qd 2>&1) || rc=$?
if [ "$rc" = "143" ] && echo "$out" | grep -q "signal 15"; then pass "a tool killed by a signal is reported as such"; else
    fail "a tool killed by a signal is reported as such" "rc=$rc: $out"; fi

echo ""
echo "=== io::readline end-of-input (needs controlled stdin) ==="

# Lives here rather than in the qd suite because that suite inherits stdin: a
# readline test there would block on a terminal. Running out of input is how a
# read loop ends, so it must not set the error state -- it used to, and because
# Quadrate cannot clear that state a *successful* drain reported failure to its
# caller. examples/wc/wc.qd carried a comment about hand-rolling around it.
mkdir -p "$WORK_DIR/rl"
cat > "$WORK_DIR/rl/readline.qd" <<'ENDQD'
use io

fn count_lines( -- n:i64)! {
	0 -> n
	loop {
		io::readline switch {
			Ok { -> more -> line more 0 == if { line drop break } line drop n 1 + -> n }
			_ { drop drop "READ-FAILURE" print nl break }
		}
	}
	n
}

fn main() {
	count_lines switch {
		Ok { -> n "counted=" print n print nl }
		_ { drop "caller-saw-failure" print nl }
	}
	"errcode=" print err -> code drop code print nl
}
ENDQD

if "$QUADC" "$WORK_DIR/rl/readline.qd" -o "$WORK_DIR/rl/readline" > /dev/null 2>&1; then
    out=$(printf 'a\nb\nc\n' | "$WORK_DIR/rl/readline" 2>&1)
    if echo "$out" | grep -q "counted=3"; then pass "a full drain reports success"; else
        fail "a full drain reports success" "$(echo "$out" | tr '\n' ' ')"; fi
    if echo "$out" | grep -q "errcode=0"; then pass "end of input leaves no error state"; else
        fail "end of input leaves no error state" "$(echo "$out" | tr '\n' ' ')"; fi
    if echo "$out" | grep -q "caller-saw-failure"; then
        fail "caller must not see a failure" "$(echo "$out" | tr '\n' ' ')"
    else pass "the caller is not told it failed"; fi

    out_empty=$(printf '' | "$WORK_DIR/rl/readline" 2>&1)
    if echo "$out_empty" | grep -q "counted=0"; then pass "empty stdin counts zero lines"; else
        fail "empty stdin counts zero lines" "$(echo "$out_empty" | tr '\n' ' ')"; fi
    if echo "$out_empty" | grep -q "errcode=0"; then pass "empty stdin leaves no error state"; else
        fail "empty stdin leaves no error state" "$(echo "$out_empty" | tr '\n' ' ')"; fi
else
    fail "readline test program compiles" "compilation failed"
fi

echo ""
echo "=== shared CLI surface ==="

for spec in "quaddoc:$QUADDOC" "quadrepl:$QUADREPL"; do
    name="${spec%%:*}"; bin="${spec#*:}"
    expect_rc       "$name --help exits 0"        0 "$bin" --help
    expect_contains "$name --help names the tool" "$name" "$bin" --help
    expect_rc       "$name --version exits 0"     0 "$bin" --version
    expect_contains "$name --version reports it"  "$name" "$bin" --version
    expect_rc       "$name rejects unknown options" 1 "$bin" --definitely-not-a-flag
done

echo ""
echo "=== hostile input ==="

# Everything below is a regression for a crash, a wedge or a wrong exit code
# found by fuzzing the tools with the arguments and files a user never types on
# purpose but a script, an editor or a stray glob eventually will.

# A path longer than NAME_MAX reached the throwing std::filesystem overloads
# (is_directory / recursive_directory_iterator) and aborted with an uncaught
# filesystem_error -- no diagnostic, just SIGABRT and a core dump.
LONG_NAME=$(printf 'A%.0s' $(seq 1 100000))
for spec in "quadc:$QUADC" "quadfmt:$QUADFMT" "quadlint:$QUADLINT"; do
    name="${spec%%:*}"; bin="${spec#*:}"
    err=$("$bin" "$LONG_NAME" 2>&1 >/dev/null || true)
    rc=0; "$bin" "$LONG_NAME" >/dev/null 2>&1 || rc=$?
    if [ "$rc" -lt 128 ]; then pass "$name survives an over-long path"; else
        fail "$name survives an over-long path" "exit $rc"; fi
    if echo "$err" | grep -q "terminate called"; then
        fail "$name does not abort on an over-long path" "$(echo "$err" | head -1)"
    else pass "$name does not abort on an over-long path"; fi
done

# A directory tree holding something unreadable made the plain recursive
# iterator throw mid-walk. The tools must skip what they may not read.
mkdir -p "$WORK_DIR/hostile/readable" "$WORK_DIR/hostile/locked"
echo 'fn main() { 1 drop }' > "$WORK_DIR/hostile/readable/ok.qd"
echo 'fn other() { }' > "$WORK_DIR/hostile/locked/hidden.qd"
chmod 000 "$WORK_DIR/hostile/locked" 2>/dev/null || true
for spec in "quadfmt:$QUADFMT" "quadlint:$QUADLINT"; do
    name="${spec%%:*}"; bin="${spec#*:}"
    err=$("$bin" "$WORK_DIR/hostile" 2>&1 >/dev/null || true)
    rc=0; "$bin" "$WORK_DIR/hostile" >/dev/null 2>&1 || rc=$?
    if [ "$rc" -lt 128 ]; then pass "$name walks past an unreadable directory"; else
        fail "$name walks past an unreadable directory" "exit $rc"; fi
    if echo "$err" | grep -q "terminate called"; then
        fail "$name does not abort on an unreadable directory" "$(echo "$err" | head -1)"
    else pass "$name does not abort on an unreadable directory"; fi
done
chmod 755 "$WORK_DIR/hostile/locked" 2>/dev/null || true

# readFile() streamed a character device forever: `quadfmt /dev/zero` never
# returned. Only regular files are read now.
if [ -c /dev/zero ]; then
    for spec in "quadfmt:$QUADFMT" "quadlint:$QUADLINT"; do
        name="${spec%%:*}"; bin="${spec#*:}"
        if timeout 20 "$bin" /dev/zero >/dev/null 2>&1; rc=$?; [ "${rc:-0}" -ne 124 ]; then
            pass "$name does not hang on a character device"
        else
            fail "$name does not hang on a character device" "timed out"
        fi
    done
fi

# A directory passed where a file belongs must be reported, not read.
for spec in "quadfmt:$QUADFMT"; do
    name="${spec%%:*}"; bin="${spec#*:}"
    rc=0; "$bin" "$WORK_DIR/hostile/readable/" >/dev/null 2>&1 || rc=$?
    if [ "$rc" -lt 128 ]; then pass "$name handles a directory argument"; else
        fail "$name handles a directory argument" "exit $rc"; fi
done

# A file the scanner cannot read used to parse as a clean empty program, so
# quadlint printed "error: Invalid UTF-8" and still exited 0 -- a CI check over
# a binary file passed silently.
printf 'fn main() { 1 drop }\n\xff\xfe not utf8\n' > "$WORK_DIR/badutf8.qd"
for spec in "quadc:$QUADC" "quadfmt:$QUADFMT" "quadlint:$QUADLINT"; do
    name="${spec%%:*}"; bin="${spec#*:}"
    rc=0; "$bin" "$WORK_DIR/badutf8.qd" >/dev/null 2>&1 || rc=$?
    if [ "$rc" -eq 1 ]; then pass "$name exits 1 on invalid UTF-8"; else
        fail "$name exits 1 on invalid UTF-8" "exit $rc"; fi
done

# Reporting a diagnostic recomputed line/column by scanning the file from byte
# zero, so a file that is nothing but errors cost O(n^2) to reject: 20k stray
# braces took about nine seconds. The precomputed source maps make it linear.
printf '}%.0s' $(seq 1 20000) > "$WORK_DIR/allerrors.qd"
for spec in "quadfmt:$QUADFMT" "quadlint:$QUADLINT"; do
    name="${spec%%:*}"; bin="${spec#*:}"
    if timeout 20 "$bin" "$WORK_DIR/allerrors.qd" >/dev/null 2>&1; rc=$?; [ "${rc:-0}" -ne 124 ]; then
        pass "$name reports a file of pure errors promptly"
    else
        fail "$name reports a file of pure errors promptly" "timed out (quadratic diagnostics?)"
    fi
done

# Deep nesting must not run the parser out of stack.
{ printf 'fn main() {'; printf '{%.0s' $(seq 1 50000); printf '}%.0s' $(seq 1 50000); printf '}\n'; } \
    > "$WORK_DIR/deep.qd"
rc=0; timeout 60 "$QUADFMT" "$WORK_DIR/deep.qd" >/dev/null 2>&1 || rc=$?
if [ "$rc" -lt 128 ]; then pass "quadfmt survives 50k levels of nesting"; else
    fail "quadfmt survives 50k levels of nesting" "exit $rc"; fi

# Arguments made of invisible or control characters must be reported like any
# other missing file, never crash and never be executed by a shell.
for payload in "$(printf '\xe2\x80\x8b')" "$(printf '\xef\xbb\xbf')" "$(printf '\033[2J')" "-" "--" "; touch $WORK_DIR/pwned; #"; do
    rc=0; "$QUADLINT" "$payload" >/dev/null 2>&1 || rc=$?
    if [ "$rc" -lt 128 ]; then pass "quadlint survives an invisible/control argument"; else
        fail "quadlint survives an invisible/control argument" "exit $rc"; fi
done
if [ -e "$WORK_DIR/pwned" ]; then
    fail "arguments are not run through a shell" "a shell metacharacter argument created a file"
else
    pass "arguments are not run through a shell"
fi

# An output path that cannot be written must say which path and name the tool,
# rather than printing a bare strerror line with no context.
err=$("$QUADC" -o /dev/null/nope "$WORK_DIR/hostile/readable/ok.qd" 2>&1 || true)
if echo "$err" | grep -q "quadc: cannot write output '/dev/null/nope'"; then
    pass "quadc names the file it could not open"
else
    fail "quadc names the file it could not open" "$(echo "$err" | head -1)"
fi

# quadrepl reports its stack with agreeing grammar.
out=$(printf '42\nstack\n' | "$QUADREPL" 2>&1 || true)
if echo "$out" | grep -q "Stack (1 item)"; then pass "quadrepl says '1 item', not '1 items'"; else
    fail "quadrepl says '1 item', not '1 items'" "$(echo "$out" | grep -i item | head -1)"; fi
out=$(printf '1 2\nstack\n' | "$QUADREPL" 2>&1 || true)
if echo "$out" | grep -q "Stack (2 items)"; then pass "quadrepl still pluralises above one"; else
    fail "quadrepl still pluralises above one" "$(echo "$out" | grep -i item | head -1)"; fi

# --default-float d128 reads the named file's floats as d128 -- and only that file's: an
# imported module is written for f64, and math::sqrt still takes and gives one. In a
# directory of its own, as `use math` would find a math.qd beside it first.
mkdir -p "$WORK_DIR/floats"
cat > "$WORK_DIR/floats/floats.qd" <<'QD'
use math

fn main() {
	"sum " print 0.1 0.2 + 0.3 == print nl
	"half " print 7 2.0 / print nl
	"root " print 2.0 cast<f64> math::sqrt print nl
}
QD
expect_contains "quadc --default-float d128 reads 0.1 as decimal" "sum 1" \
    "$QUADC" --default-float d128 -r "$WORK_DIR/floats/floats.qd"
expect_contains "and widens an integer where it meets one" "half 3.5" \
    "$QUADC" --default-float d128 -r "$WORK_DIR/floats/floats.qd"
expect_contains "and leaves an imported module's f64 alone" "root 1.41421" \
    "$QUADC" --default-float d128 -r "$WORK_DIR/floats/floats.qd"
expect_contains "by default 0.1 0.2 + is binary, and not 0.3" "sum 0" "$QUADC" -r "$WORK_DIR/floats/floats.qd"
expect_rc "--default-float refuses another type" 1 "$QUADC" --default-float f32 "$WORK_DIR/floats/floats.qd"

echo ""
echo "=== tools/check_docs.py ==="

if output=$(python3 "$PROJECT_ROOT/tests/check_docs_test.py" "$PROJECT_ROOT/dist/bin/quad" 2>&1); then
    pass "documented results are read and compared"
else
    fail "check_docs_test.py" "$(echo "$output" | tail -20)"
fi

echo ""
echo "=== tools/check_wrap_vulns.py ==="

if output=$(python3 "$PROJECT_ROOT/tests/check_wrap_vulns_test.py" 2>&1); then
    pass "vulnerable and unchecked wraps are reported"
else
    fail "check_wrap_vulns_test.py" "$(echo "$output" | tail -20)"
fi

echo ""
if [ "$TESTS_FAILED" -gt 0 ]; then
    echo -e "${RED}FAILED${NC}: $TESTS_FAILED of $TESTS_RUN checks failed"
    exit 1
fi
echo -e "${GREEN}PASSED${NC}: all $TESTS_RUN checks passed, $TESTS_SKIPPED skipped"
exit 0
