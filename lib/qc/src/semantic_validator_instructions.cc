// Instruction type checking for semantic validator
// Extracted from semantic_validator_typecheck.cc for maintainability

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <quadrate/qc/ast_node.h>
#include <quadrate/qc/ast_node_function.h>
#include <quadrate/qc/ast_node_instruction.h>
#include <quadrate/qc/ast_node_literal.h>
#include <quadrate/qc/instructions.h>
#include <quadrate/qc/numeric_literal.h>
#include <quadrate/qc/semantic_validator.h>
#include <quadrate/qc/string_literal.h>

namespace Qd {

#include "semantic_validator_internal.h"

	namespace {
		// The node that follows this one in its parent block, or nullptr. A fallible call's
		// next sibling is what the rule against an `if` straight after it is about.
		IAstNode* nextSiblingOf(IAstNode* node) {
			if (!node) {
				return nullptr;
			}
			IAstNode* parent = node->parent();
			if (!parent) {
				return nullptr;
			}
			for (size_t i = 0; i + 1 < parent->childCount(); i++) {
				if (parent->child(i) == node) {
					return parent->child(i + 1);
				}
			}
			return nullptr;
		}

		// The node before this one in its parent block, or nullptr
		IAstNode* previousSiblingOf(IAstNode* node) {
			if (!node || !node->parent()) {
				return nullptr;
			}
			IAstNode* parent = node->parent();
			for (size_t i = 1; i < parent->childCount(); i++) {
				if (parent->child(i) == node) {
					return parent->child(i - 1);
				}
			}
			return nullptr;
		}

		// What the runtime takes as an operand of a builtin
		enum class Operands {
			Integer, // i64 only
			Real,	 // i64 or f64
			Numeric, // i64, f64 or d128
		};

		// Whether a value of this type is known to be refused. A type still open is left to the
		// runtime's own check.
		bool operandRejected(StackValueType type, Operands takes) {
			switch (type) {
			case StackValueType::STRING:
			case StackValueType::PTR:
				return true;
			case StackValueType::FLOAT:
				return takes == Operands::Integer;
			case StackValueType::D128:
				return takes != Operands::Numeric;
			default:
				return false;
			}
		}

		// The error for the top `arity` values when one of them is refused, or "" when none is
		std::string operandTypeError(
				const char* name, size_t arity, Operands takes, const std::vector<StackValueType>& typeStack) {
			bool rejected = false;
			std::string got;
			for (size_t i = 0; i < arity; i++) {
				const StackValueType type = typeStack[typeStack.size() - arity + i];
				rejected = rejected || operandRejected(type, takes);
				if (i > 0) {
					got += i + 1 == arity ? " and " : ", ";
				}
				got += stackValueTypeToString(type);
			}
			if (!rejected) {
				return "";
			}
			const char* expected = takes == Operands::Integer ? "integer"
								   : takes == Operands::Real  ? "int or float"
															  : "numeric";
			return std::string("Type error in '") + name + "': Expected " + expected +
				   (arity == 1 ? " type, got " : " types, got ") + got;
		}

		// A builtin that takes `arity` values and leaves one int
		struct SimpleBuiltin {
			const char* name;
			size_t arity;
			Operands takes;
		};

		const SimpleBuiltin kSimpleBuiltins[] = {
				// Logical and, or, and the bitwise forms behind the bits module
				{"and", 2, Operands::Integer},
				{"or", 2, Operands::Integer},
				{"__and", 2, Operands::Integer},
				{"__or", 2, Operands::Integer},
				{"__xor", 2, Operands::Integer},
				// Shifts behind bits::shl and bits::shr
				{"__shl", 2, Operands::Integer},
				{"__shr", 2, Operands::Integer},
				// Logical 'not', the bitwise form behind the bits module, and 'ok' and 'fail',
				// which test a fallible call's status
				{"not", 1, Operands::Integer},
				{"__not", 1, Operands::Integer},
				{"ok", 1, Operands::Integer},
				{"fail", 1, Operands::Integer},
				// within ( value min max -- flag )
				{"within", 3, Operands::Real},
		};

		const SimpleBuiltin* findSimpleBuiltin(const char* name) {
			for (const SimpleBuiltin& b : kSimpleBuiltins) {
				if (strcmp(name, b.name) == 0) {
					return &b;
				}
			}
			return nullptr;
		}

		// Pop `arity` values and push one int. The struct-type stack is popped only when it holds
		// all `arity` slots, as each of these words did by hand.
		void popNPushInt(
				size_t arity, std::vector<StackValueType>& typeStack, std::vector<std::string>& structTypeStack) {
			typeStack.resize(typeStack.size() - arity);
			if (structTypeStack.size() >= arity) {
				structTypeStack.resize(structTypeStack.size() - arity);
			}
			typeStack.push_back(StackValueType::INT);
			structTypeStack.push_back("");
		}
	}

	void SemanticValidator::typeCheckInstruction(IAstNode* node, const char* name,
			std::vector<StackValueType>& typeStack, std::vector<std::string>& structTypeStack) {
		const std::vector<StackValueType> before = typeStack;
		typeCheckInstructionInternal(node, name, typeStack, structTypeStack, true);
		// What it took is what changed: the slots past the part of the stack it left alone. A
		// type that could be a string counts as one. A check that knew a type to be still open --
		// a `fn { }` body inferred before it is checked where it runs -- says nothing either way.
		if (node && node->type() == IAstNode::Type::INSTRUCTION) {
			size_t kept = 0;
			while (kept < before.size() && kept < typeStack.size() && before[kept] == typeStack[kept]) {
				kept++;
			}
			bool anyString = false;
			bool open = false;
			for (size_t i = kept; i < before.size(); i++) {
				const StackValueType t = before[i];
				open = open || t == StackValueType::UNKNOWN || t == StackValueType::TYPEVAR;
				anyString = anyString || t == StackValueType::STRING || t == StackValueType::PTR ||
							t == StackValueType::ANY;
			}
			if (anyString || !open) {
				static_cast<AstNodeInstruction*>(node)->noteOperands(anyString);
			}
		}
	}

