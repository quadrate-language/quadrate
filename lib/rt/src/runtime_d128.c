// The d128 side of the arithmetic, comparison and cast instructions.
//
// runtime_ops.c dispatches here once it has seen a d128 operand. A d128 meets another
// d128, or an i64, which widens to one exactly; an f64 does not mix, and a cast is how
// one becomes a d128. The compiler rejects that case, so reaching it here is a type
// error in code that went around it -- an `any` parameter, say.

#define _POSIX_C_SOURCE 200809L

#include "runtime_internal.h"
#include <quadrate/rt/runtime.h>
#include <string.h>

// An operand as a d128: one already, or an i64 widened to one
static bool as_d128(const qd_stack_element_t* e, qd_d128_t* out) {
	if (e->type == QD_STACK_TYPE_D128) {
		*out = e->value.d;
		return true;
	}
	if (e->type == QD_STACK_TYPE_INT) {
		*out = qd_d128_from_i64(e->value.i);
		return true;
	}
	return false;
}

// Pops the two operands of a binary instruction that has a d128 among them: `a` is the
// deeper one.
static void pop_two_d128(qd_context* ctx, const char* op, qd_d128_t* a, qd_d128_t* b) {
	QDRT_CHECK_STACK(ctx, op, 2);
	qd_stack* st = ctx->st;
	const qd_stack_element_t* ea = &st->data[st->size - 2];
	const qd_stack_element_t* eb = &st->data[st->size - 1];
	if (!as_d128(ea, a) || !as_d128(eb, b)) {
		QDRT_FATAL(ctx, op, "Type error (d128 does not mix with %s; cast one side)",
				qd_type_name(ea->type == QD_STACK_TYPE_D128 ? eb->type : ea->type));
	}
	st->size -= 2;
}

void qdrt_d128_binary(qd_context* ctx, const char* op, qd_d128_t (*fn)(qd_d128_t, qd_d128_t)) {
	qd_d128_t a;
	qd_d128_t b;
	pop_two_d128(ctx, op, &a, &b);
	qd_push_d(ctx, fn(a, b));
}

void qdrt_d128_compare(qd_context* ctx, const char* op, bool (*test)(int order)) {
	qd_d128_t a;
	qd_d128_t b;
	pop_two_d128(ctx, op, &a, &b);
	if (qd_stack_push_int(ctx->st, test(qd_d128_compare(a, b)) ? 1 : 0) != QD_STACK_OK) {
		QDRT_FATAL(ctx, op, "Stack overflow pushing result");
	}
}

int qd_castd(qd_context* ctx) {
	QDRT_CHECK_STACK(ctx, "castd", 1);

	qd_stack_element_t elem;
	if (qd_stack_pop(ctx->st, &elem) != QD_STACK_OK) {
		QDRT_FATAL(ctx, "castd", "Failed to pop value");
	}

	qd_d128_t result;
	switch (elem.type) {
	case QD_STACK_TYPE_INT:
		result = qd_d128_from_i64(elem.value.i);
		break;
	case QD_STACK_TYPE_FLOAT:
		result = qd_d128_from_f64(elem.value.f);
		break;
	case QD_STACK_TYPE_D128:
		result = elem.value.d;
		break;
	default:
		qdrt_release_element(&elem);
		QDRT_FATAL(ctx, "castd", "Cannot cast %s to d128", qd_type_name(elem.type));
	}
	qd_push_d(ctx, result);
	return (int){0};
}

int qd_cast_param(qd_context* ctx, int64_t depth, int64_t type) {
	QDRT_CHECK_STACK(ctx, "cast", (size_t)depth + 1);
	qd_stack_element_t* e = &ctx->st->data[ctx->st->size - 1 - (size_t)depth];
	if (e->type == (qd_stack_type)type) {
		return (int){0};
	}
	if (e->type == QD_STACK_TYPE_INT && type == QD_STACK_TYPE_D128) {
		e->value.d = qd_d128_from_i64(e->value.i);
	} else if (e->type == QD_STACK_TYPE_INT && type == QD_STACK_TYPE_FLOAT) {
		e->value.f = (double)e->value.i;
	} else if (e->type == QD_STACK_TYPE_FLOAT && type == QD_STACK_TYPE_INT) {
		e->value.i = (int64_t)e->value.f;
	} else {
		QDRT_FATAL(ctx, "cast", "Cannot convert %s to %s", qd_type_name(e->type), qd_type_name((qd_stack_type)type));
	}
	e->type = (qd_stack_type)type;
	return (int){0};
}

// An i64 becomes the f64 or d128 that is wanted; false for any other pair of types
static bool widen_int(qd_stack_element_t* e, int64_t type) {
	if (e->type != QD_STACK_TYPE_INT) {
		return false;
	}
	if (type == QD_STACK_TYPE_D128) {
		e->value.d = qd_d128_from_i64(e->value.i);
	} else if (type == QD_STACK_TYPE_FLOAT) {
		e->value.f = (double)e->value.i;
	} else {
		return false;
	}
	e->type = (qd_stack_type)type;
	return true;
}

// The name of the struct type a counted struct was made as, or `wanted` where it is not known: a
// native library need not say
static const char* struct_type_or(void* fields, const char* wanted) {
	const char* type = qd_struct_get_header(fields)->type;
	return type != NULL ? type : wanted;
}

