/**
 * @file freestanding.c
 * @brief Freestanding (no-libc) Quadrate runtime
 *
 * This is the slimmed runtime for `quadc --freestanding` builds — kernels,
 * bootloaders, microcontrollers, anything where libc is unavailable.
 *
 * Provides the minimum set of symbols a freestanding-compiled `.o` needs:
 *   - qd_freestanding_ctx     : a statically-allocated qd_context
 *   - qd_freestanding_halt    : weak halt hook (busy `cli; hlt` by default)
 *   - The value-stack push/pop functions (qd_push_*, qd_pop_*, etc.)
 *   - No-op stubs for call-stack tracking and error reporting
 *
 * What is NOT provided (and is intentionally absent):
 *   - malloc/free            — no heap.
 *   - printf/fprintf/etc.    — no I/O.
 *   - String / array / struct / closure machinery — anything that allocates.
 *
 * If the user's program references those, they'll get an undefined-symbol
 * link error — which is the right outcome: those features genuinely don't
 * work without a hosted environment, and the error tells them exactly
 * what they used.
 *
 * Build: linked together as libqdrt-freestanding.a. Compile flags should
 * include -ffreestanding -fno-builtin to avoid the toolchain trying to
 * substitute libc primitives.
 */

#include <quadrate/rt/context.h>
#include <quadrate/rt/qd_string.h>
#include <quadrate/rt/runtime.h>
#include <quadrate/rt/stack.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>

// ---------------------------------------------------------------------------
// Static context with a fixed-size value stack.
// ---------------------------------------------------------------------------

#ifndef QD_FREESTANDING_STACK_CAP
#define QD_FREESTANDING_STACK_CAP 1024
#endif

// Storage for the static stack.
static qd_stack_element_t g_stack_storage[QD_FREESTANDING_STACK_CAP];
static qd_stack g_stack = {
		.data = g_stack_storage,
		.capacity = QD_FREESTANDING_STACK_CAP,
		.size = 0,
};

// The static context exposed to generated code as @qd_freestanding_ctx.
qd_context qd_freestanding_ctx = {
		.st = &g_stack,
		.error_code = 0,
		.has_error = 0,
		.error_msg = (char*)0,
		.argc = 0,
		.argv = (char**)0,
		.program_name = (char*)0,
		.call_stack_depth = 0,
		.userdata = (void*)0,
};

// ---------------------------------------------------------------------------
// Halt hook. Weak so users can override with their own (e.g. a kernel panic
// that prints to VGA before halting).
// ---------------------------------------------------------------------------

__attribute__((weak)) void qd_freestanding_halt(void) {
	for (;;) {
#if defined(__x86_64__) || defined(__i386__)
		__asm__ volatile("cli; hlt");
#elif defined(__aarch64__)
		__asm__ volatile("msr daifset, #2; wfi");
#elif defined(__arm__)
		__asm__ volatile("cpsid i; wfi");
#else
		// Generic spin — at least don't busy-loop without yielding the CPU.
		__asm__ volatile("");
#endif
	}
}

// The exit that compiler-emitted error paths (a failed `!` call) take. It just halts:
// there's no recoverable "exit" in a kernel.
__attribute__((noreturn)) void qdrt_fatal_exit(void) {
	qd_freestanding_halt();
	__builtin_unreachable();
}

// `write` stub: silently discard. Generated code may call write() via
// fwrite/printf paths in some configurations; we don't have a stdout.
long write(int fd, const void* buf, unsigned long count) {
	(void)fd;
	(void)buf;
	return (long)count;
}

// Tiny memcpy / memset implementations. Compilers (especially clang)
// lower variable-size `__builtin_memcpy` / `__builtin_memset` calls to
// the libc symbols, even with `-fno-builtin`. We provide them here so
// freestanding code links cleanly. Byte loops are fine — they're not
// hot paths in the kernel demo, and the compiler is free to vectorize.
void* memcpy(void* dst, const void* src, unsigned long n) {
	unsigned char* d = (unsigned char*)dst;
	const unsigned char* s = (const unsigned char*)src;
	for (unsigned long i = 0; i < n; i++) {
		d[i] = s[i];
	}
	return dst;
}

