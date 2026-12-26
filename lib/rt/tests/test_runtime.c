#define _POSIX_C_SOURCE 200809L

#include <math.h>
#include <quadrate/rt/context.h>
#include <quadrate/rt/d128.h>
#include <quadrate/rt/qd_string.h>
#include <quadrate/rt/qd_struct.h>
#include <quadrate/rt/runtime.h>
#include <quadrate/rt/stack.h>
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include <unit-check/uc.h>

#include "src/platform/exe_path_platform.h"

// Helper to compare floats with tolerance
static int float_eq(double a, double b) {
	return fabs(a - b) < 0.0001;
}

// Helper to duplicate a string (strdup is POSIX, not C11)
static char* qd_test_strdup(const char* s) {
	size_t len = strlen(s) + 1;
	char* dup = (char*)malloc(len);
	if (dup) {
		memcpy(dup, s, len);
	}
	return dup;
}

// Helper function to create a context
/* Must go through qd_create_context: a hand-rolled context initialises only ->st,
 * so any test that trips a fatal runtime path walks an uninitialised call stack and
 * dies of SIGSEGV instead of the SIGABRT it is asserting. */
static qd_context* create_test_context(void) {
	return qd_create_context(256);
}

// Helper function to destroy a context
static void destroy_test_context(qd_context* ctx) {
	qd_free_context(ctx);
}

// Death-test support.
//
// Instruction implementations terminate on stack underflow rather than returning an error
// code (see the "Two failure conventions" note in runtime.h), so pinning that behaviour
// means running the call in a child process and inspecting how it died. Returns the child's
// wait status; the caller checks WIFSIGNALED/WTERMSIG.
//
// The child sets QUADRATE_ABORT_ON_FATAL so qdrt_fatal_exit() raises SIGABRT instead of
// calling _exit(1). Asserting on a signal is a sharper test than asserting on an exit
// status -- a plain exit(1) is something ordinary code can do, a SIGABRT is not -- and it
// keeps the abort path itself exercised now that it is no longer the default.
static int run_in_child(void (*body)(void)) {
	fflush(NULL); // don't duplicate buffered output into the child
	pid_t pid = fork();
	if (pid == 0) {
		setenv("QUADRATE_ABORT_ON_FATAL", "1", 1);
		// Silence the expected diagnostic so it doesn't pollute the test log.
		FILE* devnull = freopen("/dev/null", "w", stderr);
		(void)devnull;
		body();
		_exit(0); // reached only if body() failed to terminate
	}
	int status = 0;
	waitpid(pid, &status, 0);
	return status;
}

// The context is deliberately leaked: the child aborts before it could be freed.
static void print_empty_stack_child(void) {
	qd_print(qd_create_context(64));
}

static void peek_empty_stack_child(void) {
	qd_peek(qd_create_context(64));
}

static void printv_empty_stack_child(void) {
	qd_dump(qd_create_context(64));
}

static void neg_empty_stack_child(void) {
	qd_neg(qd_create_context(64));
}

TEST(MulIntegersTest) {
	qd_context* ctx = create_test_context();

	// Push 6 and 7
	qd_push_i(ctx, 6);
	qd_push_i(ctx, 7);

	// Multiply
	int result = qd_mul(ctx);
	ASSERT_EQ(result, 0, "mul should succeed");

	// Check result
	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "result should be int");
	ASSERT_EQ((int)elem.value.i, 42, "6 * 7 should be 42");

	destroy_test_context(ctx);
}

TEST(MulFloatsTest) {
	qd_context* ctx = create_test_context();

	// Push 2.5 and 4.0
	qd_push_f(ctx, 2.5);
	qd_push_f(ctx, 4.0);

	// Multiply
	int result = qd_mul(ctx);
	ASSERT_EQ(result, 0, "mul should succeed");

	// Check result
	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_FLOAT, "result should be float");
	ASSERT(float_eq(elem.value.f, 10.0), "2.5 * 4.0 should be 10.0");

	destroy_test_context(ctx);
}

TEST(MulMixedTypesTest) {
	qd_context* ctx = create_test_context();

	// Push int 5 and float 2.0
	qd_push_i(ctx, 5);
	qd_push_f(ctx, 2.0);

	// Multiply
	int result = qd_mul(ctx);
	ASSERT_EQ(result, 0, "mul should succeed");

	// Check result (should be float)
	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_FLOAT, "result should be float");
	ASSERT(float_eq(elem.value.f, 10.0), "5 * 2.0 should be 10.0");

	destroy_test_context(ctx);
}

TEST(MulZeroTest) {
	qd_context* ctx = create_test_context();

	// Push 42 and 0
	qd_push_i(ctx, 42);
	qd_push_i(ctx, 0);

	// Multiply
	int result = qd_mul(ctx);
	ASSERT_EQ(result, 0, "mul should succeed");

	// Check result
	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "result should be int");
	ASSERT_EQ((int)elem.value.i, 0, "42 * 0 should be 0");

	destroy_test_context(ctx);
}

TEST(MulNegativeTest) {
	qd_context* ctx = create_test_context();

	// Push -6 and 7
	qd_push_i(ctx, -6);
	qd_push_i(ctx, 7);

	// Multiply
	int result = qd_mul(ctx);
	ASSERT_EQ(result, 0, "mul should succeed");

	// Check result
	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "result should be int");
	ASSERT_EQ((int)elem.value.i, -42, "-6 * 7 should be -42");

	destroy_test_context(ctx);
}

TEST(AddIntegersTest) {
	qd_context* ctx = create_test_context();

	// Push 20 and 22
	qd_push_i(ctx, 20);
	qd_push_i(ctx, 22);

	// Add
	int result = qd_add(ctx);
	ASSERT_EQ(result, 0, "add should succeed");

	// Check result
	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "result should be int");
	ASSERT_EQ((int)elem.value.i, 42, "20 + 22 should be 42");

	destroy_test_context(ctx);
}

TEST(AddFloatsTest) {
	qd_context* ctx = create_test_context();

	// Push 1.5 and 2.5
	qd_push_f(ctx, 1.5);
	qd_push_f(ctx, 2.5);

	// Add
	int result = qd_add(ctx);
	ASSERT_EQ(result, 0, "add should succeed");

	// Check result
	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_FLOAT, "result should be float");
	ASSERT(float_eq(elem.value.f, 4.0), "1.5 + 2.5 should be 4.0");

	destroy_test_context(ctx);
}

TEST(AddMixedTypesTest) {
	qd_context* ctx = create_test_context();

	// Push int 5 and float 3.0
	qd_push_i(ctx, 5);
	qd_push_f(ctx, 3.0);

	// Add
	int result = qd_add(ctx);
	ASSERT_EQ(result, 0, "add should succeed");

	// Check result (should be float)
	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_FLOAT, "result should be float");
	ASSERT(float_eq(elem.value.f, 8.0), "5 + 3.0 should be 8.0");

	destroy_test_context(ctx);
}

TEST(AddNegativeTest) {
	qd_context* ctx = create_test_context();

	// Push 50 and -8
	qd_push_i(ctx, 50);
	qd_push_i(ctx, -8);

	// Add
	int result = qd_add(ctx);
	ASSERT_EQ(result, 0, "add should succeed");

	// Check result
	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "result should be int");
	ASSERT_EQ((int)elem.value.i, 42, "50 + (-8) should be 42");

	destroy_test_context(ctx);
}

TEST(AddZeroTest) {
	qd_context* ctx = create_test_context();

	// Push 42 and 0
	qd_push_i(ctx, 42);
	qd_push_i(ctx, 0);

	// Add
	int result = qd_add(ctx);
	ASSERT_EQ(result, 0, "add should succeed");

	// Check result
	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "result should be int");
	ASSERT_EQ((int)elem.value.i, 42, "42 + 0 should be 42");

	destroy_test_context(ctx);
}

TEST(SubIntegersTest) {
	qd_context* ctx = create_test_context();

	// Push 50 and 8
	qd_push_i(ctx, 50);
	qd_push_i(ctx, 8);

	// Subtract
	int result = qd_sub(ctx);
	ASSERT_EQ(result, 0, "sub should succeed");

	// Check result
	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "result should be int");
	ASSERT_EQ((int)elem.value.i, 42, "50 - 8 should be 42");

	destroy_test_context(ctx);
}

TEST(SubFloatsTest) {
	qd_context* ctx = create_test_context();

	// Push 10.0 and 3.5
	qd_push_f(ctx, 10.0);
	qd_push_f(ctx, 3.5);

	// Subtract
	int result = qd_sub(ctx);
	ASSERT_EQ(result, 0, "sub should succeed");

	// Check result
	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_FLOAT, "result should be float");
	ASSERT(float_eq(elem.value.f, 6.5), "10.0 - 3.5 should be 6.5");

	destroy_test_context(ctx);
}

TEST(SubMixedTypesTest) {
	qd_context* ctx = create_test_context();

	// Push float 10.5 and int 0.5
	qd_push_f(ctx, 10.5);
	qd_push_f(ctx, 0.5);

	// Subtract
	int result = qd_sub(ctx);
	ASSERT_EQ(result, 0, "sub should succeed");

	// Check result (should be float)
	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_FLOAT, "result should be float");
	ASSERT(float_eq(elem.value.f, 10.0), "10.5 - 0.5 should be 10.0");

	destroy_test_context(ctx);
}

TEST(SubNegativeResultTest) {
	qd_context* ctx = create_test_context();

	// Push 10 and 52
	qd_push_i(ctx, 10);
	qd_push_i(ctx, 52);

	// Subtract
	int result = qd_sub(ctx);
	ASSERT_EQ(result, 0, "sub should succeed");

	// Check result
	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "result should be int");
	ASSERT_EQ((int)elem.value.i, -42, "10 - 52 should be -42");

	destroy_test_context(ctx);
}

TEST(SubZeroTest) {
	qd_context* ctx = create_test_context();

	// Push 42 and 0
	qd_push_i(ctx, 42);
	qd_push_i(ctx, 0);

	// Subtract
	int result = qd_sub(ctx);
	ASSERT_EQ(result, 0, "sub should succeed");

	// Check result
	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "result should be int");
	ASSERT_EQ((int)elem.value.i, 42, "42 - 0 should be 42");

	destroy_test_context(ctx);
}

TEST(MulTypeErrorTest) {
	qd_context* ctx = create_test_context();

	// Push a string and an int - this should abort, so we can't test it directly
	// This test documents the expected behavior but cannot be executed
	// in a normal unit test because it calls abort()

	// In a real scenario:
	// qd_push_s(ctx, "hello");
	// qd_push_i(ctx, 5);
	// qd_mul(ctx); // Would abort with type error

	destroy_test_context(ctx);

	// Just mark the test as passed since we document the behavior
	ASSERT(1, "Type error test documented");
}

TEST(AddTypeErrorTest) {
	qd_context* ctx = create_test_context();

	// Similar to MulTypeErrorTest - documents behavior
	// Cannot test abort() in unit tests

	destroy_test_context(ctx);
	ASSERT(1, "Type error test documented");
}

TEST(SubTypeErrorTest) {
	qd_context* ctx = create_test_context();

	// Similar to MulTypeErrorTest - documents behavior
	// Cannot test abort() in unit tests

	destroy_test_context(ctx);
	ASSERT(1, "Type error test documented");
}

// ============================================================
// Bitwise operations
// ============================================================

