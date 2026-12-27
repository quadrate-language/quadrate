// Runs the checks and casts of the freestanding runtime, which are written apart from the
// hosted ones. Halting jumps back into the test instead of stopping the machine.

#include <quadrate/rt/context.h>
#include <quadrate/rt/runtime.h>
#include <quadrate/rt/stack.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unit-check/uc.h>

extern qd_context qd_freestanding_ctx;
void qd_freestanding_halt(void);

static jmp_buf halt_jump;
static bool halt_expected = false;

// Replaces the weak one in freestanding.c
void qd_freestanding_halt(void) {
	if (!halt_expected) {
		fprintf(stderr, "the freestanding runtime halted unexpectedly\n");
		abort();
	}
	longjmp(halt_jump, 1);
}

// Whether `call` halts
static bool halts(void (*call)(qd_context*)) {
	if (setjmp(halt_jump) != 0) {
		halt_expected = false;
		return true;
	}
	halt_expected = true;
	call(&qd_freestanding_ctx);
	halt_expected = false;
	return false;
}

// The one static context, emptied
static qd_context* empty_context(void) {
	qd_context* ctx = &qd_freestanding_ctx;
	ctx->st->size = 0;
	ctx->error_msg = NULL;
	return ctx;
}

static void push_str(qd_context* ctx) {
	// Nothing makes a string here, so the slot is written by hand
	qd_stack_element_t e = {.value.s = NULL, .type = QD_STACK_TYPE_STR};
	qd_push_slot(ctx, &e);
}

static bool is_int(const qd_stack_element_t* e, int64_t value) {
	return e->type == QD_STACK_TYPE_INT && e->value.i == value;
}

// Exact on purpose: every float used here is converted without rounding
static bool is_float(const qd_stack_element_t* e, double value) {
	return e->type == QD_STACK_TYPE_FLOAT && e->value.f >= value && e->value.f <= value;
}

static void param_int(qd_context* ctx) {
	qd_check_param(ctx, 0, QD_STACK_TYPE_INT, NULL, 1, "f");
}

static void param_float(qd_context* ctx) {
	qd_check_param(ctx, 0, QD_STACK_TYPE_FLOAT, NULL, 1, "f");
}

static void param_int_below(qd_context* ctx) {
	qd_check_param(ctx, 1, QD_STACK_TYPE_INT, NULL, 1, "f");
}

static void result_int(qd_context* ctx) {
	qd_check_result(ctx, 0, QD_STACK_TYPE_INT, NULL, 1, "f");
}

static void result_int_below(qd_context* ctx) {
	qd_check_result(ctx, 1, QD_STACK_TYPE_INT, NULL, 1, "f");
}

static void cast_int(qd_context* ctx) {
	qd_cast_param(ctx, 0, QD_STACK_TYPE_INT);
}

static void cast_int_below(qd_context* ctx) {
	qd_cast_param(ctx, 1, QD_STACK_TYPE_INT);
}

static void struct_top(qd_context* ctx) {
	qd_check_struct(ctx, 0, "Point", "<<x");
}

static void struct_below(qd_context* ctx) {
	qd_check_struct(ctx, 1, "Point", "<<x");
}

static void local_int(qd_context* ctx) {
	qd_check_local(ctx, QD_STACK_TYPE_INT, NULL, "x");
}

static void local_float(qd_context* ctx) {
	qd_check_local(ctx, QD_STACK_TYPE_FLOAT, NULL, "x");
}

static void global_int(qd_context* ctx) {
	qd_check_global(ctx, &ctx->st->data[0], QD_STACK_TYPE_INT, NULL, "-> g");
}

TEST(FreestandingCheckParamTest) {
	qd_context* ctx = empty_context();
	const qd_stack_element_t* slots = ctx->st->data;
	qd_push_i(ctx, 5);
	param_int(ctx);
	ASSERT(is_int(&slots[0], 5), "an i64 passes as an i64");
	param_float(ctx);
	ASSERT(is_float(&slots[0], 5.0), "an i64 widens to an f64");
	param_float(ctx);
	ASSERT(is_float(&slots[0], 5.0), "an f64 passes as an f64");
	ASSERT(ctx->st->size == 1, "the argument stays on the stack");

	ASSERT(halts(param_int), "an f64 is not narrowed to an i64");
	ASSERT(ctx->error_msg != NULL && strcmp(ctx->error_msg, "f") == 0, "the function is left on the context");
	ASSERT(halts(param_int_below), "a parameter below the bottom of the stack halts");

	empty_context();
	push_str(ctx);
	ASSERT(halts(param_int), "a str is not an i64");
	ASSERT(halts(param_float), "a str is not an f64");

	empty_context();
	ASSERT(halts(param_int), "an empty stack halts");
}

