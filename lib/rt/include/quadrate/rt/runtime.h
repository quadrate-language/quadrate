/**
 * @file runtime.h
 * @brief Core runtime functions for Quadrate execution
 *
 * Provides low-level runtime functions for stack-based execution of Quadrate programs.
 * This includes:
 * - Stack manipulation (push, pop, dup, swap, etc.)
 * - Arithmetic operations (add, sub, mul, div, etc.)
 * - I/O operations (print, read)
 * - Context management (create, destroy)
 * - Error handling and call stack tracking
 *
 * @par Two failure conventions
 *
 * The functions here fall into two groups, and they fail differently:
 *
 * - **Embedding API** — @ref StackPush and @ref StackPop (`qd_push_i`, `qd_pop_s`, ...).
 *   These are called by host programs with stack state the runtime cannot vouch for, so they
 *   report failure by return code (see exec_result.h) and never abort.
 *
 * - **Instruction implementations** — everything else taking only a `qd_context*`
 *   (@ref StackManip, @ref Arithmetic, @ref Bitwise, @ref Comparison, @ref TypeCast, and the
 *   `qd_print` family). These are the runtime side of compiled Quadrate instructions, whose
 *   operands the compiler has already type- and arity-checked. A stack underflow or overflow
 *   reaching one of them means the generated code was wrong, so they report it with a message,
 *   a stack dump and a Quadrate stack trace, then `abort()` — they do not return. Their
 *   non-zero return codes are reserved for conditions the compiler does not check, chiefly
 *   type mismatches (QD_ERR_TYPE_MISMATCH, QD_ERR_INVALID_OP).
 *
 * Do not add a silent error return to the second group: a failure the caller cannot observe
 * (generated code discards these return values) turns a compiler bug into a wrong answer.
 */

#ifndef QD_QUADRATE_RUNTIME_RUNTIME_H
#define QD_QUADRATE_RUNTIME_RUNTIME_H

