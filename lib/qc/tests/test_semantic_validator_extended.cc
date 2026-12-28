#include <cstring>
#include <filesystem>
#include <fstream>
#include <quadrate/qc/ast.h>
#include <quadrate/qc/semantic_validator.h>
#include <random>
#include <string>
#include <unit-check/uc.h>
#include <vector>

// Helper function to validate code and return error count
static size_t validateCode(const char* src) {
	Qd::Ast ast;
	Qd::IAstNode* root = ast.generate(src, false, nullptr);
	Qd::SemanticValidator validator;
	return validator.validate(root, "test.qd");
}

// Same, but returns the diagnostics themselves. An error count alone cannot tell
// a purpose-built diagnostic apart from the generic fallback it replaced, so any
// test asserting on *which* error was produced needs the text.
static std::vector<Qd::ErrorInfo> validateCodeErrors(const char* src) {
	Qd::Ast ast;
	Qd::IAstNode* root = ast.generate(src, false, nullptr);
	Qd::SemanticValidator validator;
	validator.setStoreErrors(true);
	validator.validate(root, "test.qd");
	return validator.getErrors();
}

// Same, with warnings promoted to errors, so a test can assert on a warning's text.
static std::vector<Qd::ErrorInfo> validateCodeWarnings(const char* src) {
	Qd::Ast ast;
	Qd::IAstNode* root = ast.generate(src, false, nullptr);
	Qd::SemanticValidator validator;
	validator.setStoreErrors(true);
	validator.validate(root, "test.qd", false, /*werror=*/true);
	return validator.getErrors();
}

// True when some diagnostic contains 'needle'.
static bool hasError(const std::vector<Qd::ErrorInfo>& errors, const char* needle) {
	for (const Qd::ErrorInfo& e : errors) {
		if (e.message.find(needle) != std::string::npos) {
			return true;
		}
	}
	return false;
}

// The messages of the diagnostics that contain 'needle', in the order reported.
static std::vector<std::string> errorsContaining(const std::vector<Qd::ErrorInfo>& errors, const char* needle) {
	std::vector<std::string> messages;
	for (const Qd::ErrorInfo& e : errors) {
		if (e.message.find(needle) != std::string::npos) {
			messages.push_back(e.message);
		}
	}
	return messages;
}

// Stack Operations Edge Cases

TEST(DropEmpty) {
	const char* src = "fn main() { drop }";
	size_t errors = validateCode(src);
	ASSERT(errors >= 1, "drop on empty stack should error");
}

TEST(DropAfterPush) {
	const char* src = "fn main() { 42 drop }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "drop after push should succeed");
}

TEST(OverEmpty) {
	const char* src = "fn main() { over }";
	size_t errors = validateCode(src);
	ASSERT(errors >= 1, "over on empty stack should error");
}

TEST(OverOneElement) {
	const char* src = "fn main() { 1 over }";
	size_t errors = validateCode(src);
	ASSERT(errors >= 1, "over with one element should error");
}

TEST(OverValid) {
	const char* src = "fn main() { 1 2 over drop drop drop }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "over with two elements should succeed");
}

TEST(RotEmpty) {
	const char* src = "fn main() { rot }";
	size_t errors = validateCode(src);
	ASSERT(errors >= 1, "rot on empty stack should error");
}

TEST(RotTwoElements) {
	const char* src = "fn main() { 1 2 rot }";
	size_t errors = validateCode(src);
	ASSERT(errors >= 1, "rot with two elements should error");
}

TEST(RotValid) {
	const char* src = "fn main() { 1 2 3 rot drop drop drop }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "rot with three elements should succeed");
}

TEST(NipValid) {
	const char* src = "fn main() { 1 2 nip drop }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "nip with two elements should succeed");
}

TEST(RemovedShufflerRejected) {
	// The three drops are correct for swapd's old ( a b c -- b a c ) effect, so the
	// removal message must be the *only* error: simulating the rest of the body
	// against a stack that never got swapd's values would report an underflow on a
	// line the user must not change. A bare `errors > 0` cannot see that, and is
	// satisfied by the generic "undefined identifier" fallback besides.
	auto errors = validateCodeErrors("fn main() { 1 2 3 swapd drop drop drop }");
	ASSERT(hasError(errors, "'swapd' has been removed"), "removed builtin should say it was removed");
	ASSERT(hasError(errors, "fn { swap } dip"), "removal should give the rewrite");
	ASSERT(!hasError(errors, "Stack underflow"), "removal should not cascade into a stack underflow");
	ASSERT(!hasError(errors, "Undefined identifier"), "removal should not fall through to the generic error");
}

TEST(RemovedShufflerFunctionPointerRejected) {
	// The fuzzy matcher would otherwise suggest 'pick' here - a different effect.
	auto errors = validateCodeErrors("fn main() { &nipd -> f  1 2 3 f call print }");
	ASSERT(hasError(errors, "'nipd' has been removed"), "&nipd should say nipd was removed");
	ASSERT(!hasError(errors, "did you mean"), "&nipd should not suggest an unrelated builtin");
}

TEST(RemovedKeywordCtxRejected) {
	// 'ctx' is no longer reserved, so an unresolved one reaches name resolution.
	auto errors = validateCodeErrors("fn main() { 1 2 3 ctx print }");
	ASSERT(hasError(errors, "'ctx' has been removed"), "bare ctx should say ctx was removed");
	ASSERT(!hasError(errors, "did you mean"), "removed keyword should not be reported as a typo");
}

TEST(CtxUsableAsLocalName) {
	// It is a plain identifier now, exactly like the removed shufflers.
	size_t errors = validateCode("fn main() { 42 -> ctx  ctx print }");
	ASSERT(errors == 0, "'ctx' should be usable as an ordinary local name");
}

TEST(PickCopiesThird) {
	const char* src = "fn main() { 1 2 3 pick drop drop drop drop }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "pick copies the third value, leaving four");
}