void* memset(void* dst, int c, unsigned long n) {
	unsigned char* d = (unsigned char*)dst;
	unsigned char b = (unsigned char)c;
	for (unsigned long i = 0; i < n; i++) {
		d[i] = b;
	}
	return dst;
}

// `free` stub: in freestanding mode there's no heap, so there's nothing
// to free. The compiler emits free() calls in defensive local-cleanup
// paths even when the user code never allocates. They're no-ops here.
void free(void* p) {
	(void)p;
}

// Refcount-decrement stubs: same rationale as free() above. The compiler
// emits these when locals go out of scope; in freestanding mode no
// strings or refcounted pointers are ever created, so no-ops are safe.
// Signatures match the real runtime declarations exactly.
void qd_string_release(qd_string_t* s) {
	(void)s;
}

void qd_stack_truncate(qd_context* ctx, int64_t target) {
	qd_stack* st = ctx->st;
	if (target < 0) {
		target = 0;
	}
	if ((int64_t)st->size > target) {
		st->size = (size_t)target;
	}
}

// A function value in freestanding code is the static one the compiler emits for `&name`:
// { fn, env, captures } with no environment. Closures need a heap, which there is none of.
int qd_call_value(qd_context* ctx, void* value) {
	void* const* fields = (void* const*)value;
	int (*fn)(qd_context*);
	memcpy(&fn, &fields[0], sizeof(fn));
	return fn(ctx);
}

// String-pointer push for compiler-emitted code paths that may try to
// push string literals. In freestanding mode we don't expect strings,
// but the symbol must resolve.
int qd_push_s_ref(qd_context* ctx, qd_string_t* str) {
	(void)ctx;
	(void)str;
	return 0;
}

// Generic stack-pop for code paths that don't care about type.
qd_stack_error qd_stack_pop(qd_stack* st, qd_stack_element_t* out) {
	if (st->size == 0) {
		qd_freestanding_halt();
	}
	if (out) {
		*out = st->data[st->size - 1];
	}
	st->size--;
	return QD_STACK_OK;
}

// ---------------------------------------------------------------------------
// Call-stack tracking — no-op stubs. The real runtime uses these for stack
// traces in panic messages, but a freestanding kernel has nowhere to print.
// ---------------------------------------------------------------------------

void qd_push_call(qd_context* ctx, const char* name, const char* file, size_t line) {
	(void)ctx;
	(void)name;
	(void)file;
	(void)line;
}

void qd_pop_call(qd_context* ctx) {
	(void)ctx;
}

void qd_print_stack_trace(qd_context* ctx) {
	(void)ctx;
}

void qd_fatal_recover(qd_context* ctx, const char* op, const char* detail) {
	(void)ctx;
	(void)op;
	(void)detail;
}

void qd_print_error_msg(qd_context* ctx, const char* func_name) {
	(void)ctx;
	(void)func_name;
}

// Set error message on the context. The hosted runtime strdup()s; we
// just store the pointer, since freestanding callers always pass static
// string literals (and our `free` stub above is a no-op anyway, so even
// double-frees would be safe).
void qd_set_error_msg(qd_context* ctx, const char* msg) {
	ctx->error_msg = (char*)msg;
}

// Messages are static literals here (see above), so the pointer serves as the copy.
char* qd_copy_error_msg(const qd_context* ctx) {
	return ctx->error_msg;
}

void qd_restore_error_msg(qd_context* ctx, char* msg) {
	ctx->error_msg = msg;
}

// A raised error halts: there is no stderr to report it on and no recovery point. The
// operation's name, a literal, is left on the context for a debugger.
__attribute__((noreturn)) void qd_fatal_raise(qd_context* ctx, const char* op, const char* fmt, ...) {
	(void)fmt;
	if (ctx != (qd_context*)0) {
		ctx->error_msg = (char*)op;
	}
	qd_freestanding_halt();
	__builtin_unreachable();
}

