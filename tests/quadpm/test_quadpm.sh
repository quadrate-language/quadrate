#!/bin/bash

# Test suite for quadpm

set -u

# The fixtures below build throwaway git repositories to fetch from. A developer
# with commit signing on globally would have every one of those commits block on
# a passphrase prompt with no tty attached, hanging the suite rather than failing
# it. Injected through the environment so it reaches each git call without
# repeating the flag at twenty call sites.
export GIT_CONFIG_COUNT=1
export GIT_CONFIG_KEY_0=commit.gpgsign
export GIT_CONFIG_VALUE_0=false

# Colors for output
RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
NC='\033[0m' # No Color

# Test counters
TESTS_RUN=0
TESTS_PASSED=0
TESTS_FAILED=0

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# Get quadpm binary path (convert to absolute path)
QUADPM="${QUADPM:-build/debug/cmd/quadpm/quadpm}"
# Convert to absolute path if relative
if [[ "$QUADPM" != /* ]]; then
    QUADPM="$(pwd)/$QUADPM"
fi

# Temporary directory for tests
TEST_CACHE_DIR="/tmp/quadpm_test_$$"

# Cleanup function
cleanup() {
    rm -rf "$TEST_CACHE_DIR"
}

trap cleanup EXIT

# Test helper functions
pass() {
    echo -e "${GREEN}✓${NC} $1"
    ((TESTS_PASSED++))
    ((TESTS_RUN++))
}

fail() {
    echo -e "${RED}✗${NC} $1"
    echo "  $2"
    ((TESTS_FAILED++))
    ((TESTS_RUN++))
}

skip() {
    echo -e "${YELLOW}⊘${NC} $1"
}

# Check if quadpm binary exists
if [ ! -x "$QUADPM" ]; then
    echo -e "${RED}Error: quadpm binary not found at $QUADPM${NC}"
    exit 1
fi

echo "Testing quadpm..."
echo "Binary: $QUADPM"
echo ""

# Test 1: Help output
echo "Test 1: Help output"
if output=$("$QUADPM" --help 2>&1); then
    if echo "$output" | grep -q "quadpm - Quadrate module manager"; then
        pass "Help message displays correctly"
    else
        fail "Help message missing expected content" "$output"
    fi
else
    fail "Help command failed" ""
fi

# Test 2: Version output
echo ""
echo "Test 2: Version output"
# meson passes the version it configured the binary with, which stays right when a
# tag is added after configuring. Run by hand, fall back to the latest git tag (the
# same source meson.build uses).
EXPECTED_VERSION="${QUADPM_EXPECTED_VERSION:-$(git -C "$SCRIPT_DIR/../.." describe --tags --abbrev=0 2>/dev/null || echo "0.0.0-unknown")}"
if output=$("$QUADPM" --version 2>&1); then
    # The trailing space keeps 0.7.0 from matching 0.7.01 or 0.7.0-rc1
    if [[ "$output" == "quadpm $EXPECTED_VERSION "* ]]; then
        pass "Version displays correctly"
    else
        fail "Version output incorrect" "expected version $EXPECTED_VERSION, got: $output"
    fi
else
    fail "Version command failed" ""
fi

# Test 3: No arguments
echo ""
echo "Test 3: No arguments (should show help)"
if output=$("$QUADPM" 2>&1); then
    # Should exit with error and show usage
    if echo "$output" | grep -q "Usage:"; then
        pass "Shows usage when no arguments provided"
    else
        fail "Should show usage" "$output"
    fi
else
    # Expected to fail, but should show help
    pass "Exits with error when no arguments"
fi

# Test 4: Unknown command
echo ""
echo "Test 4: Unknown command"
if output=$("$QUADPM" foobar 2>&1); then
    fail "Should reject unknown command" "$output"
else
    if echo "$output" | grep -q "unknown command"; then
        pass "Rejects unknown command with error"
    else
        fail "Error message unclear" "$output"
    fi
fi

# Test 5: get without URL
echo ""
echo "Test 5: get command without URL"
if output=$("$QUADPM" get 2>&1); then
    fail "Should require URL argument" "$output"
else
    if echo "$output" | grep -q "requires a Git URL"; then
        pass "Rejects get without URL"
    else
        fail "Error message unclear" "$output"
    fi
fi

# Test 6: list with empty cache
echo ""
echo "Test 6: list with empty cache"
if output=$(QUADRATE_PATH="$TEST_CACHE_DIR" "$QUADPM" list 2>&1); then
    if echo "$output" | grep -q "No modules installed"; then
        pass "Lists empty cache correctly"
    else
        fail "Unexpected output for empty cache" "$output"
    fi
else
    fail "List command failed" ""
fi

# Test 7: get from invalid URL (local non-existent path, no network)
echo ""
echo "Test 7: get from non-existent URL"
if output=$(QUADRATE_PATH="$TEST_CACHE_DIR" "$QUADPM" get file:///nonexistent/path/to/repo@v1.0.0 2>&1); then
    fail "Should fail for invalid URL" "$output"
else
    if echo "$output" | grep -q "failed to clone"; then
        pass "Rejects invalid Git URL"
    else
        fail "Error message unclear" "$output"
    fi
fi

# Test 8: get with invalid ref format
echo ""
echo "Test 8: get from local repo with invalid ref"
# Create a test repo
TEST_REPO="$TEST_CACHE_DIR/test-repo"
mkdir -p "$TEST_REPO"
cd "$TEST_REPO"
git init -q
git config user.name "Test User"
git config user.email "test@example.com"
git config commit.gpgSign false
git config tag.gpgSign false
echo "fn test() { }" > module.qd
git add module.qd
git commit -q -m "Initial"

# Try to get non-existent tag
if output=$(QUADRATE_PATH="$TEST_CACHE_DIR/cache" "$QUADPM" get "$TEST_REPO@nonexistent-tag" 2>&1); then
    fail "Should fail for non-existent ref" "$output"
else
    if echo "$output" | grep -q "failed to clone"; then
        pass "Rejects non-existent Git ref"
    else
        fail "Error message unclear" "$output"
    fi
fi

cd - > /dev/null

# Test 9: Successful installation
echo ""
echo "Test 9: Successful package installation"
cd "$TEST_REPO"
git tag -a v1.0.0 -m "Version 1.0.0"
cd - > /dev/null

if output=$(QUADRATE_PATH="$TEST_CACHE_DIR/cache" "$QUADPM" get "$TEST_REPO@v1.0.0" 2>&1); then
    if echo "$output" | grep -q "✓ Installed to"; then
        if echo "$output" | grep -q "✓ Found .qd files"; then
            # Verify package was actually created (uses Go-style path: local/path/to/repo@version)
            if find "$TEST_CACHE_DIR/cache" -type d -name "test-repo@v1.0.0" | grep -q .; then
                pass "Installs package successfully"
            else
                fail "Package directory not created" "$output"
            fi
        else
            fail ".qd files not found after install" "$output"
        fi
    else
        fail "Installation output incorrect" "$output"
    fi
else
    fail "Installation failed" "$output"
fi

# Test 10: Duplicate installation
echo ""
echo "Test 10: Duplicate installation (should skip)"
if output=$(QUADRATE_PATH="$TEST_CACHE_DIR/cache" "$QUADPM" get "$TEST_REPO@v1.0.0" 2>&1); then
    if echo "$output" | grep -q "Module already exists"; then
        pass "Detects duplicate installation"
    else
        fail "Should detect existing package" "$output"
    fi
else
    fail "Duplicate check failed" "$output"
fi

# Test 11: list with installed package
echo ""
echo "Test 11: list with installed packages"
if output=$(QUADRATE_PATH="$TEST_CACHE_DIR/cache" "$QUADPM" list 2>&1); then
    if echo "$output" | grep -q "test-repo"; then
        if echo "$output" | grep -q "v1.0.0"; then
            pass "Lists installed packages"
        else
            fail "Package version not shown" "$output"
        fi
    else
        fail "Package not listed" "$output"
    fi
else
    fail "List command failed" ""
fi

# Test 12: Package with C sources
echo ""
echo "Test 12: Package with C sources"
TEST_C_REPO="$TEST_CACHE_DIR/test-c-repo"
mkdir -p "$TEST_C_REPO/src"
cd "$TEST_C_REPO"
git init -q
git config user.name "Test User"
git config user.email "test@example.com"
git config commit.gpgSign false
git config tag.gpgSign false
echo "fn test() { }" > module.qd
cat > src/test.c << 'EOF'
int add(int a, int b) {
    return a + b;
}
EOF
git add .
git commit -q -m "Initial"
git tag -a v1.0.0 -m "Version 1.0.0"
cd - > /dev/null

if output=$(QUADRATE_PATH="$TEST_CACHE_DIR/cache" "$QUADPM" get "$TEST_C_REPO@v1.0.0" 2>&1); then
    if echo "$output" | grep -q "Found src/ directory"; then
        if echo "$output" | grep -q "✓ Built"; then
            # Verify library was created (uses Go-style path: local/path/to/repo@version/lib/)
            # Library name: lib<module>_static.a (third-party modules don't use libqd prefix)
            if find "$TEST_CACHE_DIR/cache" -name "libtest-c-repo_static.a" | grep -q .; then
                pass "Compiles C sources successfully"
            else
                fail "Library file not created" "$output"
            fi
        else
            fail "C compilation output missing" "$output"
        fi
    else
        fail "src/ directory not detected" "$output"
    fi
else
    fail "Installation with C sources failed" "$output"
fi

# Test 13: Package with invalid C code
echo ""
echo "Test 13: Package with invalid C code"
TEST_BAD_C_REPO="$TEST_CACHE_DIR/test-bad-c-repo"
mkdir -p "$TEST_BAD_C_REPO/src"
cd "$TEST_BAD_C_REPO"
git init -q
git config user.name "Test User"
git config user.email "test@example.com"
git config commit.gpgSign false
git config tag.gpgSign false
echo "fn test() { }" > module.qd
cat > src/bad.c << 'EOF'
#include <nonexistent.h>
this is not valid C code
EOF
git add .
git commit -q -m "Initial"
git tag -a v1.0.0 -m "Version 1.0.0"
cd - > /dev/null

output=$(QUADRATE_PATH="$TEST_CACHE_DIR/cache" "$QUADPM" get "$TEST_BAD_C_REPO@v1.0.0" 2>&1)
status=$?

# A module whose C sources did not compile is not installed: nothing may be
# left behind for the next run to mistake for a finished install.
if [ -z "$(find "$TEST_CACHE_DIR/cache" -name "test-bad-c-repo@*" -print -quit 2>/dev/null)" ]; then
    pass "No checkout is left behind when C compilation fails"
else
    fail "A failed build left its checkout behind" "$(find "$TEST_CACHE_DIR/cache" -name "test-bad-c-repo@*")"
fi

output2=$(QUADRATE_PATH="$TEST_CACHE_DIR/cache" "$QUADPM" get "$TEST_BAD_C_REPO@v1.0.0" 2>&1)
if [ $? -ne 0 ] && ! echo "$output2" | grep -q "Module already exists"; then
    pass "A second get after a failed build does not report success"
else
    fail "A second get after a failed build reported the module as installed" "$output2"
fi

if echo "$output" | grep -q "✗ Failed to compile"; then
    pass "C compilation errors are reported"
else
    fail "C compilation error not clearly reported" "$output"
fi

if [ $status -ne 0 ] && ! echo "$output" | grep -q "Success!"; then
    pass "get does not claim success when C compilation fails"
else
    fail "get claimed success for a module whose C sources do not compile" "$output"
fi

# Test 14: XDG_DATA_HOME support
echo ""
echo "Test 14: XDG_DATA_HOME support"
XDG_DIR="$TEST_CACHE_DIR/xdg-test"
if output=$(XDG_DATA_HOME="$XDG_DIR" "$QUADPM" list 2>&1); then
    if echo "$output" | grep -q "$XDG_DIR/quadrate/modules"; then
        pass "Respects XDG_DATA_HOME"
    else
        fail "XDG_DATA_HOME not used" "$output"
    fi
else
    fail "List with XDG_DATA_HOME failed" ""
fi

# Test 15: QUADRATE_PATH override
echo ""
echo "Test 15: QUADRATE_PATH override"
CUSTOM_CACHE="$TEST_CACHE_DIR/custom-cache"
if output=$(QUADRATE_PATH="$CUSTOM_CACHE" "$QUADPM" list 2>&1); then
    if echo "$output" | grep -q "$CUSTOM_CACHE"; then
        pass "Respects QUADRATE_PATH"
    else
        fail "QUADRATE_PATH not used" "$output"
    fi
else
    fail "List with QUADRATE_PATH failed" ""
fi

# ============================================
# Lockfile Tests
# ============================================

# Test 16: install --frozen without lockfile
echo ""
echo "Test 16: install --frozen without lockfile"
LOCKFILE_TEST_DIR="$TEST_CACHE_DIR/lockfile-test"
mkdir -p "$LOCKFILE_TEST_DIR"
cat > "$LOCKFILE_TEST_DIR/qd.json" << 'EOF'
{
  "name": "lockfile-test",
  "dependencies": {
    "testmod": "./testmod"
  }
}
EOF
mkdir -p "$LOCKFILE_TEST_DIR/testmod"
echo "fn test() { 1 }" > "$LOCKFILE_TEST_DIR/testmod/module.qd"

cd "$LOCKFILE_TEST_DIR"
if output=$("$QUADPM" install --frozen 2>&1); then
    fail "Should fail without lockfile" "$output"
else
    if echo "$output" | grep -q "requires qd.lock"; then
        pass "install --frozen fails without lockfile"
    else
        fail "Error message unclear" "$output"
    fi
fi
cd - > /dev/null

# Test 17: install creates lockfile
echo ""
echo "Test 17: install creates lockfile"
cd "$LOCKFILE_TEST_DIR"
if output=$("$QUADPM" install 2>&1); then
    if [ -f "qd.lock" ]; then
        if grep -q '"version": 1' qd.lock; then
            if grep -q '"testmod"' qd.lock; then
                pass "install creates valid lockfile"
            else
                fail "Lockfile missing dependency" "$(cat qd.lock)"
            fi
        else
            fail "Lockfile missing version" "$(cat qd.lock)"
        fi
    else
        fail "Lockfile not created" "$output"
    fi
else
    fail "Install command failed" "$output"
fi
cd - > /dev/null

# Test 18: install --frozen with valid lockfile
echo ""
echo "Test 18: install --frozen with valid lockfile"
cd "$LOCKFILE_TEST_DIR"
if output=$("$QUADPM" install --frozen 2>&1); then
    if echo "$output" | grep -q "Installing from lockfile"; then
        pass "install --frozen works with valid lockfile"
    else
        fail "Should indicate lockfile usage" "$output"
    fi
else
    fail "install --frozen failed with valid lockfile" "$output"
fi
cd - > /dev/null

# Test 19: install --frozen with outdated lockfile (missing dep)
echo ""
echo "Test 19: install --frozen with outdated lockfile"
cd "$LOCKFILE_TEST_DIR"
# Add new dependency to qd.json but not to lockfile
mkdir -p "$LOCKFILE_TEST_DIR/newmod"
echo "fn new() { 2 }" > "$LOCKFILE_TEST_DIR/newmod/module.qd"
cat > "$LOCKFILE_TEST_DIR/qd.json" << 'EOF'
{
  "name": "lockfile-test",
  "dependencies": {
    "testmod": "./testmod",
    "newmod": "./newmod"
  }
}
EOF
if output=$("$QUADPM" install --frozen 2>&1); then
    fail "Should fail with outdated lockfile" "$output"
else
    if echo "$output" | grep -q "not in the lockfile"; then
        pass "install --frozen detects outdated lockfile"
    else
        fail "Error message unclear" "$output"
    fi
fi
cd - > /dev/null

# Test 20: lock command generates lockfile
echo ""
echo "Test 20: lock command generates lockfile"
cd "$LOCKFILE_TEST_DIR"
rm -f qd.lock
if output=$("$QUADPM" lock 2>&1); then
    if [ -f "qd.lock" ]; then
        if grep -q '"newmod"' qd.lock && grep -q '"testmod"' qd.lock; then
            pass "lock command generates complete lockfile"
        else
            fail "Lockfile incomplete" "$(cat qd.lock)"
        fi
    else
        fail "Lockfile not created" "$output"
    fi
else
    fail "lock command failed" "$output"
fi
cd - > /dev/null

# Test 21: lock command with missing dependencies
echo ""
echo "Test 21: lock command with missing dependencies"
LOCK_MISSING_DIR="$TEST_CACHE_DIR/lock-missing-test"
mkdir -p "$LOCK_MISSING_DIR"
cat > "$LOCK_MISSING_DIR/qd.json" << 'EOF'
{
  "name": "lock-missing-test",
  "dependencies": {
    "nonexistent": "./nonexistent"
  }
}
EOF
cd "$LOCK_MISSING_DIR"
if output=$("$QUADPM" lock 2>&1); then
    fail "Should report missing dependencies" "$output"
else
    if echo "$output" | grep -q "not found\|not installed"; then
        pass "lock command reports missing dependencies"
    else
        fail "Error message unclear" "$output"
    fi
fi
cd - > /dev/null

# Test 22: lockfile with git dependency (using test repo)
echo ""
echo "Test 22: lockfile with git dependency"
LOCK_GIT_DIR="$TEST_CACHE_DIR/lock-git-test"
mkdir -p "$LOCK_GIT_DIR"
# Use file:// protocol to ensure it's treated as a git URL, not a local path
cat > "$LOCK_GIT_DIR/qd.json" << EOF
{
  "name": "lock-git-test",
  "dependencies": {
    "test-repo": "file://$TEST_REPO@v1.0.0"
  }
}
EOF
cd "$LOCK_GIT_DIR"
if output=$(QUADRATE_PATH="$TEST_CACHE_DIR/cache" "$QUADPM" install 2>&1); then
    if [ -f "qd.lock" ]; then
        if grep -q '"resolved":' qd.lock; then
            pass "lockfile records git commit hash"
        else
            fail "Lockfile missing resolved commit" "$(cat qd.lock)"
        fi
    else
        fail "Lockfile not created for git dep" "$output"
    fi
else
    fail "Install with git dep failed" "$output"
fi
cd - > /dev/null

# Test 23: Transitive dependencies
echo ""
echo "Test 23: Transitive dependencies"
TRANSITIVE_DIR="$TEST_CACHE_DIR/transitive-test"
mkdir -p "$TRANSITIVE_DIR/module_c" "$TRANSITIVE_DIR/module_b" "$TRANSITIVE_DIR/module_a" "$TRANSITIVE_DIR/main"

# Module C (leaf)
echo "fn c_func() { 100 }" > "$TRANSITIVE_DIR/module_c/module.qd"

# Module B depends on C
echo "fn b_func() { 200 }" > "$TRANSITIVE_DIR/module_b/module.qd"
cat > "$TRANSITIVE_DIR/module_b/qd.json" << 'EOF'
{
  "name": "module_b",
  "dependencies": {
    "module_c": "../module_c"
  }
}
EOF

# Module A depends on B
echo "fn a_func() { 300 }" > "$TRANSITIVE_DIR/module_a/module.qd"
cat > "$TRANSITIVE_DIR/module_a/qd.json" << 'EOF'
{
  "name": "module_a",
  "dependencies": {
    "module_b": "../module_b"
  }
}
EOF

# Main depends on A
cat > "$TRANSITIVE_DIR/main/qd.json" << 'EOF'
{
  "name": "main",
  "dependencies": {
    "module_a": "../module_a"
  }
}
EOF

cd "$TRANSITIVE_DIR/main"
if output=$("$QUADPM" install 2>&1); then
    # Check that all 3 modules were installed (A, B, C)
    if echo "$output" | grep -q "3 dependencies installed"; then
        if grep -q '"module_c"' qd.lock; then
            pass "Transitive dependencies resolved correctly"
        else
            fail "Transitive dep (module_c) not in lockfile" "$(cat qd.lock)"
        fi
    else
        fail "Should install 3 dependencies (1 direct + 2 transitive)" "$output"
    fi
else
    fail "Install with transitive deps failed" "$output"
fi
cd - > /dev/null

# Test 24: Diamond dependencies (A depends on B and C, both depend on D)
echo ""
echo "Test 24: Diamond dependencies"
DIAMOND_DIR="$TEST_CACHE_DIR/diamond-test"
mkdir -p "$DIAMOND_DIR/mod_d" "$DIAMOND_DIR/mod_c" "$DIAMOND_DIR/mod_b" "$DIAMOND_DIR/mod_a" "$DIAMOND_DIR/main"

# Module D (leaf - shared dependency)
echo "fn d_func() { 400 }" > "$DIAMOND_DIR/mod_d/module.qd"

# Module C depends on D
echo "fn c_func() { 300 }" > "$DIAMOND_DIR/mod_c/module.qd"
cat > "$DIAMOND_DIR/mod_c/qd.json" << 'EOF'
{
  "name": "mod_c",
  "dependencies": {
    "mod_d": "../mod_d"
  }
}
EOF

# Module B depends on D
echo "fn b_func() { 200 }" > "$DIAMOND_DIR/mod_b/module.qd"
cat > "$DIAMOND_DIR/mod_b/qd.json" << 'EOF'
{
  "name": "mod_b",
  "dependencies": {
    "mod_d": "../mod_d"
  }
}
EOF

# Module A depends on B and C
echo "fn a_func() { 100 }" > "$DIAMOND_DIR/mod_a/module.qd"
cat > "$DIAMOND_DIR/mod_a/qd.json" << 'EOF'
{
  "name": "mod_a",
  "dependencies": {
    "mod_b": "../mod_b",
    "mod_c": "../mod_c"
  }
}
EOF

# Main depends on A
cat > "$DIAMOND_DIR/main/qd.json" << 'EOF'
{
  "name": "main",
  "dependencies": {
    "mod_a": "../mod_a"
  }
}
EOF

cd "$DIAMOND_DIR/main"
if output=$("$QUADPM" install 2>&1); then
    # Should install 4 unique deps: A, B, C, D (D only once despite diamond)
    if echo "$output" | grep -q "4 dependencies installed"; then
        # Check D appears exactly once in lockfile
        d_count=$(grep -c '"mod_d"' qd.lock)
        if [ "$d_count" -eq 1 ]; then
            pass "Diamond dependencies deduplicated correctly"
        else
            fail "Module D should appear exactly once in lockfile" "count=$d_count"
        fi
    else
        fail "Should install 4 dependencies" "$output"
    fi
else
    fail "Install with diamond deps failed" "$output"
fi
cd - > /dev/null

# Test 25: Deep dependency chain (5 levels)
echo ""
echo "Test 25: Deep dependency chain (5 levels)"
DEEP_DIR="$TEST_CACHE_DIR/deep-test"
mkdir -p "$DEEP_DIR/level5" "$DEEP_DIR/level4" "$DEEP_DIR/level3" "$DEEP_DIR/level2" "$DEEP_DIR/level1" "$DEEP_DIR/main"

# Level 5 (deepest - no deps)
echo "fn level5() { 5 }" > "$DEEP_DIR/level5/module.qd"

# Level 4 depends on 5
echo "fn level4() { 4 }" > "$DEEP_DIR/level4/module.qd"
cat > "$DEEP_DIR/level4/qd.json" << 'EOF'
{
  "name": "level4",
  "dependencies": { "level5": "../level5" }
}
EOF

# Level 3 depends on 4
echo "fn level3() { 3 }" > "$DEEP_DIR/level3/module.qd"
cat > "$DEEP_DIR/level3/qd.json" << 'EOF'
{
  "name": "level3",
  "dependencies": { "level4": "../level4" }
}
EOF

# Level 2 depends on 3
echo "fn level2() { 2 }" > "$DEEP_DIR/level2/module.qd"
cat > "$DEEP_DIR/level2/qd.json" << 'EOF'
{
  "name": "level2",
  "dependencies": { "level3": "../level3" }
}
EOF

# Level 1 depends on 2
echo "fn level1() { 1 }" > "$DEEP_DIR/level1/module.qd"
cat > "$DEEP_DIR/level1/qd.json" << 'EOF'
{
  "name": "level1",
  "dependencies": { "level2": "../level2" }
}
EOF

# Main depends on level1
cat > "$DEEP_DIR/main/qd.json" << 'EOF'
{
  "name": "main",
  "dependencies": { "level1": "../level1" }
}
EOF

cd "$DEEP_DIR/main"
if output=$("$QUADPM" install 2>&1); then
    if echo "$output" | grep -q "5 dependencies installed"; then
        # Verify deepest level is in lockfile
        if grep -q '"level5"' qd.lock; then
            pass "Deep dependency chain resolved (5 levels)"
        else
            fail "Deepest dependency not in lockfile" "$(cat qd.lock)"
        fi
    else
        fail "Should install 5 dependencies" "$output"
    fi
else
    fail "Install with deep deps failed" "$output"
fi
cd - > /dev/null

# Test 26: Multiple direct deps with shared transitive
echo ""
echo "Test 26: Multiple direct deps with shared transitive"
SHARED_DIR="$TEST_CACHE_DIR/shared-test"
mkdir -p "$SHARED_DIR/shared" "$SHARED_DIR/dep_x" "$SHARED_DIR/dep_y" "$SHARED_DIR/main"

# Shared module (used by both X and Y)
echo "fn shared_func() { 999 }" > "$SHARED_DIR/shared/module.qd"

# Dep X depends on shared
echo "fn x_func() { 1 }" > "$SHARED_DIR/dep_x/module.qd"
cat > "$SHARED_DIR/dep_x/qd.json" << 'EOF'
{
  "name": "dep_x",
  "dependencies": { "shared": "../shared" }
}
EOF

# Dep Y depends on shared
echo "fn y_func() { 2 }" > "$SHARED_DIR/dep_y/module.qd"
cat > "$SHARED_DIR/dep_y/qd.json" << 'EOF'
{
  "name": "dep_y",
  "dependencies": { "shared": "../shared" }
}
EOF

# Main depends on both X and Y directly
cat > "$SHARED_DIR/main/qd.json" << 'EOF'
{
  "name": "main",
  "dependencies": {
    "dep_x": "../dep_x",
    "dep_y": "../dep_y"
  }
}
EOF

cd "$SHARED_DIR/main"
if output=$("$QUADPM" install 2>&1); then
    # Should install 3 deps: X, Y, shared (shared only once)
    if echo "$output" | grep -q "3 dependencies installed"; then
        shared_count=$(grep -c '"shared"' qd.lock)
        if [ "$shared_count" -eq 1 ]; then
            pass "Shared transitive dep installed once"
        else
            fail "Shared dep should appear once" "count=$shared_count"
        fi
    else
        fail "Should install 3 dependencies" "$output"
    fi
else
    fail "Install with shared deps failed" "$output"
fi
cd - > /dev/null

# Test 27: Re-install with existing transitive deps
echo ""
echo "Test 27: Re-install with existing transitive deps"
cd "$SHARED_DIR/main"
rm -f qd.lock
if output=$("$QUADPM" install 2>&1); then
    # Run install again - should use lockfile and succeed
    if output2=$("$QUADPM" install 2>&1); then
        # For local deps, it uses lockfile on second run
        if echo "$output2" | grep -q "Installing from lockfile\|3 dependencies installed"; then
            pass "Re-install handles existing transitive deps"
        else
            fail "Should complete successfully" "$output2"
        fi
    else
        fail "Re-install failed" "$output2"
    fi
else
    fail "Initial install failed" "$output"
fi
cd - > /dev/null

# Test 28: Transitive dep with empty dependencies
echo ""
echo "Test 28: Transitive dep with qd.json but no dependencies"
EMPTY_DEPS_DIR="$TEST_CACHE_DIR/empty-deps-test"
mkdir -p "$EMPTY_DEPS_DIR/leaf" "$EMPTY_DEPS_DIR/middle" "$EMPTY_DEPS_DIR/main"

# Leaf has qd.json but empty dependencies
echo "fn leaf_func() { 1 }" > "$EMPTY_DEPS_DIR/leaf/module.qd"
cat > "$EMPTY_DEPS_DIR/leaf/qd.json" << 'EOF'
{
  "name": "leaf",
  "dependencies": {}
}
EOF

# Middle depends on leaf
echo "fn middle_func() { 2 }" > "$EMPTY_DEPS_DIR/middle/module.qd"
cat > "$EMPTY_DEPS_DIR/middle/qd.json" << 'EOF'
{
  "name": "middle",
  "dependencies": { "leaf": "../leaf" }
}
EOF

# Main depends on middle
cat > "$EMPTY_DEPS_DIR/main/qd.json" << 'EOF'
{
  "name": "main",
  "dependencies": { "middle": "../middle" }
}
EOF

cd "$EMPTY_DEPS_DIR/main"
if output=$("$QUADPM" install 2>&1); then
    if echo "$output" | grep -q "2 dependencies installed"; then
        pass "Handles qd.json with empty dependencies"
    else
        fail "Should install 2 dependencies" "$output"
    fi
else
    fail "Install failed" "$output"
fi
cd - > /dev/null

# Test 29: Transitive dep without qd.json (pure Quadrate module)
echo ""
echo "Test 29: Transitive dep without qd.json"
PURE_DIR="$TEST_CACHE_DIR/pure-test"
mkdir -p "$PURE_DIR/pure_leaf" "$PURE_DIR/wrapper" "$PURE_DIR/main"

# Pure leaf - only module.qd, no qd.json
echo "fn pure_func() { 42 }" > "$PURE_DIR/pure_leaf/module.qd"

# Wrapper depends on pure_leaf
echo "fn wrapper_func() { 1 }" > "$PURE_DIR/wrapper/module.qd"
cat > "$PURE_DIR/wrapper/qd.json" << 'EOF'
{
  "name": "wrapper",
  "dependencies": { "pure_leaf": "../pure_leaf" }
}
EOF

# Main depends on wrapper
cat > "$PURE_DIR/main/qd.json" << 'EOF'
{
  "name": "main",
  "dependencies": { "wrapper": "../wrapper" }
}
EOF

cd "$PURE_DIR/main"
if output=$("$QUADPM" install 2>&1); then
    if echo "$output" | grep -q "2 dependencies installed"; then
        if grep -q '"pure_leaf"' qd.lock; then
            pass "Handles transitive dep without qd.json"
        else
            fail "Pure leaf not in lockfile" "$(cat qd.lock)"
        fi
    else
        fail "Should install 2 dependencies" "$output"
    fi
else
    fail "Install failed" "$output"
fi
cd - > /dev/null

# Test 30: Frozen install with transitive deps in lockfile
echo ""
echo "Test 30: Frozen install with transitive deps"
cd "$PURE_DIR/main"
# First create lockfile
"$QUADPM" install > /dev/null 2>&1
# Now try frozen install
if output=$("$QUADPM" install --frozen 2>&1); then
    if echo "$output" | grep -q "Installing from lockfile"; then
        pass "Frozen install works with transitive deps"
    else
        fail "Should use lockfile" "$output"
    fi
else
    fail "Frozen install failed" "$output"
fi
cd - > /dev/null

# Test 31: Namespace registration
echo ""
echo "Test 31: Namespace registration"
NAMESPACE_DIR="$TEST_CACHE_DIR/namespace-test"
mkdir -p "$NAMESPACE_DIR/mylib"

# Create a module with custom namespace
echo "fn lib_func() { 1 }" > "$NAMESPACE_DIR/mylib/module.qd"
cat > "$NAMESPACE_DIR/mylib/qd.json" << 'EOF'
{
  "name": "mylib",
  "namespace": "ml"
}
EOF
cd "$NAMESPACE_DIR/mylib"
git init -q
git config user.name "Test User"
git config user.email "test@example.com"
git config commit.gpgSign false
git config tag.gpgSign false
git add .
git commit -q -m "Initial"
git tag -a v1.0.0 -m "v1.0.0"
cd - > /dev/null

if output=$(QUADRATE_PATH="$TEST_CACHE_DIR/cache" "$QUADPM" get "$NAMESPACE_DIR/mylib@v1.0.0" 2>&1); then
    if echo "$output" | grep -q "Namespace 'ml' registered"; then
        # Check that symlink was created
        if [ -L "$TEST_CACHE_DIR/cache/_namespaces/ml" ]; then
            pass "Namespace registered with symlink"
        else
            fail "Namespace symlink not created" "$output"
        fi
    else
        fail "Namespace not registered" "$output"
    fi
else
    fail "Installation failed" "$output"
fi

# Test 32: Namespace from module name (no explicit namespace)
echo ""
echo "Test 32: Namespace defaults to module name"
mkdir -p "$NAMESPACE_DIR/anotherlib"
echo "fn another_func() { 2 }" > "$NAMESPACE_DIR/anotherlib/module.qd"
cat > "$NAMESPACE_DIR/anotherlib/qd.json" << 'EOF'
{
  "name": "anotherlib"
}
EOF
cd "$NAMESPACE_DIR/anotherlib"
git init -q
git config user.name "Test User"
git config user.email "test@example.com"
git config commit.gpgSign false
git config tag.gpgSign false
git add .
git commit -q -m "Initial"
git tag -a v1.0.0 -m "v1.0.0"
cd - > /dev/null

if output=$(QUADRATE_PATH="$TEST_CACHE_DIR/cache" "$QUADPM" get "$NAMESPACE_DIR/anotherlib@v1.0.0" 2>&1); then
    if echo "$output" | grep -q "Namespace 'anotherlib' registered"; then
        if [ -L "$TEST_CACHE_DIR/cache/_namespaces/anotherlib" ]; then
            pass "Namespace defaults to module name"
        else
            fail "Namespace symlink not created" "$output"
        fi
    else
        fail "Namespace not registered" "$output"
    fi
else
    fail "Installation failed" "$output"
fi

# Test 33: Namespace conflict warning
echo ""
echo "Test 33: Namespace conflict warning"
mkdir -p "$NAMESPACE_DIR/conflicting"
echo "fn conflict_func() { 3 }" > "$NAMESPACE_DIR/conflicting/module.qd"
# Use same namespace "ml" as Test 31
cat > "$NAMESPACE_DIR/conflicting/qd.json" << 'EOF'
{
  "name": "conflicting",
  "namespace": "ml"
}
EOF
cd "$NAMESPACE_DIR/conflicting"
git init -q
git config user.name "Test User"
git config user.email "test@example.com"
git config commit.gpgSign false
git config tag.gpgSign false
git add .
git commit -q -m "Initial"
git tag -a v1.0.0 -m "v1.0.0"
cd - > /dev/null

if output=$(QUADRATE_PATH="$TEST_CACHE_DIR/cache" "$QUADPM" get "$NAMESPACE_DIR/conflicting@v1.0.0" 2>&1); then
    if echo "$output" | grep -q "namespace 'ml' is also claimed by"; then
        if echo "$output" | grep -q "Use full path"; then
            pass "Namespace conflict detected with instructions"
        else
            fail "Missing disambiguation instructions" "$output"
        fi
    else
        fail "Namespace conflict not detected" "$output"
    fi
else
    fail "Installation failed" "$output"
fi

# Tests 33b-33d: a program uses what quadpm installed. The compiler, the validator and the
# language server resolve `use` through one search (lib/qc/module_resolver), and these are
# what it is for: before, the validator looked for packages in a directory quadpm no longer
# writes, and nothing here compiled a program against an installed package at all.
QUADC="${QUADC:-$(pwd)/dist/bin/quadc}"
compile_and_run() { # compile_and_run <dir> <source>: prints the program's output, or its errors
    printf '%s\n' "$2" > "$1/main.qd"
    (cd "$1" && QUADRATE_PATH="$TEST_CACHE_DIR/cache" QUADRATE_ROOT="$(pwd)/dist/share/quadrate" \
        QUADRATE_LIBDIR="$(pwd)/dist/lib" "$QUADC" main.qd -r 2>&1)
}
mkdir -p "$NAMESPACE_DIR/greeter" "$TEST_CACHE_DIR/program"
printf 'pub fn hello( -- s:str) {\n\t"hello from greeter"\n}\n' > "$NAMESPACE_DIR/greeter/greeter.qd"
printf '{\n  "name": "greeter",\n  "namespace": "gr"\n}\n' > "$NAMESPACE_DIR/greeter/qd.json"
(cd "$NAMESPACE_DIR/greeter" && git init -q && git -c user.name=t -c user.email=t@t -c commit.gpgSign=false add . &&
    git -c user.name=t -c user.email=t@t -c commit.gpgSign=false commit -q -m init &&
    git -c user.name=t -c user.email=t@t -c tag.gpgSign=false tag -a v1.0.0 -m v1.0.0)
QUADRATE_PATH="$TEST_CACHE_DIR/cache" "$QUADPM" get "$NAMESPACE_DIR/greeter@v1.0.0" > /dev/null 2>&1

echo ""
echo "Test 33b: A program uses an installed package by its namespace"
output=$(compile_and_run "$TEST_CACHE_DIR/program" 'use gr
fn main() {
	gr::hello print nl
}')
if [ "$output" = "hello from greeter" ]; then
    pass "use gr finds the package installed as greeter"
else
    fail "Installed package not found by namespace" "$output"
fi

echo ""
echo "Test 33c: A namespace two packages claim is an error naming both"
output=$(compile_and_run "$TEST_CACHE_DIR/program" 'use ml
fn main() {
}')
if echo "$output" | grep -q "Ambiguous module 'ml'" && echo "$output" | grep -q "use local/.*/mylib" &&
        echo "$output" | grep -q "use local/.*/conflicting"; then
    pass "Ambiguous namespace reported with both full paths"
else
    fail "Ambiguous namespace not reported" "$output"
fi

echo ""
echo "Test 33d: A full-path import is found, and refused by name until it can be compiled"
GREETER_PATH="local${NAMESPACE_DIR}/greeter"
output=$(compile_and_run "$TEST_CACHE_DIR/program" "use \"$GREETER_PATH\"
fn main() {
	gr::hello print nl
}")
if echo "$output" | grep -q "a full-path import cannot be compiled yet; write 'use gr'"; then
    pass "Full-path import resolved to its namespace and reported"
else
    fail "Full-path import not resolved" "$output"
fi

# Test 34: Go-style directory structure
echo ""
echo "Test 34: Go-style directory structure"
# Check that the directory structure uses host/path format
# For git URLs it should be like: github.com/user/repo@version
# For local paths it should be like: local/path/to/repo@version
if find "$TEST_CACHE_DIR/cache" -type d -name "mylib@v1.0.0" | grep -q "local/"; then
    pass "Go-style directory structure for local paths"
else
    fail "Wrong directory structure" "$(find "$TEST_CACHE_DIR/cache" -type d -name '*@*')"
fi

# Test 35: List shows namespaces
echo ""
echo "Test 35: List command shows namespaces"
if output=$(QUADRATE_PATH="$TEST_CACHE_DIR/cache" "$QUADPM" list 2>&1); then
    if echo "$output" | grep -q "namespace:"; then
        if echo "$output" | grep -q "Registered namespaces:"; then
            pass "List command shows namespaces"
        else
            fail "Namespace section not shown" "$output"
        fi
    else
        fail "Namespace info not shown in list" "$output"
    fi
else
    fail "List command failed" "$output"
fi

# ============================================
# Frozen lockfile integrity (git dependencies)
# ============================================
# The lockfile tests above all use local-path deps, which return before any git
# logic runs. These drive the git path, where the lockfile pins a commit but the
# ref actually cloned is symbolic and can move underneath it.

# Test 36: install --frozen rejects a moved tag on a clean machine
echo ""
echo "Test 36: install --frozen rejects a moved tag"
GIT_TEST_DIR="$TEST_CACHE_DIR/frozen-git"
GIT_UPSTREAM="$GIT_TEST_DIR/upstream"
GIT_PROJ="$GIT_TEST_DIR/proj"
GIT_MODULES="$GIT_TEST_DIR/modules"
mkdir -p "$GIT_UPSTREAM" "$GIT_PROJ" "$GIT_MODULES"

git -C "$GIT_UPSTREAM" init -q -b main .
git -C "$GIT_UPSTREAM" config user.email test@example.com
git -C "$GIT_UPSTREAM" config user.name test
# The six other throwaway repos in this file disable signing; this one did not,
# so on a machine with commit.gpgsign set globally the commit below blocked on
# pinentry for 60 seconds and then failed, taking tests 36 and 37 with it.
git -C "$GIT_UPSTREAM" config commit.gpgSign false
git -C "$GIT_UPSTREAM" config tag.gpgSign false
echo 'fn good( -- x:i64) { 1 }' > "$GIT_UPSTREAM/module.qd"
echo '{"name": "pinned", "version": "1.0.0"}' > "$GIT_UPSTREAM/qd.json"
git -C "$GIT_UPSTREAM" add -A
git -C "$GIT_UPSTREAM" commit -qm "good"
git -C "$GIT_UPSTREAM" tag -a v1.0.0 -m v1.0.0
GOOD_COMMIT=$(git -C "$GIT_UPSTREAM" rev-parse HEAD)

cat > "$GIT_PROJ/qd.json" << EOF
{
  "name": "frozen-git-test",
  "dependencies": {
    "pinned": "file://$GIT_UPSTREAM@v1.0.0"
  }
}
EOF

cd "$GIT_PROJ"
QUADRATE_PATH="$GIT_MODULES" "$QUADPM" install > /dev/null 2>&1

if ! grep -q "$GOOD_COMMIT" qd.lock 2>/dev/null; then
    fail "Lockfile did not pin the original commit" "$(cat qd.lock 2>/dev/null)"
else
    # Move the tag to a different commit, then wipe the module cache so the
    # fresh-clone path runs -- a clean machine restoring from the lockfile.
    echo 'fn moved( -- x:i64) { 666 }' > "$GIT_UPSTREAM/module.qd"
    git -C "$GIT_UPSTREAM" add -A
    git -C "$GIT_UPSTREAM" commit -qm "moved"
    git -C "$GIT_UPSTREAM" tag -f -a v1.0.0 -m v1.0.0 > /dev/null 2>&1
    rm -rf "$GIT_MODULES"; mkdir -p "$GIT_MODULES"

    if output=$(QUADRATE_PATH="$GIT_MODULES" "$QUADPM" install --frozen 2>&1); then
        fail "Frozen install accepted a moved tag" "$output"
    elif echo "$output" | grep -q "Commit mismatch (frozen)"; then
        if [ -z "$(find "$GIT_MODULES" -name module.qd 2>/dev/null)" ]; then
            pass "install --frozen rejects a moved tag and removes the clone"
        else
            fail "Rejected but left the clone on disk" "$output"
        fi
    else
        fail "Error message unclear" "$output"
    fi
fi
cd - > /dev/null

# Test 37: install --frozen still accepts a tag that has not moved
echo ""
echo "Test 37: install --frozen accepts an unmoved tag"
cd "$GIT_PROJ"
git -C "$GIT_UPSTREAM" tag -f -a v1.0.0 -m v1.0.0 "$GOOD_COMMIT" > /dev/null 2>&1
rm -rf "$GIT_MODULES"; mkdir -p "$GIT_MODULES"
if output=$(QUADRATE_PATH="$GIT_MODULES" "$QUADPM" install --frozen 2>&1); then
    installed=$(find "$GIT_MODULES" -name module.qd 2>/dev/null | head -1)
    if [ -n "$installed" ] && grep -q "fn good" "$installed"; then
        pass "install --frozen installs the pinned commit"
    else
        fail "Wrong content installed" "$output"
    fi
else
    fail "Frozen install failed on an unmoved tag" "$output"
fi
cd - > /dev/null


echo ""
echo "Test 38: prebuild script runs for the module you are in"
mkdir -p "$TEST_CACHE_DIR/hook_local"
cd "$TEST_CACHE_DIR/hook_local"
cat > qd.json <<'JSON'
{
	"name": "hooklocal",
	"scripts": { "prebuild": "mkdir -p src && echo 'int generated(void){return 1;}' > src/gen.c" }
}
JSON
output=$("$QUADPM" build 2>&1)
if [ -f src/gen.c ] && echo "$output" | grep -q "Prebuild finished"; then
    pass "prebuild runs before the src/ check, so it can create src/"
else
    fail "prebuild did not run for a local module" "$output"
fi
cd - > /dev/null

echo ""
echo "Test 39: a failing prebuild script fails the build"
mkdir -p "$TEST_CACHE_DIR/hook_bad"
cd "$TEST_CACHE_DIR/hook_bad"
printf '{\n\t"name": "hookbad",\n\t"scripts": { "prebuild": "exit 3" }\n}\n' > qd.json
output=$("$QUADPM" build 2>&1)
status=$?
if [ $status -ne 0 ] && echo "$output" | grep -q "Prebuild script failed"; then
    pass "a failing prebuild script fails the build"
else
    fail "A failing prebuild script did not fail the build" "$output"
fi
cd - > /dev/null

echo ""
echo "Test 40: a fetched module's prebuild script runs by default"
mkdir -p "$TEST_CACHE_DIR/hook_remote"
cd "$TEST_CACHE_DIR/hook_remote"
cat > qd.json <<'JSON'
{
	"name": "hookremote",
	"scripts": { "prebuild": "mkdir -p src && echo 'int fetched(void){return 1;}' > src/gen.c" }
}
JSON
echo "fn nothing() {}" > hookremote.qd
git init -q . && git add -A && git -c user.email=t@t -c user.name=t commit -qm init > /dev/null 2>&1
export QUADRATE_PATH="$TEST_CACHE_DIR/hook_modules"
output=$("$QUADPM" get "file://$TEST_CACHE_DIR/hook_remote" 2>&1)
if echo "$output" | grep -q "Prebuild finished" && echo "$output" | grep -q "mkdir -p src"; then
    pass "a fetched module's script runs, and the command is echoed"
else
    fail "A fetched module's script did not run" "$output"
fi

echo ""
echo "Test 41: --no-scripts skips it without failing"
rm -rf "$TEST_CACHE_DIR/hook_modules"
output=$("$QUADPM" get "file://$TEST_CACHE_DIR/hook_remote" --no-scripts 2>&1)
status=$?
if [ $status -eq 0 ] && echo "$output" | grep -q "Skipping prebuild script"; then
    pass "--no-scripts skips the script and still succeeds"
else
    fail "--no-scripts did not skip cleanly" "$output"
fi
unset QUADRATE_PATH
cd - > /dev/null


echo ""
echo "Test 42: native.cflags reach the compiler"
mkdir -p "$TEST_CACHE_DIR/cflags/src"
cd "$TEST_CACHE_DIR/cflags"
cat > qd.json <<'JSON'
{
	"name": "cflagsmod",
	"native": { "cflags": ["-DANSWER=42"] }
}
JSON
cat > src/a.c <<'CSRC'
#ifndef ANSWER
#error "cflags did not reach the compiler"
#endif
int answer(void) { return ANSWER; }
CSRC
output=$("$QUADPM" build 2>&1)
if [ -f lib/libcflagsmod_static.a ] && echo "$output" | grep -q "Compile flags"; then
    pass "native.cflags are passed to the compiler and reported"
else
    fail "cflags did not reach the compiler" "$output"
fi

rm -rf lib
printf '{\n\t"name": "cflagsmod"\n}\n' > qd.json
output=$("$QUADPM" build 2>&1)
if [ ! -f lib/libcflagsmod_static.a ]; then
    pass "without them the same source fails, so the check means something"
else
    fail "Build succeeded without the flag it needs" "$output"
fi
cd - > /dev/null


echo ""
echo "Test 43: update visits each module once"
mkdir -p "$TEST_CACHE_DIR/upd_src"
cd "$TEST_CACHE_DIR/upd_src"
printf '{\n\t"name": "updonce"\n}\n' > qd.json
echo "fn nothing() {}" > updonce.qd
git init -q . && git add -A && git -c user.email=t@t -c user.name=t commit -qm init > /dev/null 2>&1
export QUADRATE_PATH="$TEST_CACHE_DIR/upd_modules"
"$QUADPM" get "file://$TEST_CACHE_DIR/upd_src" > /dev/null 2>&1

# A module may leave a checkout of its own behind -- a prebuild script that
# vendors an upstream tree does. That is not a module, and neither is the
# namespace symlink pointing at this one.
installed=$(dirname "$(find "$TEST_CACHE_DIR/upd_modules" -name qd.json -path "*upd_src@*" | head -1)")
if [ ! -d "$installed" ]; then
    fail "Could not find the installed module" "$(find "$TEST_CACHE_DIR/upd_modules" -maxdepth 4)"
fi
mkdir -p "$installed/.vendor/upstream"
git init -q "$installed/.vendor/upstream"

output=$("$QUADPM" update 2>&1)
status=$?
updates=$(echo "$output" | grep -c "✓ Updated")
if [ $status -eq 0 ] && [ "$updates" -eq 1 ]; then
    pass "update walks past a module's own checkout and the namespace symlink"
else
    fail "update visited a module more than once (or failed)" "$output"
fi
unset QUADRATE_PATH
cd - > /dev/null


echo ""
echo "Test 44: a native build failure is not a success"
mkdir -p "$TEST_CACHE_DIR/broken_src/src"
cd "$TEST_CACHE_DIR/broken_src"
printf '{\n\t"name": "brokenmod"\n}\n' > qd.json
echo "fn nothing() {}" > brokenmod.qd
echo "int usr_brokenmod_hello(void* ctx) { this is not C; }" > src/broken.c
git init -q . && git add -A && git -c user.email=t@t -c user.name=t commit -qm init > /dev/null 2>&1
export QUADRATE_PATH="$TEST_CACHE_DIR/broken_modules"

output=$("$QUADPM" get "file://$TEST_CACHE_DIR/broken_src" 2>&1)
status=$?
if [ $status -ne 0 ] && ! echo "$output" | grep -q "Success!"; then
    pass "get reports a C compile failure instead of claiming success"
else
    fail "get claimed success for a module whose C sources do not compile" "$output"
fi

# Sources compile, but the library they are asked to link against does not exist
mkdir -p "$TEST_CACHE_DIR/linkfail"
cd "$TEST_CACHE_DIR/linkfail"
printf '{\n\t"name": "linkfailmod",\n\t"native": {\n\t\t"link": ["no_such_library_anywhere"]\n\t}\n}\n' > qd.json
mkdir -p src
echo "int usr_linkfailmod_hello(void* ctx) { (void)ctx; return 0; }" > src/ok.c
output=$("$QUADPM" build 2>&1)
status=$?
if [ $status -ne 0 ] && ! echo "$output" | grep -q "Build complete!"; then
    pass "build reports a link failure instead of claiming success"
else
    fail "build claimed success when the shared library failed to link" "$output"
fi
unset QUADRATE_PATH
cd - > /dev/null


# ============================================
# Regression tests for install-path, pinning and namespace handling
# ============================================

make_repo() {
    local dir="$1"
    local branch="${2:-main}"
    git -C "$dir" init -q -b "$branch" .
    git -C "$dir" config user.name "Test User"
    git -C "$dir" config user.email "test@example.com"
    git -C "$dir" config commit.gpgSign false
    git -C "$dir" config tag.gpgSign false
    git -C "$dir" add -A
    git -C "$dir" commit -qm init
}

commit_all() {
    git -C "$1" add -A
    git -C "$1" commit -qm "$2"
}

REG="$TEST_CACHE_DIR/reg"
mkdir -p "$REG"

echo ""
echo "Test 45: a URL cannot place a module outside the modules directory"
mkdir -p "$REG/esc/lib"
echo "fn f() {}" > "$REG/esc/lib/lib.qd"
make_repo "$REG/esc/lib"
export QUADRATE_PATH="$REG/esc_modules"
"$QUADPM" get "file:///../../../..$REG/esc/lib" > /dev/null 2>&1
escaped=$(find "$REG" -name "lib@*" -not -path "$REG/esc_modules/*" 2>/dev/null)
if [ -z "$escaped" ] && [ -d "$REG/esc_modules/local$REG/esc/lib@HEAD" ]; then
    pass "file:///../.. installs under the modules directory"
else
    fail "file:///../.. escaped the modules directory" "$escaped"
fi
output=$("$QUADPM" get "https://evil.invalid/../../../../x" 2>&1)
if [ $? -ne 0 ] && echo "$output" | grep -q "refusing to install outside the modules directory"; then
    pass "a remote URL with .. segments is refused before cloning"
else
    fail "a remote URL with .. segments was not refused" "$output"
fi
mkdir -p "$REG/esc_proj"
printf '{"name": "escproj", "dependencies": {"evil": "https://evil.invalid/a/../../../../x"}}\n' > "$REG/esc_proj/qd.json"
output=$(cd "$REG/esc_proj" && "$QUADPM" install 2>&1)
if [ $? -ne 0 ] && echo "$output" | grep -q "Refusing to install outside the modules directory"; then
    pass "install refuses a dependency URL with .. segments"
else
    fail "install did not refuse a dependency URL with .. segments" "$output"
fi
unset QUADRATE_PATH

echo ""
echo "Test 46: a module is not warned about its own namespace"
mkdir -p "$REG/self"
echo "fn f() {}" > "$REG/self/self.qd"
printf '{"name": "selfns"}\n' > "$REG/self/qd.json"
make_repo "$REG/self"
export QUADRATE_PATH="$REG/self_modules"
output=$("$QUADPM" get "file://$REG/self" 2>&1)
if ! echo "$output" | grep -q "also claimed"; then
    pass "no self-conflict warning for a file:// install"
else
    fail "a file:// install was warned about its own namespace" "$output"
fi
unset QUADRATE_PATH

echo ""
echo "Test 47: get only suggests 'use' when the namespace was registered"
mkdir -p "$REG/ns1" "$REG/ns2"
echo "fn a() {}" > "$REG/ns1/a.qd"
printf '{"name": "first", "namespace": "shared"}\n' > "$REG/ns1/qd.json"
make_repo "$REG/ns1"
echo "fn b() {}" > "$REG/ns2/b.qd"
printf '{"name": "second", "namespace": "shared"}\n' > "$REG/ns2/qd.json"
make_repo "$REG/ns2"
export QUADRATE_PATH="$REG/ns_modules"
output1=$("$QUADPM" get "file://$REG/ns1" 2>&1)
output2=$("$QUADPM" get "file://$REG/ns2" 2>&1)
if echo "$output1" | grep -q "use shared" && echo "$output2" | grep -q "already registered to different package" &&
    ! echo "$output2" | grep -q "^  use "; then
    pass "use line printed for the registered namespace only"
else
    fail "use line printed for an unregistered namespace" "$output2"
fi
unset QUADRATE_PATH

echo ""
echo "Test 48: remove leaves a namespace pointing at a similarly named module"
mkdir -p "$REG/rm/ab" "$REG/rm/b"
echo "fn a() {}" > "$REG/rm/ab/ab.qd"
printf '{"name": "ab", "namespace": "b"}\n' > "$REG/rm/ab/qd.json"
make_repo "$REG/rm/ab"
git -C "$REG/rm/ab" tag v1
echo "fn b() {}" > "$REG/rm/b/b.qd"
printf '{"name": "b"}\n' > "$REG/rm/b/qd.json"
make_repo "$REG/rm/b"
git -C "$REG/rm/b" tag v1
export QUADRATE_PATH="$REG/rm_modules"
"$QUADPM" get "file://$REG/rm/ab@v1" > /dev/null 2>&1
"$QUADPM" get "file://$REG/rm/b@v1" > /dev/null 2>&1
"$QUADPM" remove "b@v1" > /dev/null 2>&1
if [ -L "$REG/rm_modules/_namespaces/b" ] && readlink "$REG/rm_modules/_namespaces/b" | grep -q "/ab@v1$"; then
    pass "removing b@v1 keeps the namespace link to ab@v1"
else
    fail "removing b@v1 removed the namespace link to ab@v1" "$(ls -l "$REG/rm_modules/_namespaces" 2>&1)"
fi
unset QUADRATE_PATH

echo ""
echo "Test 49: native.cflags are checked against an allow-list"
mkdir -p "$REG/cflags/src" "$REG/cflags/include"
echo '#define FROM_HEADER 1' > "$REG/cflags/include/extra.h"
cat > "$REG/cflags/src/a.c" << 'CSRC'
#include "extra.h"
int answer(void) { return FROM_HEADER + ANSWER; }
CSRC
cd "$REG/cflags"
bad_accepted=""
for flag in "-B/tmp" "-fplugin=/tmp/x.so" "-wrapper" "-specs=/tmp/s" "--sysroot=/" "-Xclang" "-fno-integrated-as" \
    "-include" "@/tmp/flags" "-o" "-Wl,-z,now" "-I/etc" "-I../outside"; do
    printf '{"name": "cfl", "native": {"cflags": ["%s", "-DANSWER=1", "-Iinclude"]}}\n' "$flag" > qd.json
    rm -rf lib
    output=$("$QUADPM" build 2>&1)
    if [ $? -eq 0 ] || ! echo "$output" | grep -q "is not allowed"; then
        bad_accepted="$bad_accepted $flag"
    fi
done
if [ -z "$bad_accepted" ]; then
    pass "dangerous cflags are rejected with an error"
else
    fail "dangerous cflags were accepted:$bad_accepted" ""
fi
printf '{"name": "cfl", "native": {"cflags": ["-DANSWER=1", "-Iinclude", "-O2", "-std=c11", "-Wno-unused", "-fvisibility=hidden"]}}\n' > qd.json
rm -rf lib
output=$(cd / && cd "$REG/cflags" && "$QUADPM" build 2>&1)
if [ $? -eq 0 ] && [ -f lib/libcfl_static.a ]; then
    pass "safe cflags, including a relative -I inside the module, still build"
else
    fail "safe cflags were rejected" "$output"
fi
printf '{"name": "cfl", "native": {"cflags": ["-DANSWER=1", "-Iinclude"], "link": ["m -Wl,-plugin"]}}\n' > qd.json
output=$("$QUADPM" build 2>&1)
if [ $? -ne 0 ] && echo "$output" | grep -q "native.link"; then
    pass "a native.link entry that is not a library name is rejected"
else
    fail "a bogus native.link entry was accepted" "$output"
fi
cd - > /dev/null

echo ""
echo "Test 49b: lib/ must not lead outside the module"
mkdir -p "$REG/liblink/src" "$REG/liblink_outside"
echo 'int f(void) { return 1; }' > "$REG/liblink/src/a.c"
printf '{"name": "liblink"}\n' > "$REG/liblink/qd.json"
ln -s ../liblink_outside "$REG/liblink/lib"
output=$(cd "$REG/liblink" && "$QUADPM" build 2>&1)
if [ $? -ne 0 ] && echo "$output" | grep -q "resolves outside the module" && [ -z "$(ls -A "$REG/liblink_outside")" ]; then
    pass "a lib/ symlink that leaves the module is rejected and nothing is written through it"
else
    fail "a lib/ symlink that leaves the module was followed" "$output"
fi

echo ""
echo "Test 49c: build outputs do not follow symlinks shipped in lib/"
mkdir -p "$REG/outlink/src" "$REG/outlink/lib" "$REG/outlink_victims"
echo "fn f() {}" > "$REG/outlink/outlink.qd"
echo 'int f(void) { return 1; }' > "$REG/outlink/src/a.c"
printf '{"name": "outlink", "native": {"link": ["m"]}}\n' > "$REG/outlink/qd.json"
for out in a.o liboutlink.so liboutlink_static.a liboutlink_static.deps; do
    echo "precious" > "$REG/outlink_victims/$out"
    ln -s "$REG/outlink_victims/$out" "$REG/outlink/lib/$out"
done
make_repo "$REG/outlink"
export QUADRATE_PATH="$REG/outlink_modules"
output=$("$QUADPM" get "file://$REG/outlink" --no-scripts 2>&1)
status=$?
unset QUADRATE_PATH
overwritten=""
for out in a.o liboutlink.so liboutlink_static.a liboutlink_static.deps; do
    [ "$(cat "$REG/outlink_victims/$out" 2>/dev/null)" = "precious" ] || overwritten="$overwritten $out"
done
built="$REG/outlink_modules/local$REG/outlink@HEAD/lib"
if [ $status -eq 0 ] && [ -z "$overwritten" ] && [ ! -L "$built/liboutlink_static.deps" ] &&
    [ "$(cat "$built/liboutlink_static.deps")" = "-lm" ] && [ -f "$built/liboutlink_static.a" ]; then
    pass "symlinks at the output paths are replaced, their targets untouched"
else
    fail "a build output was written through a symlink:$overwritten" "$output"
fi

echo ""
echo "Test 49c2: a shipped .deps file is removed when the module has nothing to put in it"
echo "-levil" > "$REG/staledeps_victim"
for kind in file symlink; do
    root="$REG/staledeps_$kind"
    deps="$root/lib/libstaledeps_static.deps"
    mkdir -p "$root/src" "$root/lib"
    echo 'int f(void) { return 1; }' > "$root/src/a.c"
    printf '{"name": "staledeps"}\n' > "$root/qd.json"
    case $kind in
        file) echo "-levil" > "$deps" ;;
        symlink) ln -s "$REG/staledeps_victim" "$deps" ;;
    esac
    output=$(cd "$root" && "$QUADPM" build 2>&1)
    status=$?
    # -L as well as -e: -e is false for a symlink whose target is gone
    if [ $status -eq 0 ] && [ -f "$root/lib/libstaledeps_static.a" ] && [ ! -e "$deps" ] && [ ! -L "$deps" ] &&
        [ "$(cat "$REG/staledeps_victim" 2>/dev/null)" = "-levil" ]; then
        pass "a shipped .deps is removed when there is nothing to write ($kind)"
    else
        fail "a shipped .deps was kept, or its target changed ($kind)" "$output"
    fi
done

echo ""
echo "Test 49d: only library names and module libraries are taken from a dependency's .deps"
mkdir -p "$REG/tdeps/helper/lib" "$REG/tdeps/other/lib" "$REG/tdeps/user/src"
printf '{"name": "helper"}\n' > "$REG/tdeps/helper/qd.json"
touch "$REG/tdeps/helper/lib/libhelper_static.a" "$REG/tdeps/other/lib/libother_static.a"
cat > "$REG/tdeps/helper/lib/libhelper_static.deps" << DEPS
-lm
-lm; touch /tmp/x
-Wl,-plugin
touch /tmp/x
/etc/evil.a
$REG/tdeps/other/lib/libother_static.a
DEPS
echo 'int f(void) { return 1; }' > "$REG/tdeps/user/src/a.c"
printf '{"name": "user", "dependencies": {"helper": "../helper"}}\n' > "$REG/tdeps/user/qd.json"
output=$(cd "$REG/tdeps/user" && QUADRATE_PATH="$REG/tdeps_modules" "$QUADPM" build 2>&1)
lines=$(sed 's|.*/||' "$REG/tdeps/user/lib/libuser_static.deps" 2>/dev/null | tr '\n' ' ')
if [ "$lines" = "-lm libhelper_static.a libother_static.a " ] && echo "$output" | grep -q "ignoring an unexpected line"; then
    pass "other lines in a dependency's .deps are dropped"
else
    fail "a dependency's .deps was not filtered: $lines" "$output"
fi

echo ""
echo "Test 49e: an unsafe static library in a dependency's lib/ is not linked"
mkdir -p "$REG/tlib_outside"
touch "$REG/tlib_outside/outside.a"
for unsafe in symlink newline extension; do
    # A directory per case, so that no .deps file is left over from the previous one
    root="$REG/tlib_$unsafe"
    mkdir -p "$root/helper/lib" "$root/user/src"
    printf '{"name": "helper"}\n' > "$root/helper/qd.json"
    case $unsafe in
        symlink) ln -s "$REG/tlib_outside/outside.a" "$root/helper/lib/libhelper_static.a" ;;
        newline) touch "$root/helper/lib/libhelper_static.a"$'\n'"-levil.a" ;;
        extension) touch "$root/helper/lib/libhelper_static.a.txt" ;;
    esac
    echo 'int f(void) { return 1; }' > "$root/user/src/a.c"
    printf '{"name": "user", "dependencies": {"helper": "../helper"}}\n' > "$root/user/qd.json"
    output=$(cd "$root/user" && QUADRATE_PATH="$root/modules" "$QUADPM" build 2>&1)
    status=$?
    # The module has no other native dependency, so its .deps must be missing or empty
    if [ $status -eq 0 ] && [ -f "$root/user/lib/libuser_static.a" ] && [ ! -s "$root/user/lib/libuser_static.deps" ] &&
        echo "$output" | grep -q "ignoring the static library of 'helper'"; then
        pass "a dependency's unsafe static library is ignored ($unsafe)"
    else
        fail "a dependency's unsafe static library was accepted ($unsafe): $(cat "$root/user/lib/libuser_static.deps" 2>/dev/null)" "$output"
    fi