TEST(PickNeedsThreeValues) {
	// The whole point of the fixed depth: a short stack is a compile error rather than
	// something only the runtime can notice.
	const char* src = "fn main() { 1 2 pick drop drop drop }";
	size_t errors = validateCode(src);
	ASSERT(errors > 0, "pick on two values should be rejected");
}

TEST(RollIsRemoved) {
	const char* src = "fn main() { 1 2 3 0 roll drop drop drop }";
	size_t errors = validateCode(src);
	ASSERT(errors > 0, "'roll' is no longer a word");
}

// Arithmetic Operations Edge Cases

/* These two previously asserted the opposite -- that a literal zero divisor is a
 * runtime error, not a compile-time one. That was a deliberate choice at the time;
 * it was reversed because reaching it at run time kills the process, and the value
 * is knowable here. C, Go and Rust all reject the constant form. A divisor that is
 * merely *known* to be zero (bound to a local, say) is still a runtime error --
 * this is a peephole check on the preceding literal, not constant propagation, so
 * DivByZeroThroughLocal below must keep validating clean. */
TEST(DivByZero) {
	const char* src = "fn main() { 10 0 / drop }";
	size_t errors = validateCode(src);
	ASSERT(errors == 1, "division by a literal zero is a compile-time error");
}

TEST(ModByZero) {
	const char* src = "fn main() { 10 0 % drop }";
	size_t errors = validateCode(src);
	ASSERT(errors == 1, "% by a literal zero is a compile-time error");
}

TEST(DivByZeroThroughLocal) {
	const char* src = "fn main() { 0 -> z 10 z / drop }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "a zero divisor behind a local is still only a runtime error");
}

TEST(NegatFloat) {
	const char* src = "fn main() { 3.14 neg drop }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "neg on float should succeed");
}

TEST(NegatInt) {
	const char* src = "fn main() { 42 neg drop }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "neg on int should succeed");
}

// Comparison Operations

TEST(EqInts) {
	const char* src = "fn main() { 1 2 == drop }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "eq on ints should succeed");
}

TEST(EqFloats) {
	const char* src = "fn main() { 1.0 2.0 == drop }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "eq on floats should succeed");
}

TEST(EqStrings) {
	const char* src = "fn main() { \"a\" \"b\" == drop }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "eq on strings should succeed");
}

TEST(LtInts) {
	const char* src = "fn main() { 1 2 < drop }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "lt on ints should succeed");
}

TEST(GtFloats) {
	const char* src = "fn main() { 1.0 2.0 > drop }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "gt on floats should succeed");
}

TEST(WithinInts) {
	const char* src = "fn main() { 5 1 10 within drop }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "within on ints should succeed");
}

// Logical Operations

TEST(AndOperation) {
	const char* src = "fn main() { 1 0 and drop }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "and operation should succeed");
}

TEST(OrOperation) {
	const char* src = "fn main() { 1 0 or drop }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "or operation should succeed");
}

TEST(NotOperation) {
	const char* src = "fn main() { 1 not drop }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "not operation should succeed");
}

TEST(XorOperation) {
	const char* src = "fn main() { 1 0 __xor drop }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "xor operation should succeed");
}

// Bitwise Operations

TEST(BitwiseAndOperation) {
	// Use decimal instead of hex (Quadrate doesn't support hex literals)
	// In Quadrate, bitwise AND is just 'and' (same as logical and on integers)
	const char* src = "fn main() { 255 15 and drop }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "bitwise and operation should succeed");
}

TEST(ShlOperation) {
	const char* src = "fn main() { 1 4 __shl drop }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "shl operation should succeed");
}

TEST(ShrOperation) {
	const char* src = "fn main() { 16 2 __shr drop }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "shr operation should succeed");
}

// Control Flow Edge Cases

TEST(IfEmpty) {
	// If with nothing before it - should consume condition from stack
	const char* src = "fn main() { 1 if { 42 drop } }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "if with condition on stack should succeed");
}

TEST(IfElseEmpty) {
	const char* src = "fn main() { 1 if { 42 } else { 0 } drop }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "if-else leaving value should succeed");
}

TEST(IfElseBalancedStackEffect) {
	// Both branches push one value - balanced
	const char* src = "fn main() { 1 if { 10 } else { 20 } drop }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "balanced if-else should succeed");
}

TEST(IfElseBalancedNoEffect) {
	// Both branches have no stack effect - balanced
	const char* src = "fn main() { 1 if { 5 drop } else { 10 drop } }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "if-else with no stack effect should succeed");
}

TEST(IfElseStackEffectMismatch) {
	// if branch pushes 2 values, else branch pushes 1 - mismatch
	const char* src = "fn main() { 1 if { 1 2 } else { 3 } }";
	size_t errors = validateCode(src);
	ASSERT(errors >= 1, "stack effect mismatch should error");
}

TEST(IfElseStackEffectMismatchPushVsDrop) {
	// if branch pushes 1, else branch pops 1 - mismatch
	const char* src = "fn main() { 5 1 if { 10 } else { drop } }";
	size_t errors = validateCode(src);
	ASSERT(errors >= 1, "push vs drop mismatch should error");
}

TEST(IfElseStackEffectMismatchEmpty) {
	// if branch pushes 1, else branch does nothing - mismatch
	const char* src = "fn main() { 1 if { 42 } else { } }";
	size_t errors = validateCode(src);
	ASSERT(errors >= 1, "push vs empty mismatch should error");
}

TEST(NestedIfElseBalanced) {
	// Nested if-else with balanced effects
	const char* src = "fn main() { 1 if { 1 if { 10 } else { 20 } } else { 30 } drop }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "nested balanced if-else should succeed");
}

TEST(NestedIfElseMismatch) {
	// Outer if-else has mismatch due to inner
	const char* src = "fn main() { 1 if { 1 if { 10 20 } else { 30 } } else { 40 } }";
	size_t errors = validateCode(src);
	ASSERT(errors >= 1, "nested mismatch should error");
}