#include <quadrate/rt/array.h>
#include <quadrate/rt/context.h>
#include <quadrate/rt/exec_result.h>
#include <quadrate/rt/qd_struct.h>
#if __STDC_HOSTED__
#include <setjmp.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @defgroup StackPush Stack Push Operations
 * @brief Functions for pushing values onto the stack
 *
 * A push onto a full stack is a fatal stack overflow, as it is in compiled code: it
 * prints the error and exits, or unwinds to the recovery point when one is armed (see
 * qd_recovery_arm()). So a push either succeeds or does not return, and its result
 * needs no check; the functions return 0 so a native can end with `return qd_push_i(...)`.
 * @{
 */

/**
 * @brief Push a 64-bit integer onto the stack
 *
 * @param ctx Execution context
 * @param value Integer value to push
 * @return 0
 */
int qd_push_i(qd_context* ctx, int64_t value);

/**
 * @brief Push a double-precision float onto the stack
 *
 * @param ctx Execution context
 * @param value Float value to push
 * @return 0
 */
int qd_push_f(qd_context* ctx, double value);

/**
 * @brief Push a string onto the stack
 *
 * @param ctx Execution context
 * @param value String to push (will be copied)
 * @return 0
 *
 * @note The string is copied; caller retains ownership of the original
 */
int qd_push_s(qd_context* ctx, const char* value);

/**
 * @brief Push a reference-counted string onto the stack
 *
 * @param ctx Execution context
 * @param value Reference-counted string to push (will be retained)
 * @return 0
 *
 * @note The string reference count is incremented; string is shared, not copied
 */
int qd_push_s_ref(qd_context* ctx, qd_string_t* value);

/**
 * @brief Push `len` bytes starting at `data` as a new string
 *
 * @param ctx Execution context
 * @param data Bytes to copy (may contain NUL; may be NULL only when len is 0)
 * @param len Number of bytes
 * @return 0
 *
 * @note The bytes are copied once, straight into the stack's string; the caller keeps `data`.
 *       This is the one-copy form of malloc + memcpy + qd_push_s + free, and unlike qd_push_s
 *       it keeps embedded NULs.
 */
int qd_push_s_len(qd_context* ctx, const char* data, size_t len);

/**
 * @brief Push a pointer to raw memory: one from malloc, or into a string or a buffer
 *
 * Never an array, a struct or a function value. The slot is marked raw: nothing is retained
 * or released for it.
 *
 * @param ctx Execution context
 * @param value Pointer value to push
 * @return 0
 */
int qd_push_p(qd_context* ctx, void* value);

/**
 * @brief Push a struct or an array the caller hands over, its slot marked as one
 *
 * Its retains and releases go to the object's own count.
 */
int qd_push_struct(qd_context* ctx, void* value);
int qd_push_array(qd_context* ctx, void* value);
/** @brief Push a pointer as `kind` (qd_ptr_kind), taking no reference */
int qd_push_ptr_kind(qd_context* ctx, void* value, uint8_t kind);
/** @brief Push a copy of a slot, taking a reference for what it holds as its kind says */
int qd_push_slot(qd_context* ctx, const qd_stack_element_t* slot);
/** @brief Give up the reference a slot holds, as its kind says */
void qd_release_slot(const qd_stack_element_t* slot);

/// One more reference to what a slot holds, by its type and pointer kind
void qd_retain_slot(const qd_stack_element_t* slot);

/**
 * @brief Push a d128 onto the stack
 *
 * @param ctx Execution context
 * @param value Value to push
 * @return 0
 */
int qd_push_d(qd_context* ctx, qd_d128_t value);

/**
 * @brief Push a d128 given as the two words of its encoding
 *
 * What compiled code calls for `0.1d`: the compiler reads the literal and passes its
 * qd_d128_t::w[0] and w[1], which crosses into C the same way on every target, where a
 * sixteen-byte struct would not.
 *
 * @return 0
 */
int qd_push_d_bits(qd_context* ctx, uint64_t low, uint64_t high);

/**
 * @brief Whether a stack element is a d128 equal to a literal, for `switch`
 *
 * The literal arrives as qd_push_d_bits() takes it.
 *
 * @return 1 if `subject` is a d128 comparing equal to the literal, 0 otherwise
 */
int qd_d128_matches_bits(const qd_stack_element_t* subject, uint64_t low, uint64_t high);

/** @} */ // end of StackPush group

/**
 * @defgroup StackPop Stack Pop Operations
 * @brief Functions for popping values from the stack
 * @{
 */

/**
 * @brief Pop a 64-bit integer from the stack
 *
 * @param ctx Execution context
 * @param[out] value Receives the integer value
 * @return 0 on success, non-zero on error (underflow or type mismatch)
 */
int qd_pop_i(qd_context* ctx, int64_t* value);

/**
 * @brief Pop a double-precision float from the stack
 *
 * @param ctx Execution context
 * @param[out] value Receives the float value
 * @return 0 on success, non-zero on error (underflow or type mismatch)
 */
int qd_pop_f(qd_context* ctx, double* value);

/**
 * @brief Pop a string from the stack
 *
 * The returned string is copied into the provided buffer. The reference-counted
 * string on the stack is released automatically.
 *
 * @param ctx Execution context
 * @param[out] buf Buffer to receive the string
 * @param buf_size Size of the buffer
 * @return 0 on success, non-zero on error (underflow, type mismatch, or truncation)
 *
 * @note The string is null-terminated. If the buffer is too small, the string
 *       is truncated and the function returns QD_ERR_GENERIC.
 */
int qd_pop_s(qd_context* ctx, char* buf, size_t buf_size);

/**
 * @brief Pop a pointer from the stack
 *
 * @param ctx Execution context
 * @param[out] value Receives the pointer value
 * @return 0 on success, non-zero on error (underflow or type mismatch)
 */
int qd_pop_p(qd_context* ctx, void** value);

/**
 * @brief Pop a d128 from the stack
 *
 * @param ctx Execution context
 * @param[out] value Receives the value
 * @return 0 on success, non-zero on error (underflow or type mismatch)
 */
int qd_pop_d(qd_context* ctx, qd_d128_t* value);

/** @} */ // end of StackPop group

/**
 * @defgroup IO Input/Output Operations
 * @brief Functions for I/O operations
 * @{
 */

/**
 * @brief Print top stack value without newline
 *
 * Prints the top value from the stack to stdout without adding a newline.
 * The value remains on the stack.
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_print(qd_context* ctx);

/**
 * @brief Print top stack value with verbose format
 *
 * Prints the top value with type information for debugging.
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_dump(qd_context* ctx);

/**
 * @brief Print a newline
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_nl(qd_context* ctx);

/** @} */ // end of IO group

/**
 * @defgroup StackManip Stack Manipulation Operations
 * @brief Functions for manipulating the stack
 * @{
 */

/**
 * @brief Peek at the top stack element
 *
 * Examines the top element without removing it.
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_peek(qd_context* ctx);

/**
 * @brief Duplicate top element ( a -- a a )
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_dup(qd_context* ctx);

/**
 * @brief Duplicate top two elements ( a b -- a b a b )
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_dup2(qd_context* ctx);

/**
 * @brief Swap top two elements ( a b -- b a )
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_swap(qd_context* ctx);

/**
 * @brief Copy second element to top ( a b -- a b a )
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_over(qd_context* ctx);

/**
 * @brief Remove second element ( a b -- b )
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_nip(qd_context* ctx);

/**
 * @brief Drop top element ( a -- )
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_drop(qd_context* ctx);

/**
 * @brief Drop elements until the stack holds exactly `target` elements ( ... -- )
 *
 * Emitted on the failure exit of a fallible function so the caller sees the stack it
 * expects: as before the call, minus the callee's declared inputs. Strings dropped this
 * way are released. A negative target is treated as 0.
 *
 * @param ctx Execution context
 * @param target Number of elements to keep
 */
void qd_stack_truncate(qd_context* ctx, int64_t target);

/**
 * @brief Free memory pointed to by pointer on stack ( ptr -- )
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_free(qd_context* ctx);

/**
 * @brief Rotate three elements ( a b c -- b c a )
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_rot(qd_context* ctx);

/**
 * @brief Pick: copy nth element to top ( ... n -- ... n x )
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_pick(qd_context* ctx);

/**
 * @brief Roll: move nth element to top ( ... n -- ... x )
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_roll(qd_context* ctx);

/** @} */ // end of StackManip group

/**
 * @defgroup Arithmetic Arithmetic Operations
 * @brief Functions for arithmetic operations
 * @{
 */

/**
 * @brief Add top two elements ( a b -- a+b )
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_add(qd_context* ctx);

/**
 * @brief Subtract top from second ( a b -- a-b )
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_sub(qd_context* ctx);

/**
 * @brief Multiply top two elements ( a b -- a*b )
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_mul(qd_context* ctx);

/**
 * @brief Divide second by top ( a b -- a/b )
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_div(qd_context* ctx);

/**
 * @brief Modulo: remainder of division ( a b -- a%b )
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_mod(qd_context* ctx);

/**
 * @brief Negate top element ( a -- -a )
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_neg(qd_context* ctx);

/**
 * @brief Increment top element ( a -- a+1 )
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_inc(qd_context* ctx);

/**
 * @brief Decrement top element ( a -- a-1 )
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_dec(qd_context* ctx);

/** @} */ // end of Arithmetic group

/**
 * @defgroup Bitwise Bitwise Operations
 * @brief Functions for bitwise operations on integers
 * @{
 */

/**
 * @brief Bitwise AND ( a b -- a&b )
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_and(qd_context* ctx);

/**
 * @brief Bitwise OR ( a b -- a|b )
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_or(qd_context* ctx);

/**
 * @brief Bitwise XOR ( a b -- a^b )
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_xor(qd_context* ctx);

/**
 * @brief Bitwise NOT ( a -- ~a )
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_not(qd_context* ctx);

/**
 * @brief Logical AND ( a b -- 1 if both are non-zero ) -- the language's `and`
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_land(qd_context* ctx);

/**
 * @brief Logical OR ( a b -- 1 if either is non-zero ) -- the language's `or`
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_lor(qd_context* ctx);

/**
 * @brief Logical NOT ( a -- 1 if a is zero ) -- the language's `not`
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_lnot(qd_context* ctx);

/**
 * @brief ( status -- flag ) 1 if a fallible call's status is `Ok` (0) -- the language's `ok`
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_status_ok(qd_context* ctx);

/**
 * @brief ( status -- flag ) 1 if a fallible call's status is an error code -- the language's `fail`
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_status_fail(qd_context* ctx);

/**
 * @brief Shift left ( a n -- a<<n )
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_shl(qd_context* ctx);

/**
 * @brief Shift right logical ( a n -- a>>n )
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_shr(qd_context* ctx);

/** @} */ // end of Bitwise group

/**
 * @defgroup Comparison Comparison Operations
 * @brief Functions for comparison operations
 * @{
 */

/**
 * @brief Test equality ( a b -- bool )
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_eq(qd_context* ctx);

/**
 * @brief Test inequality ( a b -- bool )
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_neq(qd_context* ctx);

/**
 * @brief Test less than ( a b -- bool )
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_lt(qd_context* ctx);

/**
 * @brief Test greater than ( a b -- bool )
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_gt(qd_context* ctx);

/**
 * @brief Test less than or equal ( a b -- bool )
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_lte(qd_context* ctx);

/**
 * @brief Test greater than or equal ( a b -- bool )
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_gte(qd_context* ctx);

/**
 * @brief Test if value is within range ( val min max -- bool )
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_within(qd_context* ctx);

/** @} */ // end of Comparison group

/**
 * @defgroup TypeCast Type Casting Operations
 * @brief Functions for type conversion
 * @{
 */

/**
 * @brief Cast top element to integer
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_casti(qd_context* ctx);

/**
 * @brief Cast top element to float
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_castf(qd_context* ctx);

/**
 * @brief Cast top element to string
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_casts(qd_context* ctx);

/**
 * @brief Cast top of stack to pointer
 *
 * Stack effect: ( value -- ptr )
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_castp(qd_context* ctx);

/**
 * @brief Cast top element to d128
 *
 * An integer converts exactly; an f64 converts its binary value, correctly rounded to
 * 34 digits.
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_castd(qd_context* ctx);

/**
 * @brief Convert a function argument in place, for the casts a call implies
 *
 * The element `depth` places below the top -- 0 is the top -- becomes `type`: an i64 an
 * f64 or a d128, an f64 an i64 by truncation. Anything else is a type error.
 *
 * @param ctx Execution context
 * @param depth How far below the top the argument lies
 * @param type The qd_stack_type it becomes
 * @return Execution result (0 on success)
 */
int qd_cast_param(qd_context* ctx, int64_t depth, int64_t type);

/**
 * @brief Check an `any` argument against the parameter it is passed to
 *
 * The element `depth` places below the top must hold `type`, or an i64 where `type` is
 * f64 or d128, which it becomes. A pointer must be of the kind `expected` names, and a
 * struct of that struct type; a null passes, and so does a struct whose type is not known.
 * Anything else is a fatal type mismatch naming the parameter and the function.
 *
 * @param ctx Execution context
 * @param depth How far below the top the argument lies
 * @param type The qd_stack_type the parameter takes
 * @param expected For QD_STACK_TYPE_PTR, the type declared: `ptr`, `[]T`, `fn(...)` or a struct's
 * name; NULL for any pointer
 * @param param The parameter's number, from 1
 * @param func_name The function being called
 * @return Execution result (0 on success)
 */
int qd_check_param(
		qd_context* ctx, int64_t depth, int64_t type, const char* expected, int64_t param, const char* func_name);

/**
 * @brief Check a value popped for a store to a global against the global's type
 *
 * As qd_check_param, for a slot already off the stack: an i64 becomes an f64 or a d128, and
 * any other type than `type`, or another pointer than `expected`, is a fatal type mismatch,
 * which releases the value.
 *
 * @param ctx Execution context
 * @param slot The value to store
 * @param type The qd_stack_type the global holds
 * @param expected For QD_STACK_TYPE_PTR, the type declared, as for qd_check_param
 * @param store The store as the message names it, `-> name`
 */
void qd_check_global(qd_context* ctx, qd_stack_element_t* slot, int64_t type, const char* expected, const char* store);

/**
 * @brief Check a value of unknown type a function leaves against the result it declares
 *
 * As qd_check_param, when the function returns: an i64 becomes an f64 or a d128, and anything
 * else is a fatal type mismatch naming the result and the function.
 *
 * @param ctx Execution context
 * @param depth How far below the top the result lies
 * @param type The qd_stack_type declared
 * @param expected For QD_STACK_TYPE_PTR, the type declared, as for qd_check_param
 * @param result The result's number, from 1
 * @param func_name The function returning
 * @return Execution result (0 on success)
 */
int qd_check_result(
		qd_context* ctx, int64_t depth, int64_t type, const char* expected, int64_t result, const char* func_name);

/**
 * @brief Check that a value of unknown type can have a field read or written
 *
 * A number, a string, an array, a function value, a null or a struct of another type is fatal, and is
 * left on the stack. Raw memory, and a struct whose type is not known, is taken as the struct the
 * program says it is.
 *
 * @param ctx Execution context
 * @param depth How far below the top of the stack the value is
 * @param type Name of the struct type whose field it is
 * @param op The access as the message names it, `<<field` or `>>field`
 */
int qd_check_struct(qd_context* ctx, int64_t depth, const char* type, const char* op);

/**
 * @brief Check a value of unknown type before it is stored in a local that keeps its type
 *
 * The top of the stack must hold exactly `type`, and a pointer be what `expected` names.
 * Anything else is a fatal type mismatch naming the local.
 *
 * @param ctx Execution context
 * @param type The qd_stack_type the local has
 * @param expected For QD_STACK_TYPE_PTR, the type the local has, as for qd_check_param
 * @param name The local's name
 * @return Execution result (0 on success)
 */
int qd_check_local(qd_context* ctx, int64_t type, const char* expected, const char* name);

/** @} */ // end of TypeCast group

/**
 * @defgroup ErrorHandling Error Handling
 * @brief Functions for error management
 * @{
 */

/**
 * @brief Call a function pointer from the stack
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_call(qd_context* ctx);

/**
 * @brief Get the current error code
 *
 * @param ctx Execution context
 * @return Execution result (0 on success)
 */
int qd_err(qd_context* ctx);

/**
 * @brief Trigger a panic (error in fallible function)
 *
 * @param ctx Execution context
 * @return Execution result (non-zero indicating error)
 */
int qd_panic(qd_context* ctx);

/**
 * @brief Get the current error code from the context
 *
 * @param ctx Execution context
 * @return Error code (0 = no error)
 */
int64_t qd_error_code(const qd_context* ctx);

/**
 * @brief Get the current error message from the context
 *
 * @param ctx Execution context
 * @return Error message string, or NULL if no error
 *
 * @note The returned pointer is valid until the next error or qd_clear_error()
 */
const char* qd_error_message(const qd_context* ctx);

/**
 * @brief Clear the error state on the context
 *
 * Resets error_code to 0 and frees error_msg.
 *
 * @param ctx Execution context
 */
void qd_clear_error(qd_context* ctx);

/** @} */ // end of ErrorHandling group

/**
 * @defgroup StackValidation Stack Validation
 * @brief Functions for runtime stack validation
 * @{
 */

/**
 * @brief Check stack size and types
 *
 * Validates that the stack has at least 'count' elements and that
 * each element matches the expected type. This is used internally
 * for runtime type checking.
 *
 * @param ctx Execution context
 * @param count Number of elements to check
 * @param types Array of expected types (length must be >= count)
 * @param func_name Function name for error messages
 *
 * @note Pass QD_STACK_TYPE_PTR to skip type checking for a parameter
 * @note If validation fails, sets error state in context
 */
void qd_check_stack(qd_context* ctx, size_t count, const qd_stack_type* types, const char* func_name);

/** @} */ // end of StackValidation group

/**
 * @defgroup ContextManagement Context Management
 * @brief Functions for managing execution contexts
 * @{
 */

/**
 * @brief Create a new execution context
 *
 * Allocates and initializes a new execution context with the specified
 * stack size.
 *
 * @param stack_size Maximum number of elements the stack can hold
 * @return Pointer to the new context, or NULL on allocation failure
 *
 * @note The caller is responsible for freeing the context with qd_free_context()
 */
qd_context* qd_create_context(size_t stack_size);

/**
 * @brief Free an execution context
 *
 * Frees all resources associated with the context, including the stack.
 *
 * @param ctx Context to free (can be NULL)
 */
void qd_free_context(qd_context* ctx);

/**
 * @brief Clone an execution context (deep copy)
 *
 * Creates a deep copy of the source context, including the entire stack.
 * Provided for embedders that need an isolated execution context; the compiler
 * itself no longer emits calls to it.
 *
 * @param src Source context to clone
 * @return Pointer to the cloned context, or NULL on failure
 *
 * @note The caller is responsible for freeing the cloned context with qd_free_context()
 * @note The stack and all string values are deep copied
 * @note Command-line arguments (argc/argv) and the userdata pointer are shared
 * @note The program name and any pending error message/context are copied
 */
qd_context* qd_clone_context(const qd_context* src);

/**
 * @brief Set user-defined data pointer on context
 *
 * @param ctx Execution context
 * @param userdata Pointer to user data (embedder owns lifetime)
 */
void qd_set_userdata(qd_context* ctx, void* userdata);

/**
 * @brief Get user-defined data pointer from context
 *
 * @param ctx Execution context
 * @return User data pointer, or NULL if not set
 */
void* qd_get_userdata(qd_context* ctx);

/**
 * @brief Get the number of elements on the context's stack
 *
 * @param ctx Execution context
 * @return Number of elements currently on the stack
 */
size_t qd_context_stack_size(const qd_context* ctx);

/** @} */ // end of ContextManagement group

/**
 * @defgroup CallStack Call Stack Management
 * @brief Functions for call stack tracking (debugging/error reporting)
 * @{
 */

/**
 * @brief Push a function call onto the call stack
 *
 * Used for tracking function calls for error reporting and debugging.
 *
 * @param ctx Execution context
 * @param func_name Function name to push (must be a string literal or static string)
 * @param file Source file path (must be a string literal or static string)
 * @param line Line number in the source file
 *
 * @note The string pointers are stored directly; they must remain valid
 */
void qd_push_call(qd_context* ctx, const char* func_name, const char* file, size_t line);

/**
 * @brief Pop a function name from the call stack
 *
 * @param ctx Execution context
 */
/**
 * @brief Record that an assertion failed
 *
 * Assertions signal failure by returning a non-zero exec result, which only the caller that
 * emitted the call can see -- so a failure inside a helper printed its message and the test
 * still passed. This records it where depth does not matter. See qd_context::assertion_failures.
 */
void qd_assertion_failed(qd_context* ctx);

/** @brief Assertion failures recorded since the last reset */
int64_t qd_assertion_failures(const qd_context* ctx);

/** @brief Clear the assertion failure count, called when a test starts */
void qd_assertion_reset(qd_context* ctx);

void qd_pop_call(qd_context* ctx);

/**
 * @brief Print the current call stack trace
 *
 * Prints the call stack to stderr for debugging purposes.
 *
 * @param ctx Execution context
 */
void qd_print_stack_trace(qd_context* ctx);
void qd_install_crash_handler(void);

/**
 * @brief Register a user-defined function for coverage tracking.
 *
 * Called once per user function at the start of a coverage-instrumented
 * test runner, before any tests execute. The runtime keeps a list of
 * registered names; qd_coverage_mark marks one as called.
 *
 * @param name Function name (e.g. "module::func"). Must outlive the run.
 * @return Index of the registered function (use with qd_coverage_mark).
 */
int qd_coverage_register(const char* name);

/**
 * @brief Mark a registered function as called.
 *
 * Emitted at the start of each user function body in coverage mode.
 *
 * @param idx Index returned by qd_coverage_register.
 */
void qd_coverage_mark(int idx);

/**
 * @brief Print the coverage report (called/total + uncalled list).
 *
 * @param use_color Non-zero to use ANSI color codes in the report.
 */
void qd_coverage_report(int use_color);

/**
 * @brief Print a formatted error message for a failed function
 *
 * Prints "Fatal error: <callers> -> name failed: <error_msg> (code <error_code>)" to stderr.
 * If ctx->error_msg is empty, omits the ": <error_msg>" part, and if ctx->error_code is 0,
 * the code.
 *
 * @param ctx Execution context
 * @param func_name Name of the function that failed
 */
void qd_print_error_msg(qd_context* ctx, const char* func_name);

/**
 * @brief Print the data stack contents for debugging
 *
 * Prints all values currently on the data stack to stderr.
 *
 * Usage in GDB:
 *   call (void)qd_debug_print_stack(ctx)
 *
 * Note: The (void) cast is required because GDB cannot determine the
 * return type from the debug symbols.
 *
 * @param ctx Execution context
 */
void qd_debug_print_stack(qd_context* ctx);

/**
 * @brief Safely set error message on context
 *
 * Sets ctx->error_msg, freeing any previous message.
 * Handles strdup failure gracefully (error_msg will be NULL).
 *
 * @param ctx Execution context
 * @param msg Error message to set (will be copied)
 */
void qd_set_error_msg(qd_context* ctx, const char* msg);

/**
 * @brief Copy the error message on the context
 *
 * Called by generated code when a function first fails, so that what its defers do to the
 * error state cannot change the message it reports.
 *
 * @param ctx Execution context
 * @return The copy, which the caller owns and hands to qd_restore_error_msg(); NULL if there
 *         is no message or the allocation fails
 */
char* qd_copy_error_msg(const qd_context* ctx);

/**
 * @brief Put back an error message copied with qd_copy_error_msg()
 *
 * Frees the message on the context and replaces it.
 *
 * @param ctx Execution context
 * @param msg Message to restore; the context takes ownership of it. May be NULL
 */
void qd_restore_error_msg(qd_context* ctx, char* msg);

/** @} */ // end of CallStack group

/**
 * @defgroup FunctionValues Function values
 * @brief Closures and calling a function value from native code
 * @{
 */

/**
 * @brief Make a closure: a function value with an environment
 *
 * A function value is a counted struct { fn, env, captures }; the closure's function takes the
 * environment as its second argument. The result is held with one reference.
 */
void* qd_closure_new(void* fn, void* env, int64_t captures);

/**
 * @brief Call a function value, leaving its reference with the caller
 *
 * For native code that holds a function value it was given, a handler or a callback.
 */
int qd_call_value(qd_context* ctx, void* value);

/** @} */ // end of FunctionValues group

/**
 * @defgroup Version Version Information
 * @brief Functions for querying runtime version
 * @{
 */

/**
 * @brief Get the Quadrate version string
 *
 * @return Version string (e.g., "2.0.0-alpha")
 */
const char* qd_version(void);

/**
 * @brief Get the Quadrate API version number
 *
 * Encoded as: major * 10000 + minor * 100 + patch
 * For example, version 2.0.0 returns 20000.
 *
 * @return API version number
 */
int qd_version_api(void);

/** @} */ // end of Version group

/**
 * @defgroup RecoverableErrors Recoverable Errors
 * @brief Let a host survive a fatal runtime error instead of exiting
 *
 * Call setjmp() on qd_recovery_buf(), arm, run, disarm. A fatal error in between puts its
 * message on the context, sets the call stack back to its depth at qd_recovery_arm(), and
 * longjmps.
 *
 * The longjmp skips the rest of every function it leaves, which for compiled Quadrate code
 * means that:
 * - what those functions hold in locals (strings, arrays, structs, function values) is
 *   leaked, at each recovery;
 * - their `defer` blocks do not run, so a file stays open and a mutex stays locked.
 *
 * Values on the data stack are not lost; qd_stack_truncate() drops them. So recovery suits
 * reporting an error and carrying on now and then, not a failure expected often: check for
 * that in the Quadrate code, or return it as an error. Code run by qd_interp_eval() keeps
 * its locals in the interpreter, which releases them; compiled code it calls leaks as above.
 * @{
 */

#if __STDC_HOSTED__
/** @brief The context's recovery jump buffer, for setjmp() */
jmp_buf* qd_recovery_buf(qd_context* ctx);
#endif

/** @brief Arm recovery: a fatal runtime error longjmps to qd_recovery_buf() instead of exiting.
 *  The context stays usable, but the stack may have changed: qd_div pops before testing for zero.
 *  Compiled functions left this way leak their locals and skip their defers; see the group. */
void qd_recovery_arm(qd_context* ctx);

/** @brief Disarm recovery; unwinding disarms automatically */
void qd_recovery_disarm(qd_context* ctx);

/** @} */ // end of RecoverableErrors group

/**
 * @brief Raise a fatal runtime error
 *
 * Longjmps to the recovery buffer when recovery is armed, and otherwise reports
 * and exits as before. Stdlib modules use this so an embedder that has armed
 * recovery survives their errors too.
 */
#if defined(__cplusplus)
[[noreturn]]
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Noreturn
#endif
void qd_fatal_raise(qd_context* ctx, const char* op, const char* fmt, ...)
#ifdef __GNUC__
		__attribute__((format(printf, 3, 4)))
#endif
		;

/**
 * @brief Pop an argument of a native word, or raise
 *
 * For the stdlib and FFI words: each pops the top of the stack as the type it names, and
 * raises through qd_fatal_raise, naming `op` (`"math::sqrt"`), when the stack is empty or
 * holds another type. The compiler checks the types of every call it can see; these catch
 * the rest, such as a value that came through an `any`.
 *
 * qd_arg_f and qd_arg_d also take an i64, which widens exactly as it does in arithmetic.
 * qd_arg_s hands the caller the stack's reference to the string, to release.
 */
int64_t qd_arg_i(qd_context* ctx, const char* op);
double qd_arg_f(qd_context* ctx, const char* op);
qd_d128_t qd_arg_d(qd_context* ctx, const char* op);
void* qd_arg_p(qd_context* ctx, const char* op);
qd_string_t* qd_arg_s(qd_context* ctx, const char* op);

/**
 * @brief Pop every argument of a native word, or raise
 *
 * `sig` spells the inputs in the order they are written, deepest first, one letter each:
 * `i` i64, `f` f64, `d` d128, `s` str, `p` ptr, and `v` a value of any type. Each letter
 * takes a pointer to receive the value, in the same order: int64_t*, double*, qd_d128_t*,
 * qd_string_t**, void**, and for `v` a qd_stack_element_t*, whose reference, if it holds
 * one, is the caller's to release.
 *
 * The whole signature is checked before anything is popped, so a raise leaves the stack as
 * it was and nothing has been taken that would need releasing. Popping one argument at a
 * time with qd_arg_* cannot promise that once one of them is a string. Types follow qd_arg_*:
 * `f` and `d` also take an i64, and each string comes with the stack's reference, to release.
 *
 *     qd_string_t* s; int64_t start, length;
 *     qd_args(ctx, "strings::substring", "sii", &s, &start, &length);
 */
void qd_args(qd_context* ctx, const char* op, const char* sig, ...);

/**
 * @brief Fail a fallible native word: the one way out of a `!` word on error
 *
 * Sets `ctx->error_code` to `code` and the error message from `fmt`, pushes `code` as the
 * word's status, and returns `code`. Both halves are needed: the generated code reads the
 * failure from `error_code`, not from the return value, and drops the status the word
 * pushed. A word that returned a code without setting it read as a success; one that set
 * it without pushing a status lost one of the caller's values instead. `code` must not be 0.
 *
 *     if (!f) {
 *         return qd_fail(ctx, IO_ERR_NOT_FOUND, "io::open: %s", strerror(errno));
 *     }
 */
int qd_fail(qd_context* ctx, int code, const char* fmt, ...)
#ifdef __GNUC__
		__attribute__((format(printf, 3, 4)))
#endif
		;

/** @brief A stack type's name as the language spells it: i64, f64, d128, str, ptr */
const char* qd_type_name(qd_stack_type type);

/** @brief Longjmp to the recovery buffer if recovery is armed, otherwise return.
 *  @param op Operation name prefixed to the message, or NULL
 *  @param detail Error detail, or NULL to use the context's error message */
void qd_fatal_recover(qd_context* ctx, const char* op, const char* detail);

/** @brief Whether recovery is armed on this context */
bool qd_recovery_armed(const qd_context* ctx);

/** @brief Native function callable from Quadrate */
typedef int (*qd_native_callback)(qd_context* ctx, void* userdata);

/** @brief Make a C function callable by name. Registering a name twice replaces it.
 *  @param signature Stack effect, e.g. "(a:i64 -- r:i64)"; its inputs are counted for
 *                   the caller's arity check. NULL disables that check. */
bool qd_native_register(
		qd_context* ctx, const char* name, const char* signature, qd_native_callback fn, void* userdata);

/** @brief Look up a registered function. Any out parameter may be NULL. */
bool qd_native_lookup(const qd_context* ctx, const char* name, qd_native_callback* fn, void** userdata, size_t* arity);

/** @brief Number of registered functions */
size_t qd_native_count(const qd_context* ctx);

/** @brief Callback receiving one registered native's name; false stops the walk */
typedef bool (*qd_native_visitor)(const char* name, void* userdata);

/** @brief Visit every registered native, unordered; false if stopped early */
bool qd_native_visit(const qd_context* ctx, qd_native_visitor visit, void* userdata);

/** @brief Forget every registration; called by qd_free_context() */
void qd_native_clear(qd_context* ctx);

#ifdef __cplusplus
}
#endif

#endif // QD_QUADRATE_RUNTIME_RUNTIME_H