done

echo ""
echo "Test 50: C files with the same name in different directories"
mkdir -p "$REG/stem/src/a" "$REG/stem/src/b"
echo 'int from_a(void) { return 1; }' > "$REG/stem/src/a/util.c"
echo 'int from_b(void) { return 2; }' > "$REG/stem/src/b/util.c"
printf '{"name": "stem"}\n' > "$REG/stem/qd.json"
cd "$REG/stem"
"$QUADPM" build > /dev/null 2>&1
symbols=$(nm lib/libstem_static.a 2>/dev/null)
# Mach-O symbol names have a leading underscore
if echo "$symbols" | grep -Eq " T _?from_a" && echo "$symbols" | grep -Eq " T _?from_b"; then
    pass "both util.c files end up in the static library"
else
    fail "one util.c overwrote the other" "$symbols"
fi
cd - > /dev/null

echo ""
echo "Test 51: install without a version uses the remote default branch"
mkdir -p "$REG/trunk"
echo "fn f() {}" > "$REG/trunk/trunk.qd"
printf '{"name": "trunk"}\n' > "$REG/trunk/qd.json"
make_repo "$REG/trunk" trunk
mkdir -p "$REG/trunk_proj"
printf '{"name": "tp", "dependencies": {"trunk": "file://%s"}}\n' "$REG/trunk" > "$REG/trunk_proj/qd.json"
output=$(cd "$REG/trunk_proj" && QUADRATE_PATH="$REG/trunk_modules" "$QUADPM" install 2>&1)
if [ $? -eq 0 ] && [ -f "$REG/trunk_modules/local$REG/trunk@HEAD/trunk.qd" ]; then
    pass "a repository whose default branch is not master installs"