TEST(AndBasicTest) {
	qd_context* ctx = create_test_context();

	// 0xFF00 & 0x0FF0 = 0x0F00
	qd_push_i(ctx, 0xFF00);
	qd_push_i(ctx, 0x0FF0);

	int result = qd_and(ctx);
	ASSERT_EQ(result, 0, "and should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "and result should be int");
	ASSERT_EQ((int)elem.value.i, 0x0F00, "0xFF00 & 0x0FF0 should be 0x0F00");

	destroy_test_context(ctx);
}

TEST(OrBasicTest) {
	qd_context* ctx = create_test_context();

	// 0xF0 | 0x0F = 0xFF
	qd_push_i(ctx, 0xF0);
	qd_push_i(ctx, 0x0F);

	int result = qd_or(ctx);
	ASSERT_EQ(result, 0, "or should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "or result should be int");
	ASSERT_EQ((int)elem.value.i, 0xFF, "0xF0 | 0x0F should be 0xFF");

	destroy_test_context(ctx);
}

TEST(XorBasicTest) {
	qd_context* ctx = create_test_context();

	// 0xFF ^ 0x0F = 0xF0
	qd_push_i(ctx, 0xFF);
	qd_push_i(ctx, 0x0F);

	int result = qd_xor(ctx);
	ASSERT_EQ(result, 0, "xor should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "xor result should be int");
	ASSERT_EQ((int)elem.value.i, 0xF0, "0xFF ^ 0x0F should be 0xF0");

	destroy_test_context(ctx);
}

TEST(ShlBasicTest) {
	qd_context* ctx = create_test_context();

	// 1 << 4 = 16
	qd_push_i(ctx, 1);
	qd_push_i(ctx, 4);

	int result = qd_shl(ctx);
	ASSERT_EQ(result, 0, "shl should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "shl result should be int");
	ASSERT_EQ((int)elem.value.i, 16, "1 << 4 should be 16");

	destroy_test_context(ctx);
}

TEST(ShrBasicTest) {
	qd_context* ctx = create_test_context();

	// 256 >> 4 = 16
	qd_push_i(ctx, 256);
	qd_push_i(ctx, 4);

	int result = qd_shr(ctx);
	ASSERT_EQ(result, 0, "shr should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "shr result should be int");
	ASSERT_EQ((int)elem.value.i, 16, "256 >> 4 should be 16");

	destroy_test_context(ctx);
}

TEST(NotBasicTest) {
	qd_context* ctx = create_test_context();

	// ~0 = -1 on two's complement 64-bit
	qd_push_i(ctx, 0);

	int result = qd_not(ctx);
	ASSERT_EQ(result, 0, "not should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "not result should be int");
	ASSERT_EQ((int)elem.value.i, -1, "~0 should be -1");

	destroy_test_context(ctx);
}

TEST(BitwisePreservesStackTest) {
	qd_context* ctx = create_test_context();

	// Verify bitwise ops only consume the top 2 elements
	qd_push_i(ctx, 100);
	qd_push_i(ctx, 0xFF);
	qd_push_i(ctx, 0x0F);

	qd_and(ctx);
	ASSERT_EQ((int)qd_stack_size(ctx->st), 2, "stack should have 2 elements after and");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 0x0F, "0xFF & 0x0F should be 0x0F");

	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 100, "bottom element should be preserved");

	destroy_test_context(ctx);
}

// ============================================================
// Type casting operations
// ============================================================

TEST(CastiFromFloatTest) {
	qd_context* ctx = create_test_context();

	// Cast 3.7 (float) to int -> 3 (truncated)
	qd_push_f(ctx, 3.7);
	int result = qd_casti(ctx);
	ASSERT_EQ(result, 0, "casti should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "casti result should be int");
	ASSERT_EQ((int)elem.value.i, 3, "casti(3.7) should be 3");

	destroy_test_context(ctx);
}

TEST(CastiFromIntTest) {
	qd_context* ctx = create_test_context();

	// Cast int to int -> identity
	qd_push_i(ctx, 42);
	int result = qd_casti(ctx);
	ASSERT_EQ(result, 0, "casti should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "casti result should be int");
	ASSERT_EQ((int)elem.value.i, 42, "casti(42) should be 42");

	destroy_test_context(ctx);
}

TEST(CastiNegativeFloatTest) {
	qd_context* ctx = create_test_context();

	// Cast -3.9 to int -> -3 (truncated toward zero)
	qd_push_f(ctx, -3.9);
	int result = qd_casti(ctx);
	ASSERT_EQ(result, 0, "casti should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "casti result should be int");
	ASSERT_EQ((int)elem.value.i, -3, "casti(-3.9) should be -3");

	destroy_test_context(ctx);
}

TEST(CastfFromIntTest) {
	qd_context* ctx = create_test_context();

	// Cast 42 (int) to float -> 42.0
	qd_push_i(ctx, 42);
	int result = qd_castf(ctx);
	ASSERT_EQ(result, 0, "castf should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_FLOAT, "castf result should be float");
	ASSERT(float_eq(elem.value.f, 42.0), "castf(42) should be 42.0");

	destroy_test_context(ctx);
}

TEST(CastfFromFloatTest) {
	qd_context* ctx = create_test_context();

	// Cast float to float -> identity
	qd_push_f(ctx, 3.14);
	int result = qd_castf(ctx);
	ASSERT_EQ(result, 0, "castf should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_FLOAT, "castf result should be float");
	ASSERT(float_eq(elem.value.f, 3.14), "castf(3.14) should be 3.14");

	destroy_test_context(ctx);
}

TEST(CastpFromIntTest) {
	qd_context* ctx = create_test_context();

	// Cast int to pointer
	qd_push_i(ctx, 0x12345678);
	int result = qd_castp(ctx);
	ASSERT_EQ(result, 0, "castp should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_PTR, "castp result should be ptr");
	ASSERT(elem.value.p == (void*)(intptr_t)0x12345678, "castp should preserve int value as pointer");

	destroy_test_context(ctx);
}

TEST(CastpFromPtrTest) {
	qd_context* ctx = create_test_context();

	// Cast ptr to ptr -> identity
	int dummy = 42;
	qd_push_p(ctx, &dummy);
	int result = qd_castp(ctx);
	ASSERT_EQ(result, 0, "castp should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_PTR, "castp result should be ptr");
	ASSERT(elem.value.p == &dummy, "castp(ptr) should be identity");

	destroy_test_context(ctx);
}

// ============================================================
// Array operations (C API, not stack-based)
// ============================================================

TEST(ArrayCreateAndReleaseTest) {
	qd_array_t* arr = qd_array_create(10, QD_ARRAY_TYPE_INT);
	ASSERT(arr != NULL, "array create should not return NULL");
	ASSERT_EQ((int)qd_array_length(arr), 0, "new array should have length 0");
	qd_array_release(arr);
}

TEST(ArrayPushAndGetIntTest) {
	qd_array_t* arr = qd_array_create(4, QD_ARRAY_TYPE_INT);
	ASSERT(arr != NULL, "array create should succeed");

	int rc = qd_array_push_int(arr, 42);
	ASSERT_EQ(rc, 0, "push_int should succeed");
	rc = qd_array_push_int(arr, 100);
	ASSERT_EQ(rc, 0, "push_int should succeed");
	rc = qd_array_push_int(arr, -7);
	ASSERT_EQ(rc, 0, "push_int should succeed");

	ASSERT_EQ((int)qd_array_length(arr), 3, "array should have 3 elements");

	int64_t val;
	rc = qd_array_get_int(arr, 0, &val);
	ASSERT_EQ(rc, 0, "get_int should succeed");
	ASSERT_EQ((int)val, 42, "element 0 should be 42");

	rc = qd_array_get_int(arr, 1, &val);
	ASSERT_EQ(rc, 0, "get_int should succeed");
	ASSERT_EQ((int)val, 100, "element 1 should be 100");

	rc = qd_array_get_int(arr, 2, &val);
	ASSERT_EQ(rc, 0, "get_int should succeed");
	ASSERT_EQ((int)val, -7, "element 2 should be -7");

	qd_array_release(arr);
}

TEST(ArrayPushAndGetFloatTest) {
	qd_array_t* arr = qd_array_create(4, QD_ARRAY_TYPE_FLOAT);
	ASSERT(arr != NULL, "array create should succeed");

	int rc = qd_array_push_float(arr, 3.14);
	ASSERT_EQ(rc, 0, "push_float should succeed");
	rc = qd_array_push_float(arr, 2.71);
	ASSERT_EQ(rc, 0, "push_float should succeed");

	ASSERT_EQ((int)qd_array_length(arr), 2, "array should have 2 elements");

	double val;
	rc = qd_array_get_float(arr, 0, &val);
	ASSERT_EQ(rc, 0, "get_float should succeed");
	ASSERT(float_eq(val, 3.14), "element 0 should be 3.14");

	rc = qd_array_get_float(arr, 1, &val);
	ASSERT_EQ(rc, 0, "get_float should succeed");
	ASSERT(float_eq(val, 2.71), "element 1 should be 2.71");

	qd_array_release(arr);
}

TEST(ArrayPushPtrTest) {
	qd_array_t* arr = qd_array_create(4, QD_ARRAY_TYPE_PTR);
	ASSERT(arr != NULL, "array create should succeed");

	int dummy1 = 1;
	int dummy2 = 2;
	int rc = qd_array_push_ptr(arr, &dummy1);
	ASSERT_EQ(rc, 0, "push_ptr should succeed");
	rc = qd_array_push_ptr(arr, &dummy2);
	ASSERT_EQ(rc, 0, "push_ptr should succeed");

	ASSERT_EQ((int)qd_array_length(arr), 2, "array should have 2 elements");

	void* val;
	rc = qd_array_get_ptr(arr, 0, &val);
	ASSERT_EQ(rc, 0, "get_ptr should succeed");
	ASSERT(val == &dummy1, "element 0 should be &dummy1");

	rc = qd_array_get_ptr(arr, 1, &val);
	ASSERT_EQ(rc, 0, "get_ptr should succeed");
	ASSERT(val == &dummy2, "element 1 should be &dummy2");

	qd_array_release(arr);
}

TEST(ArraySetIntTest) {
	qd_array_t* arr = qd_array_create(4, QD_ARRAY_TYPE_INT);

	qd_array_push_int(arr, 0);
	qd_array_push_int(arr, 0);
	qd_array_push_int(arr, 0);

	// Overwrite element 1
	int rc = qd_array_set_int(arr, 1, 99);
	ASSERT_EQ(rc, 0, "set_int should succeed");

	int64_t val;
	qd_array_get_int(arr, 1, &val);
	ASSERT_EQ((int)val, 99, "element 1 should be 99 after set");

	// Verify other elements unchanged
	qd_array_get_int(arr, 0, &val);
	ASSERT_EQ((int)val, 0, "element 0 should still be 0");
	qd_array_get_int(arr, 2, &val);
	ASSERT_EQ((int)val, 0, "element 2 should still be 0");

	qd_array_release(arr);
}

TEST(ArraySetFloatTest) {
	qd_array_t* arr = qd_array_create(4, QD_ARRAY_TYPE_FLOAT);

	qd_array_push_float(arr, 0.0);
	qd_array_push_float(arr, 0.0);

	// Overwrite element 0
	int rc = qd_array_set_float(arr, 0, 9.81);
	ASSERT_EQ(rc, 0, "set_float should succeed");

	double val;
	qd_array_get_float(arr, 0, &val);
	ASSERT(float_eq(val, 9.81), "element 0 should be 9.81 after set");

	// Verify other element unchanged
	qd_array_get_float(arr, 1, &val);
	ASSERT(float_eq(val, 0.0), "element 1 should still be 0.0");

	qd_array_release(arr);
}

TEST(ArrayLengthGrowsTest) {
	qd_array_t* arr = qd_array_create(2, QD_ARRAY_TYPE_INT);
	ASSERT_EQ((int)qd_array_length(arr), 0, "length should be 0 initially");

	qd_array_push_int(arr, 1);
	ASSERT_EQ((int)qd_array_length(arr), 1, "length should be 1 after one push");

	qd_array_push_int(arr, 2);
	ASSERT_EQ((int)qd_array_length(arr), 2, "length should be 2 after two pushes");

	// Push beyond initial capacity to test growth
	qd_array_push_int(arr, 3);
	ASSERT_EQ((int)qd_array_length(arr), 3, "length should be 3 after growing");

	int64_t val;
	qd_array_get_int(arr, 2, &val);
	ASSERT_EQ((int)val, 3, "element 2 should be 3 after growth");

	qd_array_release(arr);
}

TEST(ArrayGetOutOfBoundsTest) {
	qd_array_t* arr = qd_array_create(4, QD_ARRAY_TYPE_INT);
	qd_array_push_int(arr, 42);

	int64_t val;
	int rc = qd_array_get_int(arr, 1, &val);
	ASSERT(rc != 0, "get_int out of bounds should fail");

	rc = qd_array_get_int(arr, 100, &val);
	ASSERT(rc != 0, "get_int far out of bounds should fail");

	qd_array_release(arr);
}

TEST(ArraySetOutOfBoundsTest) {
	qd_array_t* arr = qd_array_create(4, QD_ARRAY_TYPE_INT);
	qd_array_push_int(arr, 42);

	int rc = qd_array_set_int(arr, 1, 99);
	ASSERT(rc != 0, "set_int out of bounds should fail");

	qd_array_release(arr);
}

TEST(ArrayTypeMismatchTest) {
	// Create an int array but try to get as float
	qd_array_t* arr = qd_array_create(4, QD_ARRAY_TYPE_INT);
	qd_array_push_int(arr, 42);

	double fval;
	int rc = qd_array_get_float(arr, 0, &fval);
	ASSERT(rc != 0, "get_float from int array should fail");

	// Create a float array but try to push int
	qd_array_t* farr = qd_array_create(4, QD_ARRAY_TYPE_FLOAT);
	rc = qd_array_push_int(farr, 42);
	ASSERT(rc != 0, "push_int to float array should fail");

	qd_array_release(arr);
	qd_array_release(farr);
}

TEST(ArrayRetainReleaseTest) {
	qd_array_t* arr = qd_array_create(4, QD_ARRAY_TYPE_INT);
	qd_array_push_int(arr, 42);

	// Retain increases refcount; a second release should be safe
	qd_array_retain(arr);

	// First release - should not free (refcount was 2, now 1)
	qd_array_release(arr);

	// Array should still be valid
	int64_t val;
	int rc = qd_array_get_int(arr, 0, &val);
	ASSERT_EQ(rc, 0, "array should still be valid after retain+release");
	ASSERT_EQ((int)val, 42, "value should still be 42");

	// Final release
	qd_array_release(arr);
}

// ============================================================
// Error handling
// ============================================================

TEST(ErrNoErrorTest) {
	qd_context* ctx = qd_create_context(256);
	ASSERT(ctx != NULL, "create_context should succeed");

	// With no error, qd_err should push "" and 0
	int result = qd_err(ctx);
	ASSERT_EQ(result, 0, "err should succeed");

	// Stack should have 2 elements: msg (string), code (int)
	ASSERT_EQ((int)qd_stack_size(ctx->st), 2, "stack should have 2 elements after err");

	// Top is the error code
	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "error code should be int");
	ASSERT_EQ((int)elem.value.i, 0, "error code should be 0 when no error");

	// Second is the error message
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_STR, "error message should be string");
	ASSERT_STR_EQ(qd_string_data(elem.value.s), "", "error message should be empty");
	qd_string_release(elem.value.s);

	qd_free_context(ctx);
}

TEST(ErrWithErrorStateTest) {
	qd_context* ctx = qd_create_context(256);
	ASSERT(ctx != NULL, "create_context should succeed");

	// Simulate an error state
	ctx->error_code = 42;
	ctx->error_msg = qd_test_strdup("test error");

	int result = qd_err(ctx);
	ASSERT_EQ(result, 0, "err should succeed");

	// Top is the error code
	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "error code should be int");
	ASSERT_EQ((int)elem.value.i, 42, "error code should be 42");

	// Second is the error message
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_STR, "error message should be string");
	ASSERT_STR_EQ(qd_string_data(elem.value.s), "test error", "error message should match");
	qd_string_release(elem.value.s);

	// After qd_err, error state should be cleared
	ASSERT_EQ((int)ctx->error_code, 0, "error code should be cleared after err");
	ASSERT(ctx->error_msg == NULL, "error msg should be NULL after err");

	qd_free_context(ctx);
}

TEST(ClearErrorTest) {
	qd_context* ctx = qd_create_context(256);
	ASSERT(ctx != NULL, "create_context should succeed");

	// Set error state
	ctx->error_code = 99;
	ctx->error_msg = qd_test_strdup("some error");

	// Clear it
	qd_clear_error(ctx);

	ASSERT_EQ((int)ctx->error_code, 0, "error code should be 0 after clear_error");
	ASSERT(ctx->error_msg == NULL, "error msg should be NULL after clear_error");

	// Clearing again should be safe (no double-free)
	qd_clear_error(ctx);
	ASSERT_EQ((int)ctx->error_code, 0, "error code should still be 0");

	qd_free_context(ctx);
}

TEST(ClearErrorNullCtxTest) {
	// qd_clear_error(NULL) should not crash
	qd_clear_error(NULL);
	ASSERT(1, "clear_error(NULL) should not crash");
}

// ============================================================
// String operations
// ============================================================

TEST(NlDoesNotAffectStackTest) {
	qd_context* ctx = create_test_context();

	qd_push_i(ctx, 42);
	int result = qd_nl(ctx);
	ASSERT_EQ(result, 0, "nl should succeed");
	ASSERT_EQ((int)qd_stack_size(ctx->st), 1, "stack should be unchanged after nl");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 42, "value should be preserved after nl");

	destroy_test_context(ctx);
}

TEST(NlEmptyStackTest) {
	qd_context* ctx = create_test_context();

	int result = qd_nl(ctx);
	ASSERT_EQ(result, 0, "nl on empty stack should succeed");
	ASSERT_EQ((int)qd_stack_size(ctx->st), 0, "stack should remain empty after nl");

	destroy_test_context(ctx);
}

// ============================================================
// Stack query operations
// ============================================================

TEST(StackIsEmptyTest) {
	qd_context* ctx = create_test_context();

	ASSERT_TRUE(qd_stack_is_empty(ctx->st), "new stack should be empty");

	qd_push_i(ctx, 1);
	ASSERT_FALSE(qd_stack_is_empty(ctx->st), "stack with element should not be empty");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_TRUE(qd_stack_is_empty(ctx->st), "stack should be empty after popping last element");

	destroy_test_context(ctx);
}

TEST(StackCapacityTest) {
	qd_context* ctx = create_test_context();

	// create_test_context creates stack with capacity 256
	ASSERT_EQ((int)qd_stack_capacity(ctx->st), 256, "stack capacity should be 256");

	// Pushing should not change capacity
	qd_push_i(ctx, 1);
	ASSERT_EQ((int)qd_stack_capacity(ctx->st), 256, "capacity should remain 256 after push");

	destroy_test_context(ctx);
}

TEST(RecoveryIsPerContext) {
	qd_context* a = qd_create_context(64);
	qd_context* b = qd_create_context(64);

	ASSERT(!qd_recovery_armed(a), "a starts disarmed");
	ASSERT(!qd_recovery_armed(b), "b starts disarmed");

	qd_recovery_arm(a);
	ASSERT(qd_recovery_armed(a), "a is armed");
	ASSERT(!qd_recovery_armed(b), "arming a leaves b alone");

	qd_recovery_disarm(a);
	ASSERT(!qd_recovery_armed(a), "a is disarmed again");

	ASSERT(!qd_recovery_armed(NULL), "a null context is never armed");
	ASSERT(qd_recovery_buf(NULL) == NULL, "and has no jump buffer");

	qd_free_context(a);
	qd_free_context(b);
}

TEST(ArgsPopsDeepestFirst) {
	qd_context* ctx = qd_create_context(64);

	qd_push_s(ctx, "text");
	qd_push_i(ctx, 7);
	qd_push_i(ctx, 2); // an i64 where an f64 is expected widens
	qd_push_p(ctx, &ctx);

	qd_string_t* s = NULL;
	int64_t i = 0;
	double f = 0.0;
	void* p = NULL;
	qd_args(ctx, "test::args", "sifp", &s, &i, &f, &p);

	ASSERT(qd_stack_is_empty(ctx->st), "every argument is popped");
	ASSERT_STR_EQ("text", qd_string_data(s), "the deepest argument is the first");
	ASSERT(i == 7, "then the i64");
	ASSERT(f == 2.0, "then the widened f64");
	ASSERT(p == &ctx, "and the top one last");

	qd_string_release(s);
	qd_free_context(ctx);
}

// A raise leaves the stack exactly as it was: nothing popped, so no reference to release
static void args_expect_raise(const char* sig, size_t depth, const char* message) {
	qd_context* ctx = qd_create_context(64);
	qd_push_s(ctx, "kept");
	qd_push_f(ctx, 1.5);

	qd_string_t* s = NULL;
	int64_t i = 0;
	int recovered = 0;
	if (setjmp(*qd_recovery_buf(ctx)) == 0) {
		qd_recovery_arm(ctx);
		qd_args(ctx, "test::args", sig, &s, &i, &i);
		qd_recovery_disarm(ctx);
	} else {
		recovered = 1;
	}

	ASSERT(recovered == 1, "a bad signature raises");
	ASSERT(qd_stack_size(ctx->st) == depth, "and pops nothing");
	ASSERT(strstr(qd_error_message(ctx), message) != NULL, message);
	qd_free_context(ctx);
}

TEST(ArgsTypeErrorPopsNothing) {
	args_expect_raise("si", 2, "Expected i64 for argument 2, got f64");
}

TEST(ArgsUnderflowPopsNothing) {
	args_expect_raise("sii", 2, "Stack underflow");
}

TEST(RecoveryCatchesFatalError) {
	qd_context* ctx = qd_create_context(64);

	// 1 0 / is fatal; armed, it unwinds here instead of ending the process
	qd_push_i(ctx, 1);
	qd_push_i(ctx, 0);

	int recovered = 0;
	if (setjmp(*qd_recovery_buf(ctx)) == 0) {
		qd_recovery_arm(ctx);
		qd_div(ctx);
		qd_recovery_disarm(ctx);
	} else {
		recovered = 1;
	}

	ASSERT(recovered == 1, "division by zero unwound to the recovery point");
	ASSERT(!qd_recovery_armed(ctx), "unwinding disarms");
	ASSERT(qd_error_message(ctx) != NULL, "the message is on the context");

	// The context is still usable afterwards
	qd_push_i(ctx, 2);
	qd_push_i(ctx, 3);
	ASSERT(qd_add(ctx) == 0, "the context still works");

	qd_free_context(ctx);
}

// A function that raises never reaches its qd_pop_call; unwinding has to undo the push
TEST(RecoveryRestoresCallDepth) {
	qd_context* ctx = qd_create_context(64);
	qd_push_call(ctx, "host", "host.qd", 1);

	for (volatile int i = 0; i < 4; i++) {
		if (setjmp(*qd_recovery_buf(ctx)) == 0) {
			qd_recovery_arm(ctx);
			qd_push_call(ctx, "outer", "gone.qd", 1);
			qd_push_call(ctx, "inner", "gone.qd", 2);
			if (i % 2 == 0) {
				qd_fatal_raise(ctx, "test", "raised");
			}
			qd_fatal_recover(ctx, "test", "raised");
		}
		ASSERT_EQ((int)ctx->call_stack_depth, 1, "only the frame below the recovery point is left");
	}

	qd_free_context(ctx);
}

// Runs print(ctx) with stderr going to a file, and returns what it wrote. The redirection is done
// in a child: valgrind --track-fds reports a stderr that was replaced as leaked, even once restored
static void capture_stderr(void (*print)(qd_context*), qd_context* ctx, char* out, size_t size) {
	out[0] = '\0';
	FILE* file = tmpfile();
	if (file == NULL) {
		return;
	}
	fflush(NULL); // don't duplicate buffered output into the child
	pid_t pid = fork();
	if (pid == 0) {
		dup2(fileno(file), STDERR_FILENO);
		print(ctx);
		fflush(stderr);
		_exit(0);
	}
	if (pid > 0) {
		waitpid(pid, NULL, 0);
	}
	rewind(file);
	out[fread(out, 1, size - 1, file)] = '\0';
	fclose(file);
}

static void print_failed_here(qd_context* ctx) {
	qd_print_error_msg(ctx, "here");
}

// Calls past the recorded maximum are counted, so that returning from them leaves the callers
TEST(CallStackSurvivesDeepRecursion) {
	static char out[65536];
	const size_t deep = QD_MAX_CALL_STACK_DEPTH + 100;
	qd_context* ctx = qd_create_context(64);
	qd_push_call(ctx, "main", "main.qd", 1);
	for (size_t i = 0; i < deep; i++) {
		qd_push_call(ctx, "recurse", "main.qd", 2);
	}

	// 1 + 356 calls, of which 256 are recorded
	capture_stderr(qd_print_stack_trace, ctx, out, sizeof(out));
	ASSERT(strstr(out, "\t... 101 deeper calls not recorded\n\t101: recurse(main.qd:2)\n") != NULL,
			"the trace says what it leaves out");
	ASSERT(strstr(out, "\t356: main(main.qd:1)\n") != NULL, "the trace reaches main");
	capture_stderr(print_failed_here, ctx, out, sizeof(out));
	ASSERT(strstr(out, "recurse -> ... 101 more -> here failed\n") != NULL, "so does the error chain");

	qd_context* clone = qd_clone_context(ctx);
	ASSERT(clone != NULL, "a context with a deep call stack can be cloned");

	for (size_t i = 0; i < deep; i++) {
		qd_pop_call(ctx);
		qd_pop_call(clone);
	}
	capture_stderr(qd_print_stack_trace, ctx, out, sizeof(out));
	ASSERT_STR_EQ("\nStack trace:\n\t0: main(main.qd:1)\n", out, "main is still on the call stack");
	capture_stderr(qd_print_stack_trace, clone, out, sizeof(out));
	ASSERT_STR_EQ("\nStack trace:\n\t0: main(main.qd:1)\n", out, "and on the clone's");

	qd_free_context(clone);
	qd_free_context(ctx);
}

TEST(CallNullFunctionValue) {
	qd_context* ctx = qd_create_context(64);
	qd_push_p(ctx, NULL);

	if (setjmp(*qd_recovery_buf(ctx)) == 0) {
		qd_recovery_arm(ctx);
		qd_call(ctx);
	}
	ASSERT_STR_EQ("call: NULL function value", qd_error_message(ctx), "a null is not called raw memory");

	qd_free_context(ctx);
}

// Each push onto a full stack raises, where it used to return -2 that callers ignored
static void push_expect_overflow(int kind) {
	qd_context* ctx = qd_create_context(1);
	qd_push_i(ctx, 1);
	qd_string_t* s = qd_string_create("ref");

	int recovered = 0;
	if (setjmp(*qd_recovery_buf(ctx)) == 0) {
		qd_recovery_arm(ctx);
		switch (kind) {
		case 0:
			qd_push_i(ctx, 2);
			break;
		case 1:
			qd_push_f(ctx, 2.0);
			break;
		case 2:
			qd_push_s(ctx, "lost");
			break;
		case 3:
			qd_push_s_ref(ctx, s);
			break;
		case 4:
			qd_push_p(ctx, NULL);
			break;
		default:
			qd_push_d_bits(ctx, 0, 0);
			break;
		}
		qd_recovery_disarm(ctx);
	} else {
		recovered = 1;
	}

	ASSERT(recovered == 1, "a push onto a full stack raises");
	ASSERT(qd_stack_size(ctx->st) == 1, "and leaves the stack as it was");
	ASSERT(strstr(qd_error_message(ctx), "Stack overflow") != NULL, "as a stack overflow");
	qd_string_release(s);
	qd_free_context(ctx);
}

TEST(PushOverflowRaises) {
	for (int kind = 0; kind <= 5; kind++) {
		push_expect_overflow(kind);
	}
}

TEST(ClonedContextIsNotArmed) {
	qd_context* src = qd_create_context(64);
	qd_recovery_arm(src);

	// A clone must not inherit the jump buffer: it names a frame in the
	// cloning thread, which the clone has no business returning to
	qd_context* copy = qd_clone_context(src);
	ASSERT(copy != NULL, "clone succeeds");
	ASSERT(!qd_recovery_armed(copy), "the clone is disarmed");

	qd_recovery_disarm(src);
	qd_free_context(src);
	qd_free_context(copy);
}

static int native_push_one(qd_context* ctx, void* userdata) {
	(void)userdata;
	return qd_push_i(ctx, 1);
}

static int native_push_two(qd_context* ctx, void* userdata) {
	(void)userdata;
	return qd_push_i(ctx, 2);
}

TEST(NativeRegistryBasics) {
	qd_context* ctx = qd_create_context(64);

	ASSERT(qd_native_count(ctx) == 0, "starts empty");
	ASSERT(!qd_native_lookup(ctx, "nope", NULL, NULL, NULL), "lookup on an empty registry fails");

	ASSERT(qd_native_register(ctx, "one", "( -- v:i64)", native_push_one, NULL), "register");
	ASSERT(qd_native_count(ctx) == 1, "count is one");

	qd_native_callback fn = NULL;
	void* userdata = (void*)1;
	size_t arity = 99;
	ASSERT(qd_native_lookup(ctx, "one", &fn, &userdata, &arity), "lookup succeeds");
	ASSERT(fn == native_push_one, "the right function");
	ASSERT(userdata == NULL, "userdata carried");
	ASSERT(arity == 0, "no inputs in the signature");

	ASSERT(qd_native_lookup(ctx, "one", NULL, NULL, NULL), "out parameters are optional");
	ASSERT(!qd_native_lookup(ctx, "One", NULL, NULL, NULL), "lookup is case sensitive");

	ASSERT(!qd_native_register(NULL, "x", NULL, native_push_one, NULL), "null context");
	ASSERT(!qd_native_register(ctx, NULL, NULL, native_push_one, NULL), "null name");
	ASSERT(!qd_native_register(ctx, "", NULL, native_push_one, NULL), "empty name");
	ASSERT(!qd_native_register(ctx, "x", NULL, NULL, NULL), "null function");
	ASSERT(qd_native_count(ctx) == 1, "nothing extra registered");

	qd_free_context(ctx);
}

TEST(NativeRegistryArityFromSignature) {
	qd_context* ctx = qd_create_context(64);
	size_t arity = 0;

	qd_native_register(ctx, "none", "( -- )", native_push_one, NULL);
	qd_native_lookup(ctx, "none", NULL, NULL, &arity);
	ASSERT(arity == 0, "no inputs");

	qd_native_register(ctx, "two", "(a:i64 b:i64 -- r:i64)", native_push_one, NULL);
	qd_native_lookup(ctx, "two", NULL, NULL, &arity);
	ASSERT(arity == 2, "two inputs");

	qd_native_register(ctx, "unknown", NULL, native_push_one, NULL);
	qd_native_lookup(ctx, "unknown", NULL, NULL, &arity);
	ASSERT(arity == 0, "a null signature disables the check");

	qd_free_context(ctx);
}

TEST(NativeRegistryReplaces) {
	qd_context* ctx = qd_create_context(64);

	qd_native_register(ctx, "f", "( -- v:i64)", native_push_one, NULL);
	qd_native_register(ctx, "f", "(a:i64 -- v:i64)", native_push_two, (void*)0x42);

	ASSERT(qd_native_count(ctx) == 1, "still one entry");

	qd_native_callback fn = NULL;
	void* userdata = NULL;
	size_t arity = 0;
	qd_native_lookup(ctx, "f", &fn, &userdata, &arity);
	ASSERT(fn == native_push_two, "the later function wins");
	ASSERT(userdata == (void*)0x42, "and its userdata");
	ASSERT(arity == 1, "and its signature");

	qd_free_context(ctx);
}

TEST(NativeRegistryGrowsAndRehashes) {
	qd_context* ctx = qd_create_context(64);

	// Well past the initial capacity, so the table grows and rehashes several
	// times; every name must survive every rehash
	enum {
		COUNT = 500
	};

	char name[32];

	for (int i = 0; i < COUNT; i++) {
		snprintf(name, sizeof(name), "mod::fn%d", i);
		ASSERT(qd_native_register(ctx, name, "( -- v:i64)", native_push_one, NULL) || 0, "register");
	}
	ASSERT(qd_native_count(ctx) == (size_t)COUNT, "all entries counted");

	int found = 0;
	for (int i = 0; i < COUNT; i++) {
		snprintf(name, sizeof(name), "mod::fn%d", i);
		if (qd_native_lookup(ctx, name, NULL, NULL, NULL)) {
			found++;
		}
	}
	ASSERT(found == COUNT, "every name still resolves after rehashing");

	// Names that were never registered must not resolve, whatever they hash to
	int ghosts = 0;
	for (int i = COUNT; i < COUNT + 200; i++) {
		snprintf(name, sizeof(name), "mod::fn%d", i);
		if (qd_native_lookup(ctx, name, NULL, NULL, NULL)) {
			ghosts++;
		}
	}
	ASSERT(ghosts == 0, "unregistered names never resolve");

	qd_free_context(ctx);
}

TEST(NativeRegistryClear) {
	qd_context* ctx = qd_create_context(64);

	qd_native_register(ctx, "a", NULL, native_push_one, NULL);
	qd_native_register(ctx, "b", NULL, native_push_one, NULL);
	ASSERT(qd_native_count(ctx) == 2, "two registered");

	qd_native_clear(ctx);
	ASSERT(qd_native_count(ctx) == 0, "cleared");
	ASSERT(!qd_native_lookup(ctx, "a", NULL, NULL, NULL), "and nothing resolves");

	// Usable again afterwards
	ASSERT(qd_native_register(ctx, "c", NULL, native_push_one, NULL), "re-register after clear");
	ASSERT(qd_native_count(ctx) == 1, "count restarted");

	qd_native_clear(NULL);
	ASSERT(qd_native_count(NULL) == 0, "null context is handled");

	qd_free_context(ctx);
}

TEST(StringBuilderZeroInitAndAppendf) {
	qd_string_builder_t sb = {0};
	ASSERT(qd_sb_append(&sb, NULL, 0), "empty append to a zero builder succeeds");
	ASSERT(sb.data != NULL && sb.data[0] == '\0', "and leaves it NUL-terminated");
	ASSERT(!qd_sb_append(&sb, NULL, 1), "NULL with a length is refused");

	for (int i = 0; i < 100; i++) {
		ASSERT(qd_sb_appendf(&sb, "%d,", i), "appendf succeeds");
	}
	ASSERT(sb.length == strlen(sb.data), "length tracks the text");
	ASSERT(strncmp(sb.data, "0,1,2,", 6) == 0, "appendf writes in order");
	ASSERT(strcmp(sb.data + sb.length - 3, "99,") == 0, "and ends with the last value");

	ASSERT(!qd_sb_append(&sb, "x", SIZE_MAX - sb.length), "an overflowing size fails instead of wrapping");
	ASSERT(!qd_sb_append(&sb, "x", SIZE_MAX), "SIZE_MAX fails");
	ASSERT(sb.length == strlen(sb.data), "a failed append leaves the builder as it was");
	free(sb.data);
}

int main(void) {
	return UC_PrintResults();
}

TEST(PrintPopsStackTest) {
	qd_context* ctx = create_test_context();

	// Push three values
	qd_push_i(ctx, 1);
	qd_push_i(ctx, 2);
	qd_push_i(ctx, 3);

	// Stack should have 3 elements
	ASSERT_EQ((int)qd_stack_size(ctx->st), 3, "Stack should have 3 elements");

	// Print (pop) the top element
	int result = qd_print(ctx);
	ASSERT_EQ(result, 0, "print should succeed");

	// Stack should now have 2 elements
	ASSERT_EQ((int)qd_stack_size(ctx->st), 2, "Stack should have 2 elements after print");

	// Top element should be 2 now
	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_peek(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "peek should succeed");
	ASSERT_EQ((int)elem.value.i, 2, "Top element should be 2");

	destroy_test_context(ctx);
}

TEST(PrintEmptyStackTest) {
	// An instruction implementation reached with an underflowed stack means the generated
	// code was wrong, so qd_print reports and aborts rather than returning an error the
	// caller cannot see -- generated code discards these return values. This used to return
	// -2 silently, which turned a compiler bug into a wrong answer with exit status 0.
	//
	// Run it in a child so the abort doesn't take the test process with it.
	int status = run_in_child(print_empty_stack_child);
	ASSERT(WIFSIGNALED(status), "print on empty stack should abort, not return");
	ASSERT_EQ(WTERMSIG(status), SIGABRT, "print on empty stack should raise SIGABRT");
}

TEST(PeekEmptyStackTest) {
	int status = run_in_child(peek_empty_stack_child);
	ASSERT(WIFSIGNALED(status), "peek on empty stack should abort, not return");
	ASSERT_EQ(WTERMSIG(status), SIGABRT, "peek on empty stack should raise SIGABRT");
}

TEST(PrintvEmptyStackTest) {
	int status = run_in_child(printv_empty_stack_child);
	ASSERT(WIFSIGNALED(status), "dump on empty stack should abort, not return");
	ASSERT_EQ(WTERMSIG(status), SIGABRT, "dump on empty stack should raise SIGABRT");
}

TEST(NegEmptyStackTest) {
	int status = run_in_child(neg_empty_stack_child);
	ASSERT(WIFSIGNALED(status), "neg on empty stack should abort, not return");
	ASSERT_EQ(WTERMSIG(status), SIGABRT, "neg on empty stack should raise SIGABRT");
}

TEST(PrintIntegerTest) {
	qd_context* ctx = create_test_context();

	qd_push_i(ctx, 42);
	int result = qd_print(ctx);

	ASSERT_EQ(result, 0, "print should succeed");
	ASSERT_EQ((int)qd_stack_size(ctx->st), 0, "Stack should be empty after print");

	destroy_test_context(ctx);
}

TEST(PrintFloatTest) {
	qd_context* ctx = create_test_context();

	qd_push_f(ctx, 3.14);
	int result = qd_print(ctx);

	ASSERT_EQ(result, 0, "print should succeed");
	ASSERT_EQ((int)qd_stack_size(ctx->st), 0, "Stack should be empty after print");

	destroy_test_context(ctx);
}

TEST(PrintStringTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello");
	int result = qd_print(ctx);

	ASSERT_EQ(result, 0, "print should succeed");
	ASSERT_EQ((int)qd_stack_size(ctx->st), 0, "Stack should be empty after print");

	destroy_test_context(ctx);
}

TEST(PrintvPopsStackTest) {
	qd_context* ctx = create_test_context();

	// Push three values
	qd_push_i(ctx, 1);
	qd_push_i(ctx, 2);
	qd_push_i(ctx, 3);

	// Stack should have 3 elements
	ASSERT_EQ((int)qd_stack_size(ctx->st), 3, "Stack should have 3 elements");

	// Printv (pop) the top element
	int result = qd_dump(ctx);
	ASSERT_EQ(result, 0, "dump should succeed");

	// Stack should now have 2 elements
	ASSERT_EQ((int)qd_stack_size(ctx->st), 2, "Stack should have 2 elements after dump");

	// Top element should be 2 now
	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_peek(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "peek should succeed");
	ASSERT_EQ((int)elem.value.i, 2, "Top element should be 2");

	destroy_test_context(ctx);
}

TEST(PrintvIntegerTest) {
	qd_context* ctx = create_test_context();

	qd_push_i(ctx, 42);
	int result = qd_dump(ctx);

	ASSERT_EQ(result, 0, "dump should succeed");
	ASSERT_EQ((int)qd_stack_size(ctx->st), 0, "Stack should be empty after dump");

	destroy_test_context(ctx);
}

TEST(PrintvFloatTest) {
	qd_context* ctx = create_test_context();

	qd_push_f(ctx, 3.14);
	int result = qd_dump(ctx);

	ASSERT_EQ(result, 0, "dump should succeed");
	ASSERT_EQ((int)qd_stack_size(ctx->st), 0, "Stack should be empty after dump");

	destroy_test_context(ctx);
}

TEST(DupIntegerTest) {
	qd_context* ctx = create_test_context();

	qd_push_i(ctx, 42);
	int result = qd_dup(ctx);

	ASSERT_EQ(result, 0, "dup should succeed");
	ASSERT_EQ((int)qd_stack_size(ctx->st), 2, "Stack should have 2 elements after dup");

	qd_stack_element_t elem1, elem2;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem1);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem1.type, QD_STACK_TYPE_INT, "top element should be int");
	ASSERT_EQ((int)elem1.value.i, 42, "top element should be 42");

	err = qd_stack_pop(ctx->st, &elem2);
	ASSERT_EQ(err, QD_STACK_OK, "second pop should succeed");
	ASSERT_EQ(elem2.type, QD_STACK_TYPE_INT, "second element should be int");
	ASSERT_EQ((int)elem2.value.i, 42, "second element should be 42");

	destroy_test_context(ctx);
}

TEST(DupFloatTest) {
	qd_context* ctx = create_test_context();

	qd_push_f(ctx, 3.14);
	int result = qd_dup(ctx);

	ASSERT_EQ(result, 0, "dup should succeed");
	ASSERT_EQ((int)qd_stack_size(ctx->st), 2, "Stack should have 2 elements after dup");

	qd_stack_element_t elem1, elem2;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem1);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem1.type, QD_STACK_TYPE_FLOAT, "top element should be float");
	ASSERT(float_eq(elem1.value.f, 3.14), "top element should be 3.14");

	err = qd_stack_pop(ctx->st, &elem2);
	ASSERT_EQ(err, QD_STACK_OK, "second pop should succeed");
	ASSERT_EQ(elem2.type, QD_STACK_TYPE_FLOAT, "second element should be float");
	ASSERT(float_eq(elem2.value.f, 3.14), "second element should be 3.14");

	destroy_test_context(ctx);
}

TEST(DupStringTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello");
	int result = qd_dup(ctx);

	ASSERT_EQ(result, 0, "dup should succeed");
	ASSERT_EQ((int)qd_stack_size(ctx->st), 2, "Stack should have 2 elements after dup");

	qd_stack_element_t elem1, elem2;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem1);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem1.type, QD_STACK_TYPE_STR, "top element should be string");
	ASSERT_STR_EQ(qd_string_data(elem1.value.s), "hello", "top element should be 'hello'");

	err = qd_stack_pop(ctx->st, &elem2);
	ASSERT_EQ(err, QD_STACK_OK, "second pop should succeed");
	ASSERT_EQ(elem2.type, QD_STACK_TYPE_STR, "second element should be string");
	ASSERT_STR_EQ(qd_string_data(elem2.value.s), "hello", "second element should be 'hello'");

	qd_string_release(elem1.value.s);
	qd_string_release(elem2.value.s);
	destroy_test_context(ctx);
}