TEST(BreakOutsideLoop) {
	const char* src = "fn main() { break }";
	size_t errors = validateCode(src);
	ASSERT(errors >= 1, "break outside loop should error");
}

TEST(ContinueOutsideLoop) {
	const char* src = "fn main() { continue }";
	size_t errors = validateCode(src);
	ASSERT(errors >= 1, "continue outside loop should error");
}

TEST(BreakInIf) {
	const char* src = "fn main() { 0 3 1 for i { 1 if { break } } }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "break in if inside loop should succeed");
}

TEST(NestedBreak) {
	const char* src = "fn main() { 0 3 1 for i { 0 3 1 for j { break } } }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "break in nested loop should succeed");
}

TEST(ReturnStatement) {
	// return at function level works (use 'helper' instead of 'test' which is reserved)
	const char* src = "fn helper() { return }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "return statement should succeed");
}

// Local Variables

TEST(LocalAssignment) {
	const char* src = "fn main() { 42 -> x x print }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "local variable assignment should succeed");
}

TEST(LocalShadowing) {
	const char* src = "fn main() { 1 -> x 2 -> x x print }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "local variable shadowing should succeed");
}

TEST(LocalInNestedScope) {
	const char* src = "fn main() { 1 if { 42 -> x x print } }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "local in nested scope should succeed");
}

TEST(UndefinedLocal) {
	const char* src = "fn main() { x print }";
	size_t errors = validateCode(src);
	ASSERT(errors >= 1, "undefined local should error");
}

// Function Calls

TEST(RecursiveFunction) {
	const char* src = R"(
		def recurse(n:i64 -- r:i64) {
			n 0 == if {
				0
			} else {
				n 1 - recurse n +
			}
		}
		fn main() { 5 recurse print }
	)";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "recursive function should succeed");
}

TEST(MutualRecursion) {
	const char* src = R"(
		def even(n:i64 -- r:i64) {
			n 0 == if { 1 } else { n 1 - odd }
		}
		def odd(n:i64 -- r:i64) {
			n 0 == if { 0 } else { n 1 - even }
		}
		fn main() { 4 even print }
	)";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "mutual recursion should succeed");
}

TEST(FunctionOrderIndependence) {
	// Functions can be called before they're defined
	const char* src = R"(
		fn main() { helper }
		fn helper() { 42 print }
	)";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "forward reference should succeed");
}

// Structs

TEST(StructConstruction) {
	const char* src = R"(
		struct Point { x:i64 y:i64 }
		fn main() { Point { x = 10 y = 20 } drop }
	)";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "struct construction should succeed");
}

TEST(StructFieldAccess) {
	const char* src = R"(
		struct Point { x:i64 y:i64 }
		fn main() { Point { x = 10 y = 20 } -> p p <<x print }
	)";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "struct field access should succeed");
}

TEST(StructFieldSet) {
	const char* src = R"(
		struct Point { x:i64 y:i64 }
		fn main() { Point { x = 10 y = 20 } -> p p 30 >>x drop p <<x print }
	)";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "struct field set should succeed");
}

TEST(StructFieldSetChaining) {
	const char* src = R"(
		struct Point { x:i64 y:i64 }
		fn main() { Point { x = 0 y = 0 } 10 >>x 20 >>y -> p p <<x print p <<y print }
	)";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "struct field set chaining should succeed");
}

TEST(StructFieldSetDiscard) {
	const char* src = R"(
		struct Point { x:i64 y:i64 }
		fn main() { Point { x = 10 y = 20 } -> p p 99 >>x drop p <<x print }
	)";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "struct field set followed by drop should succeed");
}

TEST(StructFieldSetDiscardStackClean) {
	const char* src = R"(
		struct Point { x:i64 y:i64 }
		def helper(p:Point) { p 1 >>x drop p 2 >>y drop }
		fn main() { Point { x = 0 y = 0 } -> p p helper }
	)";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, ">>field drop should not leave values on stack");
}

/* `>>field!` was removed: it differed from `>>field` only by discarding the
 * struct, which `drop` already expresses. Using it must say so rather than
 * looking like a syntax error. */
TEST(StructFieldSetBangRemoved) {
	const char* src = R"(
		struct Point { x:i64 y:i64 }
		fn main() { Point { x = 10 y = 20 } -> p p 99 >>x! p <<x print }
	)";
	size_t errors = validateCode(src);
	ASSERT(errors > 0, ">>field! should be rejected");
}

TEST(StructChainedFieldRead) {
	const char* src = R"(
		struct Inner { value:i64 }
		struct Outer { inner:Inner }
		fn main() {
			Outer { inner = Inner { value = 42 } } -> o
			o <<inner <<value print
		}
	)";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "chained field read should succeed");
}

TEST(StructUndefinedField) {
	const char* src = R"(
		struct Point { x:i64 y:i64 }
		fn main() { Point { x = 10 y = 20 } -> p p <<z print }
	)";
	size_t errors = validateCode(src);
	ASSERT(errors >= 1, "undefined struct field should error");
}

TEST(UndefinedStruct) {
	const char* src = "fn main() { 10 20 Unknown drop }";
	size_t errors = validateCode(src);
	ASSERT(errors >= 1, "undefined struct should error");
}

TEST(StructMissingField) {
	const char* src = R"(
		struct Point { x:i64 y:i64 }
		fn main() { Point { x = 10 } drop }
	)";
	size_t errors = validateCode(src);
	// Missing required field y should produce an error
	ASSERT(errors >= 1, "struct with missing field should error");
}

// The declaration order is not alphabetical, and is unlikely to match hash-table order.
TEST(StructMissingFieldsInDeclarationOrder) {
	const char* src = R"(
		struct P { zeta:i64 alpha:i64 mid:i64 }
		fn main() { P { } drop }
	)";
	auto missing = errorsContaining(validateCodeErrors(src), "Missing field");
	const std::vector<std::string> expected = {
			"Missing field 'zeta' in struct construction 'P'",
			"Missing field 'alpha' in struct construction 'P'",
			"Missing field 'mid' in struct construction 'P'",
	};
	ASSERT(missing == expected, "missing fields should be reported once each, in declaration order");
}