else
    fail "install without a version assumed master" "$output"
fi

echo ""
echo "Test 52: branch names containing x are not version ranges"
mkdir -p "$REG/nextrepo"
echo "fn f() {}" > "$REG/nextrepo/n.qd"
printf '{"name": "nextmod"}\n' > "$REG/nextrepo/qd.json"
make_repo "$REG/nextrepo" next
git -C "$REG/nextrepo" branch fix-foo
mkdir -p "$REG/next_proj"
printf '{"name": "np", "dependencies": {"nextmod": {"url": "file://%s", "version": "fix-foo"}}}\n' "$REG/nextrepo" > "$REG/next_proj/qd.json"
output=$(cd "$REG/next_proj" && QUADRATE_PATH="$REG/next_modules" "$QUADPM" install 2>&1)
if [ $? -eq 0 ] && [ -d "$REG/next_modules/local$REG/nextrepo@fix-foo" ]; then
    pass "a branch called fix-foo is cloned as a branch"
else
    fail "fix-foo was treated as a version range" "$output"
fi

echo ""
echo "Test 53: semver resolution skips prereleases and keeps comma lower bounds"
mkdir -p "$REG/sv"
echo "fn f() {}" > "$REG/sv/sv.qd"
printf '{"name": "sv"}\n' > "$REG/sv/qd.json"
make_repo "$REG/sv"
git -C "$REG/sv" tag v0.5.0
echo "// 1.0" >> "$REG/sv/sv.qd"; commit_all "$REG/sv" 1.0; git -C "$REG/sv" tag v1.0.0
echo "// 1.1" >> "$REG/sv/sv.qd"; commit_all "$REG/sv" 1.1; git -C "$REG/sv" tag v1.1.0
echo "// beta" >> "$REG/sv/sv.qd"; commit_all "$REG/sv" beta; git -C "$REG/sv" tag v1.2.0-beta
mkdir -p "$REG/sv_proj"
cd "$REG/sv_proj"
export QUADRATE_PATH="$REG/sv_modules"
printf '{"name": "svp", "dependencies": {"sv": {"url": "file://%s", "version": "^1.0.0"}}}\n' "$REG/sv" > qd.json
output=$("$QUADPM" install 2>&1)
if echo "$output" | grep -q "Resolved to: v1.1.0"; then
    pass "^1.0.0 resolves to v1.1.0, not v1.2.0-beta"