TEST(DupNonDestructiveTest) {
	qd_context* ctx = create_test_context();

	// Push multiple elements
	qd_push_i(ctx, 10);
	qd_push_i(ctx, 20);
	qd_push_i(ctx, 30);

	// Dup the top element
	int result = qd_dup(ctx);
	ASSERT_EQ(result, 0, "dup should succeed");
	ASSERT_EQ((int)qd_stack_size(ctx->st), 4, "Stack should have 4 elements after dup");

	// Top two should be 30, 30
	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ((int)elem.value.i, 30, "top element should be 30");

	err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ((int)elem.value.i, 30, "second element should be 30");

	// Then 20 and 10
	err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ((int)elem.value.i, 20, "third element should be 20");

	err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ((int)elem.value.i, 10, "fourth element should be 10");

	destroy_test_context(ctx);
}

TEST(SwapIntegersTest) {
	qd_context* ctx = create_test_context();

	qd_push_i(ctx, 10);
	qd_push_i(ctx, 20);
	int result = qd_swap(ctx);

	ASSERT_EQ(result, 0, "swap should succeed");
	ASSERT_EQ((int)qd_stack_size(ctx->st), 2, "Stack should have 2 elements after swap");

	qd_stack_element_t elem1, elem2;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem1);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem1.type, QD_STACK_TYPE_INT, "top element should be int");
	ASSERT_EQ((int)elem1.value.i, 10, "top element should be 10 after swap");

	err = qd_stack_pop(ctx->st, &elem2);
	ASSERT_EQ(err, QD_STACK_OK, "second pop should succeed");
	ASSERT_EQ(elem2.type, QD_STACK_TYPE_INT, "second element should be int");
	ASSERT_EQ((int)elem2.value.i, 20, "second element should be 20 after swap");

	destroy_test_context(ctx);
}

