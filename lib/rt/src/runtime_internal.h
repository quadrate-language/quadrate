// Internal header for runtime implementation files
// Not part of public API - shared helpers for runtime_*.c files

#ifndef QDRT_RUNTIME_INTERNAL_H
#define QDRT_RUNTIME_INTERNAL_H

#include <quadrate/rt/array.h>
#include <quadrate/rt/qd_string.h>
#include <quadrate/rt/qd_struct.h>
#include <quadrate/rt/runtime.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

// Dump current stack contents for debugging (called on errors)
void qdrt_dump_stack(qd_context* ctx);

// Error handling macros - consolidate repetitive error reporting

// Fatal error with stack dump and abort
/* Terminate after a fatal runtime error.
 *
 * Uses _exit(1) rather than abort(): abort() raises SIGABRT, which on Haiku
 * triggers debug_server and hangs or garbles the output. That is the same
 * reason lib/llvmgen emits _exit(1) in generated code (generator.cc), and the
 * runtime is linked into those very programs, so the hazard applies equally
 * here. By the time this is called the message, stack dump and backtrace have
 * already been printed -- only the core file is lost.
 *
 * Set QUADRATE_ABORT_ON_FATAL=1 to get abort() back for gdb post-mortem.
 */
_Noreturn void qdrt_fatal_exit(void);

_Noreturn void qdrt_fatal_raise(qd_context* ctx, const char* op, const char* fmt, ...)
#ifdef __GNUC__
		__attribute__((format(printf, 3, 4)))
#endif
		;

#define QDRT_FATAL(ctx, op, ...) qdrt_fatal_raise((ctx), (op), __VA_ARGS__)

// Stack underflow error
#define QDRT_FATAL_UNDERFLOW(ctx, op, required, have)                                                                  \
	qdrt_fatal_raise(                                                                                                  \
			(ctx), (op), "Stack underflow (required %zu elements, have %zu)", (size_t)(required), (size_t)(have))

// Check stack has minimum elements, abort if not
#define QDRT_CHECK_STACK(ctx, op, required)                                                                            \
	do {                                                                                                               \
		size_t _have = qd_stack_size((ctx)->st);                                                                       \
		if (_have < (size_t)(required)) {                                                                              \
			QDRT_FATAL_UNDERFLOW(ctx, op, required, _have);                                                            \
		}                                                                                                              \
	} while (0)

// Check if a stack type is numeric (int or float)
static inline bool qdrt_is_numeric_type(qd_stack_type type) {
	return type == QD_STACK_TYPE_INT || type == QD_STACK_TYPE_FLOAT;
}

// Whether a counted struct is a function value: a closure, or a named function's static value
bool qdrt_is_function_value(void* fields);

// Validate binary numeric operation setup
// Aborts on error, returns true if validation passed
bool qdrt_validate_binary_numeric_op(qd_context* ctx, const char* op_name);

// Pop two values from stack for binary operations
void qdrt_pop_two_values(qd_context* ctx, qd_stack_element_t* a, qd_stack_element_t* b);

// The top `n` stack elements, in push order: out[0] is the deepest, out[n-1] the top. Raises
// a stack underflow for `op` when there are fewer than `n`. Peeked copies borrow the stack's
// references -- they are for type checks before qdrt_pop_operands and must not be released.
void qdrt_peek_operands(qd_context* ctx, const char* op, size_t n, qd_stack_element_t* out);

// Pop the top `n` stack elements into out[], in the same order as qdrt_peek_operands. The
// popped elements own their references. Raises a stack underflow for `op` when short.
void qdrt_pop_operands(qd_context* ctx, const char* op, size_t n, qd_stack_element_t* out);

// Convert stack element to double
static inline double qdrt_to_double(const qd_stack_element_t* elem) {
	return (elem->type == QD_STACK_TYPE_INT) ? (double)elem->value.i : elem->value.f;
}

// Drop a stack slot's reference to what it holds.
//
// A slot owns one reference to a refcounted value, whether that is a string or a pointer to
// an array or a struct, and its kind says which. A pointer with no kind is raw memory and
// holds nothing.
static inline void qdrt_release_element(qd_stack_element_t* elem) {
	if (elem->type == QD_STACK_TYPE_STR) {
		qd_string_release(elem->value.s);
	} else if (elem->type == QD_STACK_TYPE_PTR) {
		switch (elem->ptr_kind) {
		case QD_PTR_RAW:
			break;
		case QD_PTR_STRUCT:
			qd_struct_release(elem->value.p);
			break;
		case QD_PTR_ARRAY:
			qd_array_release(elem->value.p);
			break;
		default:
			break;
		}
	}
}

// A slot copied field by field. As one assignment a 24-byte struct is a memcpy call at
// -Os on some targets -- the ESP32-S3's among them -- and every pop goes through here.
static inline void qdrt_copy_element(qd_stack_element_t* dst, const qd_stack_element_t* src) {
	dst->value.d = src->value.d;
	dst->type = src->type;
	dst->is_error_tainted = src->is_error_tainted;
	dst->ptr_kind = src->ptr_kind;
}

// One more reference to what a slot holds, by its type and pointer kind
static inline void qdrt_retain_element(const qd_stack_element_t* elem) {
	if (elem->type == QD_STACK_TYPE_STR) {
		qd_string_retain(elem->value.s);
	} else if (elem->type == QD_STACK_TYPE_PTR) {
		switch (elem->ptr_kind) {
		case QD_PTR_RAW:
			break;
		case QD_PTR_STRUCT:
			qd_struct_retain(elem->value.p);
			break;
		case QD_PTR_ARRAY:
			qd_array_retain(elem->value.p);
			break;
		default:
			break;
		}
	}
}

// Push a stack element, taking a reference of its own to what it holds
qd_stack_error qdrt_push_element(qd_stack* stack, const qd_stack_element_t* elem);

// The d128 cases of the arithmetic and comparison instructions. Each takes the stack
// with its operands on top, both already known to be d128.
void qdrt_d128_binary(qd_context* ctx, const char* op, qd_d128_t (*fn)(qd_d128_t, qd_d128_t));
void qdrt_d128_compare(qd_context* ctx, const char* op, bool (*test)(int order));

#endif // QDRT_RUNTIME_INTERNAL_H