// The hosted qd_args, without the messages: check the whole signature, halt on a
// mismatch, otherwise pop every argument into the out-pointers. Strings and d128 are not
// part of the freestanding world, so only i, f, p and v are known.
void qd_args(qd_context* ctx, const char* op, const char* sig, ...) {
	qd_stack* st = ctx->st;
	size_t count = 0;
	while (sig[count] != '\0') {
		count++;
	}
	if (st->size < count) {
		qd_fatal_raise(ctx, op, "Stack underflow");
	}
	const size_t base = st->size - count;
	for (size_t i = 0; i < count; i++) {
		const qd_stack_type t = st->data[base + i].type;
		const bool ok = (sig[i] == 'i' && t == QD_STACK_TYPE_INT) ||
						(sig[i] == 'f' && (t == QD_STACK_TYPE_FLOAT || t == QD_STACK_TYPE_INT)) ||
						(sig[i] == 'p' && t == QD_STACK_TYPE_PTR) || sig[i] == 'v';
		if (!ok) {
			qd_fatal_raise(ctx, op, "Type mismatch");
		}
	}
	va_list outs;
	va_start(outs, sig);
	for (size_t i = 0; i < count; i++) {
		const qd_stack_element_t* elem = &st->data[base + i];
		switch (sig[i]) {
		case 'i':
			*va_arg(outs, int64_t*) = elem->value.i;
			break;
		case 'f':
			*va_arg(outs, double*) = elem->type == QD_STACK_TYPE_INT ? (double)elem->value.i : elem->value.f;
			break;
		case 'p':
			*va_arg(outs, void**) = elem->value.p;
			break;
		default:
			*va_arg(outs, qd_stack_element_t*) = *elem;
			break;
		}
	}
	va_end(outs);
	st->size = base;
}

// ---------------------------------------------------------------------------
// Value-stack push/pop. Minimal implementations that operate directly on
// the stack array — no error reporting (just halt on overflow/underflow).
// ---------------------------------------------------------------------------

static int push_elem(qd_context* ctx, qd_stack_element_t elem) {
	qd_stack* st = ctx->st;
	if (st->size >= st->capacity) {
		qd_freestanding_halt();
	}
	st->data[st->size++] = elem;
	return 0;
}

int qd_push_i(qd_context* ctx, int64_t value) {
	qd_stack_element_t e;
	e.type = QD_STACK_TYPE_INT;
	e.value.i = value;
	return push_elem(ctx, e);
}

int qd_push_f(qd_context* ctx, double value) {
	qd_stack_element_t e;
	e.type = QD_STACK_TYPE_FLOAT;
	e.value.f = value;
	return push_elem(ctx, e);
}

// A d128 is held in its stack slot, so it is pushed without the decimal library. Code generation
// calls this for a local whose type is only known when it runs, though nothing in a freestanding
// program makes one.
int qd_push_d_bits(qd_context* ctx, uint64_t low, uint64_t high) {
	qd_stack_element_t e;
	e.type = QD_STACK_TYPE_D128;
	e.value.d = (qd_d128_t){{low, high}};
	return push_elem(ctx, e);
}

int qd_push_ptr_kind(qd_context* ctx, void* value, uint8_t kind) {
	qd_stack_element_t e;
	e.type = QD_STACK_TYPE_PTR;
	e.ptr_kind = kind;
	e.value.p = value;
	return push_elem(ctx, e);
}

int qd_push_struct(qd_context* ctx, void* value) {
	return qd_push_ptr_kind(ctx, value, QD_PTR_STRUCT);
}

int qd_push_array(qd_context* ctx, void* value) {
	return qd_push_ptr_kind(ctx, value, QD_PTR_ARRAY);
}