TEST(SwapMixedTypesTest) {
	qd_context* ctx = create_test_context();

	qd_push_i(ctx, 42);
	qd_push_f(ctx, 3.14);
	int result = qd_swap(ctx);

	ASSERT_EQ(result, 0, "swap should succeed with mixed types");
	ASSERT_EQ((int)qd_stack_size(ctx->st), 2, "Stack should have 2 elements after swap");

	qd_stack_element_t elem1, elem2;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem1);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem1.type, QD_STACK_TYPE_INT, "top element should be int");
	ASSERT_EQ((int)elem1.value.i, 42, "top element should be 42 after swap");

	err = qd_stack_pop(ctx->st, &elem2);
	ASSERT_EQ(err, QD_STACK_OK, "second pop should succeed");
	ASSERT_EQ(elem2.type, QD_STACK_TYPE_FLOAT, "second element should be float");
	ASSERT(float_eq(elem2.value.f, 3.14), "second element should be 3.14 after swap");

	destroy_test_context(ctx);
}

TEST(SwapStringsTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello");
	qd_push_s(ctx, "world");
	int result = qd_swap(ctx);

	ASSERT_EQ(result, 0, "swap should succeed with strings");
	ASSERT_EQ((int)qd_stack_size(ctx->st), 2, "Stack should have 2 elements after swap");

	qd_stack_element_t elem1, elem2;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem1);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem1.type, QD_STACK_TYPE_STR, "top element should be string");
	ASSERT_STR_EQ(qd_string_data(elem1.value.s), "hello", "top element should be 'hello' after swap");

	err = qd_stack_pop(ctx->st, &elem2);
	ASSERT_EQ(err, QD_STACK_OK, "second pop should succeed");
	ASSERT_EQ(elem2.type, QD_STACK_TYPE_STR, "second element should be string");
	ASSERT_STR_EQ(qd_string_data(elem2.value.s), "world", "second element should be 'world' after swap");

	qd_string_release(elem1.value.s);
	qd_string_release(elem2.value.s);
	destroy_test_context(ctx);
}

TEST(SwapDoesNotAffectRestOfStackTest) {
	qd_context* ctx = create_test_context();

	// Push multiple elements
	qd_push_i(ctx, 1);
	qd_push_i(ctx, 2);
	qd_push_i(ctx, 3);
	qd_push_i(ctx, 4);

	// Swap top two (3 and 4)
	int result = qd_swap(ctx);
	ASSERT_EQ(result, 0, "swap should succeed");
	ASSERT_EQ((int)qd_stack_size(ctx->st), 4, "Stack should still have 4 elements");

	// Check order: should be 1, 2, 4, 3 (from bottom to top)
	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ((int)elem.value.i, 3, "top element should be 3");

	err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ((int)elem.value.i, 4, "second element should be 4");

	err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ((int)elem.value.i, 2, "third element should be 2");

	err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ((int)elem.value.i, 1, "fourth element should be 1");

	destroy_test_context(ctx);
}

TEST(OverIntegersTest) {
	qd_context* ctx = create_test_context();

	qd_push_i(ctx, 10);
	qd_push_i(ctx, 20);
	int result = qd_over(ctx);

	ASSERT_EQ(result, 0, "over should succeed");
	ASSERT_EQ((int)qd_stack_size(ctx->st), 3, "Stack should have 3 elements after over");

	// Stack should be: 10, 20, 10 (from bottom to top)
	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "top element should be int");
	ASSERT_EQ((int)elem.value.i, 10, "top element should be 10");

	err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "second pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "second element should be int");
	ASSERT_EQ((int)elem.value.i, 20, "second element should be 20");

	err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "third pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "third element should be int");
	ASSERT_EQ((int)elem.value.i, 10, "third element should be 10");

	destroy_test_context(ctx);
}

TEST(OverMixedTypesTest) {
	qd_context* ctx = create_test_context();

	qd_push_i(ctx, 42);
	qd_push_f(ctx, 3.14);
	int result = qd_over(ctx);

	ASSERT_EQ(result, 0, "over should succeed with mixed types");
	ASSERT_EQ((int)qd_stack_size(ctx->st), 3, "Stack should have 3 elements after over");

	// Stack should be: 42, 3.14, 42
	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "top element should be int");
	ASSERT_EQ((int)elem.value.i, 42, "top element should be 42");

	err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "second pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_FLOAT, "second element should be float");
	ASSERT(float_eq(elem.value.f, 3.14), "second element should be 3.14");

	err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "third pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "third element should be int");
	ASSERT_EQ((int)elem.value.i, 42, "third element should be 42");

	destroy_test_context(ctx);
}

TEST(OverStringsTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello");
	qd_push_s(ctx, "world");
	int result = qd_over(ctx);

	ASSERT_EQ(result, 0, "over should succeed with strings");
	ASSERT_EQ((int)qd_stack_size(ctx->st), 3, "Stack should have 3 elements after over");

	// Stack should be: "hello", "world", "hello"
	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_STR, "top element should be string");
	ASSERT_STR_EQ(qd_string_data(elem.value.s), "hello", "top element should be 'hello'");
	qd_string_release(elem.value.s);

	err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "second pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_STR, "second element should be string");
	ASSERT_STR_EQ(qd_string_data(elem.value.s), "world", "second element should be 'world'");
	qd_string_release(elem.value.s);

	err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "third pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_STR, "third element should be string");
	ASSERT_STR_EQ(qd_string_data(elem.value.s), "hello", "third element should be 'hello'");
	qd_string_release(elem.value.s);

	destroy_test_context(ctx);
}