	void SemanticValidator::typeCheckInstructionInternal(IAstNode* node, const char* name,
			std::vector<StackValueType>& typeStack, std::vector<std::string>& structTypeStack, bool reportErrors) {
		// Freestanding mode: reject builtins that need libc / hosted I/O.
		// Pure stack/arithmetic/control-flow ops are still allowed.
		if (mFreestandingMode) {
			static const char* kUnsafeBuiltins[] = {"print", "dump", "nl", "panic", "err", nullptr};
			for (size_t i = 0; kUnsafeBuiltins[i] != nullptr; i++) {
				if (strcmp(name, kUnsafeBuiltins[i]) == 0) {
					std::string err = "builtin '" + std::string(name) + "' is not available in --freestanding mode";
					reportErrorConditional(node, err.c_str(), reportErrors);
					return;
				}
			}
		}

		// Words that take N values and leave an int
		if (const SimpleBuiltin* simple = findSimpleBuiltin(name)) {
			if (typeStack.size() < simple->arity) {
				std::string errorMsg = std::string("Type error in '") + name + "': Stack underflow (requires " +
									   std::to_string(simple->arity) + (simple->arity == 1 ? " value)" : " values)");
				reportErrorConditional(node, errorMsg.c_str(), reportErrors);
				return;
			}
			const std::string mismatch = operandTypeError(name, simple->arity, simple->takes, typeStack);
			if (!mismatch.empty()) {
				reportErrorConditional(node, mismatch.c_str(), reportErrors);
			}
			popNPushInt(simple->arity, typeStack, structTypeStack);
			return;
		}

		// panic instruction: ( msg code -- ) sets error flag and returns from function
		// Can only be called inside fallible functions (marked with !)
		if (strcmp(name, "panic") == 0) {
			if (!mCurrentFunctionFallible) {
				reportErrorConditional(node,
						("'panic' can only be used inside fallible functions " + fallibleRemedy()).c_str(),
						reportErrors);
				return;
			}

			// Requires (msg code) on stack
			if (typeStack.size() < 2) {
				reportErrorConditional(
						node, "Type error in 'panic': Stack underflow (requires msg and code)", reportErrors);
				return;
			}
			// A status of 0 is `Ok`, so a failure carrying code 0 would read as a success to
			// every caller that tests it. A code written as a literal is caught here; one
			// computed at run time is caught by the runtime.
			IAstNode* codeNode = previousSiblingOf(node);
			if (codeNode && codeNode->type() == IAstNode::Type::LITERAL) {
				auto* code = static_cast<AstNodeLiteral*>(codeNode);
				int64_t value = 1;
				if (code->literalType() == AstNodeLiteral::LiteralType::BOOL) {
					value = predefinedConstantValue(code->value());
				} else if (code->literalType() == AstNodeLiteral::LiteralType::INTEGER) {
					parseIntegerLiteral(code->value(), value);
				}
				if (value == 0) {
					reportErrorWithHint(node,
							"'panic' with code 0, which is 'Ok': a caller would read the failure as a success",
							"use 'Err' for a generic failure, or a code of your own >= 2");
				}
			}

			// Pop msg and code
			typeStack.pop_back();
			typeStack.pop_back();
			if (structTypeStack.size() >= 2) {
				structTypeStack.pop_back();
				structTypeStack.pop_back();
			}
			return;
		}

		// err instruction: ( -- msg code ) retrieves error info from last failed fallible call
		if (strcmp(name, "err") == 0) {
			// Push msg (string) and code (int)
			typeStack.push_back(StackValueType::STRING);
			structTypeStack.push_back("");
			typeStack.push_back(StackValueType::INT);
			structTypeStack.push_back("");
			return;
		}

		// Increment/decrement: ++, -- (preserve type)
		if (strcmp(name, "++") == 0 || strcmp(name, "--") == 0) {
			if (typeStack.empty()) {
				std::string errorMsg = "Type error in '";
				errorMsg += name;
				errorMsg += "': Stack underflow (requires 1 numeric value)";
				reportErrorConditional(node, errorMsg.c_str(), reportErrors);
				return;
			}

			StackValueType top = typeStack.back();
			if (!isNumericType(top)) {
				std::string errorMsg = "Type error in '";
				errorMsg += name;
				errorMsg += "': Expected numeric type, got ";
				errorMsg += stackValueTypeToString(top);
				reportErrorConditional(node, errorMsg.c_str(), reportErrors);
				return;
			}
			// Type remains the same (already on stack)
			return;
		}
		// Binary arithmetic: + - * /
		else if (strcmp(name, "+") == 0 || strcmp(name, "-") == 0 || strcmp(name, "*") == 0 || strcmp(name, "/") == 0) {
			checkBuiltinArithmetic(node, name, typeStack, structTypeStack, reportErrors);
			return;
		}
		// Comparison: == != < > <= >= (consume 2, produce a flag)
		else if (strcmp(name, "==") == 0 || strcmp(name, "!=") == 0 || strcmp(name, "<") == 0 ||
				 strcmp(name, ">") == 0 || strcmp(name, "<=") == 0 || strcmp(name, ">=") == 0) {
			checkBuiltinComparison(node, name, typeStack, structTypeStack, reportErrors);
			return;
		}
		// Negation: neg (preserve numeric type)
		else if (strcmp(name, "neg") == 0) {
			if (typeStack.empty()) {
				reportErrorConditional(
						node, "Type error in 'neg': Stack underflow (requires 1 numeric value)", reportErrors);
				return;
			}
			const std::string mismatch = operandTypeError(name, 1, Operands::Numeric, typeStack);
			if (!mismatch.empty()) {
				reportErrorConditional(node, mismatch.c_str(), reportErrors);
			}
			// Type stays the same
			return;
		}
		// Type casting: cast<T> (convert to type T)
		else if (strcmp(name, "cast") == 0) {
			checkBuiltinCast(node, typeStack, structTypeStack, reportErrors);
			return;
		}
		// sizeof<T>: the size of a type, known at compile time
		else if (strcmp(name, "sizeof") == 0) {
			if (node->type() == IAstNode::Type::INSTRUCTION &&
					!static_cast<AstNodeInstruction*>(node)->hasTypeParam()) {
				reportErrorConditional(node, "'sizeof' takes a type, not a value: write 'sizeof<i64>'", reportErrors);
				return;
			}
			typeStack.push_back(StackValueType::INT);
			structTypeStack.push_back("");
			return;
		}
		// Raw memory, x86 port I/O and CPU control
		else if (checkBuiltinMachine(node, name, typeStack, structTypeStack, reportErrors)) {
			return;
		}
		// Modulo: % (consume 2 ints, produce int)
		else if (strcmp(name, "%") == 0) {
			if (typeStack.size() < 2) {
				reportErrorConditional(
						node, "Type error in '%': Stack underflow (requires 2 integer values)", reportErrors);
				return;
			}
			const StackValueType b = typeStack[typeStack.size() - 1];
			const StackValueType a = typeStack[typeStack.size() - 2];
			const std::string mismatch = operandTypeError(name, 2, Operands::Integer, typeStack);
			if (a == StackValueType::D128 || b == StackValueType::D128) {
				reportErrorConditionalWithHint(node, "Type error in '%': it is integer-only and does not take d128",
						"use 'decimal::fmod' for the truncating remainder, or 'decimal::remainder' for IEEE's",
						reportErrors);
			} else if (!mismatch.empty()) {
				const bool numeric = isNumericType(a) && isNumericType(b);
				if (numeric) {
					reportErrorConditionalWithHint(
							node, mismatch.c_str(), "use 'math::fmod' for the remainder of two f64s", reportErrors);
				} else {
					reportErrorConditional(node, mismatch.c_str(), reportErrors);
				}
			}
			popNPushInt(2, typeStack, structTypeStack);
			return;
		}
		// Print operations: print, dump
		else if (strcmp(name, "print") == 0 || strcmp(name, "dump") == 0) {
			if (typeStack.empty()) {
				std::string errorMsg = "Type error in '";
				errorMsg += name;
				errorMsg += "': Stack underflow (requires 1 value)";
				reportErrorConditional(node, errorMsg.c_str(), reportErrors);
				return;
			}
			typeStack.pop_back(); // Pop the value
			if (!structTypeStack.empty()) {
				structTypeStack.pop_back();
			}
			return;
		}
		// nl prints a newline and leaves the stack alone
		else if (strcmp(name, "nl") == 0) {
			return;
		}
		// Stack shuffles: dup, dup2, swap, over, pick, nip, drop, rot
		else if (checkBuiltinShuffle(node, name, typeStack, structTypeStack, reportErrors)) {
			return;
		}
		// call - invoke function pointer from stack
		else if (strcmp(name, "call") == 0) {
			checkBuiltinCall(node, typeStack, structTypeStack, reportErrors);
			return;
		}
		// Length: len ( arr -- n ), or a string's length in characters
		else if (strcmp(name, "len") == 0) {
			if (typeStack.empty()) {
				reportErrorConditional(
						node, "Type error in 'len': Stack underflow (requires an array or a string)", reportErrors);
				return;
			}
			StackValueType top = typeStack.back();
			if (top != StackValueType::PTR && top != StackValueType::STRING) {
				std::string errorMsg = "Type error in 'len': Expected an array or a string, got ";
				errorMsg += stackValueTypeToString(top);
				reportErrorConditional(node, errorMsg.c_str(), reportErrors);
				return;
			}
			if (top == StackValueType::PTR && !structTypeStack.empty()) {
				checkArrayOperand(node, "len", "an array or a string", structTypeStack.back(), reportErrors);
			}
			// Pop array, push int (length)
			typeStack.pop_back();
			if (!structTypeStack.empty()) {
				structTypeStack.pop_back();
			}
			typeStack.push_back(StackValueType::INT);
			structTypeStack.push_back("");
			return;
		}
		// __size ( arr|s -- n ) and __at ( arr|s i -- elem ): internal, how a searching combinator
		// reads a subject not known to be an array. Lowering writes them after validation, so
		// this is only for one written by hand.
		else if (strcmp(name, "__size") == 0 || strcmp(name, "__at") == 0) {
			const size_t inputs = strcmp(name, "__at") == 0 ? 2 : 1;
			if (typeStack.size() < inputs) {
				std::string err = std::string("Type error in '") + name + "': Stack underflow";
				reportErrorConditional(node, err.c_str(), reportErrors);
				return;
			}
			for (size_t k = 0; k < inputs; k++) {
				typeStack.pop_back();
				if (!structTypeStack.empty()) {
					structTypeStack.pop_back();
				}
			}
			typeStack.push_back(inputs == 1 ? StackValueType::INT : StackValueType::UNKNOWN);
			structTypeStack.push_back("");
			return;
		}
		// Array access: nth ( arr idx -- elem )
		// Returns element at index, consuming the array reference
		else if (strcmp(name, "nth") == 0) {
			checkBuiltinNth(node, typeStack, structTypeStack, reportErrors);
			return;
		}
		// Array set: set ( arr idx val -- )
		// Sets element at index
		else if (strcmp(name, "set") == 0) {
			checkBuiltinSet(node, typeStack, structTypeStack, reportErrors);
			return;
		}
		// Array append: append ( arr val -- arr' )
		// Appends value to array and returns new array
		else if (strcmp(name, "append") == 0) {
			checkBuiltinAppend(node, typeStack, structTypeStack, reportErrors);
			return;
		}
		// clone - a shallow copy of a struct or an array
		else if (strcmp(name, "clone") == 0) {
			checkBuiltinClone(node, typeStack, structTypeStack, reportErrors);
			return;
		}
		// free - deallocate memory pointed to by a pointer
		else if (strcmp(name, "free") == 0) {
			if (typeStack.empty()) {
				reportErrorConditional(
						node, "Type error in 'free': Stack underflow (requires a struct or an array)", reportErrors);
				return;
			}
			StackValueType top = typeStack.back();
			if (top != StackValueType::PTR) {
				std::string errorMsg = "Type error in 'free': Expected a struct or an array, got ";
				errorMsg += stackValueTypeToString(top);
				reportErrorConditional(node, errorMsg.c_str(), reportErrors);
				return;
			}
			if (reportErrors && !structTypeStack.empty()) {
				warnFreeSkipsRelease(node, structTypeStack.back());
			}
			// Pop the pointer
			typeStack.pop_back();
			// Pop struct type as well
			if (!structTypeStack.empty()) {
				structTypeStack.pop_back();
			}
			return;
		}
		// Unhandled instruction — mark stack as unpredictable
		// so the function output validation is skipped
		mHasUnpredictableStack = true;
	}