else
    fail "^1.0.0 did not resolve to the newest stable release" "$output"
fi
rm -f qd.lock
printf '{"name": "svp", "dependencies": {"sv": {"url": "file://%s", "version": ">=1.5.0, <2.0.0"}}}\n' "$REG/sv" > qd.json
output=$("$QUADPM" install 2>&1)
if [ $? -ne 0 ] && echo "$output" | grep -q "No version satisfies range"; then
    pass "a comma-separated range keeps its lower bound"
else
    fail "a comma-separated range lost its lower bound" "$output"
fi
rm -f qd.lock
printf '{"name": "svp", "dependencies": {"sv": {"url": "file://%s", "version": ">=1.0.0 banana"}}}\n' "$REG/sv" > qd.json
output=$("$QUADPM" install 2>&1)
if [ $? -ne 0 ]; then
    pass "a range with an unparsable token is an error"
else
    fail "a range with an unparsable token was accepted" "$output"
fi

echo ""
echo "Test 54: update moves the namespace and qd.lock to the new version"
rm -rf "$REG/sv_modules" qd.lock
printf '{"name": "svp", "dependencies": {"sv": {"url": "file://%s", "version": "=1.0.0"}}}\n' "$REG/sv" > qd.json
"$QUADPM" install > /dev/null 2>&1
printf '{"name": "svp", "dependencies": {"sv": {"url": "file://%s", "version": "^1.0.0"}}}\n' "$REG/sv" > qd.json
output=$("$QUADPM" update 2>&1)
link=$(readlink "$REG/sv_modules/_namespaces/sv")
if [ -e "$REG/sv_modules/_namespaces/sv" ] && echo "$link" | grep -q "sv@v1.1.0$"; then
    pass "the namespace follows the update to v1.1.0"