// Nothing is counted here, so a copy is the slot as it is, and a release nothing
int qd_push_slot(qd_context* ctx, const qd_stack_element_t* slot) {
	return push_elem(ctx, *slot);
}

void qd_release_slot(const qd_stack_element_t* slot) {
	(void)slot;
}

void qd_retain_slot(const qd_stack_element_t* slot) {
	(void)slot;
}

// Nothing is counted without a heap. Declared as the hosted runtime's headers declare them.
struct qd_array;
void* qd_struct_retain(void* p);
void qd_struct_release(void* p);
void qd_array_retain(struct qd_array* p);
void qd_array_release(struct qd_array* p);

void* qd_struct_retain(void* p) {
	return p;
}

void qd_struct_release(void* p) {
	(void)p;
}

void qd_array_retain(struct qd_array* p) {
	(void)p;
}

void qd_array_release(struct qd_array* p) {
	(void)p;
}

// Nothing is counted here, so raw and unknown are alike; the slot says which all the same
int qd_push_p(qd_context* ctx, void* value) {
	qd_stack_element_t e;
	e.type = QD_STACK_TYPE_PTR;
	e.ptr_kind = QD_PTR_RAW;
	e.value.p = value;
	return push_elem(ctx, e);
}

int qd_pop_i(qd_context* ctx, int64_t* value) {
	qd_stack* st = ctx->st;
	if (st->size == 0) {
		qd_freestanding_halt();
	}
	qd_stack_element_t e = st->data[--st->size];
	if (value) {
		*value = e.value.i;
	}
	return 0;
}

int qd_pop_f(qd_context* ctx, double* value) {
	qd_stack* st = ctx->st;
	if (st->size == 0) {
		qd_freestanding_halt();
	}
	qd_stack_element_t e = st->data[--st->size];
	if (value) {
		*value = e.value.f;
	}
	return 0;
}

int qd_pop_p(qd_context* ctx, void** value) {
	qd_stack* st = ctx->st;
	if (st->size == 0) {
		qd_freestanding_halt();
	}
	qd_stack_element_t e = st->data[--st->size];
	if (value) {
		*value = e.value.p;
	}
	return 0;
}

// ---------------------------------------------------------------------------
// Stack words the code generator calls rather than inlines. An element is
// copied as it is: nothing in a freestanding program is reference counted.
// ---------------------------------------------------------------------------

// The n-th element from the top, 1 being the top; halts when there are fewer
static qd_stack_element_t* from_top(qd_context* ctx, size_t n) {
	qd_stack* st = ctx->st;
	if (st->size < n) {
		qd_freestanding_halt();
	}
	return &st->data[st->size - n];
}

int qd_dup(qd_context* ctx) {
	return push_elem(ctx, *from_top(ctx, 1));
}

int qd_dup2(qd_context* ctx) {
	const qd_stack_element_t a = *from_top(ctx, 2);
	const qd_stack_element_t b = *from_top(ctx, 1);
	push_elem(ctx, a);
	return push_elem(ctx, b);
}

int qd_over(qd_context* ctx) {
	return push_elem(ctx, *from_top(ctx, 2));
}

int qd_pick(qd_context* ctx) {
	return push_elem(ctx, *from_top(ctx, 3));
}

int qd_drop(qd_context* ctx) {
	from_top(ctx, 1);
	ctx->st->size--;
	return 0;
}

int qd_nip(qd_context* ctx) {
	qd_stack_element_t* a = from_top(ctx, 2);
	a[0] = a[1];
	ctx->st->size--;
	return 0;
}

int qd_swap(qd_context* ctx) {
	qd_stack_element_t* a = from_top(ctx, 2);
	const qd_stack_element_t t = a[0];
	a[0] = a[1];
	a[1] = t;
	return 0;
}

// ( a b c -- b c a )
int qd_rot(qd_context* ctx) {
	qd_stack_element_t* a = from_top(ctx, 3);
	const qd_stack_element_t t = a[0];
	a[0] = a[1];
	a[1] = a[2];
	a[2] = t;
	return 0;
}