	void SemanticValidator::warnFreeSkipsRelease(const IAstNode* node, const std::string& type) {
		const std::string resolved = resolveTypeAliasChain(type);
		const AstNodeFunctionDeclaration* release = findReleaseMethod(resolved);
		// `release` itself may end by freeing the struct
		if (release == nullptr || release->body() == mCurrentFunctionBody || ownsOnlyCountedStorage(resolved)) {
			return;
		}
		reportWarning(node, ("'free' on '" + resolved + "' does not run its 'release' method; use 'release'").c_str());
	}

	const AstNodeFunctionDeclaration* SemanticValidator::findReleaseMethod(const std::string& type) const {
		const std::string base = typeBaseName(type);
		const AstNodeStructDeclaration* structDecl = findStructDeclaration(base);
		auto methodsIt = mStructMethodDecls.find(findMethodStructType(type, "release"));
		if (structDecl == nullptr || methodsIt == mStructMethodDecls.end()) {
			return nullptr;
		}
		const AstNodeFunctionDeclaration* release = methodsIt->second.at("release");

		// Methods are found by the struct's bare name too, so this may be the `release` of a struct
		// of the same name in another module: the struct it was declared for has to be this one.
		const size_t colon = base.rfind("::");
		const std::string bareName = colon == std::string::npos ? base : base.substr(colon + 2);
		bool inModule = false;
		for (const auto& [moduleStruct, decl] : mModuleStructDeclarations) {
			const size_t at = moduleStruct.rfind("::");
			if (at == std::string::npos || moduleStruct.compare(at + 2, std::string::npos, bareName) != 0) {
				continue;
			}
			auto it = mStructMethodDecls.find(moduleStruct);
			if (it == mStructMethodDecls.end()) {
				continue;
			}
			auto methodIt = it->second.find("release");
			if (methodIt == it->second.end() || methodIt->second != release) {
				continue;
			}
			if (decl == structDecl) {
				return release;
			}
			inModule = true;
		}
		if (inModule) {
			return nullptr;
		}
		auto ownIt = mStructDeclarations.find(bareName);
		return ownIt != mStructDeclarations.end() && ownIt->second == structDecl ? release : nullptr;
	}

	// `mem::Slots` is storage for a container that needs no `release`: it is cleared and freed with
	// the last reference to it. A struct built on it is let go of in full by `free`, unless it also
	// holds raw memory or a struct with a `release` of its own.
	bool SemanticValidator::ownsOnlyCountedStorage(const std::string& type) const {
		const std::string base = typeBaseName(type);
		auto it = mStructFieldStructTypes.find(base);
		if (it == mStructFieldStructTypes.end() && base.find("::") == std::string::npos) {
			// A method's signature names its struct without the module: `reset` on a `ct::Vec<i64>`
			// returns a `Vec<T>`
			const AstNodeStructDeclaration* structDecl = findStructDeclaration(base);
			for (const auto& [moduleStruct, decl] : mModuleStructDeclarations) {
				if (decl == structDecl) {
					it = mStructFieldStructTypes.find(moduleStruct);
					break;
				}
			}
		}
		if (it == mStructFieldStructTypes.end()) {
			return false;
		}
		bool hasSlots = false;
		for (const auto& [field, fieldType] : it->second) {
			const std::string held = resolveTypeAliasChain(fieldType);
			if (held == "mem::Slots") {
				hasSlots = true;
			} else if (held == "ptr" || findReleaseMethod(held) != nullptr) {
				return false;
			}
		}
		return hasSlots;
	}