else
    fail "the namespace was left on the removed version" "$link / $output"
fi
if grep -q '"ref": "v1.1.0"' qd.lock && grep -q "$(git -C "$REG/sv" rev-parse v1.1.0^{commit})" qd.lock; then
    pass "qd.lock records the updated version"
else
    fail "qd.lock was not updated" "$(cat qd.lock)"
fi
unset QUADRATE_PATH
cd - > /dev/null

echo ""
echo "Test 54a: install and update fail on a qd.lock that cannot be read"
mkdir -p "$REG/badlock" "$REG/badlock_proj"
echo "fn f() {}" > "$REG/badlock/badlock.qd"
printf '{"name": "badlock"}\n' > "$REG/badlock/qd.json"
make_repo "$REG/badlock"
cd "$REG/badlock_proj"
export QUADRATE_PATH="$REG/badlock_modules"
printf '{"name": "bp", "dependencies": {"badlock": "file://%s@main"}}\n' "$REG/badlock" > qd.json
"$QUADPM" install > /dev/null 2>&1
cp qd.lock qd.lock.good
badlock_dir=$(dirname "$(find "$QUADRATE_PATH" -name badlock.qd)")
badlock_commit=$(git -C "$badlock_dir" rev-parse HEAD)
echo "// two" >> "$REG/badlock/badlock.qd"; commit_all "$REG/badlock" two
check_bad_lock() { # what is wrong with qd.lock, expected message
    cp qd.lock qd.lock.bad
    for args in "update" "install" "install --frozen"; do
        # update runs against the installed module, install against an empty module directory
        modules="$QUADRATE_PATH"
        [ "$args" = update ] || modules="$REG/badlock_empty"
        output=$(QUADRATE_PATH="$modules" "$QUADPM" $args 2>&1)
        status=$?
        if [ $status -ne 0 ] && echo "$output" | grep -q "cannot read qd.lock: .*$2" &&
                cmp -s qd.lock qd.lock.bad && [ ! -e "$REG/badlock_empty" ] &&
                [ "$(git -C "$badlock_dir" rev-parse HEAD)" = "$badlock_commit" ]; then
            pass "$args fails on a qd.lock with $1"
        else
            fail "$args did not stop on a qd.lock with $1" "$output"
        fi
        rm -rf "$REG/badlock_empty"
        cp qd.lock.bad qd.lock
    done
}
{ echo "<<<<<<< HEAD"; cat qd.lock.good; echo ">>>>>>> other"; } > qd.lock
check_bad_lock "conflict markers" "line 1"
: > qd.lock
check_bad_lock "no content" "end of file"
sed 's/"version": 1/"version": 2/' qd.lock.good > qd.lock
check_bad_lock "another version" "lockfile version 2"
echo '{"version": 1}' > qd.lock
check_bad_lock "no packages" "no 'packages' array"
echo '{"version": 1, "packages": [{"url": "x"}]}' > qd.lock
check_bad_lock "a nameless entry" "entry 1 in 'packages' has no name"
sed 's/"resolved": "[^"]*"/"resolved": 1/' qd.lock.good > qd.lock
check_bad_lock "a commit that is not a string" "entry for 'badlock'"
unset QUADRATE_PATH
cd - > /dev/null