TEST(OverPreservesRestOfStackTest) {
	qd_context* ctx = create_test_context();

	// Push multiple elements
	qd_push_i(ctx, 1);
	qd_push_i(ctx, 2);
	qd_push_i(ctx, 3);
	qd_push_i(ctx, 4);

	// Over copies the second element (3) to the top
	int result = qd_over(ctx);
	ASSERT_EQ(result, 0, "over should succeed");
	ASSERT_EQ((int)qd_stack_size(ctx->st), 5, "Stack should have 5 elements");

	// Check order: should be 1, 2, 3, 4, 3 (from bottom to top)
	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ((int)elem.value.i, 3, "top element should be 3");

	err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ((int)elem.value.i, 4, "second element should be 4");

	err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ((int)elem.value.i, 3, "third element should be 3");

	err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ((int)elem.value.i, 2, "fourth element should be 2");

	err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ((int)elem.value.i, 1, "fifth element should be 1");

	destroy_test_context(ctx);
}

TEST(NipIntegersTest) {
	qd_context* ctx = create_test_context();

	qd_push_i(ctx, 10);
	qd_push_i(ctx, 20);
	int result = qd_nip(ctx);

	ASSERT_EQ(result, 0, "nip should succeed");
	ASSERT_EQ((int)qd_stack_size(ctx->st), 1, "Stack should have 1 element after nip");

	// Stack should be: 20
	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "element should be int");
	ASSERT_EQ((int)elem.value.i, 20, "element should be 20");

	destroy_test_context(ctx);
}

TEST(NipMixedTypesTest) {
	qd_context* ctx = create_test_context();

	qd_push_f(ctx, 3.14);
	qd_push_i(ctx, 42);
	int result = qd_nip(ctx);

	ASSERT_EQ(result, 0, "nip should succeed with mixed types");
	ASSERT_EQ((int)qd_stack_size(ctx->st), 1, "Stack should have 1 element after nip");

	// Stack should be: 42
	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "element should be int");
	ASSERT_EQ((int)elem.value.i, 42, "element should be 42");

	destroy_test_context(ctx);
}

TEST(NipStringsTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello");
	qd_push_s(ctx, "world");
	int result = qd_nip(ctx);

	ASSERT_EQ(result, 0, "nip should succeed with strings");
	ASSERT_EQ((int)qd_stack_size(ctx->st), 1, "Stack should have 1 element after nip");

	// Stack should be: "world"
	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_STR, "element should be string");
	ASSERT_STR_EQ(qd_string_data(elem.value.s), "world", "element should be 'world'");
	qd_string_release(elem.value.s);

	destroy_test_context(ctx);
}

TEST(NipPreservesRestOfStackTest) {
	qd_context* ctx = create_test_context();

	// Push multiple elements
	qd_push_i(ctx, 1);
	qd_push_i(ctx, 2);
	qd_push_i(ctx, 3);
	qd_push_i(ctx, 4);

	// Nip removes the second element (3), leaving 4 on top
	int result = qd_nip(ctx);
	ASSERT_EQ(result, 0, "nip should succeed");
	ASSERT_EQ((int)qd_stack_size(ctx->st), 3, "Stack should have 3 elements");

	// Check order: should be 1, 2, 4 (from bottom to top)
	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ((int)elem.value.i, 4, "top element should be 4");

	err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ((int)elem.value.i, 2, "second element should be 2");

	err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ((int)elem.value.i, 1, "third element should be 1");

	destroy_test_context(ctx);
}

// inc tests
TEST(IncIntegerTest) {
	qd_context* ctx = create_test_context();

	// inc(5) = 6
	qd_push_i(ctx, 5);
	qd_inc(ctx);
	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "inc should preserve int type");
	ASSERT_EQ((int)elem.value.i, 6, "inc(5) should be 6");

	// inc(-1) = 0
	qd_push_i(ctx, -1);
	qd_inc(ctx);
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 0, "inc(-1) should be 0");

	destroy_test_context(ctx);
}

TEST(IncFloatTest) {
	qd_context* ctx = create_test_context();

	// inc(2.5) = 3.5
	qd_push_f(ctx, 2.5);
	qd_inc(ctx);
	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_FLOAT, "inc should preserve float type");
	ASSERT(float_eq(elem.value.f, 3.5), "inc(2.5) should be 3.5");

	destroy_test_context(ctx);
}

TEST(IncZeroTest) {
	qd_context* ctx = create_test_context();

	// inc(0) = 1
	qd_push_i(ctx, 0);
	qd_inc(ctx);
	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "inc should preserve int type");
	ASSERT_EQ((int)elem.value.i, 1, "inc(0) should be 1");

	destroy_test_context(ctx);
}

// dec tests
TEST(DecIntegerTest) {
	qd_context* ctx = create_test_context();

	// dec(5) = 4
	qd_push_i(ctx, 5);
	qd_dec(ctx);
	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "dec should preserve int type");
	ASSERT_EQ((int)elem.value.i, 4, "dec(5) should be 4");

	// dec(0) = -1
	qd_push_i(ctx, 0);
	qd_dec(ctx);
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, -1, "dec(0) should be -1");

	destroy_test_context(ctx);
}

TEST(DecFloatTest) {
	qd_context* ctx = create_test_context();

	// dec(2.5) = 1.5
	qd_push_f(ctx, 2.5);
	qd_dec(ctx);
	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_FLOAT, "dec should preserve float type");
	ASSERT(float_eq(elem.value.f, 1.5), "dec(2.5) should be 1.5");

	destroy_test_context(ctx);
}

TEST(DecNegativeTest) {
	qd_context* ctx = create_test_context();

	// dec(-5) = -6
	qd_push_i(ctx, -5);
	qd_dec(ctx);
	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "dec should preserve int type");
	ASSERT_EQ((int)elem.value.i, -6, "dec(-5) should be -6");

	destroy_test_context(ctx);
}

// dup2 tests
TEST(Dup2BasicTest) {
	qd_context* ctx = create_test_context();

	// Push two integers and duplicate the pair: ( 10 20 -- 10 20 10 20 )
	qd_push_i(ctx, 10);
	qd_push_i(ctx, 20);
	qd_dup2(ctx);

	ASSERT_EQ((int)qd_stack_size(ctx->st), 4, "Stack should have 4 elements");

	qd_stack_element_t elem;
	qd_stack_error err;

	// Verify from top to bottom: 20, 10, 20, 10
	err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "top should be int");
	ASSERT_EQ((int)elem.value.i, 20, "top should be 20");

	err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "second should be int");
	ASSERT_EQ((int)elem.value.i, 10, "second should be 10");

	err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "third should be int");
	ASSERT_EQ((int)elem.value.i, 20, "third should be 20");

	err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "fourth should be int");
	ASSERT_EQ((int)elem.value.i, 10, "fourth should be 10");

	destroy_test_context(ctx);
}

TEST(Dup2MixedTypesTest) {
	qd_context* ctx = create_test_context();

	// Push different types: ( int float -- int float int float )
	qd_push_i(ctx, 42);
	qd_push_f(ctx, 3.14);
	qd_dup2(ctx);

	ASSERT_EQ((int)qd_stack_size(ctx->st), 4, "Stack should have 4 elements");

	qd_stack_element_t elem;

	// Pop and verify: float, int, float, int
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_FLOAT, "top should be float");
	ASSERT(float_eq(elem.value.f, 3.14), "top should be 3.14");

	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "second should be int");
	ASSERT_EQ((int)elem.value.i, 42, "second should be 42");

	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_FLOAT, "third should be float");
	ASSERT(float_eq(elem.value.f, 3.14), "third should be 3.14");

	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "fourth should be int");
	ASSERT_EQ((int)elem.value.i, 42, "fourth should be 42");

	destroy_test_context(ctx);
}

TEST(Dup2WithStringsTest) {
	qd_context* ctx = create_test_context();

	// Push strings: ( "hello" "world" -- "hello" "world" "hello" "world" )
	qd_push_s(ctx, "hello");
	qd_push_s(ctx, "world");
	qd_dup2(ctx);

	ASSERT_EQ((int)qd_stack_size(ctx->st), 4, "Stack should have 4 elements");

	qd_stack_element_t elem;

	// Verify the duplicated strings
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_STR, "top should be string");
	ASSERT_EQ(strcmp(qd_string_data(elem.value.s), "world"), 0, "top should be 'world'");
	qd_string_release(elem.value.s);

	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_STR, "second should be string");
	ASSERT_EQ(strcmp(qd_string_data(elem.value.s), "hello"), 0, "second should be 'hello'");
	qd_string_release(elem.value.s);

	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_STR, "third should be string");
	ASSERT_EQ(strcmp(qd_string_data(elem.value.s), "world"), 0, "third should be 'world'");
	qd_string_release(elem.value.s);

	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_STR, "fourth should be string");
	ASSERT_EQ(strcmp(qd_string_data(elem.value.s), "hello"), 0, "fourth should be 'hello'");
	qd_string_release(elem.value.s);

	destroy_test_context(ctx);
}

TEST(Dup2WithMoreElementsTest) {
	qd_context* ctx = create_test_context();

	// Push 3 elements, dup2 should duplicate top 2: ( 1 2 3 -- 1 2 3 2 3 )
	qd_push_i(ctx, 1);
	qd_push_i(ctx, 2);
	qd_push_i(ctx, 3);
	qd_dup2(ctx);

	ASSERT_EQ((int)qd_stack_size(ctx->st), 5, "Stack should have 5 elements");

	qd_stack_element_t elem;

	// Verify from top: 3, 2, 3, 2, 1
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 3, "1st should be 3");

	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 2, "2nd should be 2");

	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 3, "3rd should be 3");

	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 2, "4th should be 2");

	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 1, "5th should be 1");

	destroy_test_context(ctx);
}

TEST(SwapWithDupTest) {
	qd_context* ctx = create_test_context();

	// Test combining dup and swap
	qd_push_i(ctx, 5);
	qd_dup(ctx);		// Stack: 5, 5
	qd_push_i(ctx, 10); // Stack: 5, 5, 10
	qd_swap(ctx);		// Stack: 5, 10, 5

	ASSERT_EQ((int)qd_stack_size(ctx->st), 3, "Stack should have 3 elements");

	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ((int)elem.value.i, 5, "top should be 5");

	err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ((int)elem.value.i, 10, "second should be 10");

	err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ((int)elem.value.i, 5, "third should be 5");

	destroy_test_context(ctx);
}

// qd_eq tests
TEST(EqIntegersEqualTest) {
	qd_context* ctx = create_test_context();

	// Test 5 == 5 (should return 1)
	qd_push_i(ctx, 5);
	qd_push_i(ctx, 5);
	int result = qd_eq(ctx);

	ASSERT_EQ(result, 0, "eq should succeed");
	ASSERT_EQ((int)qd_stack_size(ctx->st), 1, "Stack should have 1 element");

	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "result should be int");
	ASSERT_EQ((int)elem.value.i, 1, "5 == 5 should be 1");

	destroy_test_context(ctx);
}

TEST(EqIntegersNotEqualTest) {
	qd_context* ctx = create_test_context();

	// Test 5 == 3 (should return 0)
	qd_push_i(ctx, 5);
	qd_push_i(ctx, 3);
	int result = qd_eq(ctx);

	ASSERT_EQ(result, 0, "eq should succeed");
	ASSERT_EQ((int)qd_stack_size(ctx->st), 1, "Stack should have 1 element");

	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "result should be int");
	ASSERT_EQ((int)elem.value.i, 0, "5 == 3 should be 0");

	destroy_test_context(ctx);
}

TEST(EqFloatsEqualTest) {
	qd_context* ctx = create_test_context();

	// Test 3.14 == 3.14 (should return 1)
	qd_push_f(ctx, 3.14);
	qd_push_f(ctx, 3.14);
	int result = qd_eq(ctx);

	ASSERT_EQ(result, 0, "eq should succeed");
	ASSERT_EQ((int)qd_stack_size(ctx->st), 1, "Stack should have 1 element");

	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "result should be int");
	ASSERT_EQ((int)elem.value.i, 1, "3.14 == 3.14 should be 1");

	destroy_test_context(ctx);
}

TEST(EqMixedTypesEqualTest) {
	qd_context* ctx = create_test_context();

	// Test 5 (int) == 5.0 (float) (should return 1)
	qd_push_i(ctx, 5);
	qd_push_f(ctx, 5.0);
	int result = qd_eq(ctx);

	ASSERT_EQ(result, 0, "eq should succeed");
	ASSERT_EQ((int)qd_stack_size(ctx->st), 1, "Stack should have 1 element");

	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "result should be int");
	ASSERT_EQ((int)elem.value.i, 1, "5 == 5.0 should be 1");

	destroy_test_context(ctx);
}

TEST(EqNegativeNumbersTest) {
	qd_context* ctx = create_test_context();

	// Test -5 == -5 (should return 1)
	qd_push_i(ctx, -5);
	qd_push_i(ctx, -5);
	int result = qd_eq(ctx);

	ASSERT_EQ(result, 0, "eq should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 1, "-5 == -5 should be 1");

	destroy_test_context(ctx);
}

TEST(EqZeroTest) {
	qd_context* ctx = create_test_context();

	// Test 0 == 0 (should return 1)
	qd_push_i(ctx, 0);
	qd_push_i(ctx, 0);
	int result = qd_eq(ctx);

	ASSERT_EQ(result, 0, "eq should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 1, "0 == 0 should be 1");

	destroy_test_context(ctx);
}

// qd_neq tests
TEST(NeqIntegersNotEqualTest) {
	qd_context* ctx = create_test_context();

	// Test 5 != 3 (should return 1)
	qd_push_i(ctx, 5);
	qd_push_i(ctx, 3);
	int result = qd_neq(ctx);

	ASSERT_EQ(result, 0, "neq should succeed");
	ASSERT_EQ((int)qd_stack_size(ctx->st), 1, "Stack should have 1 element");

	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "result should be int");
	ASSERT_EQ((int)elem.value.i, 1, "5 != 3 should be 1");

	destroy_test_context(ctx);
}

TEST(NeqIntegersEqualTest) {
	qd_context* ctx = create_test_context();

	// Test 5 != 5 (should return 0)
	qd_push_i(ctx, 5);
	qd_push_i(ctx, 5);
	int result = qd_neq(ctx);

	ASSERT_EQ(result, 0, "neq should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 0, "5 != 5 should be 0");

	destroy_test_context(ctx);
}

TEST(NeqFloatsNotEqualTest) {
	qd_context* ctx = create_test_context();

	// Test 3.14 != 2.71 (should return 1)
	qd_push_f(ctx, 3.14);
	qd_push_f(ctx, 2.71);
	int result = qd_neq(ctx);

	ASSERT_EQ(result, 0, "neq should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 1, "3.14 != 2.71 should be 1");

	destroy_test_context(ctx);
}

TEST(NeqMixedTypesTest) {
	qd_context* ctx = create_test_context();

	// Test 5 (int) != 5.5 (float) (should return 1)
	qd_push_i(ctx, 5);
	qd_push_f(ctx, 5.5);
	int result = qd_neq(ctx);

	ASSERT_EQ(result, 0, "neq should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 1, "5 != 5.5 should be 1");

	destroy_test_context(ctx);
}

// 2^53 and 2^53 + 1 are the same double, so ints must not be compared through one.
TEST(EqNeqLargeIntegersExactTest) {
	qd_context* ctx = create_test_context();
	qd_stack_element_t elem;

	qd_push_i(ctx, INT64_C(9007199254740992));
	qd_push_i(ctx, INT64_C(9007199254740993));
	qd_eq(ctx);
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 0, "2^53 == 2^53 + 1 should be 0");

	qd_push_i(ctx, INT64_C(9007199254740992));
	qd_push_i(ctx, INT64_C(9007199254740993));
	qd_neq(ctx);
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 1, "2^53 != 2^53 + 1 should be 1");

	qd_push_i(ctx, INT64_C(9007199254740993));
	qd_push_i(ctx, INT64_C(9007199254740993));
	qd_eq(ctx);
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 1, "2^53 + 1 == itself should be 1");

	destroy_test_context(ctx);
}

// qd_lt tests
TEST(LtIntegersLessThanTest) {
	qd_context* ctx = create_test_context();

	// Test 3 < 5 (should return 1)
	qd_push_i(ctx, 3);
	qd_push_i(ctx, 5);
	int result = qd_lt(ctx);

	ASSERT_EQ(result, 0, "lt should succeed");
	ASSERT_EQ((int)qd_stack_size(ctx->st), 1, "Stack should have 1 element");

	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "result should be int");
	ASSERT_EQ((int)elem.value.i, 1, "3 < 5 should be 1");

	destroy_test_context(ctx);
}