	// Binary arithmetic operations: add, sub, mul, div
	void SemanticValidator::checkBuiltinArithmetic(IAstNode* node, const char* name,
			std::vector<StackValueType>& typeStack, std::vector<std::string>& structTypeStack, bool reportErrors) {
		if (typeStack.size() < 2) {
			std::string errorMsg = "Type error in '";
			errorMsg += name;
			errorMsg += "': Stack underflow (requires 2 numeric values)";
			reportErrorConditional(node, errorMsg.c_str(), reportErrors);
			return;
		}

		StackValueType b = typeStack.back();
		typeStack.pop_back();
		StackValueType a = typeStack.back();
		typeStack.pop_back();
		// Keep structTypeStack in sync
		if (structTypeStack.size() >= 2) {
			structTypeStack.pop_back();
			structTypeStack.pop_back();
		}

		if (a == StackValueType::D128 || b == StackValueType::D128) {
			// d128 meets d128, and an i64, which widens to it exactly: every i64 has at most
			// 19 digits of the 34. An f64 does not mix. Converting one on the quiet would
			// bring in exactly the binary rounding a decimal type is for keeping out:
			// `0.1 0.1d +` would not be 0.2.
			const StackValueType other = (a == StackValueType::D128) ? b : a;
			const bool otherOpen = other == StackValueType::ANY || other == StackValueType::UNKNOWN ||
								   other == StackValueType::TYPEVAR;
			if (other != StackValueType::D128 && other != StackValueType::INT && !otherOpen) {
				std::string errorMsg = "Type error in '";
				errorMsg += name;
				errorMsg += "': d128 does not mix with ";
				errorMsg += stackValueTypeToString(other);
				reportErrorConditionalWithHint(node, errorMsg.c_str(),
						"convert the other operand with 'cast<d128>', or write the literal with a 'd': '2.5d'",
						reportErrors);
			}
			typeStack.push_back(StackValueType::D128);
			structTypeStack.push_back("");
			return;
		}

		// An operand whose type is not known -- an inferred `fn { }`'s input, say -- gives a
		// result whose type is not known either, unless the other is an f64, which wins whatever
		// the first turns out to be. It used to give nothing at all, so the stack lost a value.
		if (a == StackValueType::UNKNOWN || b == StackValueType::UNKNOWN) {
			const StackValueType other = (a == StackValueType::UNKNOWN) ? b : a;
			if (other == StackValueType::STRING || other == StackValueType::PTR) {
				std::string errorMsg = "Type error in '";
				errorMsg += name;
				errorMsg += "': Expected numeric types, got ";
				errorMsg += stackValueTypeToString(other);
				reportErrorConditional(node, errorMsg.c_str(), reportErrors);
			}
			typeStack.push_back(other == StackValueType::FLOAT ? StackValueType::FLOAT : StackValueType::UNKNOWN);
			structTypeStack.push_back("");
			return;
		}

		if (!isNumericType(a) || !isNumericType(b)) {
			std::string errorMsg = "Type error in '";
			errorMsg += name;
			errorMsg += "': Expected numeric types, got ";
			errorMsg += stackValueTypeToString(a);
			errorMsg += " and ";
			errorMsg += stackValueTypeToString(b);
			reportErrorConditional(node, errorMsg.c_str(), reportErrors);
			return;
		}

		// Result is float if either operand is float, otherwise int
		StackValueType result = (a == StackValueType::FLOAT || b == StackValueType::FLOAT) ? StackValueType::FLOAT
																						   : StackValueType::INT;
		typeStack.push_back(result);
		structTypeStack.push_back(""); // Arithmetic result is never a struct
		return;
	}

	// Comparison operations: eq, neq, lt, gt, lte, gte (consume 2, produce int/bool)
	void SemanticValidator::checkBuiltinComparison(IAstNode* node, const char* name,
			std::vector<StackValueType>& typeStack, std::vector<std::string>& structTypeStack, bool reportErrors) {
		if (typeStack.size() < 2) {
			std::string errorMsg = "Type error in '";
			errorMsg += name;
			errorMsg += "': Stack underflow (requires 2 values)";
			reportErrorConditional(node, errorMsg.c_str(), reportErrors);
			return;
		}
		// A d128 compares with a d128, or an i64 widened to one. Against an f64 the answer
		// would come from a conversion nobody asked for, as with the arithmetic above.
		{
			const StackValueType b = typeStack[typeStack.size() - 1];
			const StackValueType a = typeStack[typeStack.size() - 2];
			if ((a == StackValueType::D128) != (b == StackValueType::D128)) {
				const StackValueType other = (a == StackValueType::D128) ? b : a;
				if (other != StackValueType::ANY && other != StackValueType::UNKNOWN &&
						other != StackValueType::TYPEVAR && other != StackValueType::INT) {
					std::string errorMsg = "Type error in '";
					errorMsg += name;
					errorMsg += "': a d128 compares only with a d128 or an i64, not with ";
					errorMsg += stackValueTypeToString(other);
					reportErrorConditionalWithHint(node, errorMsg.c_str(),
							"convert the other operand with 'cast<d128>', or write the literal with a 'd': '2.5d'",
							reportErrors);
				}
			}
		}
		// Pop both operands
		typeStack.pop_back();
		typeStack.pop_back();
		if (structTypeStack.size() >= 2) {
			structTypeStack.pop_back();
			structTypeStack.pop_back();
		}
		// Push result (always int/bool)
		typeStack.push_back(StackValueType::INT);
		structTypeStack.push_back("");
		return;
	}

