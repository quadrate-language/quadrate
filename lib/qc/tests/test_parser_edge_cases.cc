#include <cstring>
#include <quadrate/qc/ast.h>
#include <quadrate/qc/ast_node.h>
#include <quadrate/qc/ast_node_anonymous_function.h>
#include <quadrate/qc/ast_node_constant.h>
#include <quadrate/qc/ast_node_enum.h>
#include <quadrate/qc/ast_node_function.h>
#include <quadrate/qc/ast_node_global_var.h>
#include <quadrate/qc/ast_node_identifier.h>
#include <quadrate/qc/ast_node_import.h>
#include <quadrate/qc/ast_node_instruction.h>
#include <quadrate/qc/ast_node_loop.h>
#include <quadrate/qc/ast_node_parameter.h>
#include <quadrate/qc/ast_node_scoped.h>
#include <quadrate/qc/ast_node_struct.h>
#include <quadrate/qc/ast_node_struct_construction.h>
#include <quadrate/qc/ast_node_test.h>
#include <quadrate/qc/ast_node_type_alias.h>
#include <quadrate/qc/ast_node_use.h>
#include <quadrate/qc/ast_printer.h>
#include <quadrate/qc/numeric_literal.h>
#include <quadrate/qc/source_text.h>
#include <unit-check/uc.h>

// Empty and Whitespace Inputs

TEST(EmptyInput) {
	Qd::Ast ast;
	const char* src = "";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null for empty input");
	ASSERT(root->type() == Qd::IAstNode::Type::PROGRAM, "root should be a Program");
	ASSERT(root->childCount() == 0, "empty program should have 0 children");
}

TEST(WhitespaceOnly) {
	Qd::Ast ast;
	const char* src = "   \t\n\r\n   ";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null for whitespace input");
	ASSERT(root->childCount() == 0, "whitespace-only program should have 0 children");
}

TEST(OnlyNewlines) {
	Qd::Ast ast;
	const char* src = "\n\n\n\n\n";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(root->childCount() == 0, "newlines-only should have 0 children");
}

// Comment Edge Cases

TEST(CommentOnly) {
	Qd::Ast ast;
	const char* src = "// this is just a comment";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	// Comment at top level might or might not be captured
	(void)root->childCount();
}

TEST(BlockCommentOnly) {
	Qd::Ast ast;
	const char* src = "/* this is a block comment */";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
}

TEST(NestedBlockComments) {
	Qd::Ast ast;
	// Note: nested block comments may or may not be supported
	const char* src = "fn main() { /* outer /* inner */ still outer */ 42 }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
}

TEST(CommentWithSpecialChars) {
	Qd::Ast ast;
	const char* src = "fn main() { // comment with \" and ' and /* and */ symbols\n 42 }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(root->childCount() == 1, "should have 1 function");
}

TEST(EmptyBlockComment) {
	Qd::Ast ast;
	const char* src = "fn main() { /**/ 42 }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(root->childCount() == 1, "should have 1 function");
}

// String Edge Cases

TEST(EmptyString) {
	Qd::Ast ast;
	const char* src = "fn main() { \"\" print }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(root->childCount() == 1, "should have 1 function");
}

TEST(StringWithEscapes) {
	Qd::Ast ast;
	const char* src = "fn main() { \"hello\\nworld\\ttab\\\"quote\" print }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(root->childCount() == 1, "should have 1 function");
}

TEST(StringWithBackslash) {
	Qd::Ast ast;
	const char* src = "fn main() { \"path\\\\to\\\\file\" print }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
}