echo ""
echo "Test 54b: update of a package whose ref contains a slash"
mkdir -p "$REG/slashlib/src" "$REG/slash_proj"
echo "fn f() {}" > "$REG/slashlib/slashlib.qd"
printf '{"name": "slashlib"}\n' > "$REG/slashlib/qd.json"
echo "int usr_slashlib_one(void* ctx) { (void)ctx; return 0; }" > "$REG/slashlib/src/slashlib.c"
make_repo "$REG/slashlib"
git -C "$REG/slashlib" checkout -q -b feature/x
export QUADRATE_PATH="$REG/slash_modules"
cd "$REG/slash_proj"
# The default branch is installed too: the lock entry must not be moved to it
"$QUADPM" get "file://$REG/slashlib" > /dev/null 2>&1
printf '{"name": "slashp", "dependencies": {"slashlib": "file://%s@feature/x"}}\n' "$REG/slashlib" > qd.json
"$QUADPM" install > /dev/null 2>&1
echo "int usr_slashlib_two(void* ctx) { (void)ctx; return 0; }" >> "$REG/slashlib/src/slashlib.c"
commit_all "$REG/slashlib" two
output=$("$QUADPM" update slashlib@feature/x 2>&1)
status=$?
slash_lib=$(find "$QUADRATE_PATH" -path "*/slashlib@feature/x/lib" -type d)
if [ $status -eq 0 ] && grep -q usr_slashlib_two "$slash_lib/libqdslashlib_static.a" &&
        [ ! -e "$slash_lib/libx_static.a" ]; then
    pass "update rebuilds the library under the package's name"
else
    fail "update did not rebuild libqdslashlib_static.a" "$(ls "$slash_lib") / $output"
fi
if grep -q '"ref": "feature/x"' qd.lock &&
        grep -q "\"resolved\": \"$(git -C "$REG/slashlib" rev-parse feature/x)\"" qd.lock; then
    pass "qd.lock keeps the ref and records its new commit"
else
    fail "qd.lock has the wrong ref or commit" "$(cat qd.lock)"
fi
unset QUADRATE_PATH
cd - > /dev/null

echo ""
echo "Test 55: a pinned commit is checked against an existing install"
mkdir -p "$REG/pin"
echo "fn f() {}" > "$REG/pin/pin.qd"
printf '{"name": "pin"}\n' > "$REG/pin/qd.json"
make_repo "$REG/pin"
OLD_PIN=$(git -C "$REG/pin" rev-parse HEAD)
echo "// two" >> "$REG/pin/pin.qd"; commit_all "$REG/pin" two
mkdir -p "$REG/pin_proj"
cd "$REG/pin_proj"
export QUADRATE_PATH="$REG/pin_modules"
printf '{"name": "pp", "dependencies": {"pin": {"url": "file://%s", "version": "main"}}}\n' "$REG/pin" > qd.json
"$QUADPM" install > /dev/null 2>&1
rm -f qd.lock
printf '{"name": "pp", "dependencies": {"pin": {"url": "file://%s", "version": "main", "commit": "%s"}}}\n' "$REG/pin" "$OLD_PIN" > qd.json
output=$("$QUADPM" install 2>&1)
if [ $? -ne 0 ] && echo "$output" | grep -q "Pinned commit mismatch"; then
    pass "an installed checkout at another commit does not satisfy the pin"
else
    fail "the pin was ignored for an installed module" "$output"
fi
unset QUADRATE_PATH
cd - > /dev/null

echo ""
echo "Test 56: install --frozen pins transitive dependencies"
mkdir -p "$REG/leaf" "$REG/mid"
echo "fn l() {}" > "$REG/leaf/leaf.qd"
printf '{"name": "leaf"}\n' > "$REG/leaf/qd.json"
make_repo "$REG/leaf"
echo "fn m() {}" > "$REG/mid/mid.qd"
printf '{"name": "mid", "dependencies": {"leaf": "file://%s@main"}}\n' "$REG/leaf" > "$REG/mid/qd.json"
make_repo "$REG/mid"
mkdir -p "$REG/frozen_proj"
cd "$REG/frozen_proj"
export QUADRATE_PATH="$REG/frozen_modules"
printf '{"name": "fp", "dependencies": {"mid": "file://%s@main"}}\n' "$REG/mid" > qd.json
"$QUADPM" install > /dev/null 2>&1
cp qd.lock qd.lock.full
python3 - << 'PY'
import json
d = json.load(open("qd.lock"))
d["packages"] = [p for p in d["packages"] if p["name"] != "leaf"]
json.dump(d, open("qd.lock", "w"))
PY
output=$("$QUADPM" install --frozen 2>&1)
if [ $? -ne 0 ] && echo "$output" | grep -q "Not in the lockfile (frozen)"; then
    pass "a transitive dependency missing from qd.lock fails --frozen"
else
    fail "--frozen accepted a transitive dependency missing from qd.lock" "$output"
fi
cp qd.lock.full qd.lock
echo "// moved" >> "$REG/leaf/leaf.qd"; commit_all "$REG/leaf" moved
rm -rf "$REG/frozen_modules"
output=$("$QUADPM" install --frozen 2>&1)
if [ $? -ne 0 ] && echo "$output" | grep -q "Commit mismatch (frozen)"; then
    pass "a moved transitive dependency fails --frozen"
else
    fail "--frozen accepted a transitive dependency that moved" "$output"
fi
unset QUADRATE_PATH
cd - > /dev/null

echo ""
echo "Test 57: outdated asks each remote once, and compares every installed version"
export QUADRATE_PATH="$TEST_CACHE_DIR/outdated_modules"
for pkg in a@1.0.0 a@1.1.0 b@2.0.0 c@1.0.0 d@1.0.0 e@1.0.0 f@1.0.0 g@1.0.0 h@1.0.0 i@1.0.0 locked@1.0.0; do
    mkdir -p "$QUADRATE_PATH/example.com/u/$pkg"
    echo '{"name": "x"}' > "$QUADRATE_PATH/example.com/u/$pkg/qd.json"
done
# A git that logs the URL it was asked for. "locked" needs a credential prompt.
mkdir -p "$TEST_CACHE_DIR/outdated_bin"
export OUTDATED_LOG="$TEST_CACHE_DIR/outdated.log"
: > "$OUTDATED_LOG"
cat > "$TEST_CACHE_DIR/outdated_bin/git" << 'EOF'
#!/bin/sh
for url; do :; done
echo "$url" >> "$OUTDATED_LOG"
case "$url" in
    */a) printf '1\trefs/tags/1.0.0\n2\trefs/tags/1.2.0\n' ;;
    */locked)
        [ "${GIT_TERMINAL_PROMPT:-1}" = 0 ] && exit 128
        printf '1\trefs/tags/3.0.0\n' ;;
    *) printf '1\trefs/tags/1.0.0\n' ;;