	// Type casting: cast<T> (convert to type T)
	void SemanticValidator::checkBuiltinCast(IAstNode* node, std::vector<StackValueType>& typeStack,
			std::vector<std::string>& structTypeStack, bool reportErrors) {
		if (typeStack.empty()) {
			reportErrorConditional(node, "Type error in 'cast': Stack underflow (requires 1 value)", reportErrors);
			return;
		}
		// Pop any type, remembering it: a string operand is the one case 'cast' cannot
		// handle honestly (see the rejection below).
		const StackValueType operandType = typeStack.back();
		typeStack.pop_back();
		if (!structTypeStack.empty()) {
			structTypeStack.pop_back();
		}
		// Determine result type from type parameter
		StackValueType resultType = StackValueType::STRING; // default
		if (node->type() == IAstNode::Type::INSTRUCTION) {
			AstNodeInstruction* instr = static_cast<AstNodeInstruction*>(node);
			if (instr->hasTypeParam()) {
				const std::string& typeParam = instr->typeParam();
				// The sized-type rejection is read through `type` aliases -- `type Byte = u8`
				// used to slip past it. An alias of any other type has been replaced by the type:
				// expandAliases.
				const std::string sizedTarget = sizedIntTypeThroughAliases(typeParam);
				if (!sizedTarget.empty()) {
					// `300 cast<u8>` yielded 300: the target named a width and the cast did
					// nothing with it. A cast target is a stack value, which is always 64
					// bits, so there is no width to apply -- mask if that is what is wanted.
					resultType = StackValueType::INT;
					reportErrorConditionalWithHint(node,
							sizedTypeMisuseMessage(typeParam, sizedTarget, "a cast target").c_str(),
							"to keep the low bits, mask: 'value 255 and' for a byte", reportErrors);
				} else if (typeParam == "i64") {
					resultType = StackValueType::INT;
				} else if (typeParam == "f64") {
					resultType = StackValueType::FLOAT;
				} else if (typeParam == "d128") {
					resultType = StackValueType::D128;
				} else if (typeParam == "str") {
					resultType = StackValueType::STRING;
				} else if (typeParam == "ptr") {
					resultType = StackValueType::PTR;
				} else if (isCurrentTypeParam(typeParam)) {
					// `cast<T>` inside a generic: the target is not known here.
					resultType = StackValueType::TYPEVAR;
				} else {
					// Anything else used to fall through to the STRING default in silence:
					// `p cast<Node>` type-checked and produced a string, and the mistake
					// surfaced a long way away as "the value on the stack is string, not a
					// struct". 'cast' offers four targets and a struct is not one of them: a value
					// is a struct when it was declared as one.
					std::string err = "Type error in 'cast': '";
					err += typeParam;
					err += "' is not a type 'cast' converts to";
					if (isStructTypeName(typeParam)) {
						std::string hint = "nothing converts to a struct: declare the value as '";
						hint += typeParam;
						hint += "' where it is bound or passed";
						reportErrorConditionalWithHint(node, err.c_str(), hint.c_str(), reportErrors);
					} else {
						reportErrorConditionalWithHint(
								node, err.c_str(), "'cast' converts between i64, f64, d128, ptr and str", reportErrors);
					}
				}
			}
		}
		// A string cannot be cast to a number. Every other direction 'cast' offers is
		// total -- an int to a float, a float to an int, anything to a string -- but
		// parsing can fail, and this one reported failure as the value 0: "notanumber"
		// cast<i64> and "0" cast<i64> both gave 0, with nothing to tell them apart. It
		// also stopped at the first bad character, so "42abc" silently became 42.
		//
		// strconv already has the honest version of every one of these, fallible, so
		// this direction was a quiet duplicate of an existing API rather than a feature.
		// Removing it rather than making 'cast' fallible keeps 'cast' what it is: a
		// total conversion that never needs its result checked.
		if (operandType == StackValueType::STRING &&
				(resultType == StackValueType::INT || resultType == StackValueType::FLOAT ||
						resultType == StackValueType::D128)) {
			const char* hint = (resultType == StackValueType::INT)
									   ? "use 'strconv::atoi' (or 'strconv::parse_int' for a base), which is fallible: "
										 "'s strconv::atoi if { -> n ... } else { ... }'"
							   : (resultType == StackValueType::FLOAT)
									   ? "use 'strconv::parse_float', which is fallible: "
										 "'s strconv::parse_float if { -> x ... } else { ... }'"
									   : "use 'strconv::parse_d128', which is fallible: "
										 "'s strconv::parse_d128 if { -> x ... } else { ... }'";
			std::string err = "Type error in 'cast': a string cannot be cast to ";
			err += (resultType == StackValueType::INT)	   ? "an integer"
				   : (resultType == StackValueType::FLOAT) ? "a float"
														   : "a d128";
			err += "; parsing can fail and 'cast' has no way to report it";
			reportErrorConditionalWithHint(node, err.c_str(), hint, reportErrors);
		}

		// A d128 is a number that happens to be boxed; the box is not something a program
		// can do anything with, so there is no pointer to cast it to.
		if (operandType == StackValueType::D128 && resultType == StackValueType::PTR) {
			reportErrorConditional(node, "Type error in 'cast': a d128 cannot be cast to ptr", reportErrors);
		}

		typeStack.push_back(resultType);
		structTypeStack.push_back(resultType == StackValueType::PTR ? "ptr" : "");
		return;
	}

	// Whether a signature is of the function type `declared` was read from, spelling aside
	bool SemanticValidator::hasFnType(const FunctionSignature& sig, const FunctionSignature& declared) const {
		auto same = [this](const std::vector<StackValueType>& types,
							const std::unordered_map<size_t, std::string>& names,
							const std::vector<StackValueType>& declaredTypes,
							const std::unordered_map<size_t, std::string>& declaredNames) {
			if (types.size() != declaredTypes.size()) {
				return false;
			}
			for (size_t i = 0; i < types.size(); i++) {
				const auto name = names.find(i);
				const auto declaredName = declaredNames.find(i);
				if (name != names.end() && declaredName != declaredNames.end() &&
						!fieldTypesCompatible(declaredName->second, name->second)) {
					return false;
				}
			}
			return true;
		};
		return same(sig.consumes, sig.parameterTypeNames, declared.consumes, declared.parameterTypeNames) &&
			   same(sig.produces, sig.producesTypeNames, declared.produces, declared.producesTypeNames);
	}