// What a pointer is instead of the `expected` type, or NULL when it is that. A null is of every
// pointer type.
static const char* other_pointee(const qd_stack_element_t* e, const char* expected) {
	if (expected == NULL || e->value.p == NULL) {
		return NULL;
	}
	const bool wants_array = strncmp(expected, "[]", 2) == 0;
	const bool wants_function = strncmp(expected, "fn(", 3) == 0;
	const bool wants_raw = strcmp(expected, "ptr") == 0;
	if (e->ptr_kind == QD_PTR_ARRAY) {
		return wants_array ? NULL : "an array";
	}
	if (e->ptr_kind != QD_PTR_STRUCT) {
		return wants_raw ? NULL : "ptr";
	}
	if (qdrt_is_function_value(e->value.p)) {
		return wants_function ? NULL : "a function value";
	}
	if (wants_array || wants_function || wants_raw) {
		return struct_type_or(e->value.p, "a struct");
	}
	const char* type = struct_type_or(e->value.p, expected);
	return strcmp(type, expected) == 0 ? NULL : type;
}

// Checks a value on its way into or out of a function; `role` and `number` say which it is
static int check_passed(qd_context* ctx, int64_t depth, int64_t type, const char* expected, const char* role,
		int64_t number, const char* func_name) {
	QDRT_CHECK_STACK(ctx, func_name, (size_t)depth + 1);
	qd_stack_element_t* e = &ctx->st->data[ctx->st->size - 1 - (size_t)depth];
	if (e->type != (qd_stack_type)type && !widen_int(e, type)) {
		QDRT_FATAL(ctx, func_name, "Type mismatch for %s %lld (expected %s, got %s)", role, (long long)number,
				qd_type_name((qd_stack_type)type), qd_type_name(e->type));
	}
	const char* other = e->type == QD_STACK_TYPE_PTR ? other_pointee(e, expected) : NULL;
	if (other != NULL) {
		QDRT_FATAL(ctx, func_name, "Type mismatch for %s %lld (expected %s, got %s)", role, (long long)number, expected,
				other);
	}
	return (int){0};
}

int qd_check_param(
		qd_context* ctx, int64_t depth, int64_t type, const char* expected, int64_t param, const char* func_name) {
	return check_passed(ctx, depth, type, expected, "parameter", param, func_name);
}

int qd_check_result(
		qd_context* ctx, int64_t depth, int64_t type, const char* expected, int64_t result, const char* func_name) {
	return check_passed(ctx, depth, type, expected, "result", result, func_name);
}

void qd_check_global(qd_context* ctx, qd_stack_element_t* slot, int64_t type, const char* expected, const char* store) {
	if (slot->type != (qd_stack_type)type && !widen_int(slot, type)) {
		const qd_stack_type got = slot->type;
		qdrt_release_element(slot);
		QDRT_FATAL(ctx, store, "Type mismatch for global (expected %s, got %s)", qd_type_name((qd_stack_type)type),
				qd_type_name(got));
	}
	// A struct type's name outlives the struct
	const char* other = slot->type == QD_STACK_TYPE_PTR ? other_pointee(slot, expected) : NULL;
	if (other != NULL) {
		qdrt_release_element(slot);
		QDRT_FATAL(ctx, store, "Type mismatch for global (expected %s, got %s)", expected, other);
	}
}

int qd_check_struct(qd_context* ctx, int64_t depth, const char* type, const char* op) {
	QDRT_CHECK_STACK(ctx, op, (size_t)depth + 1);
	const qd_stack_element_t* e = &ctx->st->data[ctx->st->size - 1 - (size_t)depth];
	if (e->type != QD_STACK_TYPE_PTR) {
		QDRT_FATAL(ctx, op, "Expected a struct, got %s", qd_type_name(e->type));
	}
	if (e->value.p == NULL) {
		QDRT_FATAL(ctx, op, "Expected a struct, got null");
	}
	if (e->ptr_kind == QD_PTR_ARRAY) {
		QDRT_FATAL(ctx, op, "Expected a struct, got an array");
	}
	if (e->ptr_kind == QD_PTR_STRUCT && qdrt_is_function_value(e->value.p)) {
		QDRT_FATAL(ctx, op, "Expected a struct, got a function value");
	}
	if (e->ptr_kind == QD_PTR_STRUCT) {
		const char* other = other_pointee(e, type);
		if (other != NULL) {
			QDRT_FATAL(ctx, op, "Expected the struct %s, got %s", type, other);
		}
	}
	return (int){0};
}

int qd_check_local(qd_context* ctx, int64_t type, const char* expected, const char* name) {
	QDRT_CHECK_STACK(ctx, "->", 1);
	const qd_stack_element_t* e = &ctx->st->data[ctx->st->size - 1];
	if (e->type != (qd_stack_type)type) {
		QDRT_FATAL(ctx, "->", "Type mismatch for local '%s' (expected %s, got %s)", name,
				qd_type_name((qd_stack_type)type), qd_type_name(e->type));
	}
	const char* other = e->type == QD_STACK_TYPE_PTR ? other_pointee(e, expected) : NULL;
	if (other != NULL) {
		QDRT_FATAL(ctx, "->", "Type mismatch for local '%s' (expected %s, got %s)", name, expected, other);
	}
	return (int){0};
}