TEST(FreestandingCheckDepthTest) {
	qd_context* ctx = empty_context();
	const qd_stack_element_t* slots = ctx->st->data;
	qd_push_i(ctx, 6);
	qd_push_i(ctx, 7);
	qd_push_i(ctx, 8);
	qd_check_param(ctx, 1, QD_STACK_TYPE_FLOAT, NULL, 2, "f");
	ASSERT(is_int(&slots[0], 6), "the slot below is unchanged");
	ASSERT(is_float(&slots[1], 7.0), "depth 1 is the one below the top");
	ASSERT(is_int(&slots[2], 8), "the top is unchanged");
	ASSERT(ctx->st->size == 3, "nothing is popped");
}

TEST(FreestandingCheckResultTest) {
	qd_context* ctx = empty_context();
	const qd_stack_element_t* slots = ctx->st->data;
	qd_push_i(ctx, 7);
	qd_push_i(ctx, 8);
	qd_check_result(ctx, 1, QD_STACK_TYPE_FLOAT, NULL, 1, "f");
	ASSERT(is_float(&slots[0], 7.0), "an i64 result widens to an f64");
	ASSERT(is_int(&slots[1], 8), "the top is unchanged");
	ASSERT(!halts(result_int), "an i64 result passes as an i64");
	ASSERT(halts(result_int_below), "an f64 result is not an i64");
}

TEST(FreestandingCheckGlobalTest) {
	qd_context* ctx = empty_context();
	qd_stack_element_t slot = {.value.i = 5, .type = QD_STACK_TYPE_INT};
	qd_check_global(ctx, &slot, QD_STACK_TYPE_FLOAT, NULL, "-> g");
	ASSERT(is_float(&slot, 5.0), "an i64 stored in an f64 global widens");

	push_str(ctx);
	ASSERT(halts(global_int), "a str is not stored in an i64 global");
	ASSERT(ctx->error_msg != NULL && strcmp(ctx->error_msg, "-> g") == 0, "the store is left on the context");
}

TEST(FreestandingCastParamTest) {
	qd_context* ctx = empty_context();
	const qd_stack_element_t* slots = ctx->st->data;
	qd_push_f(ctx, 2.9);
	cast_int(ctx);
	ASSERT(is_int(&slots[0], 2), "an f64 is truncated to an i64");

	empty_context();
	qd_push_f(ctx, -2.9);
	cast_int(ctx);
	ASSERT(is_int(&slots[0], -2), "towards zero");
	qd_cast_param(ctx, 0, QD_STACK_TYPE_FLOAT);
	ASSERT(is_float(&slots[0], -2.0), "an i64 becomes an f64");

	empty_context();
	qd_push_f(ctx, 3.5);
	qd_push_f(ctx, 4.5);
	cast_int_below(ctx);
	ASSERT(is_int(&slots[0], 3), "depth 1 is the one below the top");
	ASSERT(is_float(&slots[1], 4.5), "the top is unchanged");

	empty_context();
	push_str(ctx);
	ASSERT(halts(cast_int), "a str is not cast to an i64");
	ASSERT(halts(cast_int_below), "a cast below the bottom of the stack halts");
}

TEST(FreestandingCheckStructTest) {
	int64_t fields[1] = {0};
	qd_context* ctx = empty_context();
	qd_push_struct(ctx, fields);
	ASSERT(!halts(struct_top), "a struct passes");
	ASSERT(halts(struct_below), "a value below the bottom of the stack halts");
	qd_push_i(ctx, 1);
	ASSERT(!halts(struct_below), "a struct below the top passes");
	ASSERT(halts(struct_top), "an i64 is not a struct");

	empty_context();
	qd_push_p(ctx, fields);
	ASSERT(!halts(struct_top), "raw memory is taken as a struct");

	empty_context();
	qd_push_struct(ctx, NULL);
	ASSERT(halts(struct_top), "a null halts");

	empty_context();
	qd_push_array(ctx, fields);
	ASSERT(halts(struct_top), "an array is not a struct");
}

TEST(FreestandingCheckLocalTest) {
	qd_context* ctx = empty_context();
	ASSERT(halts(local_int), "an empty stack halts");
	qd_push_i(ctx, 5);
	ASSERT(!halts(local_int), "an i64 passes for an i64 local");
	ASSERT(halts(local_float), "a local keeps its type, so an i64 does not widen");
	ASSERT(is_int(&ctx->st->data[0], 5), "and is left as it was");
	push_str(ctx);
	ASSERT(halts(local_int), "a str is not stored in an i64 local");
}

int main(void) {
	return UC_PrintResults();
}