	// call - invoke function pointer from stack
	void SemanticValidator::checkBuiltinCall(IAstNode* node, std::vector<StackValueType>& typeStack,
			std::vector<std::string>& structTypeStack, bool reportErrors, const char* name) {
		if (typeStack.empty()) {
			reportErrorConditional(node,
					(std::string("Type error in '") + name + "': Stack underflow (requires 1 value)").c_str(),
					reportErrors);
			return;
		}
		// Pop the function pointer - runtime will verify it's a pointer type
		typeStack.pop_back();
		// Pop struct type as well, remembering it: for a pointer that came from a typed
		// parameter, a struct field, an array element or a local declared with a `fn(...)`
		// type, the type string is the only description of the callee there is.
		std::string fnTypeStr;
		if (!structTypeStack.empty()) {
			fnTypeStr = structTypeStack.back();
			structTypeStack.pop_back();
		}

		// A pending signature from `&f` or a lambda is preferred -- it is the real
		// signature, with struct types the type string cannot carry. Otherwise the declared
		// `fn(...)` type says what the call does.
		// One left by another function value, as `g`'s is in `&f &g drop call`, has another type.
		if (!fnTypeStr.empty()) {
			const std::optional<FunctionSignature> declared = parseFnTypeString(fnTypeStr);
			if (!mPendingFnSignature.has_value() ||
					(declared.has_value() && !hasFnType(*mPendingFnSignature, *declared))) {
				mPendingFnSignature = declared;
			}
		}

		if (mPendingFnSignature.has_value()) {
			const FunctionSignature& sig = mPendingFnSignature.value();

			// A fallible callee is handled at the call site exactly as a fallible name is:
			// `!` aborts, `?` propagates, and a bare call has to be read by an `if` or a
			// `switch`. The site cannot see any of this for itself -- what it calls is a
			// value -- so the resolved signature is what answers, and the answer is recorded
			// on the node for code generation, which has no signature to consult.
			if (AstNodeInstruction* callInst = (node && node->type() == IAstNode::Type::INSTRUCTION)
													   ? static_cast<AstNodeInstruction*>(node)
													   : nullptr) {
				const bool abort = callInst->abortOnError();
				const bool propagate = callInst->propagateOnError();
				if ((abort || propagate) && !sig.throws) {
					std::string op = abort ? "!" : "?";
					std::string errorMsg =
							"Cannot use '" + op + "' operator on 'call': the function called is not fallible";
					reportErrorConditional(node, errorMsg.c_str(), reportErrors);
				}
				if (propagate && !mCurrentFunctionFallible) {
					reportErrorConditional(node,
							("Cannot use '?' operator on 'call': enclosing function must be fallible " +
									fallibleRemedy())
									.c_str(),
							reportErrors);
				}
				if (sig.throws) {
					callInst->setCalleeFallible(true);
					mCallSiteSignatures[node] = sig;
					if (!abort && !propagate && reportErrors) {
						mBareFallibleCalls[node] = "call"; // for a `when` or `unless` after it
						IAstNode* nextNode = nextSiblingOf(node);
						while (nextNode && nextNode->type() == IAstNode::Type::COMMENT) {
							nextNode = nextSiblingOf(nextNode);
						}
						checkStatusTestedDirectly(node, "call", nextNode);
					}
				}
			}

			// A function value typed with stack variables works on the stack the function stands on
			if (!sig.inputStackVariable.empty() || !sig.outputStackVariable.empty()) {
				if (!applyFloorCall(node, name, sig.inputStackVariable, sig.outputStackVariable, sig.consumes.size(),
							typeStack)) {
					mPendingFnSignature.reset();
					return;
				}
			}

			// Consume input parameters from stack
			if (typeStack.size() < sig.consumes.size()) {
				std::string errorMsg =
						std::string("Type error in '") + name + "': Stack underflow for function pointer (requires ";
				errorMsg += std::to_string(sig.consumes.size());
				errorMsg += " values, have ";
				errorMsg += std::to_string(typeStack.size());
				errorMsg += ")";
				reportErrorConditional(node, errorMsg.c_str(), reportErrors);
				mPendingFnSignature.reset();
				return;
			}

			// The arguments against the parameters, as a call by name checks them
			std::map<std::string, std::string> bindings;
			if (reportErrors) {
				std::vector<CastDirection> casts(sig.consumes.size(), CastDirection::NONE);
				for (size_t j = 0; j < sig.consumes.size(); j++) {
					const size_t stackIdx = typeStack.size() - sig.consumes.size() + j;
					casts[j] = argumentCast(node, "function call", name, j + 1, sig.consumes[j], typeStack[stackIdx]);
				}
				if (node && node->type() == IAstNode::Type::INSTRUCTION) {
					casts.push_back(CastDirection::NONE); // the function value, on top of its arguments
					static_cast<AstNodeInstruction*>(node)->setParameterCasts(casts);
				}
				bindCallTypeParams(sig, typeStack, structTypeStack, {}, node, name, bindings);
			}

			// Pop consumed types
			for (size_t j = 0; j < sig.consumes.size(); j++) {
				typeStack.pop_back();
				if (!structTypeStack.empty()) {
					structTypeStack.pop_back();
				}
			}

			// Push produced types, with any struct/array/fn types the signature carries, so a
			// call that returns a struct or another function pointer can be chained.
			FunctionSignature applied = sig;
			const bool bareFallible = applied.throws && node && node->type() == IAstNode::Type::INSTRUCTION &&
									  !static_cast<AstNodeInstruction*>(node)->abortOnError() &&
									  !static_cast<AstNodeInstruction*>(node)->propagateOnError();
			mPendingFnSignature.reset();
			pushCallResults(applied, bindings, {}, typeStack, structTypeStack);
			if (bareFallible) {
				// The status the following `if`/`switch` reads, as a bare fallible call by
				// name leaves.
				typeStack.push_back(StackValueType::INT);
				structTypeStack.push_back("");
			}
			// The effect is fully known, so the function-level checks stay in force. Falling
			// out of this branch instead would reach the "unhandled instruction" marker at the
			// end of this function -- a plain statement, not an `else` -- and switch off the
			// arity, if-arm and defer checks in every function containing a `call`.
			return;
		}
		// No signature: an untyped `ptr` was called and the effect really is unknown. Code
		// generation has no fallible callee to apply a suffix to, so it would be dropped.
		if (node && node->type() == IAstNode::Type::INSTRUCTION && strcmp(name, "call") == 0) {
			const auto* callInst = static_cast<AstNodeInstruction*>(node);
			if (callInst->abortOnError() || callInst->propagateOnError()) {
				const std::string op = callInst->abortOnError() ? "!" : "?";
				reportErrorConditional(node,
						("Cannot use '" + op + "' operator on 'call': the type of the function called is not known")
								.c_str(),
						reportErrors);
			}
		}
		mHasUnpredictableStack = true;
		return;
	}

	// Array access: nth ( arr idx -- elem )
	// Returns element at index, consuming the array reference
	void SemanticValidator::checkBuiltinNth(IAstNode* node, std::vector<StackValueType>& typeStack,
			std::vector<std::string>& structTypeStack, bool reportErrors) {
		if (typeStack.size() < 2) {
			reportErrorConditional(node,
					"Type error in 'nth': Stack underflow (requires an array or a string, and an index)", reportErrors);
			return;
		}
		// Pop index
		typeStack.pop_back();
		if (!structTypeStack.empty()) {
			structTypeStack.pop_back();
		}
		// A string's element is a character, as its codepoint
		StackValueType arr = typeStack.back();
		if (arr == StackValueType::STRING) {
			typeStack.back() = StackValueType::INT;
			if (!structTypeStack.empty()) {
				structTypeStack.back() = "";
			}
			return;
		}
		if (arr != StackValueType::PTR) {
			std::string errorMsg = "Type error in 'nth': Expected an array or a string, got ";
			errorMsg += stackValueTypeToString(arr);
			reportErrorConditional(node, errorMsg.c_str(), reportErrors);
			return;
		}
		// Pop array, push element type based on array's tracked element type
		std::string arrayType = "";
		if (!structTypeStack.empty()) {
			arrayType = structTypeStack.back();
			structTypeStack.pop_back();
		}
		checkArrayOperand(node, "nth", "an array or a string", arrayType, reportErrors);
		typeStack.pop_back();
		std::string elemType;
		if (arrayType.size() > 2 && arrayType[0] == '[' && arrayType[1] == ']') {
			elemType = arrayType.substr(2);
			if (elemType == "i64") {
				typeStack.push_back(StackValueType::INT);
				structTypeStack.push_back("");
			} else if (elemType == "f64") {
				typeStack.push_back(StackValueType::FLOAT);
				structTypeStack.push_back("");
			} else if (elemType == "d128") {
				typeStack.push_back(StackValueType::D128);
				structTypeStack.push_back("");
			} else if (elemType == "str") {
				typeStack.push_back(StackValueType::STRING);
				structTypeStack.push_back("");
			} else if (elemType == "ptr") {
				typeStack.push_back(StackValueType::PTR); // raw memory, as the array was declared
				structTypeStack.push_back("ptr");
			} else if (elemType == "any") {
				typeStack.push_back(StackValueType::ANY);
				structTypeStack.push_back("");
			} else if (elemType == "_") {
				// `fn { -> e [e] 0 nth }`: as unknown as `e` itself
				typeStack.push_back(StackValueType::UNKNOWN);
				structTypeStack.push_back("_");
			} else {
				// Struct element type
				typeStack.push_back(StackValueType::PTR);
				structTypeStack.push_back(elemType);
			}
		} else {
			// Unknown array type, fall back to ANY
			typeStack.push_back(StackValueType::ANY);
			structTypeStack.push_back("");
		}
		// Hand the element type to the backend, which has no way to reach it: see
		// AstNodeInstruction::resolvedType. Only on the reporting pass -- the isolated
		// signature analysis walks the same nodes with a stack it has less information
		// about, and its answer must not overwrite this one.
		if (reportErrors && node != nullptr && node->type() == IAstNode::Type::INSTRUCTION) {
			static_cast<AstNodeInstruction*>(node)->setResolvedType(elemType);
		}
		return;
	}