esac
EOF
chmod +x "$TEST_CACHE_DIR/outdated_bin/git"
output=$(PATH="$TEST_CACHE_DIR/outdated_bin:$PATH" "$QUADPM" outdated 2>&1)
if [ "$(echo "$output" | grep -c "Latest:.*1\.2\.0")" -eq 2 ] && echo "$output" | grep -q "3 packages can be updated"; then
    pass "outdated reports every installed version that is behind"
else
    fail "outdated reported the wrong packages" "$output"
fi
if echo "$output" | grep -q "Latest:.*3\.0\.0" && [ "$(grep -c "/locked$" "$OUTDATED_LOG")" -eq 2 ]; then
    pass "a remote that needs credentials is asked again with prompting allowed"
else
    fail "a remote that needs credentials was not asked again" "$output"
fi
if [ -z "$(grep -v "/locked$" "$OUTDATED_LOG" | sort | uniq -d)" ] && [ "$(sort -u "$OUTDATED_LOG" | wc -l)" -eq 10 ]; then
    pass "each remote is queried once"
else
    fail "a remote was queried more than once, or not at all" "$(sort "$OUTDATED_LOG")"
fi
unset QUADRATE_PATH OUTDATED_LOG

echo ""
echo "Test 58: only installed packages count, not what is inside them or being staged"
export QUADRATE_PATH="$TEST_CACHE_DIR/nested_modules"
OUTER="$QUADRATE_PATH/example.com/u/outer@1.0.0"
NATIVE="$QUADRATE_PATH/example.com/u/native@1.0.0"
SLASHED="$QUADRATE_PATH/example.com/u/slashed@feature/x"
STAGED="$QUADRATE_PATH/.quadpm-tmp/abc/staged@1.0.0"
mkdir -p "$OUTER/vendor/inner@1.0.0" "$NATIVE/.git" "$NATIVE/vendor/inner@1.0.0" "$SLASHED" "$STAGED"
echo '{"name": "outer"}' > "$OUTER/qd.json"
echo '{"name": "inner"}' > "$OUTER/vendor/inner@1.0.0/qd.json"
echo '{"name": "inner"}' > "$NATIVE/vendor/inner@1.0.0/qd.json"
echo '{"name": "slashed"}' > "$SLASHED/qd.json"
echo '{"name": "staged"}' > "$STAGED/qd.json"
output=$("$QUADPM" list 2>&1)
if echo "$output" | grep -q "u/outer @ 1.0.0" && echo "$output" | grep -q "u/native @ 1.0.0" &&
    echo "$output" | grep -q "u/slashed @ feature/x" && ! echo "$output" | grep -q "inner\|staged"; then
    pass "list shows the installed packages only"
else
    fail "list showed the wrong packages" "$output"
fi
mkdir -p "$TEST_CACHE_DIR/nested_bin"
export NESTED_LOG="$TEST_CACHE_DIR/nested.log"
printf '#!/bin/sh\necho "$*" >> "$NESTED_LOG"\n' > "$TEST_CACHE_DIR/nested_bin/git"
chmod +x "$TEST_CACHE_DIR/nested_bin/git"
output=$(PATH="$TEST_CACHE_DIR/nested_bin:$PATH" "$QUADPM" outdated 2>&1)
if grep -q "u/outer" "$NESTED_LOG" && ! grep -q "inner\|staged" "$NESTED_LOG"; then
    pass "outdated asks about the installed packages only"
else
    fail "outdated asked about the wrong packages" "$(cat "$NESTED_LOG") / $output"
fi
refused=true
for name in inner inner@1.0.0 staged; do
    "$QUADPM" remove "$name" > /dev/null 2>&1 && refused=false
done
if $refused && [ -f "$OUTER/vendor/inner@1.0.0/qd.json" ] && [ -f "$NATIVE/vendor/inner@1.0.0/qd.json" ] &&
    [ -f "$STAGED/qd.json" ]; then
    pass "remove refuses a directory inside a package or in staging"
else
    fail "remove deleted something that is not an installed package" "$(find "$QUADRATE_PATH")"
fi
"$QUADPM" remove outer > /dev/null 2>&1
"$QUADPM" remove slashed > /dev/null 2>&1
if [ ! -e "$OUTER" ] && [ ! -e "$QUADRATE_PATH/example.com/u/slashed@feature" ] && [ -d "$NATIVE" ]; then
    pass "remove still removes an installed package, slashes in its ref or not"
else
    fail "remove did not remove the installed package" "$(find "$QUADRATE_PATH")"
fi
unset QUADRATE_PATH NESTED_LOG

echo ""
echo "Test 59: lock pins the installed version of a git dependency"
mkdir -p "$REG/lk" "$REG/lk_proj"
echo "fn f() {}" > "$REG/lk/lk.qd"
printf '{"name": "lk"}\n' > "$REG/lk/qd.json"
make_repo "$REG/lk"; git -C "$REG/lk" tag v1.0.0
echo "// 1.9" >> "$REG/lk/lk.qd"; commit_all "$REG/lk" 1.9; git -C "$REG/lk" tag v1.9.0
echo "// 1.10" >> "$REG/lk/lk.qd"; commit_all "$REG/lk" 1.10; git -C "$REG/lk" tag v1.10.0
echo "// 2.0" >> "$REG/lk/lk.qd"; commit_all "$REG/lk" 2.0; git -C "$REG/lk" tag v2.0.0
echo "// main" >> "$REG/lk/lk.qd"; commit_all "$REG/lk" main
export QUADRATE_PATH="$REG/lk_modules"
cd "$REG/lk_proj"
lk_manifest() { # lk_manifest <@version, or nothing>
    printf '{"name": "lkp", "dependencies": {"lk": "file://%s%s"}}\n' "$REG/lk" "$1" > qd.json
}
for version in @v1.0.0 @v1.9.0 @v1.10.0 @v2.0.0 @main ""; do
    lk_manifest "$version"
    rm -f qd.lock
    "$QUADPM" install > /dev/null 2>&1
    mv qd.lock qd.lock.install
    output=$("$QUADPM" lock 2>&1)
    if [ $? -eq 0 ] && cmp -s qd.lock qd.lock.install; then
        pass "lock writes what install wrote for '${version:-no version}'"
    else
        fail "lock and install disagree for '${version:-no version}'" "$output"
    fi
done
lk_manifest "@^1.0.0"
output=$("$QUADPM" lock 2>&1)
if [ $? -eq 0 ] && grep -q '"ref": "v1.10.0"' qd.lock &&
        grep -q "\"resolved\": \"$(git -C "$REG/lk" rev-parse 'v1.10.0^{commit}')\"" qd.lock; then
    pass "a range locks the highest installed version that satisfies it"
else
    fail "a range did not lock v1.10.0" "$output"
fi
if output=$("$QUADPM" install --frozen 2>&1); then
    pass "install --frozen accepts the lockfile written by lock"
else
    fail "install --frozen rejected the lockfile written by lock" "$output"
fi
cp qd.lock qd.lock.before
for missing in "file://$REG/lk@^3.0.0" "file://$REG/lk@v3.0.0" "./nowhere"; do
    printf '{"name": "lkp", "dependencies": {"lk": "file://%s@v1.0.0", "gone": "%s"}}\n' "$REG/lk" "$missing" > qd.json
    output=$("$QUADPM" lock 2>&1)
    if [ $? -ne 0 ] && cmp -s qd.lock qd.lock.before; then
        pass "lock fails and keeps qd.lock when ${missing##*/} is missing"
    else
        fail "lock rewrote qd.lock without ${missing##*/}" "$output"
    fi
done

# lock follows the dependencies of dependencies: a git module's git dependency, and a path module's
# relative path, which starts from that module. The cycle back to lkmid must not loop.
mkdir -p "$REG/lkleaf" "$REG/lkmid" "$REG/lk_paths/near/deep"
echo 'pub fn one( -- r:i64) { 1 }' | tee "$REG/lkleaf/module.qd" "$REG/lkmid/module.qd" \
    "$REG/lk_paths/near/module.qd" "$REG/lk_paths/near/deep/module.qd" > /dev/null
printf '{"name": "lkleaf", "dependencies": {"lkmid": "file://%s@v1.0.0"}}\n' "$REG/lkmid" > "$REG/lkleaf/qd.json"
printf '{"name": "lkmid", "dependencies": {"lkleaf": "file://%s@v1.0.0"}}\n' "$REG/lkleaf" > "$REG/lkmid/qd.json"
echo '{"name": "near", "dependencies": {"deep": "./deep"}}' > "$REG/lk_paths/near/qd.json"
for module in lkleaf lkmid; do
    make_repo "$REG/$module"
    git -C "$REG/$module" tag v1.0.0
done
printf '{"name": "lkp", "dependencies": {"lkmid": "file://%s@v1.0.0", "near": "../lk_paths/near"}}\n' "$REG/lkmid" > qd.json
rm -f qd.lock
"$QUADPM" install > /dev/null 2>&1
mv qd.lock qd.lock.install
output=$("$QUADPM" lock 2>&1)
if [ $? -eq 0 ] && cmp -s qd.lock qd.lock.install && grep -q '"lkleaf"' qd.lock && grep -q '"deep"' qd.lock; then
    pass "lock pins transitive dependencies as install does"
else
    fail "lock and install disagree on transitive dependencies" "$output"
fi
if output=$("$QUADPM" install --frozen 2>&1); then
    pass "install --frozen accepts a lockfile with transitive dependencies written by lock"
else
    fail "install --frozen rejected lock's transitive dependencies" "$output"
fi
cp qd.lock qd.lock.before
mv "$REG/lk_paths/near/deep" "$REG/lk_paths/near/moved"
output=$("$QUADPM" lock 2>&1)
if [ $? -ne 0 ] && cmp -s qd.lock qd.lock.before; then
    pass "lock fails and keeps qd.lock when a transitive dependency is missing"
else
    fail "lock rewrote qd.lock without a transitive dependency" "$output"
fi
unset QUADRATE_PATH
cd - > /dev/null

echo ""
echo "Test 60: update with a name updates only the module it names"
export QUADRATE_PATH="$REG/upd_modules"
for module in one two; do
    mkdir -p "$REG/upd/$module"
    echo "fn f() {}" > "$REG/upd/$module/module.qd"
    printf '{"name": "%s"}\n' "$module" > "$REG/upd/$module/qd.json"
    make_repo "$REG/upd/$module"
    git -C "$REG/upd/$module" branch dev
    "$QUADPM" get "file://$REG/upd/$module@main" > /dev/null 2>&1
    "$QUADPM" get "file://$REG/upd/$module@dev" > /dev/null 2>&1
done
upd_advance() { # commit to every branch of both upstreams
    local module branch
    for module in one two; do
        for branch in main dev; do
            git -C "$REG/upd/$module" checkout -q "$branch"
            echo "// more" >> "$REG/upd/$module/module.qd"
            commit_all "$REG/upd/$module" "more on $branch"
        done
    done
}
upd_current() { # print the installed modules that are at their upstream's commit
    local module branch current=""
    for module in one two; do
        for branch in main dev; do
            if [ "$(git -C "$QUADRATE_PATH/local$REG/upd/$module@$branch" rev-parse HEAD 2>&1)" = \
                "$(git -C "$REG/upd/$module" rev-parse "$branch")" ]; then
                current="$current $module@$branch"
            fi
        done
    done
    echo "${current# }"
}
upd_check() { # upd_check <update argument> <modules expected to move>
    local output status before after
    upd_advance
    before=$(upd_current)
    output=$("$QUADPM" update "$1" 2>&1)
    status=$?
    after=$(upd_current)
    if [ $status -eq 0 ] && [ -z "$before" ] && [ "$after" = "$2" ]; then
        pass "update $1 moves only $2"
    else
        fail "update $1 should move only $2" "exit $status, current before: '$before', after: '$after' / $output"
    fi
}
if [ "$(upd_current)" = "one@main one@dev two@main two@dev" ]; then
    pass "both versions of both modules are installed"
else
    fail "the modules to update were not installed" "$(find "$QUADRATE_PATH" -name '*@*' 2>&1)"
fi
upd_check one "one@main one@dev"
upd_check two@dev "two@dev"
upd_advance
for unknown in three one@nope; do
    output=$("$QUADPM" update "$unknown" 2>&1)
    status=$?
    if [ $status -ne 0 ] && echo "$output" | grep -q "module '$unknown' not found" && [ -z "$(upd_current)" ]; then
        pass "update $unknown fails and updates nothing"
    else
        fail "update $unknown should fail and update nothing" "exit $status, current: '$(upd_current)' / $output"
    fi
done
unset QUADRATE_PATH

echo ""
echo "Test 61: remove finds a module by host path, namespace or manifest name"
export QUADRATE_PATH="$REG/sel_modules"
# The directory, manifest name and namespace of each module all differ, so each
# target can match in one way only.
for module in red blue; do
    mkdir -p "$REG/sel/${module}dir"
    echo "fn f() {}" > "$REG/sel/${module}dir/module.qd"
    printf '{"name": "%sname", "namespace": "%sns"}\n' "$module" "$module" > "$REG/sel/${module}dir/qd.json"
    make_repo "$REG/sel/${module}dir"