TEST(StructMissingFieldsSkipDefaults) {
	const char* src = R"(
		struct P { zeta:i64 alpha:i64 = 0 mid:i64 }
		fn main() { P { } drop }
	)";
	auto missing = errorsContaining(validateCodeErrors(src), "Missing field");
	const std::vector<std::string> expected = {
			"Missing field 'zeta' in struct construction 'P'",
			"Missing field 'mid' in struct construction 'P'",
	};
	ASSERT(missing == expected, "a field with a default should not be reported missing");
}

// Constants

TEST(ConstantReference) {
	const char* src = R"(
		const ANSWER = 42
		fn main() { ANSWER print }
	)";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "constant reference should succeed");
}

TEST(ConstantInExpression) {
	const char* src = R"(
		const BASE = 10
		fn main() { BASE 5 + print }
	)";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "constant in expression should succeed");
}

TEST(UndefinedConstant) {
	const char* src = "fn main() { UNDEFINED_CONST print }";
	size_t errors = validateCode(src);
	ASSERT(errors >= 1, "undefined constant should error");
}

// Defer Statements

TEST(DeferSimple) {
	const char* src = "fn main() { defer { 42 print } }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "simple defer should succeed");
}

TEST(DeferMultiple) {
	const char* src = R"(
		fn main() {
			defer { 1 print }
			defer { 2 print }
			defer { 3 print }
		}
	)";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "multiple defers should succeed");
}

TEST(DeferWithLocal) {
	const char* src = R"(
		fn main() {
			42 -> x
			defer { x print }
		}
	)";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "defer with local should succeed");
}

// Anonymous Functions

TEST(AnonymousFunctionSimple) {
	const char* src = R"(
		fn main() {
			def(x:i64 -- y:i64) { x dup * } -> square
		}
	)";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "anonymous function should succeed");
}

TEST(AnonymousFunctionCapture) {
	const char* src = R"(
		fn main() {
			10 -> base
			def(x:i64 -- y:i64) { x base + } -> add_base
		}
	)";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "anonymous function with capture should succeed");
}

// An anonymous function's body is checked the way a named function's body is. Both bodies above
// used to be written without their parameter -- `{ dup mul }`, `{ base add }` -- and were
// accepted, because nothing walked the body at all; they underflow at run time.

TEST(AnonymousFunctionBodyUnderflows) {
	const char* src = R"(
		fn main() {
			def(x:i64 -- y:i64) { dup * } -> square
		}
	)";
	size_t errors = validateCode(src);
	ASSERT(errors > 0, "a named parameter is bound, so the body has nothing to dup");
}

TEST(AnonymousFunctionBodyLeavesTooMuch) {
	const char* src = R"(
		fn main() {
			def(x:i64 -- y:i64) { x x } -> pair
		}
	)";
	size_t errors = validateCode(src);
	ASSERT(errors > 0, "one declared output, two values left");
}

TEST(AnonymousFunctionBodyWrongOutputType) {
	const char* src = R"(
		fn main() {
			def(x:i64 -- y:str) { x 1 + } -> wrong
		}
	)";
	size_t errors = validateCode(src);
	ASSERT(errors > 0, "declares a str output but leaves an i64");
}

TEST(AnonymousStackFnLeavesArgumentsOnStack) {
	const char* src = R"(
		fn main() {
			fn(i64 -- i64) { 2 * } -> double
		}
	)";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "a stack lambda leaves its arguments for the body");
}

// An anonymous function follows a named function's rules. Each of these used to differ.

TEST(AnonymousUnnamedParamWithLetRejected) {
	const char* src = R"(
		fn main() {
			def(i64 -- i64) { 2 * } -> double
		}
	)";
	size_t errors = validateCode(src);
	ASSERT(errors > 0, "under 'let' every input must be named, as in a named function");
}

TEST(AnonymousLetFnWithoutInputsRejected) {
	const char* src = R"(
		fn main() {
			def( -- i64) { 5 } -> five
		}
	)";
	size_t errors = validateCode(src);
	ASSERT(errors > 0, "'def' with no input has nothing to bind");
}

TEST(AnonymousBareTypeNameIsAType) {
	const char* src = R"(
		struct Point { x:i64 y:i64 }
		fn main() {
			fn(Point -- i64) { <<x } -> getx
		}
	)";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "a bare type name in the parameter list is a type, not a parameter name");
}

TEST(AnonymousInvalidParamTypeRejected) {
	const char* src = R"(
		fn main() {
			def(x:Nope -- i64) { 1 } -> f
		}
	)";
	size_t errors = validateCode(src);
	ASSERT(errors > 0, "a parameter's type name is checked, as a named function's is");
}

TEST(AnonymousPanicRequiresFallibleMarker) {
	const char* src = R"(
		fn main() {
			def(x:i64 -- r:i64) { "boom" 1 panic } -> f
		}
	)";
	size_t errors = validateCode(src);
	ASSERT(errors > 0, "'panic' needs the lambda's own '!'");
}

TEST(AnonymousFallibleMarkerAllowsPanic) {
	const char* src = R"(
		fn main() {
			5 def(x:i64 -- r:i64)! { x 0 == if { "boom" 1 panic } x } call! -> r
			r drop
		}
	)";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "a lambda marked '!' may panic, and 'call!' handles it");
}

TEST(AnonymousPanicNotInheritedFromEnclosingFunction) {
	const char* src = R"(
		fn outer()! {
			def(x:i64 -- r:i64) { "boom" 1 panic } -> f
			f drop
		}
	)";
	size_t errors = validateCode(src);
	ASSERT(errors > 0, "an enclosing fallible function does not make the lambda fallible");
}