	// Whether a tracked type is a struct or a function type: a pointer, but never an array
	bool SemanticValidator::isKnownNonArray(const std::string& type) const {
		if (type.empty() || isCurrentTypeParam(type)) {
			return false;
		}
		const std::string resolved = resolveTypeAliasChain(type);
		return resolved.compare(0, 3, "fn(") == 0 || (!isArrayTypeName(resolved) && isStructTypeName(resolved));
	}

	// The array operand of `len`, `nth`, `set` and `append`. A struct or a function value is a
	// pointer as an array is, and the runtime takes the pointer at its word: it would read the
	// object's own memory as an array header.
	void SemanticValidator::checkArrayOperand(
			IAstNode* node, const char* op, const char* expected, const std::string& type, bool reportErrors) {
		if (!isKnownNonArray(type)) {
			return;
		}
		const std::string msg =
				std::string("Type error in '") + op + "': Expected " + expected + ", got '" + type + "'";
		// A container counts its elements with a method; a vector's `length` is an f64 magnitude
		if (strcmp(op, "len") == 0) {
			const std::string owner = findMethodStructType(type, "length");
			const auto sig = mFunctionSignatures.find(owner + "::length");
			if (!owner.empty() && sig != mFunctionSignatures.end() && sig->second.produces.size() == 1 &&
					sig->second.produces[0] == StackValueType::INT) {
				const std::string hint = "'" + type + "' has a method for this: use 'length'";
				reportErrorConditionalWithHint(node, msg.c_str(), hint.c_str(), reportErrors);
				return;
			}
		}
		reportErrorConditional(node, msg.c_str(), reportErrors);
	}

	// A pointer going into a typed array is checked by its real type, as an argument is: a
	// struct is no array, an array of one type is not of another, and a `[]ptr` holds raw
	// memory only. Only scalars used to be checked, so `[1]ptr -> a  a 0 [1 2] set` stored an
	// array where raw memory was promised.
	void SemanticValidator::checkPointerElement(IAstNode* node, const char* op, const std::string& arrayType,
			StackValueType valType, const std::string& valueType, bool reportErrors) {
		if (valType != StackValueType::PTR || valueType.empty()) {
			return;
		}
		const std::string elemType = arrayType.substr(2);
		if (elemType == "i64" || elemType == "f64" || elemType == "d128" || elemType == "str" || elemType == "any" ||
				elemType.empty()) {
			return;
		}
		std::map<std::string, std::string> bindings;
		std::string why;
		auto canon = [this](const std::string& n) { return canonicalStructName(n); };
		if (!unifyTypeName(elemType, valueType, mCurrentTypeParams, bindings, mMergedModules, canon, why)) {
			std::string msg = std::string("Type error in '") + op + "': Array is '" + arrayType + "': " + why;
			reportErrorConditional(node, msg.c_str(), reportErrors);
		}
	}

	// Array set: set ( arr idx val -- )
	// Sets element at index
	void SemanticValidator::checkBuiltinSet(IAstNode* node, std::vector<StackValueType>& typeStack,
			std::vector<std::string>& structTypeStack, bool reportErrors) {
		if (typeStack.size() < 3) {
			reportErrorConditional(
					node, "Type error in 'set': Stack underflow (requires array, index, and value)", reportErrors);
			return;
		}
		// Check element type against typed array
		StackValueType valType = typeStack.back();
		// Array is 3rd from top (arr idx val)
		size_t arrIdx = typeStack.size() - 3;
		if (arrIdx < structTypeStack.size()) {
			const std::string& arrayType = structTypeStack[arrIdx];
			if (typeStack[arrIdx] == StackValueType::PTR) {
				checkArrayOperand(node, "set", "an array", arrayType, reportErrors);
			}
			if (arrayType.size() > 2 && arrayType[0] == '[' && arrayType[1] == ']') {
				std::string elemType = arrayType.substr(2);
				StackValueType expectedElemType = StackValueType::ANY;
				if (elemType == "i64") {
					expectedElemType = StackValueType::INT;
				} else if (elemType == "f64") {
					expectedElemType = StackValueType::FLOAT;
				} else if (elemType == "d128") {
					expectedElemType = StackValueType::D128;
				} else if (elemType == "str") {
					expectedElemType = StackValueType::STRING;
				}
				if (expectedElemType != StackValueType::ANY && valType != StackValueType::ANY &&
						valType != StackValueType::UNKNOWN && valType != expectedElemType) {
					std::string errorMsg = "Type error in 'set': Array is '";
					errorMsg += arrayType;
					errorMsg += "' but value is ";
					errorMsg += stackValueTypeToString(valType);
					reportErrorConditional(node, errorMsg.c_str(), reportErrors);
				}
				checkPointerElement(node, "set", arrayType, valType,
						structTypeStack.empty() ? std::string() : structTypeStack.back(), reportErrors);
			}
		}
		// Pop value, index, array
		typeStack.pop_back(); // value
		typeStack.pop_back(); // index
		typeStack.pop_back(); // array
		if (structTypeStack.size() >= 3) {
			structTypeStack.pop_back();
			structTypeStack.pop_back();
			structTypeStack.pop_back();
		}
		return;
	}

	// Array append: append ( arr val -- arr' )
	// Appends value to array and returns new array
	void SemanticValidator::checkBuiltinAppend(IAstNode* node, std::vector<StackValueType>& typeStack,
			std::vector<std::string>& structTypeStack, bool reportErrors) {
		if (typeStack.size() < 2) {
			reportErrorConditional(
					node, "Type error in 'append': Stack underflow (requires array and value)", reportErrors);
			return;
		}
		// Check element type against typed array before popping
		StackValueType valType = typeStack.back();
		// Array is 2nd from top (arr val)
		size_t arrIdx = typeStack.size() - 2;
		if (arrIdx < structTypeStack.size()) {
			const std::string& arrayType = structTypeStack[arrIdx];
			if (typeStack[arrIdx] == StackValueType::PTR) {
				checkArrayOperand(node, "append", "an array", arrayType, reportErrors);
			}
			if (arrayType.size() > 2 && arrayType[0] == '[' && arrayType[1] == ']') {
				std::string elemType = arrayType.substr(2);
				StackValueType expectedElemType = StackValueType::ANY;
				if (elemType == "i64") {
					expectedElemType = StackValueType::INT;
				} else if (elemType == "f64") {
					expectedElemType = StackValueType::FLOAT;
				} else if (elemType == "d128") {
					expectedElemType = StackValueType::D128;
				} else if (elemType == "str") {
					expectedElemType = StackValueType::STRING;
				}
				if (expectedElemType != StackValueType::ANY && valType != StackValueType::ANY &&
						valType != StackValueType::UNKNOWN && valType != expectedElemType) {
					std::string errorMsg = "Type error in 'append': Array is '";
					errorMsg += arrayType;
					errorMsg += "' but value is ";
					errorMsg += stackValueTypeToString(valType);
					reportErrorConditional(node, errorMsg.c_str(), reportErrors);
				}
				checkPointerElement(node, "append", arrayType, valType,
						structTypeStack.empty() ? std::string() : structTypeStack.back(), reportErrors);
			}
		}
		// Pop value
		typeStack.pop_back();
		if (!structTypeStack.empty()) {
			structTypeStack.pop_back();
		}
		// Verify array is a pointer
		StackValueType arr = typeStack.back();
		if (arr != StackValueType::PTR) {
			std::string errorMsg = "Type error in 'append': Expected array (ptr), got ";
			errorMsg += stackValueTypeToString(arr);
			reportErrorConditional(node, errorMsg.c_str(), reportErrors);
			return;
		}
		// Array stays on stack (as modified array), already PTR type
		return;
	}