done
sel_installed() { # sel_installed <red|blue>: its directory is there and its namespace leads to it
    [ -f "$QUADRATE_PATH/local$REG/sel/${1}dir@main/qd.json" ] &&
        [ "$QUADRATE_PATH/_namespaces/${1}ns/qd.json" -ef "$QUADRATE_PATH/local$REG/sel/${1}dir@main/qd.json" ]
}
sel_check() { # sel_check <kind of target> <target> <module to remove> <module to keep>
    local output status
    "$QUADPM" get "file://$REG/sel/${3}dir@main" > /dev/null 2>&1
    "$QUADPM" get "file://$REG/sel/${4}dir@main" > /dev/null 2>&1
    if ! sel_installed "$3" || ! sel_installed "$4"; then
        fail "the modules to remove by $1 were not installed" "$(find "$QUADRATE_PATH" -name '*dir@*' -o -name '*ns' 2>&1)"
        return
    fi
    output=$("$QUADPM" remove "$2" 2>&1)
    status=$?
    if [ $status -eq 0 ] && [ ! -e "$QUADRATE_PATH/local$REG/sel/${3}dir@main" ] &&
        [ ! -L "$QUADRATE_PATH/_namespaces/${3}ns" ] && sel_installed "$4"; then
        pass "remove by $1 removes ${3}dir and its namespace only"
    else
        fail "remove by $1 should remove ${3}dir and its namespace only" "exit $status / $output"
    fi
}
# Each module takes a turn, so that removing whichever is found first cannot pass.
for pair in "red blue" "blue red"; do
    read -r gone kept <<< "$pair"
    sel_check "host path" "local$REG/sel/${gone}dir" "$gone" "$kept"
    sel_check "namespace" "${gone}ns" "$gone" "$kept"
    sel_check "manifest name" "${gone}name" "$gone" "$kept"
done
unset QUADRATE_PATH

echo ""
echo "Test 62: install warns about conflicting versions behind a version range"
export QUADRATE_PATH="$REG/vc_modules"
mkdir -p "$REG/vc/proj"
vc_module() { # vc_module <name> <dependencies>: tagged v1.0.0
    mkdir -p "$REG/vc/$1"
    echo "fn f() {}" > "$REG/vc/$1/module.qd"
    printf '{"name": "%s", "dependencies": {%s}}\n' "$1" "$2" > "$REG/vc/$1/qd.json"
    make_repo "$REG/vc/$1"
    git -C "$REG/vc/$1" tag v1.0.0
}
vc_module vcleaf ""
git -C "$REG/vc/vcleaf" tag v2.0.0
vc_module vcone "\"vcleaf\": \"file://$REG/vc/vcleaf@^1.0.0\""
vc_module vctwo "\"vcleaf\": \"file://$REG/vc/vcleaf@^2.0.0\""
vc_module vcsame "\"vcleaf\": \"file://$REG/vc/vcleaf@^1.0.0\""
cd "$REG/vc/proj"
vc_install() { # vc_install <module> <module> <version>: the output once both are installed
    printf '{"name": "vcp", "dependencies": {"%s": "file://%s@%s", "%s": "file://%s@%s"}}\n' \
        "$1" "$REG/vc/$1" "$3" "$2" "$REG/vc/$2" "$3" > qd.json
    "$QUADPM" install > /dev/null 2>&1
    "$QUADPM" install 2>&1
}
for version in v1.0.0 ^1.0.0; do
    output=$(vc_install vcone vctwo "$version")
    if echo "$output" | grep -q "detected version conflicts" && echo "$output" | grep -q "vcone requires .*^1.0.0" &&
            echo "$output" | grep -q "vctwo requires .*^2.0.0"; then
        pass "conflict between the dependencies of modules on $version is reported"
    else
        fail "conflict between the dependencies of modules on $version was missed" "$output"
    fi
done
output=$(vc_install vcone vcsame "^1.0.0")
if echo "$output" | grep -q "dependencies installed" && ! echo "$output" | grep -q "version conflicts"; then
    pass "no conflict is reported when the versions agree"
else
    fail "agreeing versions were reported as a conflict" "$output"
fi
# ./deep only exists below near, so it is found only when resolved against the module that names it
mkdir -p near/deep
echo "fn f() {}" > near/module.qd
echo "fn f() {}" > near/deep/module.qd
echo '{"name": "near", "dependencies": {"deep": "./deep"}}' > near/qd.json
echo "{\"name\": \"deep\", \"dependencies\": {\"vcleaf\": \"file://$REG/vc/vcleaf@^1.0.0\"}}" > near/deep/qd.json
echo "{\"name\": \"vcp\", \"dependencies\": {\"near\": \"./near\", \"vctwo\": \"file://$REG/vc/vctwo@v1.0.0\"}}" > qd.json
"$QUADPM" install > /dev/null 2>&1
output=$("$QUADPM" install 2>&1)
if echo "$output" | grep -q "detected version conflicts" && echo "$output" | grep -q "deep requires .*^1.0.0" &&
        echo "$output" | grep -q "vctwo requires .*^2.0.0"; then
    pass "conflict reached through nested path dependencies is reported"
else
    fail "conflict reached through nested path dependencies was missed" "$output"
fi
unset QUADRATE_PATH
cd - > /dev/null

echo ""
echo "Test 63: install keeps to the commits in qd.lock"
mkdir -p "$REG/mv" "$REG/mv_proj"
echo "fn f() {}" > "$REG/mv/mv.qd"
printf '{"name": "mv"}\n' > "$REG/mv/qd.json"
make_repo "$REG/mv"
git -C "$REG/mv" tag v1.0.0
MV_OLD=$(git -C "$REG/mv" rev-parse HEAD)
export QUADRATE_PATH="$REG/mv_modules"
MV_MARKER="$REG/mv_marker"
cd "$REG/mv_proj"
mv_manifest() { # mv_manifest <version> [commit]
    printf '{"name": "mvp", "dependencies": {"mv": {"url": "file://%s", "version": "%s"%s}}}\n' \
        "$REG/mv" "$1" "${2:+, \"commit\": \"$2\"}" > qd.json
}
mv_locked() { # mv_locked <ref> <commit>
    grep -q "\"ref\": \"$1\"" qd.lock && grep -q "\"resolved\": \"$2\"" qd.lock
}
mv_manifest "^1.0.0"
"$QUADPM" install > /dev/null 2>&1
cp qd.lock qd.lock.range
mv_manifest main
rm -f qd.lock
"$QUADPM" install > /dev/null 2>&1
cp qd.lock qd.lock.branch
mv_manifest v1.0.0
rm -f qd.lock
"$QUADPM" install > /dev/null 2>&1
cp qd.lock qd.lock.tag

# A newer release does not move a range that is locked
printf '{"name": "mv", "scripts": {"prebuild": "touch %s"}}\n' "$MV_MARKER" > "$REG/mv/qd.json"
commit_all "$REG/mv" new
MV_NEW=$(git -C "$REG/mv" rev-parse HEAD)
git -C "$REG/mv" tag v1.1.0
mv_manifest "^1.0.0"
cp qd.lock.range qd.lock
rm -rf "$QUADRATE_PATH"
output=$("$QUADPM" install 2>&1)
if [ $? -eq 0 ] && cmp -s qd.lock qd.lock.range && [ ! -e "$MV_MARKER" ]; then
    pass "a locked range stays at its locked version"
else
    fail "a locked range moved to a newer version" "$output"
fi

git -C "$REG/mv" tag -f v1.0.0 > /dev/null 2>&1
for kind in tag range branch; do
    case $kind in
        tag) mv_manifest v1.0.0 ;;
        range) mv_manifest "^1.0.0" ;;
        branch) mv_manifest main ;;
    esac
    cp "qd.lock.$kind" qd.lock
    rm -rf "$QUADRATE_PATH" "$MV_MARKER"
    output=$("$QUADPM" install 2>&1)
    if [ $? -ne 0 ] && echo "$output" | grep -q "is not at the commit in qd.lock" && [ ! -e "$MV_MARKER" ] &&
            cmp -s qd.lock "qd.lock.$kind" && [ -z "$(find "$QUADRATE_PATH" -name mv.qd)" ]; then
        pass "a moved ref fails install, runs nothing and keeps qd.lock ($kind)"
    else
        fail "a moved ref was not refused ($kind)" "$output"
    fi
done

# Installed at another commit than the locked one
mv_manifest v1.0.0
cp qd.lock.tag qd.lock
"$QUADPM" get "file://$REG/mv@v1.0.0" > /dev/null 2>&1
output=$("$QUADPM" install 2>&1)
if [ $? -ne 0 ] && echo "$output" | grep -q "but qd.lock pins" && cmp -s qd.lock qd.lock.tag; then
    pass "an installed module at another commit does not satisfy qd.lock"
else
    fail "an installed module at another commit was accepted" "$output"
fi

# With the tag back at the locked commit, that installed module is replaced
git -C "$REG/mv" tag -f v1.0.0 "$MV_OLD" > /dev/null 2>&1
cp qd.lock.tag qd.lock
output=$("$QUADPM" install 2>&1)
status=$?
mv_installed=$(find "$QUADRATE_PATH" -type d -name "mv@v1.0.0")
if [ $status -eq 0 ] && echo "$output" | grep -q "but qd.lock pins" && [ -n "$mv_installed" ] &&
        [ "$(git -C "$mv_installed" rev-parse HEAD 2>/dev/null)" = "$MV_OLD" ] && cmp -s qd.lock qd.lock.tag; then
    pass "an installed module at another commit is replaced by the one in qd.lock"
else
    fail "an installed module at another commit was not replaced" "$output"
fi
git -C "$REG/mv" tag -f v1.0.0 "$MV_NEW" > /dev/null 2>&1

# What changed in qd.json is resolved afresh
rm -rf "$QUADRATE_PATH"
mv_manifest v1.0.0 "$MV_NEW"
output=$("$QUADPM" install 2>&1)
if [ $? -eq 0 ] && mv_locked v1.0.0 "$MV_NEW"; then
    pass "a new commit in qd.json replaces the locked one"
else
    fail "a new commit in qd.json was not installed" "$output"
fi
cp qd.lock.tag qd.lock
mv_manifest "^1.1.0"
output=$("$QUADPM" install 2>&1)
if [ $? -eq 0 ] && mv_locked v1.1.0 "$MV_NEW" && ! grep -q "$MV_OLD" qd.lock; then
    pass "a changed version in qd.json is resolved and locked"
else
    fail "a changed version in qd.json was not installed" "$output"
fi

# The way out that the error names
mv_manifest v1.0.0
echo '{"version": 1, "packages": []}' > qd.lock
rm -rf "$QUADRATE_PATH"
output=$("$QUADPM" install 2>&1)
if [ $? -eq 0 ] && mv_locked v1.0.0 "$MV_NEW"; then
    pass "a dependency removed from qd.lock is resolved afresh"
else
    fail "a dependency removed from qd.lock was not installed" "$output"
fi
unset QUADRATE_PATH
cd - > /dev/null

echo ""
echo "Test 64: install --frozen fails when qd.json no longer matches qd.lock"
mkdir -p "$REG/stale" "$REG/stale_path/a" "$REG/stale_path/b" "$REG/stale_proj"
echo "fn f() {}" | tee "$REG/stale/stale.qd" "$REG/stale_path/a/a.qd" > "$REG/stale_path/b/b.qd"
printf '{"name": "stale"}\n' > "$REG/stale/qd.json"
make_repo "$REG/stale"
git -C "$REG/stale" tag v1.0.0
echo "// two" >> "$REG/stale/stale.qd"; commit_all "$REG/stale" two; git -C "$REG/stale" tag v2.0.0
cd "$REG/stale_proj"
export QUADRATE_PATH="$REG/stale_modules"
stale_manifest() { # version
    printf '{"name": "sp", "dependencies": {"stale": {"url": "file://%s", "version": "%s"}}}\n' "$REG/stale" "$1" > qd.json
}
stale_path_manifest() { # path
    printf '{"name": "sp", "dependencies": {"stale": "%s"}}\n' "$1" > qd.json
}
check_frozen_stale() { # what changed
    cp qd.lock qd.lock.before
    rm -rf "$QUADRATE_PATH"
    if output=$("$QUADPM" install --frozen 2>&1); then
        fail "--frozen accepted $1" "$output"
    elif echo "$output" | grep -q "qd.lock is outdated (frozen)" && cmp -s qd.lock qd.lock.before &&
            [ -z "$(find "$QUADRATE_PATH" -name stale.qd 2>/dev/null)" ]; then
        pass "--frozen rejects $1"
    else
        fail "--frozen did not stop cleanly on $1" "$output"
    fi
}
stale_manifest v1.0.0
"$QUADPM" install > /dev/null 2>&1
stale_manifest v2.0.0
check_frozen_stale "a changed version"
stale_manifest "^2.0.0"
check_frozen_stale "a range without the locked version"
stale_manifest main
check_frozen_stale "a version changed to a branch"
stale_path_manifest "$REG/stale_path/a"
check_frozen_stale "a git dependency changed to a path"
stale_manifest "^1.0.0"
if output=$("$QUADPM" install --frozen 2>&1) && echo "$output" | grep -q "installed @ v1.0.0"; then
    pass "--frozen accepts a range that the locked version satisfies"
else
    fail "--frozen rejected a range that the locked version satisfies" "$output"
fi
stale_path_manifest "$REG/stale_path/a"
"$QUADPM" install > /dev/null 2>&1
stale_path_manifest "$REG/stale_path/b"
check_frozen_stale "a changed path"
unset QUADRATE_PATH
cd - > /dev/null

# Print summary
echo ""
echo "=========================================="
echo "Test Summary"
echo "=========================================="
echo "Tests run: $TESTS_RUN"
echo -e "${GREEN}Passed: $TESTS_PASSED${NC}"
if [ $TESTS_FAILED -gt 0 ]; then
    echo -e "${RED}Failed: $TESTS_FAILED${NC}"
    exit 1
else
    echo -e "${GREEN}All tests passed!${NC}"
    exit 0
fi