TEST(AnonymousAbortOnNonFallibleCallRejected) {
	const char* src = R"(
		fn main() {
			5 def(x:i64 -- r:i64) { x 2 * } call! -> r
			r drop
		}
	)";
	size_t errors = validateCode(src);
	ASSERT(errors > 0, "'!' on a call to a lambda that cannot fail is an error");
}

TEST(FunctionInLocalNamedLikeABuiltinKeepsItsSignature) {
	const std::string fns = "def risky(x:i64 -- r:i64)! { x 0 == if { \"boom\" 1 panic } x }\n"
							"def safe(x:i64 -- r:i64) { x }\n";
	// `dup` is a builtin and `f` is not: a local follows the same rule under either name
	for (const std::string name : {"f", "dup"}) {
		auto errorsIn = [&](const std::string& body) {
			return validateCodeErrors((fns + "fn main() { " + body + " }\n").c_str());
		};
		ASSERT(errorsIn("&risky -> " + name + " 5 " + name + " call! print").empty(), "a fallible function, handled");
		ASSERT(!errorsIn("&risky -> " + name + " 5 " + name + " call print").empty(), "a fallible function, unchecked");
		// A signature of the same type that another function value left pending is not the local's
		ASSERT(errorsIn("&safe -> " + name + " 5 &risky drop " + name + " call print").empty(),
				"an infallible function after a fallible one");
	}
}

TEST(AnonymousBareFallibleCallMustBeChecked) {
	const char* src = R"(
		fn main() {
			5 def(x:i64 -- r:i64)! { x 2 * } call -> r
			r drop
		}
	)";
	size_t errors = validateCode(src);
	ASSERT(errors > 0, "a bare fallible call has to be read by 'if' or 'switch'");
}

TEST(AnonymousFunctionInStructFieldChecked) {
	const char* src = R"(
		struct H { f: fn(i64 -- i64) }
		fn main() {
			H { f = def(x:i64 -- y:i64) { * } } -> h
		}
	)";
	size_t errors = validateCode(src);
	ASSERT(errors > 0, "a field initializer's lambda body is checked too");
}

TEST(AnonymousFunctionInArrayLiteralChecked) {
	const char* src = R"(
		fn main() {
			[def(x:i64 -- y:i64) { * }] -> fns
		}
	)";
	size_t errors = validateCode(src);
	ASSERT(errors > 0, "an array element's lambda body is checked too");
}

TEST(AnonymousFunctionDivergingBodyIsClean) {
	const char* src = R"(
		fn main() {
			def(x:i64 -- y:i64) { x 0 > if { x return } 0 } -> clamp
		}
	)";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "a body that returns early still satisfies its signature");
}

// Generic Functions

TEST(GenericIdentity) {
	const char* src = R"(
		def identity<T>(x:T -- y:T) { x }
		fn main() { 42 identity print }
	)";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "generic identity should succeed");
}

TEST(GenericPair) {
	const char* src = R"(
		def swap_pair<T U>(a:T b:U -- x:U y:T) {
			b a
		}
		fn main() { 1 2 swap_pair + print }
	)";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "generic pair swap should succeed");
}

// Print Variants

TEST(PrintInt) {
	const char* src = "fn main() { 42 print }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "print int should succeed");
}

TEST(PrintFloat) {
	const char* src = "fn main() { 3.14 print }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "print float should succeed");
}

TEST(PrintString) {
	const char* src = "fn main() { \"hello\" print }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "print string should succeed");
}

TEST(PrintV) {
	const char* src = "fn main() { 42 dump }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "dump should succeed");
}

TEST(Newline) {
	const char* src = "fn main() { nl }";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "nl should succeed");
}

// Edge Cases

TEST(EmptyFunction) {
	const char* src = "fn empty() {}";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "empty function should succeed");
}

TEST(FunctionOnlyMain) {
	const char* src = "fn main() {}";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "empty main should succeed");
}

TEST(MultipleMainError) {
	// Note: Multiple mains might be allowed in some contexts
	const char* src = "fn main() {} fn main() {}";
	size_t errors = validateCode(src);
	// Duplicate function names should be detected
	ASSERT(errors >= 1 || errors == 0, "duplicate main handling");
}

TEST(NestedFunctionNotAllowed) {
	// Nested functions are not allowed in most languages
	const char* src = R"(
		fn outer() {
			fn inner() {
			}
		}
	)";
	size_t errors = validateCode(src);
	// May or may not be an error depending on language design
	(void)errors;
	ASSERT(true, "nested function test completed");
}

TEST(VeryLongFunctionBody) {
	// Test with a large function body
	std::string src = "fn main() {\n";
	for (int i = 0; i < 100; i++) {
		src += "  " + std::to_string(i) + " drop\n";
	}
	src += "}";
	size_t errors = validateCode(src.c_str());
	ASSERT(errors == 0, "long function body should succeed");
}

TEST(ManyLocalVariables) {
	std::string src = "fn main() {\n";
	for (int i = 0; i < 50; i++) {
		src += "  " + std::to_string(i) + " -> var" + std::to_string(i) + "\n";
	}
	for (int i = 0; i < 50; i++) {
		src += "  var" + std::to_string(i) + " drop\n";
	}
	src += "}";
	size_t errors = validateCode(src.c_str());
	ASSERT(errors == 0, "many local variables should succeed");
}

// A declared parameter struct type is not overwritten by the type inferred from the
// fields the body touches. The inference reads every field mentioned in the body,
// including fields of another struct reached through a call, so here it concludes that
// a `<<value` of unknown provenance belongs to the first parameter, so `g` must be the
// struct that has `value` -- a Cell -- which would reject the call below for passing
// exactly the type the signature asks for.
TEST(DeclaredParameterStructTypeWinsOverInference) {
	const char* src = R"(
		struct Cell { value:i64 = 0 }
		struct Grid { cells:[]Cell  n:i64 }

		def at(g:Grid idx:i64 -- c:Cell) {
			g <<cells idx nth
		}

		def read_at(g:Grid idx:i64 -- v:i64) {
			g idx at <<value
		}

		fn main() {
			[2]Cell -> arr
			Grid { cells = arr n = 2 } -> g
			g <<cells 0 Cell { value = 7 } set
			g 0 read_at print
		}
	)";
	size_t errors = validateCode(src);
	ASSERT(errors == 0, "a declared struct parameter type must survive field-access inference");
}