// ---------------------------------------------------------------------------
// Arithmetic / comparison / bitwise stack ops. The full runtime has
// type-aware versions; freestanding code is integer-only by convention,
// so we operate directly on i64 values with no type checking.
// ---------------------------------------------------------------------------

static int64_t pop_i_inline(qd_context* ctx) {
	qd_stack* st = ctx->st;
	if (st->size == 0) {
		qd_freestanding_halt();
	}
	return st->data[--st->size].value.i;
}

static int push_i_inline(qd_context* ctx, int64_t v) {
	qd_stack_element_t e;
	e.type = QD_STACK_TYPE_INT;
	e.value.i = v;
	return push_elem(ctx, e);
}

#define BINOP_I(name, expr)                                                                                            \
	int name(qd_context* ctx) {                                                                                        \
		int64_t b = pop_i_inline(ctx);                                                                                 \
		int64_t a = pop_i_inline(ctx);                                                                                 \
		return push_i_inline(ctx, (expr));                                                                             \
	}

BINOP_I(qd_add, a + b)
BINOP_I(qd_sub, a - b)
BINOP_I(qd_mul, a* b)
BINOP_I(qd_and, a& b)
BINOP_I(qd_or, a | b)
BINOP_I(qd_xor, a ^ b)
BINOP_I(qd_shl, a << b)
BINOP_I(qd_shr, (int64_t)((uint64_t)a >> b))
BINOP_I(qd_eq, a == b ? 1 : 0)
BINOP_I(qd_neq, a != b ? 1 : 0)
BINOP_I(qd_lt, a < b ? 1 : 0)
BINOP_I(qd_lte, a <= b ? 1 : 0)
BINOP_I(qd_gt, a > b ? 1 : 0)
BINOP_I(qd_gte, a >= b ? 1 : 0)

int qd_not(qd_context* ctx) {
	int64_t a = pop_i_inline(ctx);
	return push_i_inline(ctx, ~a);
}

// Logical AND and OR: every non-zero value counts as true, unlike the bitwise ops above.
BINOP_I(qd_land, (a != 0 && b != 0) ? 1 : 0)
BINOP_I(qd_lor, (a != 0 || b != 0) ? 1 : 0)

// Logical negation, as distinct from the bitwise `not` above.
int qd_lnot(qd_context* ctx) {
	int64_t a = pop_i_inline(ctx);
	return push_i_inline(ctx, a == 0 ? 1 : 0);
}

int qd_status_ok(qd_context* ctx) {
	int64_t a = pop_i_inline(ctx);
	return push_i_inline(ctx, a == 0 ? 1 : 0);
}

int qd_status_fail(qd_context* ctx) {
	int64_t a = pop_i_inline(ctx);
	return push_i_inline(ctx, a != 0 ? 1 : 0);
}

int qd_neg(qd_context* ctx) {
	int64_t a = pop_i_inline(ctx);
	// Negate through uint64_t: -INT64_MIN is signed overflow (UB); this
	// wraps to INT64_MIN, matching the hosted runtime.
	return push_i_inline(ctx, (int64_t)(0 - (uint64_t)a));
}

// Stack underflow / type check used in defensive codegen paths. The
// full runtime would print a stack trace; we just halt if undersized.
void qd_check_stack(qd_context* ctx, size_t count, const qd_stack_type* types, const char* func_name) {
	(void)types;
	(void)func_name;
	if (ctx->st->size < count) {
		qd_freestanding_halt();
	}
}

// Makes a value of unknown type the `type` wanted: an i64 widens to an f64, and anything else
// halts. There is no d128 here, and no struct is allocated, so there is no header to compare.
static void check_value(qd_context* ctx, qd_stack_element_t* slot, int64_t type, const char* where) {
	if (slot->type == (qd_stack_type)type) {
		return;
	}
	if (slot->type != QD_STACK_TYPE_INT || type != QD_STACK_TYPE_FLOAT) {
		qd_fatal_raise(ctx, where, "Type mismatch");
	}
	slot->value.f = (double)slot->value.i;
	slot->type = QD_STACK_TYPE_FLOAT;
}

