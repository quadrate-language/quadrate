#!/bin/bash

# Regression tests for quadc command-line behaviour: output paths, -r program
# execution, input errors and link-time library names

set -u

RED='\033[0;31m'
GREEN='\033[0;32m'
NC='\033[0m'

TESTS_RUN=0
TESTS_PASSED=0
TESTS_FAILED=0

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"

QUADC="${QUADC:-build/debug/cmd/quadc/quadc}"
if [[ "$QUADC" != /* ]]; then
    QUADC="$(pwd)/$QUADC"
fi

TEST_DIR="$(mktemp -d /tmp/quadc_cli_test_XXXXXXXX)"
PWN_MARKER="$TEST_DIR/pwned"

cleanup() {
    chmod -R u+rwx "$TEST_DIR" 2>/dev/null
    rm -rf "$TEST_DIR"
}
trap cleanup EXIT

pass() {
    echo -e "  ${GREEN}✓${NC} $1"
    ((TESTS_PASSED++))
    ((TESTS_RUN++))
}

fail() {
    echo -e "  ${RED}✗${NC} $1"
    if [[ -n "${2:-}" ]]; then
        echo "    $2"
    fi
    ((TESTS_FAILED++))
    ((TESTS_RUN++))
}

mkdir -p "$TEST_DIR/cache" "$TEST_DIR/tmp" "$TEST_DIR/src"
export XDG_CACHE_HOME="$TEST_DIR/cache"
export QUADRATE_ROOT="$(realpath "${QUADRATE_ROOT:-dist/share/quadrate}")"
export QUADRATE_LIBDIR="$(realpath "${QUADRATE_LIBDIR:-dist/lib}")"
export NO_COLOR=1

if [ ! -x "$QUADC" ]; then
    echo -e "${RED}Error: quadc not found at $QUADC${NC}"
    exit 1
fi

cd "$TEST_DIR/src" || exit 1

cat > hello.qd << 'EOF'
fn main() {
    "Hello" print nl
}
EOF

cat > echo_args.qd << 'EOF'
use os

fn main() {
	os::args -> args
	args len -> argc
	"argc=" print argc print nl
	0 argc 1 for i {
		"arg" print i print "=[" print args i nth print "]" print nl
	}
	args free
}
EOF

cat > exit3.qd << 'EOF'
use os
fn main() {
    3 os::exit
}
EOF

# ===================================================================
# Output path must not overwrite an input file
# ===================================================================
cp hello.qd same.qd
output=$("$QUADC" -o same.qd same.qd 2>&1)
if [[ $? -ne 0 ]] && cmp -s hello.qd same.qd && echo "$output" | grep -q "same as input"; then
    pass "-o naming the input file is refused"
else
    fail "-o naming the input file must be refused" "$output"
fi

for name in main prog; do
    cp hello.qd "$name"
    output=$("$QUADC" "$name" 2>&1)
    if [[ $? -ne 0 ]] && cmp -s hello.qd "$name"; then
        pass "extensionless input '$name' is not clobbered by the default output"
    else
        fail "extensionless input '$name' was clobbered or accepted" "$output"
    fi
done

cp hello.qd script
actual=$("$QUADC" -r script 2>&1)
if [[ "$actual" == "Hello" ]] && cmp -s hello.qd script; then
    pass "-r still runs an extensionless source"
else
    fail "-r on an extensionless source failed" "$actual"
fi

cp hello.qd obj.o
output=$("$QUADC" --freestanding -o obj obj.o 2>&1)
if [[ $? -ne 0 ]] && cmp -s hello.qd obj.o; then
    pass "--freestanding object output does not clobber the input"
else
    fail "--freestanding object output clobbered the input" "$output"
fi

# ===================================================================
# The intermediate object file does not touch <output>.o
# ===================================================================
echo "precious" > keep.o
"$QUADC" --no-jit -o keep hello.qd > /dev/null 2>&1
if [[ "$(cat keep.o 2>/dev/null)" == "precious" ]]; then
    pass "existing <output>.o is left alone"
else
    fail "existing <output>.o was overwritten or deleted"
fi

# ===================================================================
# Missing output directory is an error with and without the cache
# ===================================================================
"$QUADC" -o cached hello.qd > /dev/null 2>&1
for attempt in 1 2; do
    output=$("$QUADC" -o nodir/x hello.qd 2>&1)
    if [[ $? -ne 0 ]] && [[ ! -e nodir ]]; then
        pass "-o into a missing directory fails (attempt $attempt)"
    else
        fail "-o into a missing directory must fail (attempt $attempt)" "$output"
    fi
done

output=$("$QUADC" -o hello.qd/x hello.qd 2>&1)
if [[ $? -ne 0 ]] && echo "$output" | grep -q "is not a directory" && cmp -s hello.qd same.qd; then
    pass "-o under a regular file fails and names the reason"
else
    fail "-o under a regular file must fail" "$output"
fi

# ===================================================================
# Input file errors
# ===================================================================
output=$("$QUADC" -o out missing.qd 2>&1)
if [[ $? -ne 0 ]] && echo "$output" | grep -q "No such file" && ! echo "$output" | grep -q "no main module"; then
    pass "missing input file is an error"
else
    fail "missing input file must be an error" "$output"
fi

if [[ $(id -u) -ne 0 ]]; then
    cp hello.qd unreadable.qd
    chmod 000 unreadable.qd
    output=$("$QUADC" -o out unreadable.qd 2>&1)
    if [[ $? -ne 0 ]] && echo "$output" | grep -q "Permission denied"; then
        pass "unreadable input reports the real error"
    else
        fail "unreadable input must report permission denied" "$output"
    fi
    chmod 644 unreadable.qd
fi

mkdir -p other
cp hello.qd first.qd
cp hello.qd other/second.qd
output=$("$QUADC" -o out first.qd other/second.qd 2>&1)
if [[ $? -ne 0 ]] && echo "$output" | grep -q "multiple input files define 'main'"; then
    pass "two input files defining main are rejected"
else
    fail "two input files defining main must be rejected" "$output"
fi

# ===================================================================
# -r passes arguments verbatim and reports the exit status
# ===================================================================
expected='argc=3
arg0=[]
arg1=[*]
arg2=[a;b $HOME]'
for attempt in uncached cached; do
    actual=$("$QUADC" -r --no-jit echo_args.qd -- '' '*' 'a;b $HOME' 2>/dev/null)
    if [[ "$actual" == "$expected" ]]; then
        pass "-r passes empty, glob and shell-special arguments verbatim ($attempt)"
    else
        fail "-r mangled program arguments ($attempt)" "got: $actual"
    fi
done

for attempt in uncached cached; do
    "$QUADC" -r --no-jit exit3.qd > /dev/null 2>&1
    code=$?
    if [[ $code -eq 3 ]]; then
        pass "-r propagates the program exit code ($attempt)"
    else
        fail "-r must propagate exit code 3 ($attempt)" "got $code"
    fi
done

mkdir -p "$TEST_DIR/tmp with space"
actual=$(TMPDIR="$TEST_DIR/tmp with space" "$QUADC" -r --no-jit -o 'my prog' echo_args.qd -- x 2>&1)
if [[ "$actual" == "argc=1
arg0=[x]" ]]; then
    pass "-r works with spaces in TMPDIR and output name"
else
    fail "-r failed with spaces in TMPDIR or output name" "$actual"
fi
if [[ -z "$(ls -A "$TEST_DIR/tmp with space")" ]]; then
    pass "-r cleans up its temporary directory"
else
    fail "-r left files in TMPDIR" "$(ls -A "$TEST_DIR/tmp with space")"
fi

# ===================================================================
# Library names from imports are not interpreted by a shell
# ===================================================================
cat > inject.qd << EOF
import "libm;touch \${IFS}$PWN_MARKER;.so" as "cm" {
    fn cos(x:f64 -- r:f64)
}
fn main() {
    1.0 cm::cos print nl
}
EOF
output=$("$QUADC" -o inject inject.qd 2>&1)
code=$?
if [[ ! -e "$PWN_MARKER" ]] && [[ $code -ne 0 ]]; then
    pass "shell metacharacters in an import library name are not executed"
else
    fail "import library name was passed through a shell" "$output"
fi

cat > libm_import.qd << 'EOF'
import "libm.so" as "cm" {
    fn cos(x:f64 -- r:f64)
}
fn main() {
    0.0 cm::cos print nl
}
EOF
actual=$("$QUADC" -o libm_import libm_import.qd 2>&1)
if [[ $? -eq 0 && -x libm_import ]]; then
    pass "a plain .so import still links"
else
    fail "a plain .so import failed to link" "$actual"
fi

# ===================================================================
# A freestanding program links against the freestanding runtime
# ===================================================================
# Nothing else builds one: the runtime stopped compiling when the hosted context gained a
# jmp_buf, and stack code needed words it never had, unnoticed until the kernel example was
# built. Stack words, a local, a store to a global, a field of an untyped pointer, an `any` and
# an i64 passed to typed parameters, and a loop, linked with what the runtime defines, leave
# nothing undefined.
# The objects are ELF, which Apple's ld cannot link: on macOS, unless lld is installed, the
# symbols the program needs are compared with those the runtime defines instead.
elf_ld=""
if command -v ld.lld > /dev/null 2>&1; then
    elf_ld=ld.lld
elif [[ "$(uname -s)" != Darwin ]] && command -v ld > /dev/null 2>&1; then
    elf_ld=ld
fi
if command -v clang > /dev/null 2>&1; then
    printf 'var total = 0\nstruct P { x:i64 }\nfn field(p:ptr -- x:i64) { <<x }\nfn id(v:any -- r:any) { }\nfn k(v:i64 -- r:i64) { }\nfn half(v:f64 -- r:f64) { }\nfn _start() {\n\t1 2 3 rot drop2 dup over swap nip 4 pick drop2 tuck drop2 drop\n\t7 -> x\n\tx -> total\n\tnull field drop\n\t5 id k drop\n\t5 half drop\n\tloop { }\n}\n' > bare.qd
    if ! output=$("$QUADC" --freestanding --target x86_64-unknown-none-elf bare.qd -o bare.o 2>&1); then
        fail "a freestanding program did not compile" "$output"
    elif ! output=$(clang --target=x86_64-unknown-none-elf -ffreestanding -fno-builtin -nostdlib \
            -fno-stack-protector -mno-red-zone -O2 -I"$REPO_ROOT/lib/rt/include" \
            -c "$REPO_ROOT/lib/rt/src/freestanding.c" -o rt.o 2>&1); then
        fail "the freestanding runtime did not compile" "$output"
    elif [[ -z "$elf_ld" ]]; then
        nm -u bare.o | awk '{ print $NF }' | sort -u > needed.txt
        nm rt.o | awk 'NF == 3 { print $3 }' | sort -u > defined.txt
        missing=$(comm -23 needed.txt defined.txt | tr '\n' ' ')
        if [[ ! -s needed.txt || ! -s defined.txt ]]; then
            fail "the symbols of a freestanding program could not be read"
        elif [[ -n "$missing" ]]; then
            fail "a freestanding program needs symbols its runtime does not define" "$missing"
        else
            pass "the freestanding runtime defines what a freestanding program needs"
        fi
    elif ! output=$("$elf_ld" -r -o linked.o bare.o rt.o 2>&1); then
        fail "a freestanding program did not link" "$output"
    elif [[ -n "$(nm -u linked.o)" ]]; then
        fail "a freestanding program left symbols undefined" "$(nm -u linked.o | tr '\n' ' ')"
    else
        pass "a freestanding program links against the freestanding runtime"
    fi
    # Later programs here are compiled with the files beside them, and this one has a warning
    rm -f bare.qd
fi

# ===================================================================
# A fallible main that fails is a failure in every way of running it
# ===================================================================
printf 'fn f( -- )! { "boom" 3 panic }\nfn main( -- )! { f? "no" print nl }\n' > main_fails.qd
for flags in "-r -O0" "-r -O2" "-r --no-jit -O0" "-r --no-jit -O2" "-r -g"; do
    stdout=$("$QUADC" $flags main_fails.qd 2> main_fails.err)
    code=$?
    if [[ $code -ne 0 && -z "$stdout" ]] && grep -qF 'main failed: boom (code 3)' main_fails.err; then
        pass "a failed main is reported and exits non-zero ($flags)"
    else
        fail "a failed main must be reported and exit non-zero ($flags)" "exit $code: $stdout $(cat main_fails.err)"
    fi
done

for entry in _start main; do
    printf 'fn %s(a:i64 -- r:i64) { }\n' "$entry" > entry_values.qd
    output=$("$QUADC" --freestanding entry_values.qd -o entry_values.o 2>&1)
    if [[ $? -ne 0 && "$output" == *"'$entry'"*"cannot have inputs"*"cannot have outputs"* ]]; then
        pass "--freestanding rejects inputs and outputs of $entry"
    else
        fail "--freestanding must reject inputs and outputs of $entry" "$output"
    fi
done

# A call to another module's word keeps the caller's native version when the word has one.
# Whether it did depended on declaration order: the program is declared before its modules, so
# `bits::mask` had no native version yet when `add32` was looked at, and sha256, built of such
# words, ran entirely on the runtime stack.
printf 'use bits\nfn add32(a:i64 b:i64 -- r:i64) { + 32 bits::mask }\nfn main() { 1 2 add32 print nl }\n' > native_across.qd
if ! output=$("$QUADC" --dump-ir native_across.qd -o native_across 2>&1); then
    fail "a call to bits::mask did not compile" "$output"
elif ! grep -q 'add32_native' <<< "$output"; then
    fail "a function calling bits::mask lost its native version"
else
    pass "a function calling bits::mask keeps its native version"
fi

# A word of several results has a native version, and so does a word that calls one
printf 'fn divmod(a:i64 b:i64 -- q:i64 r:i64) { dup2 / rrot %% }\nfn digits(n:i64 -- s:i64) { 0 swap loop { dup 0 == if { break } 10 divmod rot + swap } drop }\nfn main() { 123 digits print nl }\n' > several_results.qd
if ! output=$("$QUADC" --dump-ir several_results.qd -o several_results 2>&1); then
    fail "a word of several results did not compile" "$output"
elif ! grep -q 'divmod_native' <<< "$output" || ! grep -q 'digits_native' <<< "$output"; then
    fail "a word of several results, or its caller, has no native version"
else
    pass "a word of several results and its caller have native versions"
fi

# A function taking a ptr among numbers has a native version; one that prints the ptr has not
printf 'use mem\ndef word(buf:ptr i:i64 -- v:i64) { buf i 8 * mem::get_i64 }\ndef shown(buf:ptr -- ) { buf print nl }\nfn main() { 16 mem::alloc! -> b  7 b 0 mem::set_i64  b 0 word print nl  b mem::free }\n' > native_ptr.qd
if ! output=$("$QUADC" --dump-ir native_ptr.qd -o native_ptr 2>&1); then
    fail "a function taking a ptr did not compile" "$output"
elif ! grep -q 'word_native' <<< "$output"; then
    fail "a function taking a ptr has no native version"
elif grep -q 'shown_native' <<< "$output"; then
    fail "a function printing a ptr has a native version, which would print it as an integer"
else
    pass "a function taking a ptr has a native version, unless it prints it"
fi

# A function reading a str by len and nth has a native version; one comparing strings has not
printf 'fn lines(s:str -- n:i64) { 0 swap fn { 10 == + } each }\ndef same(a:str b:str -- yes:i64) { a b == }\nfn main() { "a\\nb" lines print "x" "x" same print nl }\n' > native_str.qd
if ! output=$("$QUADC" --dump-ir native_str.qd -o native_str 2>&1); then
    fail "a function taking a str did not compile" "$output"
elif ! grep -q 'lines_native' <<< "$output"; then
    fail "a function reading a str by len and nth has no native version"
elif grep -q 'same_native' <<< "$output"; then
    fail "a function comparing strings has a native version, which would compare addresses"
else
    pass "a function reading a str has a native version, unless it uses it as a string"
fi

# A small generic word costs its caller no native version, `inline` or not. One too large, and one
# whose local holds values of two types, stay calls, as does a word called from a function that is
# not native anyway; so does an ordinary function, whose caller is native without a copy.
cat > native_generic.qd << 'EOF'
fn bigger<T>(x:T y:T -- z:T) { -> y -> x  x y > if { x } else { y } }
fn settle<T>(x:T -- y:T) { -> x  0 -> r  x -> r  r }
fn many<T>(x:T -- y:T) { dup dup dup dup dup dup dup dup dup dup dup drop drop drop drop drop drop drop drop drop drop drop dup dup dup dup dup dup dup dup dup dup dup drop drop drop drop drop drop drop drop drop drop drop }
fn plain(x:i64 -- y:i64) { 1 + }
fn best_i(n:i64 -- r:i64) { -> n  0 -> m  0 n 1 for i { m i bigger -> m } m }
fn best_f(x:f64 -- r:f64) { 0.5 bigger }
fn settles(x:i64 -- r:i64) { settle }
fn larges(x:i64 -- r:i64) { many }
fn plains(x:i64 -- r:i64) { plain }
fn shown(s:str x:i64 -- ) { 3 bigger print print nl }
fn main() { 9 best_i print 0.1 best_f print 1 settles print 1 larges print 1 plains print nl "a" 4 shown }
EOF
if ! output=$("$QUADC" --dump-ir native_generic.qd -o native_generic 2>&1); then
    fail "small generic words did not compile" "$output"
else
    native=$(grep '^define.*_native(' <<< "$output")
    if ! grep -q 'best_i_native' <<< "$native" || ! grep -q 'best_f_native' <<< "$native"; then
        fail "a function calling a small generic word lost its native version"
    elif grep -q 'settles_native\|larges_native\|shown_native' <<< "$native"; then
        fail "a function has a native version that its callees or body rule out"
    elif ! grep -q 'call .*native_generic.*_bigger"\?(' <<< "$output"; then
        fail "a generic word was copied into a function that is not native"
    elif ! grep -q 'call .*native_generic.*_plain_native"\?(' <<< "$output"; then
        fail "an ordinary function was spliced without being declared inline"
    else
        pass "a function calling a small generic word is native without \`inline\`"
    fi
fi

# A local, parameter or `for` iterator that shares a builtin's name is not the builtin, and costs
# no native version. `early` uses the builtin before binding the name, which still does.
cat > native_builtin_names.qd << 'EOF'
use mem
def stored(n:i64 -- len:i64) { 0 -> len loop { len n >= if { break } len ++ -> len } len }
def second(n:i64 -- r:i64) { n -> nth nth nth + }
def param(len:i64 -- r:i64) { len 2 * }
def iter(n:i64 -- r:i64) { 0 -> s 0 n 1 for len { s len + -> s } s }
def param_set(set:i64 -- r:i64) { set 3 * }
def iter_append(n:i64 -- r:i64) { 0 -> s 0 n 1 for append { s append + -> s } s }
def of_ptr(p:ptr -- r:i64) { p drop 4 -> print print }
def of_str(s:str -- r:i64) { s len -> append append 1 + }
def early(p:ptr -- r:i64) { p null == if { 7 return } p len -> len len }
fn main() {
	5 stored print nl 5 second print nl 5 param print nl 5 iter print nl 5 param_set print nl
	5 iter_append print nl null of_ptr print nl "abc" of_str print nl null early print nl
}
EOF
if ! output=$("$QUADC" --dump-ir native_builtin_names.qd -o native_builtin_names 2>&1); then
    fail "locals named like builtins did not compile" "$(tail -n 3 <<< "$output")"
else
    missing=""
    for word in stored second param iter param_set iter_append of_ptr of_str; do
        grep -qE "^define .*_${word}_native\(" <<< "$output" || missing+=" $word"
    done
    if [[ -n "$missing" ]]; then
        fail "a local named like a builtin cost a function its native version" "$missing"
    elif grep -q 'early_native' <<< "$output"; then
        fail "a function using the builtin len on a ptr has a native version"
    elif [[ "$(./native_builtin_names)" != $'5\n10\n10\n10\n15\n10\n4\n4\n7' ]]; then
        fail "locals named like builtins gave the wrong output" "$(./native_builtin_names)"
    else
        pass "a local named like a builtin costs no native version"
    fi
fi

# A word with no inputs has a native version; one reading a str global or constant has not
printf 'var count = 0\nvar name:str = "x"\nconst Greeting = "hi"\nfn answer( -- n:i64) { 42 }\nfn tick( -- ) { count 1 + -> count }\nfn shown( -- ) { name print nl }\nfn greet( -- ) { Greeting print nl }\nfn main() { answer print tick shown greet }\n' > native_noinputs.qd
if ! output=$("$QUADC" --dump-ir native_noinputs.qd -o native_noinputs 2>&1); then
    fail "a word with no inputs did not compile" "$output"
elif ! grep -q 'answer_native' <<< "$output" || ! grep -q 'tick_native' <<< "$output"; then
    fail "a word with no inputs has no native version"
elif grep -q 'shown_native' <<< "$output" || grep -q 'greet_native' <<< "$output"; then
    fail "a word reading a str global or constant has a native version, which would read it as a number"
else
    pass "a word with no inputs has a native version, unless it reads a str global or constant"
fi

# An `inline fn` with locals, or a generic one, is spliced: nothing calls it, and a caller of
# numbers has a native version. One whose types could meet as a T and an i64 costs the caller
# that, as native code gives a local one type, and is spliced all the same.
cat > spliced.qd << 'EOF'
use strings
inline fn w_locals(a:i64 b:i64 -- s:i64) { -> b -> a  0 0 a 1 for i { i b * + } }
inline fn w_nested(n:i64 -- s:i64) { -> n  n n w_locals n n w_locals + }
inline fn w_string(s:str -- t:str) { -> s  s s strings::concat }
inline fn w_bigger<T>(x:T y:T -- z:T) { -> y -> x  x y > if { x } else { y } }
inline fn w_last<T>(a:[]T -- x:T) { -> a  a a len 1 - nth }
inline fn w_under<..a, ..b, T>(..a x:T q:fn(..a -- ..b) -- ..b x:T) { -> q -> x  q call x }
inline fn w_mixes<T>(x:T -- y:T) { -> x  0 -> r  x -> r  r }
inline fn w_same<T>(x:T y:T -- flag:i64) { == }
fn numbers(n:i64 -- s:i64) { w_nested 7 w_bigger }
fn floats(n:f64 -- s:f64) { 0.5 w_bigger }
fn mixing(n:f64 -- s:f64) { w_mixes }
fn pointers(p:ptr q:ptr -- flag:i64) { w_same }
fn main() {
	3 numbers print 2.5 floats print 1.5 mixing print null null pointers print nl
	0 2 1 for i { "a" w_string print [i 5] w_last print 1 2 9 fn { + } w_under print print } nl
}
EOF
# The calls of a `w_` word, but for those in the words' own functions, which nothing calls
calls_of_words() { awk '/^define .*_w_/ { word = 1 } !word && /call .*_w_[a-z]/ { print } /^}/ { word = 0 }'; }
if ! output=$("$QUADC" --dump-ir spliced.qd -o spliced 2>&1); then
    fail "inline words with locals or type parameters did not compile" "$output"
elif [[ -n "$(calls_of_words <<< "$output")" ]]; then
    fail "an inline word with locals or type parameters was called, not spliced" "$(calls_of_words <<< "$output")"
elif ! grep -q 'numbers_native' <<< "$output" || ! grep -q 'floats_native' <<< "$output"; then
    fail "a function of numbers lost its native version to a spliced word"
elif grep -q 'mixing_native' <<< "$output" || grep -q 'pointers_native' <<< "$output"; then
    fail "a function has a native version though a spliced word leaves its types open"
elif [[ "$(./spliced)" != $'182.51.51\naa593aa593' ]]; then
    fail "spliced inline words gave the wrong output" "$(./spliced)"
else
    pass "inline words with locals or type parameters are spliced, and keep native versions"
fi

# Integer overflow wraps at every optimisation level: LLVM may not assume it never happens
cat > wrap.qd << 'EOF'
def add(x:i64 -- r:i64) { x 1 + x < }
def sub(x:i64 -- r:i64) { x 1 - x > }
def inc(x:i64 -- r:i64) { x ++ x < }
def dec(x:i64 -- r:i64) { x -- x > }
def mul(x:i64 -- r:i64) { x 2 * 2 / x == }
fn main() {
	9223372036854775807 add print
	-9223372036854775807 1 - sub print
	9223372036854775807 inc print
	-9223372036854775807 1 - dec print
	9223372036854775807 mul print nl
}
EOF
for level in -O0 -O1 -O2 -O3; do
    if ! output=$("$QUADC" "$level" wrap.qd -o "wrap$level" 2>&1); then
        fail "overflow comparisons did not compile at $level" "$output"
    elif output=$("./wrap$level" 2>&1); [[ "$output" != "11110" ]]; then
        fail "integer overflow does not wrap at $level" "expected 11110, got: $output"
    else
        pass "integer overflow wraps at $level"
    fi
done
if ! output=$("$QUADC" --dump-ir wrap.qd -o wrap_ir 2>&1); then
    fail "overflow comparisons did not compile with --dump-ir" "$(tail -n 3 <<< "$output")"
elif grep -qE '= (add|sub|mul) (nuw )?nsw ' <<< "$output"; then
    fail "integer arithmetic is emitted as no-signed-wrap"
else
    pass "integer arithmetic is not emitted as no-signed-wrap"
fi

# ===================================================================
# A module's $"..." uses sb, which is reported when there is no standard library
# ===================================================================
mkdir -p interp_mod no_stdlib/bin no_stdlib/root
printf 'pub def f(s:str -- r:str) {\n\t$"own {s}"\n}\n' > interp_mod/interp_mod.qd
printf 'use interp_mod\n\nfn main() {\n\t"hi" interp_mod::f print nl\n}\n' > interp_main.qd
output=$("$QUADC" -r interp_main.qd 2>&1)
if [[ "$output" == "own hi" ]]; then
    pass "a module's string interpolation runs without 'use sb'"
else
    fail "a module's string interpolation did not run" "$output"
fi
# A copy, so that no standard library is found beside the binary; an installed one still may be
if [ -d /usr/share/quadrate/sb ] || [ -d /boot/system/data/quadrate/sb ]; then
    echo "  - skipped: missing sb (a standard library is installed)"
else
    cp "$QUADC" no_stdlib/bin/quadc
    output=$(HOME="$TEST_DIR" QUADRATE_ROOT="$PWD/no_stdlib/root" LD_LIBRARY_PATH="$QUADRATE_LIBDIR" \
        DYLD_LIBRARY_PATH="$QUADRATE_LIBDIR" no_stdlib/bin/quadc -r interp_main.qd 2>&1)
    if [[ "$output" == *"interp_mod.qd: Module 'sb' not found"* && "$output" != *"LLVM"* ]]; then
        pass "a missing sb is reported for a module's string interpolation"
    else
        fail "a missing sb was not reported for a module's string interpolation" "$output"
    fi
fi

# ===================================================================
# A local nothing reads is a warning, and an error with --werror
# ===================================================================
printf 'fn main() {\n\t0 -> counter\n\t5 -> countr\n\tcounter print nl\n}\n' > typo.qd
output=$("$QUADC" -r typo.qd 2>&1)
status=$?
if [[ $status -eq 0 && "$output" == *"typo.qd:3:4: warning: Unused local variable 'countr'"* &&
        "$output" != *"'counter'"* ]]; then
    pass "a misspelt assignment is warned about"
else
    fail "a misspelt assignment was not warned about" "$output"
fi
rm -f typo_out
output=$("$QUADC" --werror typo.qd -o typo_out 2>&1)
status=$?
if [[ $status -ne 0 && ! -e typo_out && "$output" == *"typo.qd:3:4: error: Unused local variable 'countr'"* ]]; then
    pass "--werror makes an unused local an error"
else
    fail "--werror did not make an unused local an error (exit $status)" "$output"
fi

# ===================================================================
# `free` on a struct with a `release` method is a warning, and an error with --werror
# ===================================================================
printf 'use thread\n\nfn main() {\n\tthread::mutex_new! -> m\n\tm free\n}\n' > free_mutex.qd
printf 'struct Conn { fd:i64 }\nfn (c:Conn) release() { }\nfn main() {\n\tConn { fd = 1 } -> c\n\tc free\n}\n' > free_own.qd
for case in "free_mutex thread::Mutex" "free_own Conn"; do
    read -r file type <<< "$case"
    message="'free' on '$type' does not run its 'release' method; use 'release'"
    output=$("$QUADC" -r "$file.qd" 2>&1)
    status=$?
    if [[ $status -eq 0 && $(grep -cF "$file.qd:5:4: warning: $message" <<< "$output") -eq 1 ]]; then
        pass "'free' on a $type is warned about once"
    else
        fail "'free' on a $type was not warned about once (exit $status)" "$output"
    fi
    output=$("$QUADC" --werror "$file.qd" -o free_out 2>&1)
    status=$?
    if [[ $status -ne 0 && ! -e free_out && "$output" == *"$file.qd:5:4: error: $message"* ]]; then
        pass "--werror makes 'free' on a $type an error"
    else
        fail "--werror did not make 'free' on a $type an error (exit $status)" "$output"
    fi
    rm -f free_out
done
printf 'use ct\nuse mem\nfn main() {\n\tct::Vec<i64> {} 1 push! -> v\n\tv free\n\t[1 2] -> a\n\ta free\n\t8 mem::alloc! mem::free\n}\n' > free_silent.qd
output=$("$QUADC" --werror -r free_silent.qd 2>&1)
status=$?
if [[ $status -eq 0 && -z "$output" ]]; then
    pass "'free' on a ct::Vec or an array, and mem::free, are not warned about"
else
    fail "'free' on a ct::Vec or an array, or mem::free, was reported (exit $status)" "$output"
fi

# A module of the program's own is warned about; one quadpm installed is not the user's to fix
mkdir -p own_locals packages/their_locals packages/_namespaces
printf 'pub fn f( -- r:i64) {\n\t1 -> own\n\t2\n}\n' > own_locals/own_locals.qd
printf 'pub fn f( -- r:i64) {\n\t1 -> theirs\n\t3\n}\n' > packages/their_locals/their_locals.qd
ln -s "$PWD/packages/their_locals" packages/_namespaces/their_locals
printf 'use own_locals\nfn main() {\n\town_locals::f print nl\n}\n' > use_own.qd
printf 'use their_locals\nfn main() {\n\ttheir_locals::f print nl\n}\n' > use_theirs.qd
output=$("$QUADC" -r use_own.qd 2>&1)
if [[ "$output" == *"own_locals.qd:2:4: warning: Unused local variable 'own'"* ]]; then
    pass "an unused local in the program's own module is warned about"
else
    fail "an unused local in the program's own module was not warned about" "$output"
fi
output=$(QUADRATE_PATH="$PWD/packages" "$QUADC" --werror -r use_theirs.qd 2>&1)
if [[ "$output" == "3" ]]; then
    pass "an unused local in an installed module is not reported"
else
    fail "an unused local in an installed module was reported" "$output"
fi

printf 'pub def f(theirs:i64 -- r:i64) {\n\t3\n}\n' > packages/their_locals/their_locals.qd
printf 'use their_locals\nfn main() {\n\t1 their_locals::f print nl\n}\n' > use_theirs.qd
output=$(QUADRATE_PATH="$PWD/packages" "$QUADC" --werror -r use_theirs.qd 2>&1)
if [[ "$output" == "3" ]]; then
    pass "an unused parameter in an installed module is not reported"
else
    fail "an unused parameter in an installed module was reported" "$output"
fi

# A file in another directory is checked with the main file and again as a module. The second
# file has the same warning at the same position, and is still warned about.
mkdir -p other_dir
printf 'pub def one(p:i64 -- r:i64) {\n\t1 -> loc\n\t2\n}\n' > other_dir/one.qd
printf 'pub def two(p:i64 -- r:i64) {\n\t1 -> loc\n\t3\n}\n' > other_dir/two.qd
printf 'use "other_dir/one.qd"\nuse "other_dir/two.qd"\nfn main() {\n\t1 one 1 two + print nl\n}\n' > use_other_dir.qd
output=$("$QUADC" -r use_other_dir.qd 2>&1)
repeated=""
for file in one two; do
    for warning in "1:15: warning: Unused parameter 'p'" "2:4: warning: Unused local variable 'loc'"; do
        [[ $(grep -cF "$file.qd:$warning" <<< "$output") -eq 1 ]] || repeated+="$file.qd:$warning "
    done
done
if [[ -z "$repeated" && "$output" == *5 ]]; then
    pass "each warning in a used file of another directory is reported once"
else
    fail "not reported exactly once: $repeated" "$output"
fi

# ===================================================================
# --target reaches the clang that links
# ===================================================================
# Without it clang linked for the host and rejected the target's object file. A stand-in clang
# records its arguments, so no cross toolchain is needed.
mkdir -p fake_bin
printf '#!/bin/sh\nprintf "%%s\\n" "$@" > "$CLANG_ARGS"\n' > fake_bin/clang
chmod +x fake_bin/clang
for triple in aarch64-linux-gnu x86_64-linux-gnu aarch64-apple-darwin; do
    rm -f clang_args
    if ! output=$(CLANG_ARGS="$PWD/clang_args" PATH="$PWD/fake_bin:$PATH" \
            "$QUADC" --target "$triple" hello.qd -o "hello_$triple" 2>&1); then
        fail "--target $triple did not compile" "$output"
    elif ! grep -qxF -e "--target=$triple" clang_args; then
        fail "--target $triple is not passed to clang" "$(tr '\n' ' ' < clang_args 2>&1)"
    else
        pass "--target $triple is passed to clang when linking"
    fi
done

# ===================================================================
# A program from stdin merges the files it uses
# ===================================================================
mkdir -p stdin_use/sub
echo 'fn w(n:i64 -- n:i64) { 1 + }' > stdin_use/sub/c.qd
output=$(cd stdin_use && printf 'use "sub/c.qd"\nfn main() { 3 w print nl }\n' | "$QUADC" -r - 2>&1)
if [[ "$output" == "4" ]]; then
    pass "a program from stdin calls a function of a file it uses"
else
    fail "a program from stdin does not call a function of a file it uses" "$output"
fi

# ===================================================================
# Summary
# ===================================================================
echo ""
echo "================================"
echo -e "Results: ${GREEN}$TESTS_PASSED passed${NC}, ${RED}$TESTS_FAILED failed${NC} (out of $TESTS_RUN)"
echo "================================"

if [[ $TESTS_FAILED -gt 0 ]]; then
    exit 1
fi
exit 0