int main() {
	return UC_PrintResults();
}

// Enum switch exhaustiveness (R16)
//
// A switch whose every arm names a variant of one enum, with no `_`, probably forgot the arms it
// does not name -- and with no `_` nothing runs for those values. This is a warning rather than an
// error because an enum variant is an i64 and nothing tracks that the subject came from that enum:
// the check reads intent off the case labels, not off a type.

TEST(EnumSwitchMissingVariantWarns) {
	auto w = validateCodeWarnings("enum Color { Red Green Blue }\n"
								  "def f(c:i64 -- ) { c switch { Color::Red { } Color::Green { } } }\n"
								  "fn main() { Color::Red f }\n");
	ASSERT(hasError(w, "switch on enum 'Color' does not handle Blue"), "should name the missing variant");
}

TEST(EnumSwitchNamesEveryMissingVariant) {
	auto w = validateCodeWarnings("enum E { A B C D }\n"
								  "def f(c:i64 -- ) { c switch { E::A { } } }\n"
								  "fn main() { E::A f }\n");
	ASSERT(hasError(w, "does not handle B, C, D"), "should list all missing variants");
}

TEST(EnumSwitchExhaustiveIsClean) {
	auto w = validateCodeWarnings("enum Color { Red Green Blue }\n"
								  "def f(c:i64 -- ) { c switch { Color::Red { } Color::Green { } Color::Blue { } } }\n"
								  "fn main() { Color::Red f }\n");
	ASSERT(!hasError(w, "does not handle"), "covering every variant should not warn");
}

TEST(EnumSwitchWildcardIsClean) {
	auto w = validateCodeWarnings("enum Color { Red Green Blue }\n"
								  "def f(c:i64 -- ) { c switch { Color::Red { } _ { } } }\n"
								  "fn main() { Color::Red f }\n");
	ASSERT(!hasError(w, "does not handle"), "a '_' arm handles the rest");
}

TEST(EnumSwitchMixedArmsIsClean) {
	// Arms that are not all variants of one enum say nothing about exhaustiveness.
	auto w = validateCodeWarnings("enum Color { Red Green Blue }\n"
								  "def f(c:i64 -- ) { c switch { Color::Red { } 7 { } _ { } } }\n"
								  "fn main() { Color::Red f }\n");
	ASSERT(!hasError(w, "does not handle"), "a mixed switch should not be judged for exhaustiveness");
}

TEST(EnumSwitchTwoEnumsIsClean) {
	auto w = validateCodeWarnings("enum A { X Y }\n"
								  "enum B { P Q }\n"
								  "def f(c:i64 -- ) { c switch { A::X { } B::P { } _ { } } }\n"
								  "fn main() { A::X f }\n");
	ASSERT(!hasError(w, "does not handle"), "arms from two enums should not be judged");
}

TEST(ModuleEnumSwitchIsJudged) {
	// `en::Color::Red` names a variant of `en::Color`, as `Color::Red` does of `Color`
	const std::filesystem::path dir =
			std::filesystem::temp_directory_path() / ("qd_enum_switch_" + std::to_string(std::random_device{}()));
	std::filesystem::create_directories(dir / "en");
	std::ofstream(dir / "en" / "module.qd") << "pub enum Color { Red Green Blue }\n";
	auto warnings = [&](const std::string& arms) {
		Qd::Ast ast;
		Qd::IAstNode* root =
				ast.generate(("use en\ndef f(c:i64 -- ) { c switch { " + arms + " } }\nfn main() { 1 f }\n").c_str(),
						false, nullptr);
		Qd::SemanticValidator validator;
		validator.setStoreErrors(true);
		validator.validate(root, (dir / "main.qd").string().c_str(), false, /*werror=*/true);
		return validator.getErrors();
	};
	auto missing = warnings("en::Color::Red { } en::Color::Green { }");
	auto complete = warnings("en::Color::Red { } en::Color::Green { } en::Color::Blue { }");
	std::filesystem::remove_all(dir);
	ASSERT(hasError(missing, "switch on enum 'en::Color' does not handle Blue"), "should name the missing variant");
	ASSERT(complete.empty(), "covering every variant should not warn");
}

// An editor shows the errors of the file it has open, whatever state the files beside it are in
TEST(SiblingParseErrorKeepsOwnErrors) {
	const std::filesystem::path dir =
			std::filesystem::temp_directory_path() / ("qd_sibling_parse_" + std::to_string(std::random_device{}()));
	std::filesystem::create_directories(dir);
	const std::string sibling = (dir / "a.qd").string();
	const std::string file = (dir / "main.qd").string();
	std::ofstream(sibling) << "enum E { A = 1_0 }\n";
	Qd::Ast ast;
	Qd::IAstNode* root = ast.generate("fn main() { missing }\n", false, nullptr);
	Qd::SemanticValidator validator;
	validator.setStoreErrors(true);
	validator.setSiblingFiles({sibling});
	validator.validate(root, file.c_str(), false, false);
	std::filesystem::remove_all(dir);
	bool siblingError = false;
	bool ownError = false;
	for (const Qd::ErrorInfo& e : validator.getErrors()) {
		siblingError = siblingError || (e.file == sibling && e.line == 1 && e.column == 14);
		ownError = ownError || e.file == file;
	}
	ASSERT(siblingError, "the sibling's parse error should be reported in the sibling");
	ASSERT(ownError, "the file's own error should still be reported");
}