TEST(LongString) {
	Qd::Ast ast;
	// Create a string with 1000 characters
	std::string src = "fn main() { \"";
	for (int i = 0; i < 1000; i++) {
		src += "a";
	}
	src += "\" print }";
	Qd::IAstNode* root = ast.generate(src.c_str(), false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(root->childCount() == 1, "should have 1 function");
}

// Number Edge Cases

TEST(ZeroInteger) {
	Qd::Ast ast;
	const char* src = "fn main() { 0 print }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(root->childCount() == 1, "should have 1 function");
}

TEST(NegativeInteger) {
	Qd::Ast ast;
	const char* src = "fn main() { -42 print }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
}

TEST(LargeInteger) {
	Qd::Ast ast;
	const char* src = "fn main() { 9223372036854775807 print }"; // INT64_MAX
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(root->childCount() == 1, "should have 1 function");
}

TEST(ZeroFloat) {
	Qd::Ast ast;
	const char* src = "fn main() { 0.0 print }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
}

TEST(FloatWithExponent) {
	Qd::Ast ast;
	const char* src = "fn main() { 1.5e10 print }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
}

TEST(NegativeExponent) {
	Qd::Ast ast;
	const char* src = "fn main() { 1.5e-10 print }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
}

TEST(MultipleLeadingZeros) {
	Qd::Ast ast;
	const char* src = "fn main() { 00042 print }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	// Parser behavior may vary - just ensure it doesn't crash
	ASSERT(root != nullptr, "root should not be null");
}

// Identifier Edge Cases

TEST(SingleCharIdentifier) {
	Qd::Ast ast;
	const char* src = "fn a() { b }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(root->childCount() == 1, "should have 1 function");
}

TEST(LongIdentifier) {
	Qd::Ast ast;
	std::string src = "fn ";
	// Create a 200-char identifier
	for (int i = 0; i < 200; i++) {
		src += "a";
	}
	src += "() {}";
	Qd::IAstNode* root = ast.generate(src.c_str(), false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(root->childCount() == 1, "should have 1 function");
}

TEST(IdentifierWithUnderscore) {
	Qd::Ast ast;
	const char* src = "fn my_func_name() { var_name }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(root->childCount() == 1, "should have 1 function");
}

TEST(IdentifierStartingWithUnderscore) {
	Qd::Ast ast;
	const char* src = "fn _private() { _value }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
}

TEST(IdentifierWithNumbers) {
	Qd::Ast ast;
	const char* src = "fn func123() { var456 }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(root->childCount() == 1, "should have 1 function");
}

// Deep Nesting

TEST(DeeplyNestedBlocks) {
	Qd::Ast ast;
	// 10 levels of nested if statements
	const char* src = "fn main() { if { if { if { if { if { if { if { if { if { if { 42 } } } } } } } } } } }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(root->childCount() == 1, "should have 1 function");
}

TEST(DeeplyNestedLoops) {
	Qd::Ast ast;
	const char* src = "fn main() { for { for { for { for { for { 42 } } } } } }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(root->childCount() == 1, "should have 1 function");
}

TEST(MixedNestedControl) {
	Qd::Ast ast;
	const char* src = "fn main() { if { for { if { for { switch { 1 { break } } } } } } }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
}

// Function Declaration Edge Cases

TEST(FunctionNoParams) {
	Qd::Ast ast;
	const char* src = "fn test() {}";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(root->childCount() == 1, "should have 1 function");
}

TEST(FunctionManyParams) {
	Qd::Ast ast;
	const char* src = "def test(a:i64 b:i64 c:i64 d:i64 e:i64 f:i64 g:i64 h:i64 -- r:i64) {}";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(root->childCount() == 1, "should have 1 function");
}

TEST(FunctionManyOutputs) {
	Qd::Ast ast;
	const char* src = "fn test( -- a:i64 b:i64 c:i64 d:i64 e:i64) {}";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(root->childCount() == 1, "should have 1 function");
}

TEST(FunctionOnlyOutputs) {
	Qd::Ast ast;
	const char* src = "fn producer( -- x:i64) { 42 }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(root->childCount() == 1, "should have 1 function");
}

TEST(MultipleFunctions) {
	Qd::Ast ast;
	const char* src = "fn a() {} fn b() {} fn c() {} fn d() {} fn e() {}";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(root->childCount() == 5, "should have 5 functions");
}

TEST(PublicFunction) {
	Qd::Ast ast;
	const char* src = "pub fn exported() {}";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(root->childCount() == 1, "should have 1 function");
}

// Generic Functions

TEST(GenericFunctionSingleParam) {
	Qd::Ast ast;
	const char* src = "def identity<T>(x:T -- y:T) { }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(root->childCount() == 1, "should have 1 function");
}

TEST(GenericFunctionMultipleParams) {
	Qd::Ast ast;
	const char* src = "def pair<T U>(a:T b:U -- x:T y:U) { }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(root->childCount() == 1, "should have 1 function");
}

// Struct Definitions

TEST(EmptyStruct) {
	Qd::Ast ast;
	const char* src = "struct Empty {}";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(root->childCount() == 1, "should have 1 struct");
}

TEST(StructWithFields) {
	Qd::Ast ast;
	const char* src = "struct Point { x:i64 y:i64 }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(root->childCount() == 1, "should have 1 struct");
}

TEST(StructManyFields) {
	Qd::Ast ast;
	const char* src = "struct Big { a:i64 b:i64 c:i64 d:i64 e:i64 f:i64 g:i64 h:i64 }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(root->childCount() == 1, "should have 1 struct");
}

// Constant Declarations

TEST(IntConstant) {
	Qd::Ast ast;
	const char* src = "const ANSWER = 42";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(root->childCount() == 1, "should have 1 constant");
}

TEST(FloatConstant) {
	Qd::Ast ast;
	const char* src = "const PI = 3.14159265359";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(root->childCount() == 1, "should have 1 constant");
}

TEST(StringConstant) {
	Qd::Ast ast;
	const char* src = "const GREETING = \"Hello, World!\"";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(root->childCount() == 1, "should have 1 constant");
}

TEST(MultipleConstants) {
	Qd::Ast ast;
	const char* src = "const A = 1 const B = 2 const C = 3";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(root->childCount() == 3, "should have 3 constants");
}

// Use Statements

TEST(SingleUse) {
	Qd::Ast ast;
	const char* src = "use std";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(root->childCount() == 1, "should have 1 use statement");
}

TEST(MultipleUse) {
	Qd::Ast ast;
	const char* src = "use std\nuse math\nuse io";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(root->childCount() == 3, "should have 3 use statements");
}

// Anonymous Functions

TEST(SimpleAnonymousFunction) {
	Qd::Ast ast;
	const char* src = "fn main() { def(x:i64 -- y:i64) { dup * } }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(root->childCount() == 1, "should have 1 function");
}

TEST(AnonymousFunctionNoParams) {
	Qd::Ast ast;
	const char* src = "fn main() { fn( -- x:i64) { 42 } }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
}

// Control Flow Edge Cases

TEST(IfWithoutElse) {
	Qd::Ast ast;
	const char* src = "fn main() { 1 if { 42 print } }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	Qd::IAstNode* func = root->child(0);
	Qd::IAstNode* body = func->child(0);
	Qd::IAstNode* ifStmt = body->child(1); // After the literal '1'
	ASSERT(ifStmt->type() == Qd::IAstNode::Type::IF_STATEMENT, "should be if statement");
	ASSERT(ifStmt->childCount() == 1, "if without else should have 1 child (then body)");
}

TEST(ElseIfChain) {
	Qd::Ast ast;
	const char* src = "fn main() { if { 1 } else { if { 2 } else { if { 3 } else { 4 } } } }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
}

TEST(SwitchManyCase) {
	Qd::Ast ast;
	const char* src = "fn main() { switch { 1 { a } 2 { b } 3 { c } 4 { d } 5 { e } _ { f } } }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
}

TEST(SwitchDefaultOnly) {
	Qd::Ast ast;
	const char* src = "fn main() { switch { _ { fallback } } }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
}

TEST(WhileLoopRemoved) {
	Qd::Ast ast;
	const char* src = "fn main() { 1 while { drop 0 } }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	// while is removed; parser should emit error and return null or partial AST
	// Just verify it doesn't crash
	(void)root;
}

TEST(InfiniteLoop) {
	Qd::Ast ast;
	const char* src = "fn main() { loop { break } }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
}

TEST(ForWithIterator) {
	Qd::Ast ast;
	const char* src = "fn main() { 0 10 1 for i { i print } }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
}

// Error Recovery

TEST(MissingClosingBrace) {
	Qd::Ast ast;
	const char* src = "fn test() { 42";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null even with error");
	ASSERT(ast.hasErrors(), "should have errors for missing brace");
}

TEST(MissingOpeningBrace) {
	Qd::Ast ast;
	const char* src = "fn test() 42 }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	// Parser should report an error
}

TEST(UnterminatedString) {
	Qd::Ast ast;
	const char* src = "fn main() { \"unterminated }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(ast.hasErrors(), "should have errors for unterminated string");
}

TEST(MissingFunctionName) {
	Qd::Ast ast;
	const char* src = "fn () {}";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(ast.hasErrors(), "should have errors for missing function name");
}

TEST(RecoveryAfterError) {
	Qd::Ast ast;
	const char* src = "fn bad( fn good() { 42 }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	// Parser should try to recover and parse second function
}

TEST(MultipleConsecutiveErrors) {
	Qd::Ast ast;
	const char* src = "fn { fn { fn good() {}";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(ast.hasErrors(), "should have errors");
}

// Mixed Complex Programs

TEST(AnnotatedSwitch) {
	// A dispatch table is where a comment per case is most wanted, and the
	// switch parser used to stop at the first one.
	Qd::Ast ast;
	const char* src = "def k(x:i64 -- r:i64) {\n"
					  "\tswitch {\n"
					  "\t\t1 { 10 }\t// one\n"
					  "\t\t// and the rest\n"
					  "\t\t_ { 0 }\n"
					  "\t}\n"
					  "}";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(!ast.hasErrors(), "comments between cases are not cases");
}

TEST(CompleteProgram) {
	Qd::Ast ast;
	const char* src = R"(
		use std

		const MAX = 100

		struct Point {
			x:i64
			y:i64
		}

		def add_points(a:Point b:Point -- r:Point) {
			a.x b.x + -> rx
			a.y b.y + -> ry
			rx ry Point
		}

		fn main() {
			10 20 Point -> p1
			30 40 Point -> p2
			p1 p2 add_points -> result
			result.x print nl
			result.y print nl
		}
	)";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(root->childCount() >= 4, "should have use, const, struct, and functions");
}

// Lexical constructs that run to end of file
//
// u8t ends a string token at EOF exactly as it does at a closing quote, and the
// comment reader stops at EOF the same way, so both used to be accepted silently:
// the swallowed text vanished and what was left looked like a clean parse of a
// shorter program. The formatter then re-emitted the comment with a `*/` the author
// never wrote, or took the rest of the file as a module name and grew it by a
// newline on every pass.

TEST(UnterminatedBlockCommentIsAnError) {
	Qd::Ast ast;
	const char* src = "fn main() { /* a }";
	ast.generate(src, false, nullptr);

	ASSERT(ast.hasErrors(), "an unterminated /* must be reported");
}

TEST(UnterminatedNestedBlockCommentIsAnError) {
	Qd::Ast ast;
	const char* src = "fn main() { /* a/* b/* c }";
	ast.generate(src, false, nullptr);

	ASSERT(ast.hasErrors(), "an unterminated nested /* must be reported");
}

TEST(NestedBlockCommentClosesAtItsOwnEnd) {
	Qd::Ast ast;
	const char* src = "fn t(){/*/**/}*/}";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(!ast.hasErrors(), "the inner */ does not close the outer comment");
}

TEST(UnterminatedStringInUseIsAnError) {
	Qd::Ast ast;
	const char* src = "use \"abc";
	ast.generate(src, false, nullptr);

	ASSERT(ast.hasErrors(), "an unterminated string in a use path must be reported");
}

TEST(UnterminatedStringInTestNameIsAnError) {
	Qd::Ast ast;
	const char* src = "test \"abc";
	ast.generate(src, false, nullptr);

	ASSERT(ast.hasErrors(), "an unterminated string in a test name must be reported");
}

// Tokens that cannot appear where they were being skipped
//
// Each of these used to be swallowed in silence, which left the source brace-count
// one short of what the parser had actually consumed.

TEST(BraceInNamedParameterListIsAnError) {
	Qd::Ast ast;
	const char* src = "fn i({){}";
	ast.generate(src, false, nullptr);

	ASSERT(ast.hasErrors(), "a brace in a parameter list must be reported");
}

TEST(BraceInAnonymousParameterListIsAnError) {
	Qd::Ast ast;
	const char* src = "fn n(){fn(}){}}";
	ast.generate(src, false, nullptr);

	ASSERT(ast.hasErrors(), "a brace in an anonymous fn parameter list must be reported");
}

TEST(LoneDashInParameterListIsAnError) {
	Qd::Ast ast;
	const char* src = "fn m(){fn(-}){}}";
	ast.generate(src, false, nullptr);

	ASSERT(ast.hasErrors(), "a '-' that is not part of '--' must be reported");
}

TEST(StrayTokenInParameterListIsAnError) {
	// The list, and the token the one error names
	const std::pair<const char*, const char*> lists[] = {
			{"Box <i64> -- ", "<"},
			{"b:Box <i64> -- ", "<"},
			{" -- Box <i64>", "<"},
			{"a:i64 5 -- ", "5"},
			{"a:i64; b:i64 -- ", ";"},
			{"*P -- ", "*"},
			{"a:i64 = -- ", "="},
			{"i64] -- ", "]"},
	};
	const auto check = [](const std::string& src, const std::string& token) {
		Qd::Ast ast;
		ast.generate(src.c_str(), false, nullptr);
		ASSERT(ast.errorCount() == 1, src.c_str());
		ASSERT(ast.getErrors()[0].message == "Unexpected '" + token + "' in parameter list", src.c_str());
	};
	for (const auto& [list, token] : lists) {
		check(std::string("fn f(") + list + ") { drop }", token);
		check(std::string("fn m() { fn(") + list + ") { drop } drop }", token);
	}
	// Only a named function takes a stack variable
	check("fn m() { fn(..a -- ..a) { } drop }", ".");

	Qd::Ast commas;
	commas.generate(
			"fn f(i64, Box<i64>, -- i64, i64) { }\nfn m() { fn(i64, i64 -- i64) { drop } drop }", false, nullptr);
	ASSERT(!commas.hasErrors(), "a ',' between parameters is tolerated");
}

TEST(FunctionTypeKeepsEveryPartOfItsTypes) {
	const std::pair<const char*, const char*> types[] = {
			{"fn([]i64 -- i64)", "fn([]i64 -- i64)"},
			{"fn(Box<i64> -- ?P)", "fn(Box<i64> -- ?P)"},
			{"fn(m::Box<i64> x:m::P --)", "fn(m::Box<i64> x:m::P --)"},
			{"fn(i64 q:fn(y:i64--z:i64)--[]fn(--))", "fn(i64 q:fn(y:i64 -- z:i64) -- []fn(--))"},
			{"fn(..a x:T -- ..b)", "fn(..a x:T -- ..b)"},
	};
	for (const auto& [written, read] : types) {
		Qd::Ast ast;
		const std::string src = std::string("type F = ") + written + "\n";
		Qd::IAstNode* root = ast.generate(src.c_str(), false, nullptr);

		ASSERT(root != nullptr && !ast.hasErrors(), written);
		ASSERT(root->childCount() == 1, written);
		ASSERT(static_cast<Qd::AstNodeTypeAlias*>(root->child(0))->targetType() == read, written);
	}
}

TEST(CommentsInSignatures) {
	// Each `@` becomes a comment, and the signature must read as it does without
	const char* sources[] = {
			"def @f@(@a@:@i64@--@b@:@[@]@i64@)@{ a }",
			"def @(@v@:@P@)@g@(@--@)@!@{ v <<x drop }",
			"def (v:@m@::@P@<@T@,@U@>@) g( -- ) { }",
			"fn f@<@..a@,@ T@,@U@>@(@..a@ T@ --@ ..a@ U@) { }",
			"fn f(q:@fn@(@x@:@i64@ m@::@T@<@i64@>@ --@ ?@T@)@ Vec@<@[]i64@,@T@> -- ) { }",
			"fn m() { fn @(@a@:@i64@--@)@{ drop } def @(@a@:@i64@--@)@!@{ a drop } fn @{ } }",
			"import \"l.so\" as \"l\" { fn @q@(@a@:@[]P@ --@ i64@)@! pub fn r( -- ) }",
	};
	const auto signatures = [](Qd::IAstNode* root) {
		std::string out;
		const auto add = [&out](const auto& params) {
			for (const auto& param : params) {
				out += static_cast<const Qd::AstNodeParameter*>(param.get())->displayString() + " ";
			}
			out += "| ";
		};
		Qd::IAstNode* node = root->child(0);
		if (node->type() == Qd::IAstNode::Type::IMPORT_STATEMENT) {
			for (const auto& func : static_cast<Qd::AstNodeImport*>(node)->functions()) {
				out += func->name + (func->throws ? "! " : " ");
				add(func->inputParameters);
				add(func->outputParameters);
			}
			return out;
		}
		auto* func = static_cast<Qd::AstNodeFunctionDeclaration*>(node);
		out += func->name() + (func->throws() ? "! " : " ") + func->receiverName() + ":" + func->receiverType() + " ";
		for (const std::string& param : func->receiverTypeParams()) {
			out += param + " ";
		}
		for (const std::string& param : func->declaredParameters()) {
			out += param + " ";
		}
		out += func->inputStackVariable() + func->outputStackVariable() + " ";
		add(func->inputParameters());
		add(func->outputParameters());
		for (size_t i = 0; i < func->body()->childCount(); i++) {
			if (func->body()->child(i)->type() == Qd::IAstNode::Type::ANONYMOUS_FUNCTION) {
				auto* inner = static_cast<Qd::AstNodeAnonymousFunction*>(func->body()->child(i));
				out += inner->throws() ? "fn! " : "fn ";
				add(inner->inputParameters());
				add(inner->outputParameters());
			}
		}
		return out;
	};
	for (const std::string source : sources) {
		std::string expected;
		for (const char* comment : {"", "/* a:P ) { /* } */ \" \xc3\xa9 */", "/**/", "// ) { \"\n"}) {
			std::string text;
			for (size_t i = 0; i < source.size(); i++) {
				// A line comment brings whitespace, which may not stand everywhere a comment may
				const bool tight = comment[0] == '/' && comment[1] == '/' && i + 1 < source.size() &&
								   strchr("<!:(", source[i + 1]) != nullptr;
				text += source[i] != '@' ? std::string(1, source[i]) : tight ? std::string("/**/") : comment;
			}
			Qd::Ast ast;
			Qd::IAstNode* root = ast.generate(text.c_str(), false, nullptr);
			ASSERT(root != nullptr && !ast.hasErrors() && root->childCount() == 1, text.c_str());
			if (comment[0] == '\0') {
				expected = signatures(root);
			}
			ASSERT(signatures(root) == expected, text.c_str());
		}
	}

	// Whitespace may stand around the comment, and the rest is still an error
	Qd::Ast spaced;
	spaced.generate("def f(a /* c */ :i64 -- ) { a drop }\nstruct P { x:i64 }\ndef (v /* c */ :P) g( -- ) { v drop }",
			false, nullptr);
	ASSERT(!spaced.hasErrors(), "a comment between a name and its ':'");
	for (const char* source : {"fn f(a:i64 / -- ) { }", "fn f(a:i64 / /**/ -- ) { }", "fn f(a:i64 /* -- ) { }",
				 "def (v /* :P) g( -- ) { }"}) {
		Qd::Ast ast;
		ast.generate(source, false, nullptr);
		ASSERT(ast.hasErrors(), source);
	}
}

TEST(CommentInDeclaration) {
	// The first source is what the declaration reads as; '@' is where a comment goes
	const std::string sources[] = {
			"type @ A @ = @ fn(@ x:[@]i64 -- @ m::T )",
			"const @ B @ = @ 1",
			"const @ B @ = @ env( @ \"QD_NO_SUCH_VARIABLE\" @ , @ \"d\" @ )",
			"var @ a @ : @ i64 @ = @ 1",
			"var @ a @ : @ [@]i64 @ = @ [1 2]",
			"pub struct @ P @ <T @ , @ U @ > @ { x:i64 }",
			"enum @ E @ { X }",
			"pub @ type A = i64",
			"pub @ const B = 1",
			"pub @ var a = 1",
			"pub @ enum E { X }",
			"pub @ inline @ fn f( -- ) { }",
			"inline @ def f( -- ) { }",
			"pub @ packed @ struct P { x @ : @ i64 y @ : @ [@]i64 @ = @ [1 2] z:i64 @ = @ - @ 5 }",
			"struct S { f:fn(@ i64 @ -- @ ) @ }",
			"use @ fmt",
			"use @ \"a b.qd\"",
			"test @ \"x\" @ { }",
			"import @ \"libx.a\" @ as @ \"x\" @ { pub @ inline @ fn f( -- ) }",
	};
	const auto describe = [](Qd::IAstNode* node) -> std::string {
		switch (node->type()) {
		case Qd::IAstNode::Type::TYPE_ALIAS_DECLARATION: {
			auto* alias = static_cast<Qd::AstNodeTypeAlias*>(node);
			return alias->name() + "=" + alias->targetType();
		}
		case Qd::IAstNode::Type::CONSTANT_DECLARATION: {
			auto* constant = static_cast<Qd::AstNodeConstant*>(node);
			return constant->name() + "=" + constant->value();
		}
		case Qd::IAstNode::Type::GLOBAL_VAR_DECLARATION: {
			auto* var = static_cast<Qd::AstNodeGlobalVar*>(node);
			return var->name() + ":" + var->typeName() + "=" + var->sourceExpr();
		}
		case Qd::IAstNode::Type::STRUCT_DECLARATION: {
			auto* decl = static_cast<Qd::AstNodeStructDeclaration*>(node);
			std::string out = decl->name() + (decl->isPublic() ? " pub" : "") + (decl->isPacked() ? " packed" : "");
			for (const auto& field : decl->fields()) {
				out += " " + field->name() + ":" + field->typeName() + "=" +
					   std::to_string(field->defaultValue().size());
			}
			for (const std::string& param : decl->typeParams()) {
				out += " " + param;
			}
			return out;
		}
		case Qd::IAstNode::Type::ENUM_DECLARATION: {
			auto* decl = static_cast<Qd::AstNodeEnumDeclaration*>(node);
			return decl->name() + std::to_string(decl->variants().size());
		}
		case Qd::IAstNode::Type::FUNCTION_DECLARATION: {
			auto* func = static_cast<Qd::AstNodeFunctionDeclaration*>(node);
			return func->name() + (func->isPublic() ? " pub" : "") + (func->isInline() ? " inline" : "");
		}
		case Qd::IAstNode::Type::USE_STATEMENT:
			return static_cast<Qd::AstNodeUse*>(node)->module();
		case Qd::IAstNode::Type::TEST_DECLARATION:
			return static_cast<Qd::AstNodeTest*>(node)->name();
		case Qd::IAstNode::Type::IMPORT_STATEMENT: {
			auto* import = static_cast<Qd::AstNodeImport*>(node);
			return import->library() + " " + import->namespaceName() + std::to_string(import->functions().size());
		}
		default:
			return "";
		}
	};
	for (const std::string& source : sources) {
		std::string expected;
		for (const std::string comment : {"", "/* = { /* } */ \" \xc3\xa9 */", "/**/", "// = { \"\n"}) {
			std::string text;
			for (const char c : source) {
				text += c == '@' ? comment : std::string(1, c);
			}
			Qd::Ast ast;
			Qd::IAstNode* root = ast.generate(text.c_str(), false, nullptr);
			ASSERT(root != nullptr && !ast.hasErrors() && root->childCount() == 1, text.c_str());
			if (comment.empty()) {
				expected = describe(root->child(0));
				ASSERT(!expected.empty(), text.c_str());
			}
			ASSERT(describe(root->child(0)) == expected, text.c_str());
		}
	}
	for (const char* source : {"type A / = i64", "type /* A = i64", "const B / /**/ = 1", "var a / = 1",
				 "struct P / { }", "pub / type A = i64", "use / fmt", "test / \"x\" { }", "struct P { x / :i64 }",
				 "pub /* c */ use fmt", "packed /* c */ fn f( -- ) { }"}) {
		Qd::Ast ast;
		ast.generate(source, false, nullptr);
		ASSERT(ast.hasErrors(), source);
	}
}

TEST(CommentAroundEnumValue) {
	for (const std::string comment : {" ", "/* = 9 } /* , */ */", "/**/", "// = 9\n"}) {
		const std::string text = "enum E { A" + comment + "=" + comment + "5" + comment + "B" + comment +
								 "C =" + comment + "-" + comment + "2" + comment + "}";
		Qd::Ast ast;
		Qd::IAstNode* root = ast.generate(text.c_str(), false, nullptr);
		ASSERT(root != nullptr && !ast.hasErrors() && root->childCount() == 1, text.c_str());
		const auto& variants = static_cast<Qd::AstNodeEnumDeclaration*>(root->child(0))->variants();
		ASSERT(variants.size() == 3, text.c_str());
		ASSERT(variants[0].value == 5 && variants[1].value == 6 && variants[2].value == -2, text.c_str());
	}
}

TEST(StrayTokenInEnumIsOneError) {
	for (const char* source : {"enum E { = 5 }", "enum E { A 5 }", "enum E { A, B }", "enum E { A = 1 + 2 B }",
				 "enum E { A = }", "enum E { A == 5 }", "enum E { A = 1.5 }", "enum E { A / = 5 }",
				 "enum E { A = 1_000 ; }", "enum E { A /* c */ = /* d */ }"}) {
		Qd::Ast ast;
		ast.generate(source, false, nullptr);
		ASSERT(ast.errorCount() == 1, source);
	}
}

TEST(StrayTokenInStructIsOneError) {
	for (const char* source : {"struct P { x:i64 5 ] }", "struct P { 5 x:i64 }", "struct P { x:i64, y:i64 }",
				 "struct P { x:i64; }", "struct P { x:i64 = 1 + 2 y:i64 }", "struct P { x:i64 / }",
				 "struct P { x:i64: y:i64 }", "struct P { x = 5 }", "struct P { x:[5] y:i64 }",
				 "struct P { x:i64 = 1_000 ; }", "struct P { x:i64 \"s\" }",
				 // The '}' the error is reported on still closes the struct
				 "struct P { x } fn main( -- ) { }", "struct P { x: } fn main( -- ) { }",
				 "struct P { x:i64 = } fn main( -- ) { }"}) {
		Qd::Ast ast;
		ast.generate(source, false, nullptr);
		ASSERT(ast.errorCount() == 1, source);
	}
}

TEST(StrayTokenInFunctionTypeIsAnError) {
	const char* sources[] = {
			// Found by fuzz_formatter: braces and the ends of a comment inside a nested type
			"fn n(){fn(--a:fn((I)I--a:fn((I/t P{}s/pub*\n%/}rI */\nfI)I){}}",
			"fn n(){fn(--a:fn((i64)){}}",
			"fn n(){fn(--a:fn(}){}}",
			"type F = fn(i64 - i64)",
			"type F = fn(i64 -- i64 -- i64)",
			"type F = fn(.a --)",
			"type F = fn(x: --)",
			"type F = fn(m:: --)",
			"type F = fn(5 --)",
			"type F = fn(i64 --",
	};
	for (const char* src : sources) {
		Qd::Ast ast;
		ast.generate(src, false, nullptr);
		ASSERT(ast.hasErrors(), src);
	}
}

TEST(FunctionTypeNestedTooDeeplyIsAnError) {
	for (const size_t depth : {size_t{60}, size_t{100000}}) {
		std::string src = "type F = ";
		for (size_t i = 0; i < depth; i++) {
			src += "fn(";
		}
		src += "--" + std::string(depth, ')') + "\n";
		Qd::Ast ast;
		ast.generate(src.c_str(), false, nullptr);
		ASSERT(ast.hasErrors() == (depth > 64), "only a pathological depth is refused");
	}
}

TEST(DeferWithoutABlockIsAnError) {
	Qd::Ast ast;
	const char* src = "fn main() {\n\tdefer\n}";
	ast.generate(src, false, nullptr);

	ASSERT(ast.hasErrors(), "'defer' without a block must be reported");
}

TEST(UnterminatedStructConstructionIsAnError) {
	Qd::Ast ast;
	const char* src = "var g = r{";
	ast.generate(src, false, nullptr);

	ASSERT(ast.hasErrors(), "a struct construction that reaches end of file must be reported");
}

TEST(UnterminatedEnumOrStructIsOneError) {
	for (const char* source : {"enum E {", "enum E { A\nB", "enum E { A = 5", "enum E { A = ", "enum E { A // }",
				 "enum E { A\nfn main() { }", "struct P {", "struct P { x:i64", "struct P { x:i64 = 5",
				 "struct P { x:i64 // }", "struct P { x: }", "struct P { x }", "struct P<T> { x:T"}) {
		Qd::Ast ast;
		ast.generate(source, false, nullptr);
		ASSERT(ast.errorCount() == 1, source);
	}
}

TEST(BraceInTypeArgumentsIsAnError) {
	Qd::Ast ast;
	const char* src = "fn i(){def(i<}>--){}}";
	ast.generate(src, false, nullptr);

	ASSERT(ast.hasErrors(), "a brace in a type argument list must be reported");
}

// The two places type arguments are written, a declared type and a construction, take the same
// arguments and refuse the same ones
TEST(TypeArgumentsAreWholeTypes) {
	const char* valid[] = {"i64", "i64,str", "[]i64", "[][]mod::T", "mod::T", "fn(i64 -- i64)", "Box<[]i64>, str", "?T",
			"?Box<i64>", "[]?mod::Box<[]str,?T>", "fn([]i64 Box<fn(mod::T<[]str> -- )> -- )"};
	const char* invalid[] = {
			"", "i64 str", "i64,", ",i64", "[4]i64", "(i64)", "-i64", "mod::", "mod:T", "5", "fn(mod::T<i64 str> -- )"};
	auto fails = [](const char* args, bool construction) {
		const std::string type = std::string("Box<") + args + ">";
		const std::string src =
				construction ? "fn f( -- ) { " + type + " { v = 1 } drop }" : "def f(b:" + type + " -- ) { b drop }";
		Qd::Ast ast;
		ast.generate(src.c_str(), false, nullptr);
		return ast.hasErrors();
	};
	for (const char* args : valid) {
		ASSERT(!fails(args, false), args);
		ASSERT(!fails(args, true), args);
	}
	for (const char* args : invalid) {
		ASSERT(fails(args, false), args);
		ASSERT(fails(args, true), args);
	}
	// Only a signature has comments in it
	ASSERT(!fails("/* c */ i64", false), "a comment in a signature's type arguments");
	ASSERT(fails("/* c */ i64", true), "a comment in a construction's type arguments");
}

// `next:?Node<T>` stopped at the `<`, reported as a missing ':'
TEST(NullableFieldKeepsItsTypeArguments) {
	Qd::Ast ast;
	Qd::IAstNode* root = ast.generate("struct Node<T> { v:T next:?Node<T> all:[]?m::Pair<T, []str> }", false, nullptr);

	ASSERT(root != nullptr && !ast.hasErrors(), "a nullable generic struct must parse");
	ASSERT(root->childCount() == 1, "one declaration");
	const auto* decl = static_cast<const Qd::AstNodeStructDeclaration*>(root->child(0));
	ASSERT(decl->fields().size() == 3, "three fields");
	ASSERT(decl->fields()[1]->typeName() == "?Node<T>", "the struct keeps its type argument");
	ASSERT(decl->fields()[2]->typeName() == "[]?m::Pair<T,[]str>", "so does a qualified one in an array");
}

// `*T` was the spelling of `?T`: wherever a type stands, one error that names the new one
TEST(OldNullableSpellingIsOneError) {
	const std::pair<const char*, const char*> sources[] = {
			{"struct N { v:i64 next:*N }", "`*N` is now written `?N`"},
			{"struct N { v:i64 next:*N = null w:i64 }", "`*N` is now written `?N`"},
			{"struct N { all:[]*m::Pair<T, []str> }", "`*m::Pair<T,[]str>` is now written `?m::Pair<T,[]str>`"},
			{"struct N { b:Box<*T> }", "`*T` is now written `?T`"},
			{"type P = *N", "`*N` is now written `?N`"},
			{"fn f(n:*N -- ) { drop }", "`*N` is now written `?N`"},
			{"var g:*N = null", "`*N` is now written `?N`"},
	};
	for (const auto& [src, message] : sources) {
		Qd::Ast ast;
		ast.generate(src, false, nullptr);
		ASSERT(ast.errorCount() == 1, src);
		ASSERT(ast.getErrors()[0].message == message, src);
	}

	Qd::Ast product;
	product.generate("fn f(a:i64 b:i64 -- c:i64) { * }\nfn g( -- r:i64)! { 2 3 * h? * }", false, nullptr);
	ASSERT(!product.hasErrors(), "a multiplication and a `?` after a call are no types");
}

// `a = m::Box<i64> { ... }` did not take the '<' as type arguments, so the inner '}' closed the outer
// construction. A '<' that opens none is still a comparison or a field read.
TEST(QualifiedGenericAsFieldValue) {
	const char* valid[] = {"m::Box<i64> { v = 1 }", "m::Pair<i64, []str> { a = 1 b = c }",
			"m::Box<m::Box<i64>> { v = m::Box<i64> { v = 1 } }", "Box<i64> { v = 1 }", "m::Max < x", "m::Max <= x",
			"Max < x", "Max <= x", "m::Origin <<x", "Origin <<x"};
	const char* invalid[] = {"m::Box<i64>", "Box<i64>", "m::Box<> { v = 1 }"};
	auto fails = [](const char* value) {
		Qd::Ast ast;
		const std::string src = std::string("fn f() { H { a = ") + value + " b = 2 } -> h }";
		Qd::IAstNode* root = ast.generate(src.c_str(), false, nullptr);
		return root == nullptr || ast.hasErrors();
	};
	for (const char* value : valid) {
		ASSERT(!fails(value), value);
	}
	for (const char* value : invalid) {
		ASSERT(fails(value), value);
	}
}

// A lone '=' was skipped without an error, and so was a '!' that no name takes.
TEST(StrayEqualsAndBangAreErrors) {
	auto fails = [](const std::string& body) {
		Qd::Ast ast;
		const std::string src = "fn f() { " + body + " }";
		Qd::IAstNode* root = ast.generate(src.c_str(), false, nullptr);
		return root == nullptr || ast.hasErrors();
	};
	for (const char* body : {"4 x = drop", "= 4", "4 x = = drop", "4 x === drop", "! 4", "[1 = 2]"}) {
		ASSERT(fails(body), body);
		ASSERT(fails(std::string("1 if { ") + body + " }"), body);
	}
	for (const char* body :
			{"4 x == drop", "4 x== drop", "4 x != drop", "4 x!= drop", "4 m::x!= drop", "x!", "m::x?"}) {
		ASSERT(!fails(body), body);
		ASSERT(!fails(std::string("1 if { ") + body + " }"), body);
	}
}

// `x!=` was read as `x!` and a stray '='.
TEST(NotEqualsHardAgainstANameIsAComparison) {
	for (const char* name : {"x", "m::x", "m::E::V"}) {
		for (const bool nested : {false, true}) {
			for (const bool compares : {false, true}) {
				Qd::Ast ast;
				const std::string body = std::string(name) + (compares ? "!=" : "!");
				const std::string src = nested ? "fn f() { loop { " + body + " } }" : "fn f() { " + body + " }";
				Qd::IAstNode* root = ast.generate(src.c_str(), false, nullptr);
				ASSERT(root != nullptr && !ast.hasErrors(), src.c_str());
				Qd::IAstNode* block = root->child(0)->child(0);
				if (nested) {
					block = static_cast<Qd::AstNodeLoopStatement*>(block->child(0))->body();
				}
				ASSERT(block->childCount() == (compares ? 2u : 1u), src.c_str());
				Qd::IAstNode* node = block->child(0);
				const bool aborts = node->type() == Qd::IAstNode::Type::IDENTIFIER
											? static_cast<Qd::AstNodeIdentifier*>(node)->abortOnError()
											: static_cast<Qd::AstNodeScopedIdentifier*>(node)->abortOnError();
				ASSERT(aborts == !compares, src.c_str());
				if (compares) {
					ASSERT(block->child(1)->type() == Qd::IAstNode::Type::INSTRUCTION, src.c_str());
					ASSERT(static_cast<Qd::AstNodeInstruction*>(block->child(1))->name() == "!=", src.c_str());
				}
			}
		}
	}
}

// `<=` was read as `<` and its '=' skipped, as was every token the field value parser did not know.
TEST(OperatorsInAFieldValue) {
	const struct {
		const char* value;
		std::vector<std::string> names;
	} valid[] = {{"3 x <=", {"<="}}, {"3 x >=", {">="}}, {"3 x ==", {"=="}}, {"3 x !=", {"!="}}, {"3 x!=", {"!="}},
			{"3 m::x!=", {"!="}}, {"3 4==", {"=="}}, {"3 x <", {"<"}}, {"3 x >", {">"}}, {"9 6 2 / >", {"/", ">"}},
			{"9 6 2 / <=", {"/", "<="}}, {"f call! 3 ==", {"call", "=="}}};

	for (const auto& c : valid) {
		Qd::Ast ast;
		const std::string src = std::string("fn f() { H { a = ") + c.value + " b = 2 } -> h }";
		Qd::IAstNode* root = ast.generate(src.c_str(), false, nullptr);
		ASSERT(root != nullptr && !ast.hasErrors(), c.value);
		auto* construct = static_cast<Qd::AstNodeStructConstruction*>(root->child(0)->child(0)->child(0));
		ASSERT(construct->fieldInits().size() == 2, c.value);
		std::vector<std::string> names;
		for (const auto& node : construct->fieldInits()[0].valueNodes) {
			if (node->type() == Qd::IAstNode::Type::INSTRUCTION) {
				names.push_back(static_cast<const Qd::AstNodeInstruction*>(node.get())->name());
			}
		}
		ASSERT(names == c.names, c.value);
	}
	for (const char* body : {"a = 3 = ", "a = 3 ! ", "a = 3 @ ", "a = 3 ) ", "a = 3 ; ", "a = 3 -> x ", "a = x << 1 ",
				 "a = x >> 1 ", "a == 1 "}) {
		Qd::Ast ast;
		const std::string src = std::string("fn f() { H { ") + body + "} -> h }";
		Qd::IAstNode* root = ast.generate(src.c_str(), false, nullptr);
		ASSERT(root == nullptr || ast.hasErrors(), body);
	}
}

// `n = m::Color::Green` read only `m::Color`. A `::` with no name after it swallowed the token that
// follows, in a field value and elsewhere.
TEST(QualifiedEnumVariant) {
	auto fails = [](const std::string& body) {
		Qd::Ast ast;
		Qd::IAstNode* root = ast.generate(("fn f() { " + body + " }").c_str(), false, nullptr);
		return root == nullptr || ast.hasErrors();
	};
	for (const char* value : {"m::Color::Green", "m::Color::Green 1 +", "m::Color::Green m::Color::Red !="}) {
		ASSERT(!fails(value), value);
		ASSERT(!fails(std::string("H { a = ") + value + " b = 2 } -> h"), value);
	}
	ASSERT(!fails("1 switch { m::Color::Green { } m::Color::Red{ } m::Limit { } _ { } }"), "as a case value");
	for (const char* value : {"m::Color::", "m::Color::1"}) {
		ASSERT(fails(std::string(value) + " }"), value);
		ASSERT(fails(std::string("if { ") + value + " }"), value);
		ASSERT(fails(std::string("H { a = ") + value + " } } -> h"), value);
		ASSERT(fails(std::string("1 switch { ") + value + " { } _ { } }"), value);
	}

	Qd::Ast ast;
	Qd::IAstNode* root = ast.generate("fn f() { H { a = m::Color::Green } -> h }", false, nullptr);
	ASSERT(root != nullptr && !ast.hasErrors(), "parses");
	const Qd::AstNodeScopedIdentifier* found = nullptr;
	std::vector<const Qd::IAstNode*> pending = {root};
	while (!pending.empty()) {
		const Qd::IAstNode* node = pending.back();
		pending.pop_back();
		if (node->type() == Qd::IAstNode::Type::SCOPED_IDENTIFIER) {
			found = static_cast<const Qd::AstNodeScopedIdentifier*>(node);
		}
		for (size_t i = 0; i < node->childCount(); i++) {
			pending.push_back(node->child(i));
		}
	}
	ASSERT(found != nullptr, "the field value is one scoped name");
	ASSERT(found->scope() == "m" && found->name() == "Color::Green", "with all three parts");
}

// A field value had an array reader of its own, which skipped the tokens it did not know.
TEST(ArrayLiteralInAFieldValue) {
	auto fails = [](const std::string& body) {
		Qd::Ast ast;
		Qd::IAstNode* root = ast.generate(("fn f() { " + body + " }").c_str(), false, nullptr);
		return root == nullptr || ast.hasErrors();
	};
	for (const char* value : {"[m::Color::Green 2]", "[m::x]", "[[x m::y] [1]]", "[P { x = 1 } m::P { x = 2 }]", "[]",
				 "[4]i64", "[1 /* c */ 2]"}) {
		ASSERT(!fails(std::string(value) + " -> h"), value);
		ASSERT(!fails(std::string("H { a = ") + value + " b = 2 } -> h"), value);
	}
	for (const char* value : {"[1, 2]", "[m:: 2]", "[1 ; 2]", "[1 }", "[[1 }"}) {
		ASSERT(fails(std::string(value) + " -> h"), value);
		ASSERT(fails(std::string("H { a = ") + value + " b = 2 } -> h"), value);
	}
}

// A default had a reader of its own, which took one identifier and nothing qualified.
TEST(StructFieldDefaults) {
	auto fails = [](const std::string& value) {
		Qd::Ast ast;
		Qd::IAstNode* root = ast.generate(("struct S { a:i64 = " + value + " b:i64 = 2 }").c_str(), false, nullptr);
		return root == nullptr || ast.hasErrors();
	};
	for (const char* value : {"1", "-1", "\"s\"", "true", "null", "x", "m::x", "E::A", "m::E::A", "[]", "[]i64",
				 "[4]i64", "[m::E::A 2]", "[[x m::y] [1]]", "[1 /* c */ 2]"}) {
		ASSERT(!fails(value), value);
	}
	for (const char* value : {"", "m::", "m::E::", "[1, 2]", "[m:: 2]", "[1", "break", "dup", "P { x = 1 }"}) {
		ASSERT(fails(value), value);
	}
}

TEST(DeeplyNestedTypeArgumentsAreAnError) {
	for (const char* level : {"A<", "A<fn(", "fn(m::A<"}) {
		std::string src = "def f(b:";
		for (int i = 0; i < 100000; i++) {
			src += level;
		}
		Qd::Ast ast;
		ast.generate(src.c_str(), false, nullptr);

		ASSERT(ast.hasErrors(), "type arguments nested past the limit must be reported");
	}
}

TEST(AmpersandWithoutAFunctionNameIsAnError) {
	Qd::Ast ast;
	const char* src = "fn t(){p{&}}}";
	ast.generate(src, false, nullptr);

	ASSERT(ast.hasErrors(), "'&' with no function name after it must be reported");
}

TEST(BraceAsAParameterTypeIsAnError) {
	Qd::Ast ast;
	const char* src = "fn a(){def(n:}--){}}";
	ast.generate(src, false, nullptr);

	ASSERT(ast.hasErrors(), "a parameter type that is not a type name must be reported");
}

TEST(ArrayParameterTypeStillParses) {
	Qd::Ast ast;
	const char* src = "def f(x:[]i64 -- r:i64) { x len }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(!ast.hasErrors(), "a well-formed []T parameter must still parse");
}

TEST(BareDollarIsAnError) {
	Qd::Ast ast;
	const char* src = "fn s(){$//f{\n}}";
	ast.generate(src, false, nullptr);

	ASSERT(ast.hasErrors(), "'$' not followed by a string must be reported");
}

TEST(StringInterpolationStillParses) {
	Qd::Ast ast;
	const char* src = "fn s() {\n\t42 -> n\n\t$\"n is {n}\" print nl\n}";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(!ast.hasErrors(), "a well-formed interpolated string must still parse");
}

TEST(GenericTypeParameterStillParses) {
	Qd::Ast ast;
	const char* src = "def f(b:Box<i64> -- r:i64) { b <<v }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(!ast.hasErrors(), "a well-formed generic parameter must still parse");
}

TEST(ScopeOperatorWithoutANameIsAnError) {
	Qd::Ast ast;
	const char* src = "fn m(){i::}}";
	ast.generate(src, false, nullptr);

	ASSERT(ast.hasErrors(), "'::' with no name after it must be reported");
}

TEST(ParseErrorsComeBackInSourceOrder) {
	Qd::Ast ast;
	// The unterminated string is only detected once the file has been read, well after
	// the missing '}' has been reported, so it has to be sorted back into place.
	const char* src = "fn main() {\n\t\"abc\n";
	ast.generate(src, false, nullptr);

	const auto& errors = ast.getErrors();
	ASSERT(errors.size() >= 2, "both the unterminated string and the missing '}' are reported");
	for (size_t i = 1; i < errors.size(); i++) {
		bool ordered = errors[i - 1].line < errors[i].line ||
					   (errors[i - 1].line == errors[i].line && errors[i - 1].column <= errors[i].column);
		ASSERT(ordered, "errors must be reported in source order");
	}
}

static const Qd::IAstNode* findNode(const Qd::IAstNode* node, Qd::IAstNode::Type type) {
	if (!node || node->type() == type) {
		return node;
	}
	for (size_t i = 0; i < node->childCount(); i++) {
		if (const Qd::IAstNode* found = findNode(node->child(i), type)) {
			return found;
		}
	}
	return nullptr;
}

TEST(PositionsAfterNonAsciiText) {
	// The scanner counts characters and the line map bytes
	for (const char* src : {"// \u00e5\u00e5\u00e5\u00e5\u00e5\u00e5\u00e5\u00e5\nfn m() {\n\t[1 2] &m\n}\n",
				 "#!\u00e5\u00e5\u00e5\u00e5\u00e5\u00e5\u00e5\u00e5\nfn m() {\n\t[1 2] &m\n}\n"}) {
		Qd::Ast ast;
		const Qd::IAstNode* root = ast.generate(src, false, nullptr);
		const Qd::IAstNode* array = findNode(root, Qd::IAstNode::Type::ARRAY_LITERAL);
		const Qd::IAstNode* pointer = findNode(root, Qd::IAstNode::Type::FUNCTION_POINTER_REFERENCE);

		ASSERT(array && pointer, "both nodes should be found");
		ASSERT(array->line() == 3 && array->column() == 2, "the array literal is at 3:2");
		ASSERT(pointer->line() == 3 && pointer->column() == 8, "the function pointer is at 3:8");
	}
}

TEST(ScopedIdentifierStillParses) {
	Qd::Ast ast;
	const char* src = "fn m() { math::abs }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(!ast.hasErrors(), "a well-formed scoped identifier must still parse");
}

// Float literal spelling (spec 2.3.4)

TEST(FloatLiteralSpellingsThatRead) {
	const char* accepted[] = {"0.5", "3.14", "-0.5", "1e3", "1E3", "1e+3", "1.5e-3", "-2.5E10", "1e-300",
			"1.7976931348623157e+308", "2.2250738585072014e-308", "42"};
	for (const char* text : accepted) {
		double value = 0.0;
		ASSERT(Qd::readFloatLiteral(text, value) == std::errc(), text);
	}

	double value = 0.0;
	ASSERT(Qd::readFloatLiteral("1e3", value) == std::errc() && value == 1000.0, "1e3 is one thousand");
	ASSERT(Qd::readFloatLiteral("-1.5e-3", value) == std::errc() && value == -0.0015, "-1.5e-3 reads exactly");
}

TEST(FloatLiteralSpellingsThatDoNot) {
	// A point with nothing on one side of it, an exponent with no digits, and the
	// separators and hex floats the language has not got.
	const char* rejected[] = {".5", "-.5", "5.", "1.", "1e", "1e+", "1.2.3", "1_000.5", "0x1p3", "", "1f", "e3"};
	for (const char* text : rejected) {
		double value = 0.0;
		ASSERT(Qd::readFloatLiteral(text, value) == std::errc::invalid_argument, text);
	}
}

TEST(FloatLiteralRange) {
	double value = 0.0;
	ASSERT(Qd::readFloatLiteral("1e400", value) == std::errc::result_out_of_range, "1e400 has no f64 to land in");
	ASSERT(Qd::readFloatLiteral("-1e400", value) == std::errc::result_out_of_range, "and neither has -1e400");
	// Underflow is ordinary arithmetic: it lands on a subnormal or on zero.
	ASSERT(Qd::readFloatLiteral("1e-320", value) == std::errc() && value > 0.0, "1e-320 is a subnormal, not an error");
	ASSERT(Qd::readFloatLiteral("1e-400", value) == std::errc() && value == 0.0, "1e-400 underflows to zero");
}

TEST(D128LiteralSpellings) {
	const char* accepted[] = {"0.1d", "42d", "-7d", "1e3d", "-1.5e-300d", "0.000d",
			"9.999999999999999999999999999999999e6144d", "1e-9999d", "123456789012345678901234567890123456789d"};
	for (const char* text : accepted) {
		std::string digits;
		ASSERT(Qd::readD128Literal(text, digits) == std::errc(), text);
	}

	std::string digits;
	ASSERT(Qd::readD128Literal("-1.5e-3d", digits) == std::errc() && digits == "-1.5e-3",
			"the digits come back without the d");

	const char* rejected[] = {"d", ".5d", "5.d", "1e+d", "1.2.3d", "0b10d", "0x10d", "1.5", "1dd", "1_0d"};
	for (const char* text : rejected) {
		std::string out;
		ASSERT(Qd::readD128Literal(text, out) == std::errc::invalid_argument, text);
	}
}

TEST(D128LiteralRange) {
	std::string digits;
	ASSERT(Qd::readD128Literal("1e6145d", digits) == std::errc::result_out_of_range, "past the largest exponent");
	ASSERT(Qd::readD128Literal("10e6144d", digits) == std::errc::result_out_of_range,
			"the leading digit decides, not e");
	ASSERT(Qd::readD128Literal("0.001e6147d", digits) == std::errc(), "and so it can come back in range");
	ASSERT(Qd::readD128Literal("9.9999999999999999999999999999999995e6144d", digits) == std::errc::result_out_of_range,
			"34 nines and a 5 round up past the limit");
	ASSERT(Qd::readD128Literal("9.9999999999999999999999999999999994e6144d", digits) == std::errc(),
			"and a 4 rounds down to the largest finite value");
	ASSERT(Qd::readD128Literal("0e999999d", digits) == std::errc(), "zero has no magnitude to overflow");
}

TEST(D128LiteralTextRecognition) {
	ASSERT(Qd::isD128LiteralText("1.5d"), "a d makes a d128");
	ASSERT(Qd::isD128LiteralText("42d"), "an integer spelling too");
	ASSERT(!Qd::isD128LiteralText("1.5"), "no d, no d128");
	ASSERT(!Qd::isFloatLiteralText("1.5d"), "and a d128 is not an f64");
	ASSERT(!Qd::isD128LiteralText("\"1d\""), "a string is a string");
}

TEST(FloatLiteralTextRecognition) {
	ASSERT(Qd::isFloatLiteralText("1.5"), "a point makes a float");
	ASSERT(Qd::isFloatLiteralText("1e3"), "an exponent makes a float");
	ASSERT(Qd::isFloatLiteralText("-1E3"), "sign and all");
	ASSERT(!Qd::isFloatLiteralText("1000"), "digits alone are an integer");
	ASSERT(!Qd::isFloatLiteralText("0xE1"), "the E of a hex literal is a digit");
	ASSERT(!Qd::isFloatLiteralText("-0xE1"), "sign and all");
	ASSERT(!Qd::isFloatLiteralText("0b1011"), "binary literals are integers");
	ASSERT(!Qd::isFloatLiteralText(""), "nothing is not a float");
}

TEST(ExponentLiteralParsesAsFloat) {
	Qd::Ast ast;
	const char* src = "fn m() { 1e3 print }";
	Qd::IAstNode* root = ast.generate(src, false, nullptr);

	ASSERT(root != nullptr, "root should not be null");
	ASSERT(!ast.hasErrors(), "exponent notation is a float literal, not a parse error");
}

TEST(DecrementHardAgainstANumber) {
	// `--2` is `--` and then 2, as `-- 2` is; the second '-' is not the sign of the number.
	for (const char* src : {"fn m() { 5 --2 }", "fn m() { 5 -- 2 }"}) {
		Qd::Ast ast;
		Qd::IAstNode* root = ast.generate(src, false, nullptr);
		ASSERT(root != nullptr && !ast.hasErrors(), src);
		Qd::IAstNode* body = root->child(0)->child(0);
		ASSERT(body != nullptr && body->childCount() == 3, "the number after the decrement is kept");
	}

	// So a malformed number is refused with or without the space.
	for (const char* src : {"fn m() { 5 --2e }", "fn m() { 5 -- 2e }", "fn m() { 5 --0x }", "fn m() { 5 -- 0x }"}) {
		Qd::Ast ast;
		ast.generate(src, false, nullptr);
		ASSERT(ast.hasErrors(), src);
	}
}

TEST(DigitSeparatorsAreNotANumber) {
	// The language has no digit separator: a `_` is an identifier character, so `1_000` is
	// the integer 1 followed by `_000`, and neither reader takes the spelling as a number.
	const char* rejected[] = {"1_000", "1_000_000", "-1_500", "0xdead_beef", "0b1010_1010", "1_", "_1", "1__0"};
	for (const char* text : rejected) {
		int64_t integer = 0;
		ASSERT(Qd::readIntegerLiteral(text, integer) != std::errc(), text);
	}

	double value = 0.0;
	ASSERT(Qd::readFloatLiteral("1_000.5", value) == std::errc::invalid_argument, "nor is 1_000.5 a float");
	ASSERT(Qd::readFloatLiteral("1_0e1_0", value) == std::errc::invalid_argument, "nor 1_0e1_0");
}

TEST(BlankCommentsKeepsOffsets) {
	struct Case {
		const char* source;
		const char* comments; // blanked
		const char* strings;  // blanked as well
	};

	const Case cases[] = {
			{"", "", ""},
			{"a // {\nb", "a     \nb", "a     \nb"},
			{"a /* { /* } */ { */ b", "a                   b", "a                   b"},
			{"a /* {\n} */ b", "a     \n     b", "a     \n     b"},
			{"\"http://x\" }", "\"http://x\" }", "\"        \" }"},
			{"\"/* {\" }", "\"/* {\" }", "\"    \" }"},
			{"\"\\\\\" { \"}\"", "\"\\\\\" { \"}\"", "\"  \" { \" \""},
			{"\"\\\"{\" }", "\"\\\"{\" }", "\"   \" }"},
			{"\"a\n{\" }", "\"a\n{\" }", "\" \n \" }"},
			{"/* \" */ {", "        {", "        {"},
			{"a /* {", "a     ", "a     "},
			{"\"{\\", "\"{\\", "\"  "},
	};
	for (const Case& c : cases) {
		ASSERT(Qd::blankComments(c.source) == c.comments, c.source);
		ASSERT(Qd::blankComments(c.source, true) == c.strings, c.source);
	}
}

int main() {
	return UC_PrintResults();
}