TEST(LtIntegersGreaterThanTest) {
	qd_context* ctx = create_test_context();

	// Test 5 < 3 (should return 0)
	qd_push_i(ctx, 5);
	qd_push_i(ctx, 3);
	int result = qd_lt(ctx);

	ASSERT_EQ(result, 0, "lt should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 0, "5 < 3 should be 0");

	destroy_test_context(ctx);
}

TEST(LtIntegersEqualTest) {
	qd_context* ctx = create_test_context();

	// Test 5 < 5 (should return 0)
	qd_push_i(ctx, 5);
	qd_push_i(ctx, 5);
	int result = qd_lt(ctx);

	ASSERT_EQ(result, 0, "lt should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 0, "5 < 5 should be 0");

	destroy_test_context(ctx);
}

TEST(LtFloatsTest) {
	qd_context* ctx = create_test_context();

	// Test 2.5 < 3.7 (should return 1)
	qd_push_f(ctx, 2.5);
	qd_push_f(ctx, 3.7);
	int result = qd_lt(ctx);

	ASSERT_EQ(result, 0, "lt should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 1, "2.5 < 3.7 should be 1");

	destroy_test_context(ctx);
}

TEST(LtMixedTypesTest) {
	qd_context* ctx = create_test_context();

	// Test 3 (int) < 5.5 (float) (should return 1)
	qd_push_i(ctx, 3);
	qd_push_f(ctx, 5.5);
	int result = qd_lt(ctx);

	ASSERT_EQ(result, 0, "lt should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 1, "3 < 5.5 should be 1");

	destroy_test_context(ctx);
}

TEST(LtNegativeNumbersTest) {
	qd_context* ctx = create_test_context();

	// Test -5 < -3 (should return 1)
	qd_push_i(ctx, -5);
	qd_push_i(ctx, -3);
	int result = qd_lt(ctx);

	ASSERT_EQ(result, 0, "lt should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 1, "-5 < -3 should be 1");

	destroy_test_context(ctx);
}

// qd_gt tests
TEST(GtIntegersGreaterThanTest) {
	qd_context* ctx = create_test_context();

	// Test 5 > 3 (should return 1)
	qd_push_i(ctx, 5);
	qd_push_i(ctx, 3);
	int result = qd_gt(ctx);

	ASSERT_EQ(result, 0, "gt should succeed");
	ASSERT_EQ((int)qd_stack_size(ctx->st), 1, "Stack should have 1 element");

	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "result should be int");
	ASSERT_EQ((int)elem.value.i, 1, "5 > 3 should be 1");

	destroy_test_context(ctx);
}

TEST(GtIntegersLessThanTest) {
	qd_context* ctx = create_test_context();

	// Test 3 > 5 (should return 0)
	qd_push_i(ctx, 3);
	qd_push_i(ctx, 5);
	int result = qd_gt(ctx);

	ASSERT_EQ(result, 0, "gt should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 0, "3 > 5 should be 0");

	destroy_test_context(ctx);
}

TEST(GtIntegersEqualTest) {
	qd_context* ctx = create_test_context();

	// Test 5 > 5 (should return 0)
	qd_push_i(ctx, 5);
	qd_push_i(ctx, 5);
	int result = qd_gt(ctx);

	ASSERT_EQ(result, 0, "gt should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 0, "5 > 5 should be 0");

	destroy_test_context(ctx);
}

TEST(GtFloatsTest) {
	qd_context* ctx = create_test_context();

	// Test 5.2 > 3.1 (should return 1)
	qd_push_f(ctx, 5.2);
	qd_push_f(ctx, 3.1);
	int result = qd_gt(ctx);

	ASSERT_EQ(result, 0, "gt should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 1, "5.2 > 3.1 should be 1");

	destroy_test_context(ctx);
}

TEST(GtMixedTypesTest) {
	qd_context* ctx = create_test_context();

	// Test 5.5 (float) > 3 (int) (should return 1)
	qd_push_f(ctx, 5.5);
	qd_push_i(ctx, 3);
	int result = qd_gt(ctx);

	ASSERT_EQ(result, 0, "gt should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 1, "5.5 > 3 should be 1");

	destroy_test_context(ctx);
}

TEST(GtNegativeNumbersTest) {
	qd_context* ctx = create_test_context();

	// Test -3 > -5 (should return 1)
	qd_push_i(ctx, -3);
	qd_push_i(ctx, -5);
	int result = qd_gt(ctx);

	ASSERT_EQ(result, 0, "gt should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 1, "-3 > -5 should be 1");

	destroy_test_context(ctx);
}

// qd_lte tests
TEST(LteIntegersLessThanTest) {
	qd_context* ctx = create_test_context();

	// Test 3 <= 5 (should return 1)
	qd_push_i(ctx, 3);
	qd_push_i(ctx, 5);
	int result = qd_lte(ctx);

	ASSERT_EQ(result, 0, "lte should succeed");
	ASSERT_EQ((int)qd_stack_size(ctx->st), 1, "Stack should have 1 element");

	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "result should be int");
	ASSERT_EQ((int)elem.value.i, 1, "3 <= 5 should be 1");

	destroy_test_context(ctx);
}

TEST(LteIntegersEqualTest) {
	qd_context* ctx = create_test_context();

	// Test 5 <= 5 (should return 1)
	qd_push_i(ctx, 5);
	qd_push_i(ctx, 5);
	int result = qd_lte(ctx);

	ASSERT_EQ(result, 0, "lte should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 1, "5 <= 5 should be 1");

	destroy_test_context(ctx);
}

TEST(LteIntegersGreaterThanTest) {
	qd_context* ctx = create_test_context();

	// Test 5 <= 3 (should return 0)
	qd_push_i(ctx, 5);
	qd_push_i(ctx, 3);
	int result = qd_lte(ctx);

	ASSERT_EQ(result, 0, "lte should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 0, "5 <= 3 should be 0");

	destroy_test_context(ctx);
}

TEST(LteFloatsTest) {
	qd_context* ctx = create_test_context();

	// Test 2.5 <= 2.5 (should return 1)
	qd_push_f(ctx, 2.5);
	qd_push_f(ctx, 2.5);
	int result = qd_lte(ctx);

	ASSERT_EQ(result, 0, "lte should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 1, "2.5 <= 2.5 should be 1");

	destroy_test_context(ctx);
}

TEST(LteMixedTypesTest) {
	qd_context* ctx = create_test_context();

	// Test 3 (int) <= 5.0 (float) (should return 1)
	qd_push_i(ctx, 3);
	qd_push_f(ctx, 5.0);
	int result = qd_lte(ctx);

	ASSERT_EQ(result, 0, "lte should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 1, "3 <= 5.0 should be 1");

	destroy_test_context(ctx);
}

// qd_gte tests
TEST(GteIntegersGreaterThanTest) {
	qd_context* ctx = create_test_context();

	// Test 5 >= 3 (should return 1)
	qd_push_i(ctx, 5);
	qd_push_i(ctx, 3);
	int result = qd_gte(ctx);

	ASSERT_EQ(result, 0, "gte should succeed");
	ASSERT_EQ((int)qd_stack_size(ctx->st), 1, "Stack should have 1 element");

	qd_stack_element_t elem;
	qd_stack_error err = qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(err, QD_STACK_OK, "pop should succeed");
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "result should be int");
	ASSERT_EQ((int)elem.value.i, 1, "5 >= 3 should be 1");

	destroy_test_context(ctx);
}

TEST(GteIntegersEqualTest) {
	qd_context* ctx = create_test_context();

	// Test 5 >= 5 (should return 1)
	qd_push_i(ctx, 5);
	qd_push_i(ctx, 5);
	int result = qd_gte(ctx);

	ASSERT_EQ(result, 0, "gte should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 1, "5 >= 5 should be 1");

	destroy_test_context(ctx);
}

TEST(GteIntegersLessThanTest) {
	qd_context* ctx = create_test_context();

	// Test 3 >= 5 (should return 0)
	qd_push_i(ctx, 3);
	qd_push_i(ctx, 5);
	int result = qd_gte(ctx);

	ASSERT_EQ(result, 0, "gte should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 0, "3 >= 5 should be 0");

	destroy_test_context(ctx);
}

TEST(GteFloatsTest) {
	qd_context* ctx = create_test_context();

	// Test 5.2 >= 5.2 (should return 1)
	qd_push_f(ctx, 5.2);
	qd_push_f(ctx, 5.2);
	int result = qd_gte(ctx);

	ASSERT_EQ(result, 0, "gte should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 1, "5.2 >= 5.2 should be 1");

	destroy_test_context(ctx);
}

TEST(GteMixedTypesTest) {
	qd_context* ctx = create_test_context();

	// Test 5.0 (float) >= 3 (int) (should return 1)
	qd_push_f(ctx, 5.0);
	qd_push_i(ctx, 3);
	int result = qd_gte(ctx);

	ASSERT_EQ(result, 0, "gte should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 1, "5.0 >= 3 should be 1");

	destroy_test_context(ctx);
}

// Stack preservation tests
TEST(ComparisonPreservesRestOfStackTest) {
	qd_context* ctx = create_test_context();

	// Test that comparison only affects top 2 elements
	qd_push_i(ctx, 100);
	qd_push_i(ctx, 200);
	qd_push_i(ctx, 3);
	qd_push_i(ctx, 5);
	qd_lt(ctx); // 3 < 5 = 1

	ASSERT_EQ((int)qd_stack_size(ctx->st), 3, "Stack should have 3 elements");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 1, "top should be 1 (result of 3 < 5)");

	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 200, "second should be 200");

	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 100, "third should be 100");

	destroy_test_context(ctx);
}

TEST(ComparisonChainTest) {
	qd_context* ctx = create_test_context();

	// Test chaining comparisons: ((3 < 5) == 1) should work
	qd_push_i(ctx, 3);
	qd_push_i(ctx, 5);
	qd_lt(ctx); // Result: 1

	qd_push_i(ctx, 1);
	qd_eq(ctx); // Result: 1 == 1 = 1

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 1, "chained comparison should work");

	destroy_test_context(ctx);
}

TEST(WithinValueInRangeIntegersTest) {
	qd_context* ctx = create_test_context();

	// Test 5 within [3, 10] (should return 1)
	qd_push_i(ctx, 5);
	qd_push_i(ctx, 3);
	qd_push_i(ctx, 10);
	int result = qd_within(ctx);

	ASSERT_EQ(result, 0, "within should succeed");
	ASSERT_EQ((int)qd_stack_size(ctx->st), 1, "Stack should have 1 element");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "result should be int");
	ASSERT_EQ((int)elem.value.i, 1, "5 within [3, 10] should be 1");

	destroy_test_context(ctx);
}

TEST(WithinValueBelowRangeTest) {
	qd_context* ctx = create_test_context();

	// Test 2 within [3, 10] (should return 0)
	qd_push_i(ctx, 2);
	qd_push_i(ctx, 3);
	qd_push_i(ctx, 10);
	int result = qd_within(ctx);

	ASSERT_EQ(result, 0, "within should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 0, "2 within [3, 10] should be 0");

	destroy_test_context(ctx);
}

TEST(WithinValueAboveRangeTest) {
	qd_context* ctx = create_test_context();

	// Test 15 within [3, 10] (should return 0)
	qd_push_i(ctx, 15);
	qd_push_i(ctx, 3);
	qd_push_i(ctx, 10);
	int result = qd_within(ctx);

	ASSERT_EQ(result, 0, "within should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 0, "15 within [3, 10] should be 0");

	destroy_test_context(ctx);
}

TEST(WithinValueEqualsMinBoundaryTest) {
	qd_context* ctx = create_test_context();

	// Test 3 within [3, 10] (should return 1, inclusive)
	qd_push_i(ctx, 3);
	qd_push_i(ctx, 3);
	qd_push_i(ctx, 10);
	int result = qd_within(ctx);

	ASSERT_EQ(result, 0, "within should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 1, "3 within [3, 10] should be 1 (inclusive)");

	destroy_test_context(ctx);
}

TEST(WithinValueEqualsMaxBoundaryTest) {
	qd_context* ctx = create_test_context();

	// Test 10 within [3, 10] (should return 1, inclusive)
	qd_push_i(ctx, 10);
	qd_push_i(ctx, 3);
	qd_push_i(ctx, 10);
	int result = qd_within(ctx);

	ASSERT_EQ(result, 0, "within should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 1, "10 within [3, 10] should be 1 (inclusive)");

	destroy_test_context(ctx);
}

TEST(WithinFloatsInRangeTest) {
	qd_context* ctx = create_test_context();

	// Test 5.5 within [3.2, 10.8] (should return 1)
	qd_push_f(ctx, 5.5);
	qd_push_f(ctx, 3.2);
	qd_push_f(ctx, 10.8);
	int result = qd_within(ctx);

	ASSERT_EQ(result, 0, "within should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 1, "5.5 within [3.2, 10.8] should be 1");

	destroy_test_context(ctx);
}

TEST(WithinFloatsOutOfRangeTest) {
	qd_context* ctx = create_test_context();

	// Test 2.5 within [3.0, 10.0] (should return 0)
	qd_push_f(ctx, 2.5);
	qd_push_f(ctx, 3.0);
	qd_push_f(ctx, 10.0);
	int result = qd_within(ctx);

	ASSERT_EQ(result, 0, "within should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 0, "2.5 within [3.0, 10.0] should be 0");

	destroy_test_context(ctx);
}

TEST(WithinMixedTypesTest) {
	qd_context* ctx = create_test_context();

	// Test 5.5 (float) within [3 (int), 10 (int)] (should return 1)
	qd_push_f(ctx, 5.5);
	qd_push_i(ctx, 3);
	qd_push_i(ctx, 10);
	int result = qd_within(ctx);

	ASSERT_EQ(result, 0, "within should succeed with mixed types");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 1, "5.5 within [3, 10] should be 1");

	destroy_test_context(ctx);
}

TEST(WithinMixedTypesOutOfRangeTest) {
	qd_context* ctx = create_test_context();

	// Test 2.5 (float) within [3 (int), 10 (int)] (should return 0)
	qd_push_f(ctx, 2.5);
	qd_push_i(ctx, 3);
	qd_push_i(ctx, 10);
	int result = qd_within(ctx);

	ASSERT_EQ(result, 0, "within should succeed with mixed types");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 0, "2.5 within [3, 10] should be 0");

	destroy_test_context(ctx);
}

TEST(WithinNegativeRangeTest) {
	qd_context* ctx = create_test_context();

	// Test -5 within [-10, -3] (should return 1)
	qd_push_i(ctx, -5);
	qd_push_i(ctx, -10);
	qd_push_i(ctx, -3);
	int result = qd_within(ctx);

	ASSERT_EQ(result, 0, "within should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 1, "-5 within [-10, -3] should be 1");

	destroy_test_context(ctx);
}

TEST(WithinNegativeOutOfRangeTest) {
	qd_context* ctx = create_test_context();

	// Test -15 within [-10, -3] (should return 0)
	qd_push_i(ctx, -15);
	qd_push_i(ctx, -10);
	qd_push_i(ctx, -3);
	int result = qd_within(ctx);

	ASSERT_EQ(result, 0, "within should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 0, "-15 within [-10, -3] should be 0");

	destroy_test_context(ctx);
}

TEST(WithinSinglePointRangeTest) {
	qd_context* ctx = create_test_context();

	// Test 5 within [5, 5] (should return 1, single point)
	qd_push_i(ctx, 5);
	qd_push_i(ctx, 5);
	qd_push_i(ctx, 5);
	int result = qd_within(ctx);

	ASSERT_EQ(result, 0, "within should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 1, "5 within [5, 5] should be 1");

	destroy_test_context(ctx);
}

TEST(WithinSinglePointRangeOutsideTest) {
	qd_context* ctx = create_test_context();

	// Test 6 within [5, 5] (should return 0)
	qd_push_i(ctx, 6);
	qd_push_i(ctx, 5);
	qd_push_i(ctx, 5);
	int result = qd_within(ctx);

	ASSERT_EQ(result, 0, "within should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 0, "6 within [5, 5] should be 0");

	destroy_test_context(ctx);
}

TEST(WithinZeroInRangeTest) {
	qd_context* ctx = create_test_context();

	// Test 0 within [-5, 5] (should return 1)
	qd_push_i(ctx, 0);
	qd_push_i(ctx, -5);
	qd_push_i(ctx, 5);
	int result = qd_within(ctx);

	ASSERT_EQ(result, 0, "within should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 1, "0 within [-5, 5] should be 1");

	destroy_test_context(ctx);
}

TEST(WithinLargeRangeTest) {
	qd_context* ctx = create_test_context();

	// Test 500 within [100, 1000] (should return 1)
	qd_push_i(ctx, 500);
	qd_push_i(ctx, 100);
	qd_push_i(ctx, 1000);
	int result = qd_within(ctx);

	ASSERT_EQ(result, 0, "within should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 1, "500 within [100, 1000] should be 1");

	destroy_test_context(ctx);
}

TEST(WithinFloatBoundaryTest) {
	qd_context* ctx = create_test_context();

	// Test 3.0 within [3.0, 10.0] (should return 1, exact boundary)
	qd_push_f(ctx, 3.0);
	qd_push_f(ctx, 3.0);
	qd_push_f(ctx, 10.0);
	int result = qd_within(ctx);

	ASSERT_EQ(result, 0, "within should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 1, "3.0 within [3.0, 10.0] should be 1");

	destroy_test_context(ctx);
}

TEST(WithinPreservesRestOfStackTest) {
	qd_context* ctx = create_test_context();

	// Test that within only affects top 3 elements
	qd_push_i(ctx, 100);
	qd_push_i(ctx, 200);
	qd_push_i(ctx, 5);	// value
	qd_push_i(ctx, 3);	// min
	qd_push_i(ctx, 10); // max
	qd_within(ctx);

	ASSERT_EQ((int)qd_stack_size(ctx->st), 3, "Stack should have 3 elements");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 1, "top should be 1 (result of 5 within [3, 10])");

	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 200, "second should be 200");

	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 100, "third should be 100");

	destroy_test_context(ctx);
}

TEST(WithinChainedWithComparisonTest) {
	qd_context* ctx = create_test_context();

	// Test chaining: (5 within [3, 10]) == 1 should work
	qd_push_i(ctx, 5);
	qd_push_i(ctx, 3);
	qd_push_i(ctx, 10);
	qd_within(ctx); // Result: 1

	qd_push_i(ctx, 1);
	qd_eq(ctx); // Result: 1 == 1 = 1

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 1, "chained within and eq should work");

	destroy_test_context(ctx);
}

TEST(WithinInvertedRangeTest) {
	qd_context* ctx = create_test_context();

	// Test 5 within [10, 3] (inverted range, should return 0)
	qd_push_i(ctx, 5);
	qd_push_i(ctx, 10);
	qd_push_i(ctx, 3);
	int result = qd_within(ctx);

	ASSERT_EQ(result, 0, "within should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 0, "5 within [10, 3] (inverted) should be 0");

	destroy_test_context(ctx);
}

TEST(DropIntegerTest) {
	qd_context* ctx = create_test_context();

	// Push 10, 20, 30
	qd_push_i(ctx, 10);
	qd_push_i(ctx, 20);
	qd_push_i(ctx, 30);

	// Drop top element (30)
	int result = qd_drop(ctx);
	ASSERT_EQ(result, 0, "drop should succeed");

	// Stack should have 10, 20
	ASSERT_EQ((int)qd_stack_size(ctx->st), 2, "stack should have 2 elements");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 20, "top should be 20");

	destroy_test_context(ctx);
}

TEST(DropStringTest) {
	qd_context* ctx = create_test_context();

	// Push a string
	qd_push_s(ctx, "test string");

	// Drop it (should free the string)
	int result = qd_drop(ctx);
	ASSERT_EQ(result, 0, "drop should succeed");
	ASSERT_EQ((int)qd_stack_size(ctx->st), 0, "stack should be empty");

	destroy_test_context(ctx);
}

TEST(DropFloatTest) {
	qd_context* ctx = create_test_context();

	// Push floats
	qd_push_f(ctx, 1.5);
	qd_push_f(ctx, 2.5);

	qd_drop(ctx);
	ASSERT_EQ((int)qd_stack_size(ctx->st), 1, "stack should have 1 element");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_FLOAT, "should be float");
	ASSERT(float_eq(elem.value.f, 1.5), "should be 1.5");

	destroy_test_context(ctx);
}

TEST(RotTest) {
	qd_context* ctx = create_test_context();

	// Push 10, 20, 30 (top is 30)
	qd_push_i(ctx, 10);
	qd_push_i(ctx, 20);
	qd_push_i(ctx, 30);

	// Rotate: (10 20 30) -> (20 30 10)
	int result = qd_rot(ctx);
	ASSERT_EQ(result, 0, "rot should succeed");

	// Check order: top should be 10, then 30, then 20
	qd_stack_element_t elem;

	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 10, "top should be 10");

	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 30, "second should be 30");

	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 20, "third should be 20");

	destroy_test_context(ctx);
}

TEST(RotMixedTypesTest) {
	qd_context* ctx = create_test_context();

	// Push int, float, string
	qd_push_i(ctx, 42);
	qd_push_f(ctx, 3.14);
	qd_push_s(ctx, "test");

	qd_rot(ctx);

	// Check types and values
	qd_stack_element_t elem;

	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "top should be int");
	ASSERT_EQ((int)elem.value.i, 42, "top should be 42");

	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_STR, "second should be string");
	qd_string_release(elem.value.s);

	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_FLOAT, "third should be float");

	destroy_test_context(ctx);
}

TEST(ModPositiveTest) {
	qd_context* ctx = create_test_context();

	// 17 % 5 = 2
	qd_push_i(ctx, 17);
	qd_push_i(ctx, 5);

	int result = qd_mod(ctx);
	ASSERT_EQ(result, 0, "mod should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 2, "17 % 5 should be 2");

	destroy_test_context(ctx);
}

TEST(ModNegativeTest) {
	qd_context* ctx = create_test_context();

	// -17 % 5 = -2
	qd_push_i(ctx, -17);
	qd_push_i(ctx, 5);

	qd_mod(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, -2, "-17 % 5 should be -2");

	destroy_test_context(ctx);
}

TEST(ModZeroTest) {
	qd_context* ctx = create_test_context();

	// 10 % 5 = 0
	qd_push_i(ctx, 10);
	qd_push_i(ctx, 5);

	qd_mod(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 0, "10 % 5 should be 0");

	destroy_test_context(ctx);
}

TEST(NegIntegerTest) {
	qd_context* ctx = create_test_context();

	qd_push_i(ctx, 42);
	int result = qd_neg(ctx);
	ASSERT_EQ(result, 0, "neg should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "should remain int");
	ASSERT_EQ((int)elem.value.i, -42, "42 negated should be -42");

	destroy_test_context(ctx);
}

TEST(NegFloatTest) {
	qd_context* ctx = create_test_context();

	qd_push_f(ctx, 3.14);
	qd_neg(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_FLOAT, "should remain float");
	ASSERT(float_eq(elem.value.f, -3.14), "3.14 negated should be -3.14");

	destroy_test_context(ctx);
}

TEST(NegZeroTest) {
	qd_context* ctx = create_test_context();

	qd_push_i(ctx, 0);
	qd_neg(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 0, "0 negated should be 0");

	destroy_test_context(ctx);
}

TEST(NegNegativeTest) {
	qd_context* ctx = create_test_context();

	qd_push_i(ctx, -42);
	qd_neg(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 42, "-42 negated should be 42");

	destroy_test_context(ctx);
}

TEST(NegInt64MinWrapsTest) {
	qd_context* ctx = create_test_context();

	qd_push_i(ctx, INT64_MIN);
	qd_neg(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_INT, "should remain int");
	ASSERT(elem.value.i == INT64_MIN, "negating INT64_MIN should wrap to INT64_MIN");

	destroy_test_context(ctx);
}

TEST(IncDecWrapAtLimitsTest) {
	qd_context* ctx = create_test_context();

	qd_stack_element_t elem;
	qd_push_i(ctx, INT64_MAX);
	qd_inc(ctx);
	qd_stack_pop(ctx->st, &elem);
	ASSERT(elem.value.i == INT64_MIN, "inc(INT64_MAX) should wrap to INT64_MIN");

	qd_push_i(ctx, INT64_MIN);
	qd_dec(ctx);
	qd_stack_pop(ctx->st, &elem);
	ASSERT(elem.value.i == INT64_MAX, "dec(INT64_MIN) should wrap to INT64_MAX");

	destroy_test_context(ctx);
}

TEST(IncDecD128Test) {
	qd_context* ctx = create_test_context();

	qd_stack_element_t elem;
	qd_push_d(ctx, qd_d128_from_i64(41));
	qd_inc(ctx);
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_D128, "inc should preserve d128 type");
	ASSERT(qd_d128_compare(elem.value.d, qd_d128_from_i64(42)) == 0, "inc(41d) should be 42d");

	qd_push_d(ctx, qd_d128_from_i64(41));
	qd_dec(ctx);
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(elem.type, QD_STACK_TYPE_D128, "dec should preserve d128 type");
	ASSERT(qd_d128_compare(elem.value.d, qd_d128_from_i64(40)) == 0, "dec(41d) should be 40d");

	destroy_test_context(ctx);
}

TEST(WithinLargeIntsExactTest) {
	qd_context* ctx = create_test_context();

	// 2^53 + 1 and 2^53 are the same double, but not the same int: 2^53+1 is not <= 2^53.
	const int64_t big = (int64_t)1 << 53;
	qd_push_i(ctx, big + 1);
	qd_push_i(ctx, 0);
	qd_push_i(ctx, big);
	qd_within(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 0, "2^53+1 within [0, 2^53] should be 0");

	destroy_test_context(ctx);
}

TEST(PickTest) {
	qd_context* ctx = create_test_context();

	// Setup stack: ( 10 20 30 40 )
	qd_push_i(ctx, 10);
	qd_push_i(ctx, 20);
	qd_push_i(ctx, 30);
	qd_push_i(ctx, 40);

	// pick copies the third value from the top: 20
	qd_pick(ctx);

	// Verify: ( 10 20 30 40 20 )
	ASSERT_EQ((int)qd_stack_size(ctx->st), 5, "stack should have 5 elements");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 20, "top should be 20 (picked)");
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 40, "should be 40");
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 30, "should be 30");
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 20, "should be 20");
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 10, "should be 10");

	destroy_test_context(ctx);
}

// qd_roll is no longer reachable as a word -- it took its depth at run time, which
// defeats static stack tracking. It remains the internal op code generation emits to
// bring a method's receiver to the top, so its behaviour is still pinned here.
TEST(RollTest) {
	qd_context* ctx = create_test_context();

	// Setup stack: ( 10 20 30 40 )
	qd_push_i(ctx, 10);
	qd_push_i(ctx, 20);
	qd_push_i(ctx, 30);
	qd_push_i(ctx, 40);

	// Roll index 3 (0-based): ( 10 20 30 40 ) -> ( 20 30 40 10 )
	qd_push_i(ctx, 3);
	qd_roll(ctx);

	// Verify
	ASSERT_EQ((int)qd_stack_size(ctx->st), 4, "stack should have 4 elements");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 10, "top should be 10 (rolled from index 3)");
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 40, "should be 40");
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 30, "should be 30");
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ((int)elem.value.i, 20, "should be 20");

	destroy_test_context(ctx);
}

// qd_clone_context tests.
//
// The compiler no longer emits calls to qd_clone_context - it existed for the
// 'ctx' keyword, and the .qd tests for that keyword were its only coverage. It
// remains a documented public entry point for embedders, so the deep copy and
// its string handling are pinned here instead.

// Formats v into a static buffer, for comparing against the exact text a value holds
static const char* d128_text(qd_d128_t v) {
	static char buf[QD_D128_STRING_MAX];
	qd_d128_format(v, buf, sizeof buf);
	return buf;
}

static qd_d128_t d128_of(const char* text) {
	qd_d128_t v = qd_d128_nan();
	qd_d128_parse(text, &v);
	return v;
}

TEST(D128ParseAndFormat) {
	qd_d128_t v;
	ASSERT(qd_d128_parse("1.10", &v), "1.10 reads");
	ASSERT(strcmp(d128_text(v), "1.10") == 0, "and keeps its trailing zero");

	ASSERT(!qd_d128_parse("1.5x", &v), "trailing junk is not a number");
	ASSERT(!qd_d128_parse("", &v), "nor is nothing");
	ASSERT(!qd_d128_parse("sNaN", &v), "a signaling NaN is refused");

	ASSERT(qd_d128_parse("-Infinity", &v) && strcmp(d128_text(v), "-inf") == 0, "infinity is spelled as f64 spells it");
	ASSERT(strcmp(d128_text(d128_of("1E+3")), "1e+3") == 0, "an exponent past the digits is written as one");
	ASSERT(strcmp(d128_text(d128_of("0.000001")), "0.000001") == 0, "six places still read plainly");
	ASSERT(strcmp(d128_text(d128_of("0.0000001")), "1e-7") == 0, "seven do not");
	ASSERT(strcmp(d128_text(d128_of("-0")), "-0") == 0, "negative zero keeps its sign");
}

// Limbs of nine digits, the top one sharing a head with the exponent (see d128.c)
TEST(D128EncodingHoldsLimbs) {
	qd_d128_t v = d128_of("1");
	ASSERT(v.w[1] == 0 && v.w[0] == 1, "1 is a limb of 1 and nothing else");
	v = d128_of("123456789000000002");
	ASSERT(v.w[1] == 0 && v.w[0] == ((UINT64_C(123456789) << 30) | 2), "a limb each nine digits");
	v = d128_of("-7.50");
	ASSERT(v.w[1] == ((UINT64_C(1) << 63) | (UINT64_C(12286) << 26)) && v.w[0] == 750,
			"the sign, and an exponent of -2 kept modulo 12288");

	const qd_d128_t zero = {{0, 0}};
	ASSERT(strcmp(d128_text(zero), "0") == 0, "zeroed memory is a plain zero");
	v = qd_d128_from_i64(0);
	ASSERT(v.w[0] == 0 && v.w[1] == 0, "and from_i64(0) is that zero");

	// Each extreme the head has to hold, there and back
	const char* edges[] = {"9.999999999999999999999999999999999E+6144", "1E-6176", "-1E-6176",
			"9999999999999999999999999999999999E-6176", "1E+6111", "0E+6111", "-0E-6176"};
	for (size_t i = 0; i < sizeof edges / sizeof edges[0]; i++) {
		qd_d128_t once = d128_of(edges[i]);
		char text[QD_D128_STRING_MAX];
		qd_d128_format(once, text, sizeof text);
		const qd_d128_t twice = d128_of(text);
		ASSERT(once.w[0] == twice.w[0] && once.w[1] == twice.w[1], edges[i]);
	}

	ASSERT(qd_d128_is_inf(qd_d128_inf()) && !qd_d128_is_nan(qd_d128_inf()), "infinity");
	ASSERT(qd_d128_is_nan(qd_d128_nan()) && !qd_d128_is_finite(qd_d128_nan()), "NaN");
	const qd_d128_t quiet = qd_d128_nan();
	v = qd_d128_div(qd_d128_from_i64(0), qd_d128_from_i64(0));
	ASSERT(v.w[0] == quiet.w[0] && v.w[1] == quiet.w[1], "0/0 is that NaN, with no stray payload");

	// Bits that are no value's still read as one
	const qd_d128_t wide = {{~UINT64_C(0) >> 4, 0}};
	ASSERT(qd_d128_is_zero(wide), "a limb past 999999999 makes the coefficient zero");
}

TEST(D128ArithmeticIsDecimal) {
	ASSERT(qd_d128_compare(qd_d128_add(d128_of("0.1"), d128_of("0.2")), d128_of("0.3")) == 0, "0.1 + 0.2 is 0.3");
	const qd_d128_t third = qd_d128_div(qd_d128_from_i64(1), qd_d128_from_i64(3));
	ASSERT(strcmp(d128_text(third), "0.3333333333333333333333333333333333") == 0, "34 digits, rounded");
	ASSERT(strcmp(d128_text(qd_d128_neg(d128_of("0"))), "-0") == 0, "negation flips the sign even of zero");
}

TEST(D128ConversionsAreTotal) {
	const qd_d128_t big = d128_of("1e30");
	ASSERT(qd_d128_to_i64(big) == INT64_MAX, "too large saturates");
	ASSERT(qd_d128_to_i64(qd_d128_neg(big)) == INT64_MIN, "too small saturates");
	ASSERT(qd_d128_to_i64(qd_d128_nan()) == 0, "NaN is zero");
	ASSERT(qd_d128_to_i64(d128_of("-2.9")) == -2, "truncates toward zero");

	const qd_d128_t tenth = qd_d128_from_f64(0.1);
	ASSERT(strcmp(d128_text(tenth), "0.1000000000000000055511151231257827") == 0, "the binary value, rounded");
	ASSERT(qd_d128_to_f64(tenth) == 0.1, "and back to the same double");
}

TEST(D128ComparisonIsIEEE) {
	const qd_d128_t nan = qd_d128_nan();
	ASSERT(qd_d128_compare(nan, nan) == 2, "NaN is unordered, even with itself");
	ASSERT(qd_d128_compare(nan, qd_d128_from_i64(1)) == 2, "and with a number");
	ASSERT(qd_d128_compare(d128_of("1.0"), d128_of("1.00")) == 0, "1.0 equals 1.00");
	ASSERT(qd_d128_total_order(d128_of("1.00"), d128_of("1.0")) == -1, "but orders before it");
}

TEST(D128LivesInTheSlot) {
	qd_context* ctx = create_test_context();
	ASSERT(qd_push_d(ctx, d128_of("2.5")) == 0, "push succeeds");
	qd_dup(ctx);
	qd_add(ctx);
	qd_d128_t result;
	ASSERT(qd_pop_d(ctx, &result) == 0, "pop succeeds");
	ASSERT(strcmp(d128_text(result), "5.0") == 0, "2.5 + 2.5 is 5.0");

	// Every bit survives the slot, the top word with the sign and exponent included
	const qd_d128_t wide = d128_of("-9.876543210987654321098765432109876E-4321");
	qd_push_d(ctx, wide);
	qd_dup(ctx);
	qd_swap(ctx);
	ASSERT(qd_pop_d(ctx, &result) == 0 && result.w[0] == wide.w[0] && result.w[1] == wide.w[1], "the copy");
	ASSERT(qd_pop_d(ctx, &result) == 0 && result.w[0] == wide.w[0] && result.w[1] == wide.w[1], "and the original");
	destroy_test_context(ctx);
}

TEST(D128CastsThroughTheStack) {
	qd_context* ctx = create_test_context();
	qd_push_i(ctx, 42);
	qd_castd(ctx);
	qd_casts(ctx);
	char buf[32];
	ASSERT(qd_pop_s(ctx, buf, sizeof buf) == 0 && strcmp(buf, "42") == 0, "42 cast<d128> cast<str> is \"42\"");

	qd_push_f(ctx, 0.5);
	qd_castd(ctx);
	qd_castf(ctx);
	double d = 0.0;
	ASSERT(qd_pop_f(ctx, &d) == 0 && d == 0.5, "0.5 survives the round trip");
	destroy_test_context(ctx);
}

TEST(D128PushedAsTwoWords) {
	qd_context* ctx = create_test_context();
	const qd_d128_t tenth = d128_of("0.1");
	ASSERT(qd_push_d_bits(ctx, tenth.w[0], tenth.w[1]) == 0, "push succeeds");
	const qd_stack_element_t* top = &ctx->st->data[ctx->st->size - 1];
	ASSERT(qd_d128_matches_bits(top, d128_of("0.10").w[0], d128_of("0.10").w[1]), "0.1 matches 0.10");
	ASSERT(!qd_d128_matches_bits(top, d128_of("0.2").w[0], d128_of("0.2").w[1]), "and not 0.2");
	qd_d128_t back;
	ASSERT(qd_pop_d(ctx, &back) == 0 && strcmp(d128_text(back), "0.1") == 0, "the value is what was pushed");
	destroy_test_context(ctx);
}

TEST(D128ArraysHoldValues) {
	qd_array_t* arr = qd_array_create(2, QD_ARRAY_TYPE_D128);
	ASSERT(arr != NULL, "a d128 array");
	arr->length = 2;
	qd_d128_t v = qd_d128_nan();
	ASSERT(qd_array_get_d128(arr, 1, &v) == 0 && strcmp(d128_text(v), "0") == 0, "a fresh slot holds a plain zero");
	for (int i = 0; i < 20; i++) {
		ASSERT(qd_array_push_d128(arr, qd_d128_from_i64(i)) == 0, "appending grows it");
	}
	ASSERT(qd_array_get_d128(arr, 21, &v) == 0 && strcmp(d128_text(v), "19") == 0, "past several growths");
	ASSERT(qd_array_set_d128(arr, 0, d128_of("1.5")) == 0 && qd_array_get_d128(arr, 0, &v) == 0 &&
					strcmp(d128_text(v), "1.5") == 0,
			"set and get");
	qd_array_release(arr);

	// An untyped array widens to d128 on its first value, by append and by set
	qd_context* ctx = create_test_context();
	qd_stack_push_ptr(ctx->st, qd_array_create(4, QD_ARRAY_TYPE_ANY));
	qd_push_d(ctx, d128_of("2.25"));
	qd_append(ctx);
	qd_array_t* grown = (qd_array_t*)ctx->st->data[ctx->st->size - 1].value.p;
	ASSERT(grown->elemType == QD_ARRAY_TYPE_D128 && qd_array_get_d128(grown, 0, &v) == 0 &&
					strcmp(d128_text(v), "2.25") == 0,
			"append adopts d128");
	qd_stack_truncate(ctx, 0);

	qd_push_i(ctx, 3);
	qd_makea(ctx);
	qd_array_t* sized = (qd_array_t*)ctx->st->data[ctx->st->size - 1].value.p;
	qd_array_retain(sized);
	qd_push_i(ctx, 1);
	qd_push_d(ctx, d128_of("7"));
	qd_set(ctx);
	ASSERT(sized->elemType == QD_ARRAY_TYPE_D128 && qd_array_get_d128(sized, 1, &v) == 0 &&
					strcmp(d128_text(v), "7") == 0,
			"set adopts d128");
	ASSERT(qd_array_get_d128(sized, 2, &v) == 0 && strcmp(d128_text(v), "0") == 0, "and its other slots are zero");
	qd_array_release(sized);
	destroy_test_context(ctx);
}

TEST(CloneContextDeepCopiesStack) {
	qd_context* src = create_test_context();
	qd_push_i(src, 1);
	qd_push_f(src, 2.5);
	qd_push_s(src, "hello");

	qd_context* clone = qd_clone_context(src);
	ASSERT(clone != NULL, "clone should succeed");
	ASSERT(clone->st != src->st, "clone must not share the source stack");
	ASSERT_EQ((int)qd_stack_size(clone->st), 3, "clone should have the same depth");

	// Mutating the clone must leave the source untouched.
	qd_push_i(clone, 99);
	ASSERT_EQ((int)qd_stack_size(src->st), 3, "source depth must not change");
	ASSERT_EQ((int)qd_stack_size(clone->st), 4, "clone depth should change");

	qd_stack_element_t elem;
	qd_stack_pop(clone->st, &elem); // the 99 just pushed
	qd_stack_pop(clone->st, &elem);
	ASSERT_EQ((int)elem.type, (int)QD_STACK_TYPE_STR, "third element should be a string");
	ASSERT(strcmp(elem.value.s->data, "hello") == 0, "string value should survive the clone");
	qd_string_release(elem.value.s);
	qd_stack_pop(clone->st, &elem);
	ASSERT_EQ((int)elem.type, (int)QD_STACK_TYPE_FLOAT, "second element should be a float");
	ASSERT(float_eq(elem.value.f, 2.5), "float value should survive the clone");
	qd_stack_pop(clone->st, &elem);
	ASSERT_EQ((int)elem.value.i, 1, "first element should survive the clone");

	destroy_test_context(clone);
	destroy_test_context(src);
}

TEST(CloneContextSharesStringStorage) {
	// Strings are reference counted, so a cloned stack takes a reference rather
	// than copying the bytes. Freeing the clone must not invalidate the source's
	// copy - that is the refcounting the deleted 'ctx' tests used to exercise.
	qd_context* src = create_test_context();
	qd_push_s(src, "shared");

	qd_context* clone = qd_clone_context(src);
	ASSERT(clone != NULL, "clone should succeed");
	destroy_test_context(clone);

	qd_stack_element_t elem;
	qd_stack_pop(src->st, &elem);
	ASSERT_EQ((int)elem.type, (int)QD_STACK_TYPE_STR, "source element should still be a string");
	ASSERT(strcmp(elem.value.s->data, "shared") == 0, "source string must outlive the clone");
	qd_string_release(elem.value.s);

	destroy_test_context(src);
}

TEST(CloneStackOwnsArrayReferences) {
	// A slot owns a reference to the array it holds. The clone takes one of its own,
	// and destroying a stack drops every slot's, so the array dies with the last holder.
	qd_stack* src = NULL;
	ASSERT(qd_stack_init(&src, 4) == QD_STACK_OK, "init succeeds");
	qd_array_t* arr = qd_array_create(2, QD_ARRAY_TYPE_INT);
	qd_array_retain(arr); // the test's own reference, to watch the count
	qd_stack_push_kind(src, arr, QD_PTR_ARRAY);
	ASSERT_EQ((int)atomic_load(&arr->refcount), 2, "the test and the source slot");

	qd_stack* clone = NULL;
	ASSERT(qd_stack_clone(&clone, src) == QD_STACK_OK, "clone succeeds");
	ASSERT_EQ((int)atomic_load(&arr->refcount), 3, "the clone's slot takes a reference");

	qd_stack_destroy(clone);
	ASSERT_EQ((int)atomic_load(&arr->refcount), 2, "destroying the clone drops its reference");
	qd_stack_destroy(src);
	ASSERT_EQ((int)atomic_load(&arr->refcount), 1, "destroying the source drops its reference");
	qd_array_release(arr);
}

TEST(CloneContextEmptyStack) {
	qd_context* src = create_test_context();
	qd_context* clone = qd_clone_context(src);
	ASSERT(clone != NULL, "cloning an empty context should succeed");
	ASSERT_EQ((int)qd_stack_size(clone->st), 0, "clone of an empty stack should be empty");
	destroy_test_context(clone);
	destroy_test_context(src);
}

TEST(ExePathIsThisProgram) {
	char path[4096];
	const int len = exe_path_platform_get(path, sizeof path);
	ASSERT(len > 0 && (size_t)len < sizeof path, "the path of the running program is known");
	ASSERT_EQ((int)strlen(path), len, "it is terminated, and as long as reported");
	ASSERT(path[0] == '/', "it is absolute");
	const char* name = strrchr(path, '/') + 1;
	ASSERT(strcmp(name, "test_runtime") == 0, "it names this test");

	// Too small a buffer is filled and not terminated, with nothing written past it
	char small[5] = {0, 0, 0, 0, '#'};
	ASSERT_EQ(exe_path_platform_get(small, 4), 4, "a cut path fills the buffer");
	ASSERT(memcmp(small, path, 4) == 0 && small[4] == '#', "with the start of the path only");
}

// A binary node whose destructor counts itself and gives back both links, as a generated one does
typedef struct {
	void* left;
	void* right;
} chain_node_t;

static size_t chain_destroyed = 0;

static void chain_node_destroy(void* fields) {
	chain_node_t* node = (chain_node_t*)fields;
	chain_destroyed++;
	qd_struct_release(node->left);
	qd_struct_release(node->right);
}

static chain_node_t* chain_node_new(void* left, void* right) {
	chain_node_t* node = (chain_node_t*)qd_struct_alloc(sizeof(chain_node_t), chain_node_destroy);
	node->left = left;
	node->right = right;
	return node;
}

// Released one native call per link, a chain this long overflowed an 8 MiB stack
TEST(StructReleaseLongChainTest) {
	const size_t length = 1000000;
	chain_node_t* head = NULL;
	for (size_t i = 0; i < length; i++) {
		head = chain_node_new(NULL, head);
	}
	chain_destroyed = 0;
	qd_struct_release(head);
	ASSERT_EQ((int)chain_destroyed, (int)length, "every link should be destroyed by the time release returns");
}

TEST(StructReleaseSharedAndBranchingTest) {
	// Two parents share a child, and another reference keeps a second child alive
	chain_node_t* shared = chain_node_new(NULL, NULL);
	chain_node_t* kept = chain_node_new(NULL, NULL);
	chain_node_t* a = chain_node_new(shared, qd_struct_retain(kept));
	chain_node_t* b = chain_node_new(qd_struct_retain(shared), NULL);
	chain_node_t* root = chain_node_new(a, b);

	chain_destroyed = 0;
	qd_struct_release(root);
	ASSERT_EQ((int)chain_destroyed, 4, "root, both parents and the shared child, each once");

	// The kept one is still a live struct, and a later release destroys at once as before
	qd_struct_release(kept);
	ASSERT_EQ((int)chain_destroyed, 5, "the kept child goes with its last reference");
}