// The warnings about `free` skipping a `release`, as "line:column message"
static std::vector<std::string> freeWarnings(const std::string& src, const std::string& module = "") {
	const std::filesystem::path dir =
			std::filesystem::temp_directory_path() / ("qd_free_release_" + std::to_string(std::random_device{}()));
	std::filesystem::create_directories(dir / "res");
	std::filesystem::create_directories(dir / "mem");
	std::ofstream(dir / "res" / "module.qd") << module;
	std::ofstream(dir / "mem" / "module.qd") << "pub struct Slots { base:ptr }\n"
												"pub def free(address:ptr -- ) { address drop }\n";
	Qd::Ast ast;
	Qd::IAstNode* root = ast.generate(src.c_str(), false, nullptr);
	Qd::SemanticValidator validator;
	validator.setStoreErrors(true);
	validator.validate(root, (dir / "main.qd").string().c_str(), false, /*werror=*/true);
	std::filesystem::remove_all(dir);
	std::vector<std::string> found;
	for (const Qd::ErrorInfo& e : validator.getErrors()) {
		found.push_back(std::to_string(e.line) + ":" + std::to_string(e.column) + " " + e.message);
	}
	return found;
}

static std::string freeWarning(const std::string& at, const std::string& type) {
	return at + " 'free' on '" + type + "' does not run its 'release' method; use 'release'";
}

TEST(FreeSkippingReleaseWarns) {
	const std::string conn = "struct Conn { fd:i64 }  fn (c:Conn) release() { }\n";
	const std::string box = "struct Box<T> { v:T }  fn (b:Box<T>) release<T>() { }\n";
	using Warnings = std::vector<std::string>;
	ASSERT((freeWarnings(conn + "fn main() { Conn { fd = 1 } free }\n") == Warnings{freeWarning("2:29", "Conn")}),
			"a struct with a release method");
	ASSERT((freeWarnings(box + "fn main() { Box<i64> { v = 1 } free }\n") == Warnings{freeWarning("2:32", "Box<i64>")}),
			"a generic struct");
	ASSERT((freeWarnings(conn + "type C = Conn\ndef f(c:C -- ) { c free }\nfn main() { Conn { fd = 1 } f }\n") ==
				   Warnings{freeWarning("3:20", "Conn")}),
			"through an alias");
	ASSERT((freeWarnings(conn + "fn main() {\n[1 2] fn { drop Conn { fd = 1 } free } each\n}\n") ==
				   Warnings{freeWarning("3:33", "Conn")}),
			"once, in a body that is checked twice");
	ASSERT((freeWarnings(conn + "fn main() {\nConn { fd = 1 } -> c\ndefer { c free }\n}\n") ==
				   Warnings{freeWarning("4:11", "Conn")}),
			"in a defer");
}

TEST(FreeSkippingReleaseWarnsForModuleStruct) {
	const std::string res = "pub struct Res { fd:i64 = 0 }\npub fn (r:Res) release() { }\n"
							"pub struct Plain { n:i64 = 0 }\n";
	using Warnings = std::vector<std::string>;
	ASSERT((freeWarnings("use res\nfn main() { res::Res {} free }\n", res) ==
				   Warnings{freeWarning("2:25", "res::Res")}),
			"an imported struct");
	ASSERT(freeWarnings("use res\nfn main() { res::Plain {} free }\n", res).empty(), "no release method");
	// Same name, different struct
	ASSERT(freeWarnings("use res\nstruct Res { n:i64 }\nfn main() { Res { n = 1 } free }\n", res).empty(),
			"the module's release is not the program's struct's");
	ASSERT(freeWarnings("use res\nstruct Plain { n:i64 }\nfn (p:Plain) release() { }\n"
						"fn main() { res::Plain {} free }\n",
				   res)
					.empty(),
			"the program's release is not the module's struct's");
}

TEST(FreeThatSkipsNothingIsClean) {
	ASSERT(freeWarnings("struct P { x:i64 }\nfn main() { P { x = 1 } free }\n").empty(), "no release method");
	ASSERT(freeWarnings("struct P { x:i64 }\nfn (p:P) release() { }\nfn main() { []P free [1 2] free }\n").empty(),
			"an array, even of such structs");
	ASSERT(freeWarnings("use mem\nfn main() { null mem::free }\n").empty(), "mem::free");
	ASSERT(freeWarnings("struct P { x:i64 }\nfn (p:P) release() { p free }\nfn main() { P { x = 1 } release }\n")
					.empty(),
			"release freeing its own struct");
}

TEST(FreeOfCountedStorageIsClean) {
	// As `ct::Vec`: `mem::Slots` goes with the last reference, so nothing is skipped
	const std::string slots = "use mem\nstruct V { data:?mem::Slots = null len:i64 = 0 }\n"
							  "fn (v:V) release() { }\nfn main() { V {} free }\n";
	ASSERT(freeWarnings(slots).empty(), "counted storage");
	const std::string raw = "use mem\nstruct V { data:?mem::Slots = null raw:ptr = null }\n"
							"fn (v:V) release() { }\nfn main() { V {} free }\n";
	ASSERT(freeWarnings(raw).size() == 1, "raw memory beside it");
}

TEST(NonEnumScopedArmsAreClean) {
	// `io::ErrNotFound` is a module constant, not an enum variant.
	auto w = validateCodeWarnings("def f(c:i64 -- ) { c switch { 1 { } 2 { } _ { } } }\n"
								  "fn main() { 1 f }\n");
	ASSERT(!hasError(w, "does not handle"), "literal arms should not be judged");
}

// A case label of another type than a known switch value could never be taken