void qd_check_global(qd_context* ctx, qd_stack_element_t* slot, int64_t type, const char* expected, const char* store) {
	(void)expected;
	check_value(ctx, slot, type, store);
}

// The element `depth` places below the top, 0 being the top; halts when there are fewer
static qd_stack_element_t* at_depth(qd_context* ctx, int64_t depth) {
	return from_top(ctx, (size_t)depth + 1);
}

// An argument of unknown type, where a definite one is declared
int qd_check_param(
		qd_context* ctx, int64_t depth, int64_t type, const char* expected, int64_t param, const char* func_name) {
	(void)expected;
	(void)param;
	check_value(ctx, at_depth(ctx, depth), type, func_name);
	return 0;
}

// A result of unknown type, where a definite one is declared
int qd_check_result(
		qd_context* ctx, int64_t depth, int64_t type, const char* expected, int64_t result, const char* func_name) {
	(void)expected;
	(void)result;
	check_value(ctx, at_depth(ctx, depth), type, func_name);
	return 0;
}

// The conversion a call implies: an i64 to an f64, or an f64 to an i64 by truncation
int qd_cast_param(qd_context* ctx, int64_t depth, int64_t type) {
	qd_stack_element_t* e = at_depth(ctx, depth);
	if (e->type == QD_STACK_TYPE_FLOAT && type == QD_STACK_TYPE_INT) {
		e->value.i = (int64_t)e->value.f;
		e->type = QD_STACK_TYPE_INT;
		return 0;
	}
	check_value(ctx, e, type, "cast");
	return 0;
}

// A field of a value of unknown type
int qd_check_struct(qd_context* ctx, int64_t depth, const char* type, const char* op) {
	(void)type; // no struct is allocated here, so there is no header to compare it with
	(void)op;
	const qd_stack* st = ctx->st;
	if (st->size <= (uint64_t)depth) {
		qd_freestanding_halt();
	}
	const qd_stack_element_t* e = &st->data[st->size - 1 - (uint64_t)depth];
	if (e->type != QD_STACK_TYPE_PTR || e->value.p == (void*)0 || e->ptr_kind == QD_PTR_ARRAY) {
		qd_freestanding_halt();
	}
	return 0;
}

// A value of unknown type stored in a local that keeps its type
int qd_check_local(qd_context* ctx, int64_t type, const char* expected, const char* name) {
	(void)expected;
	(void)name;
	const qd_stack* st = ctx->st;
	if (st->size == 0 || st->data[st->size - 1].type != (qd_stack_type)type) {
		qd_freestanding_halt();
	}
	return 0;
}

// `cast<ptr>` codegen lowers to qd_castp: pop value (any type), push as ptr.
// In freestanding we treat the value as i64-sized regardless of the source
// type tag, since all our types are 8-byte-equivalent.
int qd_castp(qd_context* ctx) {
	qd_stack* st = ctx->st;
	if (st->size == 0) {
		qd_freestanding_halt();
	}
	qd_stack_element_t* top = &st->data[st->size - 1];
	top->value.p = (void*)(unsigned long)top->value.i;
	top->type = QD_STACK_TYPE_PTR;
	top->ptr_kind = QD_PTR_UNKNOWN;
	return 0;
}

// Division and modulo: 64-bit / on 32-bit targets needs the compiler
// runtime (libgcc's __divdi3/__moddi3). We don't link those in
// --freestanding mode. Provide trap stubs — if the kernel needs
// division it must either link libgcc or implement int division
// itself in asm. The symbols still resolve so unrelated code compiles.
int qd_div(qd_context* ctx) {
	(void)ctx;
	qd_freestanding_halt();
	return 0;
}

int qd_mod(qd_context* ctx) {
	(void)ctx;
	qd_freestanding_halt();
	return 0;
}