	// clone - a new struct of the same type, fields copied
	void SemanticValidator::checkBuiltinClone(IAstNode* node, std::vector<StackValueType>& typeStack,
			std::vector<std::string>& structTypeStack, bool reportErrors) {
		if (typeStack.empty()) {
			reportErrorConditional(
					node, "Type error in 'clone': Stack underflow (requires a struct or an array)", reportErrors);
			return;
		}
		// An array copies its elements, whatever they are, so it needs no more than to be one.
		// Code generation tells it from a struct by the `[]` of the type recorded here.
		const std::string topType = structTypeStack.empty() ? std::string() : structTypeStack.back();
		if (typeStack.back() == StackValueType::PTR && topType.compare(0, 2, "[]") == 0) {
			if (reportErrors && node != nullptr && node->type() == IAstNode::Type::INSTRUCTION) {
				static_cast<AstNodeInstruction*>(node)->setResolvedType(topType);
			}
			return;
		}
		// The struct type is what decides the size to allocate and the fields to retain, so
		// an untyped pointer cannot be cloned: nothing says how much of it there is. `as`
		// narrows one to a struct type and is the way through.
		const std::string structType = structTypeStack.empty() ? std::string() : structTypeStack.back();
		const bool known = typeStack.back() == StackValueType::PTR && !structType.empty() &&
						   lookupStructFieldTypes(structType) != nullptr;
		if (!known) {
			std::string errorMsg = "Type error in 'clone': Expected a struct or an array, got ";
			errorMsg += structType.empty() ? stackValueTypeToString(typeStack.back()) : structType;
			if (typeStack.back() == StackValueType::PTR && structType.empty()) {
				reportErrorConditionalWithHint(node, errorMsg.c_str(),
						"the type has to be known here: declare the value with its struct type, e.g. 'p:Point'",
						reportErrors);
			} else {
				reportErrorConditional(node, errorMsg.c_str(), reportErrors);
			}
			return;
		}
		// The copy has the type of the original, so the stack is unchanged in shape: the
		// struct goes off and one of the same type comes back.
		if (reportErrors && node != nullptr && node->type() == IAstNode::Type::INSTRUCTION) {
			static_cast<AstNodeInstruction*>(node)->setResolvedType(structType);
		}
		return;
	}

	// The machine instructions: raw memory loads and stores, x86 port I/O and CPU control. Each
	// takes i64 operands and leaves an i64 or nothing. False when `name` is none of them.
	bool SemanticValidator::checkBuiltinMachine(IAstNode* node, const char* name,
			std::vector<StackValueType>& typeStack, std::vector<std::string>& structTypeStack, bool reportErrors) {
		struct Machine {
			const char* names[4];
			size_t consumes;
			bool producesValue;
			const char* operands;
		};

		static const Machine MACHINE[] = {
				{{"__st8", "__st16", "__st32", "__st64"}, 3, false, "addr offset value"},
				{{"__ld8", "__ld16", "__ld32", "__ld64"}, 2, true, "addr offset"},
				{{"__outb", "__outw", "__outl", nullptr}, 2, false, "port value"},
				{{"__inb", "__inw", "__inl", nullptr}, 1, true, "port"},
				{{"__cli", "__sti", "__hlt", nullptr}, 0, false, ""},
		};
		for (const Machine& machine : MACHINE) {
			if (std::none_of(std::begin(machine.names), std::end(machine.names),
						[name](const char* n) { return n != nullptr && strcmp(name, n) == 0; })) {
				continue;
			}
			if (typeStack.size() < machine.consumes) {
				std::string err = "Type error in '";
				err += name;
				err += "': Stack underflow (requires ";
				err += machine.operands;
				err += ")";
				reportErrorConditional(node, err.c_str(), reportErrors);
				return true;
			}
			typeStack.resize(typeStack.size() - machine.consumes);
			structTypeStack.resize(structTypeStack.size() - std::min(machine.consumes, structTypeStack.size()));
			if (machine.producesValue) {
				typeStack.push_back(StackValueType::INT);
				structTypeStack.push_back("");
			}
			return true;
		}
		return false;
	}

	// Stack shuffles: a fixed rearrangement of the top values, their struct types with them.
	// False when `name` is none of them.
	bool SemanticValidator::checkBuiltinShuffle(IAstNode* node, const char* name,
			std::vector<StackValueType>& typeStack, std::vector<std::string>& structTypeStack, bool reportErrors) {
		struct Shuffle {
			const char* name;
			size_t consumes;
			std::vector<size_t> produces; // indices into what it consumes, deepest first
		};

		static const Shuffle SHUFFLES[] = {
				{"dup", 1, {0, 0}},			// ( a -- a a )
				{"dup2", 2, {0, 1, 0, 1}},	// ( a b -- a b a b )
				{"swap", 2, {1, 0}},		// ( a b -- b a )
				{"over", 2, {0, 1, 0}},		// ( a b -- a b a )
				{"pick", 3, {0, 1, 2, 0}},	// ( x y z -- x y z x )
				{"nip", 2, {1}},			// ( a b -- b )
				{"drop", 1, {}},			// ( a -- )
				{"drop2", 2, {}},			// ( a b -- )
				{"rot", 3, {1, 2, 0}},		// ( a b c -- b c a )
				{"rrot", 3, {2, 0, 1}},		// ( a b c -- c a b )
				{"rot4", 4, {1, 2, 3, 0}},	// ( a b c d -- b c d a )
				{"rrot4", 4, {3, 0, 1, 2}}, // ( a b c d -- d a b c )
				{"tuck", 2, {1, 0, 1}},		// ( a b -- b a b )
		};
		for (const Shuffle& shuffle : SHUFFLES) {
			if (strcmp(name, shuffle.name) != 0) {
				continue;
			}
			const size_t n = shuffle.consumes;
			if (typeStack.size() < n) {
				std::string errorMsg = "Type error in '";
				errorMsg += name;
				errorMsg += "': Stack underflow (requires ";
				errorMsg += std::to_string(n);
				errorMsg += n == 1 ? " value)" : " values)";
				reportErrorConditional(node, errorMsg.c_str(), reportErrors);
				return true;
			}
			const std::vector<StackValueType> types(typeStack.end() - static_cast<std::ptrdiff_t>(n), typeStack.end());
			typeStack.resize(typeStack.size() - n);
			for (size_t index : shuffle.produces) {
				typeStack.push_back(types[index]);
			}
			// The struct types move with their values. Where fewer are tracked than there are
			// values, the untracked ones count as none.
			std::vector<std::string> structs(n);
			const size_t tracked = std::min(n, structTypeStack.size());
			std::copy(structTypeStack.end() - static_cast<std::ptrdiff_t>(tracked), structTypeStack.end(),
					structs.end() - static_cast<std::ptrdiff_t>(tracked));
			structTypeStack.resize(structTypeStack.size() - tracked);
			for (size_t index : shuffle.produces) {
				structTypeStack.push_back(structs[index]);
			}
			return true;
		}
		return false;
	}

} // namespace Qd