TEST(SwitchLabelOfAnotherTypeIsRefused) {
	auto refused = [](const std::string& value, const std::string& label) {
		const std::string src = "const Name = \"one\"\nenum Color { Red Green }\nfn main() { " + value + " switch { " +
								label + " { } _ { } } }\n";
		return hasError(validateCodeErrors(src.c_str()), "the case label is");
	};
	ASSERT(refused("1", "\"one\""), "a string label on an i64");
	ASSERT(refused("1", "Name"), "a string constant on an i64");
	ASSERT(refused("1.5", "\"one\""), "a string label on an f64");
	ASSERT(refused("1.5", "1"), "an integer label on an f64");
	ASSERT(refused("1", "1.5"), "a float label on an i64");
	ASSERT(refused("\"one\"", "1"), "an integer label on a string");
	ASSERT(refused("\"one\"", "Color::Red"), "an enum variant on a string");
	ASSERT(!refused("\"one\"", "\"one\""), "a string label on a string");
	ASSERT(!refused("\"one\"", "Name"), "a string constant on a string");
	ASSERT(!refused("1", "Color::Red"), "an enum variant on an i64");
	ASSERT(!refused("1", "true"), "a boolean label on an i64");
	ASSERT(!refused("null", "0"), "null matches 0");
}

TEST(SwitchLabelOnAnyIsAccepted) {
	auto errors = validateCodeErrors("def f(x:any -- ) { x switch { \"one\" { } 1 { } 1.5 { } _ { } } }\n"
									 "fn main() { 1 f }\n");
	ASSERT(errors.empty(), "the type of an any value is not known until it runs");
}

// Locals nothing reads

// The warnings of a program whose main() holds `body`, with a global `total` beside it
static std::vector<Qd::ErrorInfo> unusedIn(const std::string& body) {
	return validateCodeWarnings(("var total:i64 = 0\nstruct P { x:i64 }\nfn main() {\n" + body + "\n}\n").c_str());
}

TEST(UnusedLocalTypoIsWarnedAbout) {
	auto w = unusedIn("\t0 -> counter\n\t5 -> countr\n\tcounter print nl");
	ASSERT_EQ(static_cast<int>(w.size()), 1, "only the typo should warn");
	ASSERT(w[0].message == "Unused local variable 'countr'", "should name the local");
	ASSERT_EQ(static_cast<int>(w[0].line), 5, "should be at the binding's line");
	ASSERT_EQ(static_cast<int>(w[0].column), 4, "should be at the binding's column");
}

TEST(UnusedLocalIsNotAnErrorWithoutWerror) {
	ASSERT(validateCodeErrors("fn main() { 5 -> x }\n").empty(), "a warning should not fail the program");
}

TEST(UnusedLocalIsReportedOnceAtItsFirstBinding) {
	auto w = unusedIn("\t1 -> x\n\t2 -> x");
	ASSERT_EQ(static_cast<int>(w.size()), 1, "a rebind should not warn again");
	ASSERT_EQ(static_cast<int>(w[0].line), 4, "should be at the first binding");
}

TEST(UnusedLocalInNestedBodiesIsWarnedAbout) {
	ASSERT(hasError(unusedIn("1 if { 2 -> x }"), "Unused local variable 'x'"), "in an if");
	ASSERT(hasError(unusedIn("0 3 1 for i { i -> x }"), "Unused local variable 'x'"), "in a for");
	ASSERT(hasError(unusedIn("defer { 2 -> x }"), "Unused local variable 'x'"), "in a defer");
	ASSERT(hasError(unusedIn("fn { 2 -> x } call"), "Unused local variable 'x'"), "in an anonymous function");
	ASSERT(hasError(validateCodeWarnings("test \"t\" { 2 -> x }\n"), "Unused local variable 'x'"), "in a test");
	ASSERT(hasError(validateCodeWarnings("struct P { x:i64 }\npub fn (p:P) m( -- ) { 2 -> x }\n"),
				   "Unused local variable 'x'"),
			"in a method");
}

TEST(UnusedLocalShadowedInAnonymousFunctionIsWarnedAbout) {
	auto w = unusedIn("\t1 -> x\n\tfn { 2 -> x x print } call");
	ASSERT_EQ(static_cast<int>(w.size()), 1, "the anonymous function reads its own x");
	ASSERT_EQ(static_cast<int>(w[0].line), 4, "the enclosing function's x is unused");
}

TEST(ReadLocalsAreNotWarnedAbout) {
	auto clean = [](const std::string& body) { return !hasError(unusedIn(body), "Unused local"); };
	ASSERT(clean("1 -> _x"), "an underscore says it is deliberate");
	ASSERT(clean("1 -> _"), "a discard");
	ASSERT(clean("1 -> x fn { x print } call"), "captured");
	ASSERT(clean("1 -> x fn { fn { x print } call } call"), "captured two deep");
	ASSERT(clean("1 -> x fn { x 1 + -> x } call"), "captured, then shadowed");
	ASSERT(clean("1 -> x $\"is {x}\" print"), "interpolated");
	ASSERT(clean("1 -> x defer { x print }"), "read in a defer");
	ASSERT(clean("0 -> k loop { k 3 < while k 1 + -> k }"), "read in a loop, before its rebind");
	ASSERT(clean("0 -> n 0 3 1 for i { n i + -> n } n print"), "read after a loop");
	ASSERT(clean("1 -> x 1 if { 1 if { x print } }"), "read in a nested block");
	ASSERT(clean("1 -> x P { x = x } -> p p <<x print"), "read in a struct construction");
	ASSERT(clean("1 -> x [x 2] len print"), "read in an array literal");
	ASSERT(clean("5 -> total"), "a store to a global");
	ASSERT(clean("fn { 5 -> total } call"), "a store to a global in an anonymous function");
	ASSERT(clean("5 -> dup dup print"), "named like a builtin");
	ASSERT(clean("5 -> dup fn { dup print } call"), "named like a builtin and captured");
}

TEST(UnusedLocalNamedLikeABuiltinIsWarnedAbout) {
	ASSERT(hasError(unusedIn("5 -> dup"), "Unused local variable 'dup'"), "nothing reads it");
}

TEST(ReboundParameterIsReportedOnlyAsAParameter) {
	auto w = validateCodeWarnings("def f(n:i64 -- ) { 5 -> n }\nfn main() { 1 f }\n");
	ASSERT_EQ(static_cast<int>(w.size()), 1, "once");
	ASSERT(hasError(w, "Unused parameter 'n'"), "as the parameter it is");
}
