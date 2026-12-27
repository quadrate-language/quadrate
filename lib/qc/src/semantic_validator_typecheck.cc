#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <optional>
#include <quadrate/qc/ast.h>
#include <quadrate/qc/ast_node.h>
#include <quadrate/qc/ast_node_anonymous_function.h>
#include <quadrate/qc/ast_node_array_literal.h>
#include <quadrate/qc/ast_node_conditional_break.h>
#include <quadrate/qc/ast_node_constant.h>
#include <quadrate/qc/ast_node_defer.h>
#include <quadrate/qc/ast_node_field_access.h>
#include <quadrate/qc/ast_node_field_set.h>
#include <quadrate/qc/ast_node_for.h>
#include <quadrate/qc/ast_node_function.h>
#include <quadrate/qc/ast_node_function_pointer.h>
#include <quadrate/qc/ast_node_global_var.h>
#include <quadrate/qc/ast_node_identifier.h>
#include <quadrate/qc/ast_node_if.h>
#include <quadrate/qc/ast_node_import.h>
#include <quadrate/qc/ast_node_instruction.h>
#include <quadrate/qc/ast_node_literal.h>
#include <quadrate/qc/ast_node_local.h>
#include <quadrate/qc/ast_node_loop.h>
#include <quadrate/qc/ast_node_parameter.h>
#include <quadrate/qc/ast_node_scoped.h>
#include <quadrate/qc/ast_node_struct.h>
#include <quadrate/qc/ast_node_struct_field.h>
#include <quadrate/qc/ast_node_switch.h>
#include <quadrate/qc/ast_node_test.h>
#include <quadrate/qc/ast_node_use.h>
#include <quadrate/qc/instructions.h>
#include <quadrate/qc/numeric_literal.h>
#include <quadrate/qc/semantic_validator.h>
#include <quadrate/qc/string_literal.h>
#include <type_traits>
#include <unordered_set>

namespace Qd {

#include "semantic_validator_internal.h"

	// Helper: Build fn type string from FunctionSignature, e.g. "fn(i64 -- i64)".
	// Prefers the declared type name of each parameter and result, so a function returning a
	// struct renders as `fn( -- Point)` rather than `fn( -- ptr)`; the coarse stack types cannot
	// tell those apart, and a field declared `fn( -- Point)` would not match.
	static std::string buildFnTypeString(const FunctionSignature& sig) {
		auto nameAt = [](const std::unordered_map<size_t, std::string>& names, size_t i, StackValueType t) {
			auto it = names.find(i);
			return it != names.end() && !it->second.empty() ? it->second : std::string(qdTypeName(t, "any"));
		};
		std::string s = "fn(";
		for (size_t i = 0; i < sig.consumes.size(); i++) {
			if (i > 0) {
				s += " ";
			}
			s += nameAt(sig.parameterTypeNames, i, sig.consumes[i]);
		}
		if (!sig.consumes.empty()) {
			s += " ";
		}
		s += "--";
		for (size_t i = 0; i < sig.produces.size(); i++) {
			s += " ";
			s += nameAt(sig.producesTypeNames, i, sig.produces[i]);
		}
		s += ")";
		return s;
	}

	// Helper: Collect all identifier references in an AST subtree (for unused param detection)
	static void collectIdentifierRefs(const IAstNode* node, std::unordered_set<std::string>& refs,
			const std::unordered_set<std::string>& paramNames) {
		if (!node) {
			return;
		}
		if (node->type() == IAstNode::Type::IDENTIFIER) {
			const auto* ident = static_cast<const AstNodeIdentifier*>(node);
			refs.insert(ident->name());
		}
		if (node->type() == IAstNode::Type::INSTRUCTION) {
			const auto* instr = static_cast<const AstNodeInstruction*>(node);
			if (paramNames.count(instr->name())) {
				refs.insert(instr->name());
			}
		}
		for (size_t i = 0; i < node->childCount(); i++) {
			collectIdentifierRefs(node->child(i), refs, paramNames);
		}
	}

	// Helper: Convert literal type to stack value type
	static StackValueType getLiteralStackType(AstNodeLiteral::LiteralType litType) {
		switch (litType) {
		case AstNodeLiteral::LiteralType::INTEGER:
			return StackValueType::INT;
		case AstNodeLiteral::LiteralType::BOOL:
			return StackValueType::INT;
		case AstNodeLiteral::LiteralType::FLOAT:
			return StackValueType::FLOAT;
		case AstNodeLiteral::LiteralType::D128:
			return StackValueType::D128;
		case AstNodeLiteral::LiteralType::STRING:
			return StackValueType::STRING;
		case AstNodeLiteral::LiteralType::NULL_PTR:
			return StackValueType::PTR;
		default:
			return StackValueType::INT;
		}
	}

	// The stdlib entry points that consume more of the stack than their signature says.
	// `fmt::printf`/`sprintf`/`fprintf` pop one value per `%` in the format string, a count known only at
	// runtime, so no static model applies inside them. Call sites already special-case exactly
	// these names; this is the same list seen from the definition side.
	//
	// `flag::parse` used to be here too, because it consumed the argument pile `read` splayed
	// across the stack. It takes an array now, so its effect is ordinary and it is checked like
	// anything else.
	static bool isVariadicStackConsumer(const std::string& functionName, const char* filename) {
		// Keyed on the defining file rather than the package name, which is derived differently
		// depending on which pass is validating the module.
		const std::string module = filename ? std::filesystem::path(filename).stem().string() : std::string();
		if (module == "fmt") {
			return functionName == "printf" || functionName == "sprintf" || functionName == "fprintf";
		}
		return false;
	}

	namespace {
		// Where control can go from a statement
		struct ControlFlow {
			bool reachesEnd = true;	 // on to what follows it
			bool leavesLoop = false; // out of the loop around it, by a `break`, `while` or `until`
		};

		// Spec 6.1.1. What follows a diverging statement is unreachable and does not count, so
		// `"msg" 1 panic  0` diverges as `"msg" 1 panic` does, and `loop { 1 return break }` has
		// no exit.
		ControlFlow controlFlow(IAstNode* node) {
			ControlFlow flow;
			if (!node) {
				return flow;
			}
			switch (node->type()) {
			case IAstNode::Type::RETURN_STATEMENT:
			case IAstNode::Type::CONTINUE_STATEMENT:
				flow.reachesEnd = false;
				break;
			case IAstNode::Type::BREAK_STATEMENT:
				flow.reachesEnd = false;
				flow.leavesLoop = true;
				break;
			case IAstNode::Type::CONDITIONAL_BREAK:
				flow.leavesLoop = true;
				break;
			case IAstNode::Type::INSTRUCTION:
				flow.reachesEnd = static_cast<AstNodeInstruction*>(node)->name() != "panic";
				break;
			case IAstNode::Type::BLOCK:
				for (size_t i = 0; i < node->childCount() && flow.reachesEnd; i++) {
					const ControlFlow child = controlFlow(node->child(i));
					flow.reachesEnd = child.reachesEnd;
					flow.leavesLoop = flow.leavesLoop || child.leavesLoop;
				}
				break;
			case IAstNode::Type::IF_STATEMENT: {
				const auto* ifStmt = static_cast<AstNodeIfStatement*>(node);
				const ControlFlow thenFlow = controlFlow(ifStmt->thenBody());
				const ControlFlow elseFlow = controlFlow(ifStmt->elseBody()); // no `else` reaches the end
				flow.reachesEnd = thenFlow.reachesEnd || elseFlow.reachesEnd;
				flow.leavesLoop = thenFlow.leavesLoop || elseFlow.leavesLoop;
				break;
			}
			case IAstNode::Type::SWITCH_STATEMENT: {
				// Without a `_` it may match nothing
				bool hasDefault = false;
				bool armReachesEnd = false;
				for (const auto* caseNode : static_cast<AstNodeSwitchStatement*>(node)->cases()) {
					const ControlFlow arm = controlFlow(caseNode->body());
					hasDefault = hasDefault || caseNode->isDefault();
					armReachesEnd = armReachesEnd || arm.reachesEnd;
					flow.leavesLoop = flow.leavesLoop || arm.leavesLoop;
				}
				flow.reachesEnd = !hasDefault || armReachesEnd;
				break;
			}
			case IAstNode::Type::LOOP_STATEMENT:
				// The way out of a `loop` is the only way past it, and is about no other loop
				flow.reachesEnd = controlFlow(static_cast<AstNodeLoopStatement*>(node)->body()).leavesLoop;
				break;
			default:
				// A `for` may run no times, and what a `defer` or a lambda does is about itself
				break;
			}
			return flow;
		}

		// Whether control cannot reach what follows the statement, or the end of the block
		bool diverges(IAstNode* node) {
			return !controlFlow(node).reachesEnd;
		}
	} // namespace

	// The struct type a pointer result inherits from a pointer argument in the same position
	// when the signature declares none: `def f(p:ptr -- q:ptr)` passing a `Point` through. Only
	// from an argument declared `ptr` as well: one declared with its own type is not passed
	// through, and `get(re:Nfa i:i64 -- cc:ptr)` used to read as returning the Nfa.
	static std::string passThroughStructType(
			const FunctionSignature& sig, size_t produceIdx, const std::vector<std::string>& consumedStructTypes) {
		size_t producedPtrBefore = 0;
		for (size_t pi = 0; pi < produceIdx && pi < sig.produces.size(); pi++) {
			if (sig.produces[pi] == StackValueType::PTR) {
				producedPtrBefore++;
			}
		}
		size_t ptrIdx = 0;
		for (size_t ci = 0; ci < sig.consumes.size() && ci < consumedStructTypes.size(); ci++) {
			if (sig.consumes[ci] == StackValueType::PTR) {
				if (ptrIdx == producedPtrBefore) {
					auto declared = sig.parameterTypeNames.find(ci);
					const bool untyped = declared == sig.parameterTypeNames.end() || declared->second.empty() ||
										 declared->second == "ptr";
					return untyped ? consumedStructTypes[ci] : std::string();
				}
				ptrIdx++;
			}
		}
		return "";
	}

	bool SemanticValidator::bindCallTypeParams(const FunctionSignature& sig,
			const std::vector<StackValueType>& typeStack, const std::vector<std::string>& structTypeStack,
			const std::vector<CastDirection>& casts, IAstNode* site, const std::string& displayName,
			std::map<std::string, std::string>& bindings) {
		if (typeStack.size() < sig.consumes.size()) {
			return true; // the underflow is reported by the caller
		}
		bool ok = true;
		auto canon = [this](const std::string& n) { return canonicalStructName(n); };
		size_t base = typeStack.size() - sig.consumes.size();
		for (size_t idx = 0; idx < sig.consumes.size(); idx++) {
			StackValueType declared = sig.consumes[idx];
			if (declared != StackValueType::PTR && declared != StackValueType::TYPEVAR) {
				continue; // scalars were checked against the coarse types already
			}
			std::string expected;
			auto nameIt = sig.parameterTypeNames.find(idx);
			if (nameIt != sig.parameterTypeNames.end()) {
				expected = nameIt->second;
			} else {
				auto stIt = sig.parameterStructTypes.find(idx);
				if (stIt != sig.parameterStructTypes.end()) {
					expected = stIt->second;
				}
			}
			// An `any`, which the call checks when it runs. Its slot is marked as the parameter's type
			// by now, and would read as a raw `ptr`.
			if (idx < casts.size() && casts[idx] == CastDirection::ANY_TO_PTR) {
				continue;
			}
			// A declared `ptr` used to be skipped here alongside `any`. It is still a top type, but
			// `unifyTypeName` has one thing to say about it -- a `[]T` is not a raw buffer -- so
			// the check has to run.
			if (expected.empty() || expected == "any") {
				continue;
			}
			size_t stackIdx = base + idx;
			StackValueType actualType = typeStack[stackIdx];
			std::string actual;
			size_t fromTop = typeStack.size() - stackIdx; // 1 = top
			if (structTypeStack.size() >= fromTop) {
				actual = structTypeStack[structTypeStack.size() - fromTop];
			}
			if (actual.empty()) {
				// The input of a `fn { }` is `_`, which leaves a type parameter as unknown as itself
				actual = actualType == StackValueType::UNKNOWN ? "_" : qdTypeName(actualType, "", "");
			}
			if (actualType == StackValueType::PTR && (actual.empty() || actual == "ptr") &&
					expected.compare(0, 3, "fn(") == 0) {
				// A `ptr` is raw memory, never a function value: calling it would jump into data
				std::string msg = "Type error in function '" + displayName + "': Parameter " + std::to_string(idx + 1) +
								  " expects the function value '" + expected + "' but got a raw 'ptr'";
				reportError(site, msg.c_str());
				ok = false;
				continue;
			}
			if (actual.empty()) {
				continue; // nothing known about the argument
			}
			// The callee's stack variables are renamed for the call, so a caller that spells its own
			// the same does not have them mistaken for each other
			expected = renameCalleeStackVariables(expected, sig.stackVariables);
			std::string why;
			if (!unifyTypeName(expected, actual, sig.typeParams, bindings, mMergedModules, canon, why)) {
				std::string msg = "Type error in function '" + displayName + "': Parameter " + std::to_string(idx + 1) +
								  (why.compare(0, 7, "expects") == 0 ? " " : ": ") + why;
				reportTypeMismatch(site, msg, expected, actual);
				ok = false;
			}
		}
		return ok && checkNaturalOrder(site, displayName, bindings);
	}

	// `sort::asc` and the others that go by the natural order of an array's elements take a `[]T`,
	// and a signature cannot say that T must have one. At run time it is a fatal error, so it is
	// caught here where T is known. A T that is the caller's own type parameter is not.
	bool SemanticValidator::checkNaturalOrder(
			const IAstNode* site, const std::string& name, const std::map<std::string, std::string>& bindings) {
		static const std::unordered_map<std::string, const char*> alternatives = {{"sort::asc", "sort::by"},
				{"sort::desc", "sort::by"}, {"sort::is_sorted", "sort::is_sorted_by"},
				{"sort::search", "sort::lower_bound_by"}, {"sort::smallest", "sort::by"},
				{"sort::largest", "sort::by"}};
		const auto alternative = alternatives.find(name);
		const auto bound = bindings.find("T");
		if (alternative == alternatives.end() || bound == bindings.end()) {
			return true;
		}
		// The standard library's `sort`, not a module of the program's own by that name
		const auto libraries = mModuleLibraries.find("sort");
		if (libraries == mModuleLibraries.end() || libraries->second.count("libsort.a") == 0) {
			return true;
		}
		const std::string type = resolveTypeAliasChain(bound->second);
		const bool unordered = type == "ptr" || isNullableTypeName(type) || type.compare(0, 2, "[]") == 0 ||
							   type.compare(0, 3, "fn(") == 0 || findStructDeclaration(typeBaseName(type)) != nullptr;
		if (!unordered) {
			return true;
		}
		const std::string message =
				"Type error in function '" + name + "': '" + bound->second + "' has no natural order";
		const std::string hint = std::string("use '") + alternative->second + "' with a comparator, 'fn(" +
								 bound->second + " " + bound->second + " -- i64)'";
		reportErrorWithHint(site, message.c_str(), hint.c_str());
		return false;
	}

	// The declaration of the struct called `base`, of this file or of a module; null when there
	// is none at hand
	const AstNodeStructDeclaration* SemanticValidator::findStructDeclaration(const std::string& base) const {
		const AstNodeStructDeclaration* decl = nullptr;
		auto declIt = mStructDeclarations.find(base);
		if (declIt != mStructDeclarations.end()) {
			decl = declIt->second;
		} else {
			auto moduleIt = mModuleStructDeclarations.find(base);
			if (moduleIt != mModuleStructDeclarations.end()) {
				decl = moduleIt->second;
			} else if (base.find("::") == std::string::npos) {
				// A method's own signature names its struct unqualified -- `push` on a
				// `ct::Vec<i64>` returns `Vec<T>` -- so the type the result carries is
				// unqualified from there on, and the next call has only `Vec` to look up.
				const std::string suffix = "::" + base;
				for (const auto& entry : mModuleStructDeclarations) {
					if (entry.first.size() > suffix.size() &&
							entry.first.compare(entry.first.size() - suffix.size(), suffix.size(), suffix) == 0) {
						decl = entry.second;
						break;
					}
				}
			}
		}
		return decl;
	}

	// What a struct type's arguments bind the struct's own type parameters to: `Box<i64>` binds
	// T to i64 for a `struct Box<T>`. For the types of its fields, which are written with those
	// names; a method has names of its own, see methodTypeBindings.
	std::map<std::string, std::string> SemanticValidator::receiverTypeBindings(
			const std::string& receiverStructType) const {
		std::map<std::string, std::string> bindings;
		std::vector<std::string> args = typeArgsOf(receiverStructType);
		if (args.empty()) {
			return bindings;
		}

		const AstNodeStructDeclaration* decl = findStructDeclaration(typeBaseName(receiverStructType));
		if (decl == nullptr) {
			return bindings;
		}

		const auto& params = decl->typeParams();
		for (size_t idx = 0; idx < params.size() && idx < args.size(); idx++) {
			bindings[params[idx]] = args[idx];
		}
		return bindings;
	}

	// A method's names for its receiver's type arguments, as FunctionSignature keeps them. The
	// parser reads `Box<i64>` and `Box<T>` alike, so a name that is a type already, and that the
	// method does not declare as a type parameter, is left empty. So is a type that is no plain
	// name, which an alias may put there: `[]i64`.
	std::vector<std::string> SemanticValidator::receiverTypeParamNames(const AstNodeFunctionDeclaration* func) const {
		std::vector<std::string> names = func->receiverTypeParams();
		for (std::string& name : names) {
			if (!isTypeParamName(name, func->typeParams()) &&
					(isBuiltinTypeName(name) || mTypeAliases.count(name) || isStructTypeName(name) ||
							name.find_first_of("[(<?") != std::string::npos)) {
				name.clear();
			}
		}
		return names;
	}

	// What a receiver's type arguments bind a method's type parameters to: a `Box<i64>` receiver
	// binds T to i64 for a method declared on `Box<T>`, whatever the struct calls its parameter.
	// Without it a method's result is pushed as the bare type parameter, and `b unwrap 2 *` fails
	// with "Expected numeric types, got typevar and int". A receiver declared without type
	// arguments, `b:Box`, leaves only the struct's own names to go by.
	std::map<std::string, std::string> SemanticValidator::methodTypeBindings(
			const FunctionSignature& sig, const std::string& receiverStructType) const {
		if (sig.receiverTypeParams.empty()) {
			return receiverTypeBindings(receiverStructType);
		}
		std::vector<std::string> conflicting;
		std::map<std::string, std::string> bindings;
		const std::vector<std::string> args = typeArgsOf(receiverStructType);
		for (size_t idx = 0; idx < sig.receiverTypeParams.size() && idx < args.size(); idx++) {
			const std::string& name = sig.receiverTypeParams[idx];
			if (name.empty()) {
				continue;
			}
			const auto [it, added] = bindings.emplace(name, args[idx]);
			if (!added && canonicalStructName(it->second) != canonicalStructName(args[idx])) {
				conflicting.push_back(name);
			}
		}
		// `Pair<T, T>` on a `Pair<i64, str>`: T is neither, and stays unknown
		for (const std::string& name : conflicting) {
			bindings.erase(name);
		}
		return bindings;
	}

	// A method declared on `Box<i64>` takes no `Box<str>`: its body reads the fields as i64. Nor a
	// `Box` built without type arguments, whose fields may hold anything, as for a parameter.
	void SemanticValidator::checkReceiverTypeArgs(const IAstNode* site, const std::string& name,
			const FunctionSignature& sig, const std::string& receiverStructType) {
		const std::vector<std::string> expected = typeArgsOf(sig.receiverTypeName);
		const std::vector<std::string> actual = typeArgsOf(resolveTypeAliasChain(receiverStructType));
		for (size_t idx = 0; idx < expected.size() && idx < sig.receiverTypeParams.size(); idx++) {
			if (!sig.receiverTypeParams[idx].empty()) {
				continue; // a type parameter, which takes any argument
			}
			if (idx < actual.size() && fieldTypesCompatible(expected[idx], actual[idx], {})) {
				continue;
			}
			const std::string message = "Type error in method call '" + name + "': expects receiver of type '" +
										sig.receiverTypeName + "' but got '" + receiverStructType + "'";
			if (actual.empty()) {
				const std::string hint = "write the type arguments where it is constructed or declared";
				reportErrorWithHint(site, message.c_str(), hint.c_str());
			} else {
				reportError(site, message.c_str());
			}
			return;
		}
	}

	CastDirection SemanticValidator::anyCheck(StackValueType expected, const std::string& type) const {
		const std::string resolved = canonicalStructName(withoutNullable(resolveTypeAliasChain(type)));
		switch (expected) {
		case StackValueType::INT:
			return CastDirection::ANY_TO_INT;
		case StackValueType::FLOAT:
			return CastDirection::ANY_TO_FLOAT;
		case StackValueType::D128:
			return CastDirection::ANY_TO_D128;
		case StackValueType::STRING:
			return CastDirection::ANY_TO_STR;
		case StackValueType::PTR:
			// An alias is the type it names, and a struct the same one whatever its type arguments are
			return {CastDirection::ANY_TO_PTR,
					resolved.starts_with("[]") || resolved.starts_with("fn(") ? resolved : typeBaseName(resolved)};
		default:
			return CastDirection::NONE;
		}
	}

	CastDirection SemanticValidator::argumentCast(const IAstNode* site, const char* callKind, const std::string& callee,
			size_t paramNumber, const FunctionSignature& sig, size_t index, StackValueType& actual) {
		const StackValueType expected = sig.consumes[index];
		// A parameter of type any, or a generic one, takes whatever it is given
		if (expected == StackValueType::ANY || expected == StackValueType::UNKNOWN ||
				expected == StackValueType::TYPEVAR) {
			return CastDirection::NONE;
		}
		// An `any` is whatever it holds, which only the running program knows
		if (actual == StackValueType::ANY) {
			actual = expected;
			const auto declared = sig.parameterTypeNames.find(index);
			return anyCheck(expected, declared != sig.parameterTypeNames.end() ? declared->second : "");
		}
		if (actual == StackValueType::UNKNOWN || actual == StackValueType::TYPEVAR || actual == expected) {
			return CastDirection::NONE;
		}
		// An i64 widens to a d128 exactly, so there is nothing to warn about
		if (actual == StackValueType::INT && expected == StackValueType::D128) {
			actual = expected;
			return CastDirection::INT_TO_D128;
		}

		std::string message = std::string(callKind) + " '" + callee + "': Parameter " + std::to_string(paramNumber) +
							  " expects " + stackValueTypeToString(expected) + ", but got " +
							  stackValueTypeToString(actual);
		if (!isImplicitCastAllowed(actual, expected)) {
			reportError(site, ("Type error in " + message).c_str());
			return CastDirection::NONE;
		}
		reportWarning(site, ("Implicit cast in " + message).c_str());
		CastDirection cast = CastDirection::NONE;
		if (actual == StackValueType::INT && expected == StackValueType::FLOAT) {
			cast = CastDirection::INT_TO_FLOAT;
		} else if (actual == StackValueType::FLOAT && expected == StackValueType::INT) {
			cast = CastDirection::FLOAT_TO_INT;
		}
		actual = expected;
		return cast;
	}

	void SemanticValidator::pushCallResults(const FunctionSignature& sig,
			const std::map<std::string, std::string>& bindings, const std::vector<std::string>& consumedStructTypes,
			std::vector<StackValueType>& typeStack, std::vector<std::string>& structTypeStack) {
		for (size_t idx = 0; idx < sig.produces.size(); idx++) {
			StackValueType type = sig.produces[idx];
			std::string structType;
			std::string declared;
			auto declIt = sig.producesTypeNames.find(idx);
			if (declIt != sig.producesTypeNames.end()) {
				declared = declIt->second;
			}
			std::string resolved = declared.empty() ? std::string() : substituteTypeParams(declared, bindings);
			bool substituted = !declared.empty() && resolved != declared;
			if (substituted) {
				// A type parameter was bound at this call: the result has the concrete type.
				if (resolved.compare(0, 2, "[]") == 0 || resolved.compare(0, 3, "fn(") == 0) {
					type = StackValueType::PTR;
					structType = resolved;
				} else {
					StackValueType concrete = stringToStackValueType(typeBaseName(resolved));
					if (concrete == StackValueType::INT || concrete == StackValueType::FLOAT ||
							concrete == StackValueType::D128 || concrete == StackValueType::STRING) {
						type = concrete;
					} else if (concrete == StackValueType::PTR) {
						type = StackValueType::PTR;
						structType = resolved; // keeps `<...>` so the fields resolve to concrete types
					} else if (concrete == StackValueType::UNKNOWN) {
						type = StackValueType::UNKNOWN; // bound to an argument of unknown type
						structType = resolved;
					}
					// otherwise the binding itself was unknown: keep the declared coarse type
				}
			} else if (type == StackValueType::PTR) {
				auto stIt = sig.producesStructTypes.find(idx);
				if (stIt != sig.producesStructTypes.end()) {
					structType = stIt->second;
				} else {
					structType = passThroughStructType(sig, idx, consumedStructTypes);
				}
				if (structType.empty() && declared == "ptr") {
					structType = "ptr"; // raw memory, which a value of no known type need not be
				}
			}
			typeStack.push_back(type);
			structTypeStack.push_back(structType);
		}
	}

	// True when this struct's field was declared `?T` rather than `T`.
	bool SemanticValidator::isNullableField(const std::string& structName, const std::string& fieldName) const {
		auto it = mStructNullableFields.find(structName);
		if (it == mStructNullableFields.end()) {
			// Module structs may be registered under the unqualified name.
			size_t colon = structName.rfind("::");
			if (colon == std::string::npos) {
				return false;
			}
			it = mStructNullableFields.find(structName.substr(colon + 2));
			if (it == mStructNullableFields.end()) {
				return false;
			}
		}
		return it->second.find(fieldName) != it->second.end();
	}

	// Whether a value of type `actual` may initialise a field declared `expected`. Structural,
	// so spelling differences that denote the same type do not matter.
	bool SemanticValidator::fieldTypesCompatible(
			const std::string& expected, const std::string& actual, const std::vector<std::string>& typeParams) const {
		std::map<std::string, std::string> bindings;
		std::string why;
		auto canon = [this](const std::string& n) { return canonicalStructName(n); };
		// Strict from the start: a field initializer is a definite assignment, so a bare `ptr`
		// does not satisfy a typed field.
		return unifyTypeName(expected, actual, typeParams, bindings, mMergedModules, canon, why, true);
	}

	bool SemanticValidator::lacksTypeArgs(const std::string& expected, const std::string& actual) const {
		std::string wanted = resolveTypeAliasChain(expected), given = resolveTypeAliasChain(actual);
		while (isArrayTypeName(wanted) && isArrayTypeName(given)) {
			wanted = resolveTypeAliasChain(wanted.substr(2));
			given = resolveTypeAliasChain(given.substr(2));
		}
		if (typeArgsOf(wanted).empty() || !typeArgsOf(given).empty()) {
			return false;
		}
		const std::string base = canonicalStructName(typeBaseName(wanted));
		const std::string made = canonicalStructName(given);
		return made == base || structTypesMatch(made, base, mMergedModules);
	}

	// Writing a field happens in five places -- a named initializer, a positional construction of
	// a local struct, the two positional forms for a module's struct (bare name and `mod::Name`),
	// and `>>field` -- and they had five answers to the same question. The coarse
	// `StackValueType` check each does first catches a string going into an `i64`; this is the
	// part underneath it, where both sides are pointers and the pointer's real type is what
	// separates them. Three of the five did not have that part at all, `>>field` among them, so
	// they took any pointer for any pointer field: an array into a raw `ptr`, a `Point` into a
	// `[]i64`.
	//
	// All five are definite assignments rather than values of unknown provenance, which is what
	// makes the rule strict: an untyped pointer satisfies only a field that asked for a raw `ptr`,
	// and a `[]T` never satisfies one, because an array addresses its header rather than its
	// elements.
	//
	// A field declared `?T` differs in one thing: it takes `null` too (specification 3.6.2), which
	// is a pointer with no type of its own. So is a pointer nothing is known about, such as a
	// global `var P = null`, and that is let through with it. What is declared `ptr` is tracked as
	// one, and refused.
	bool SemanticValidator::fieldValueRejected(const std::string& structName, const std::string& fieldName,
			const std::string& expected, const std::string& actual, std::string& why) const {
		if (expected.empty()) {
			return false; // the field's type was never recorded
		}
		const bool nullable = isNullableField(typeBaseName(structName), fieldName);
		const std::string written = (nullable ? "?" : "") + expected;
		if (actual.empty()) {
			if (nullable || expected == "ptr") {
				return false; // `null`, or a raw pointer where one was asked for
			}
			why = "expects " + expected + ", but got ptr";
			return true;
		}
		if (expected == "ptr") {
			if (actual == "ptr") {
				return false;
			}
			why = rawPtrWhy(actual);
			return true;
		}
		// `F { f = ... }` leaves the struct's type parameters open, so the value may fix them
		std::vector<std::string> openTypeParams;
		if (typeArgsOf(structName).empty()) {
			if (const auto* decl = findStructDeclaration(structName)) {
				openTypeParams = decl->typeParams();
			}
		}
		if (fieldTypesCompatible(expected, actual, openTypeParams)) {
			return false;
		}
		if (nullable) {
			// `q:?Pt` in a module that aliases Pt: the alias is not known outside it, so what the
			// field holds is not either
			const std::string base = typeBaseName(canonicalStructName(expected));
			if (!isStructTypeName(base) && !isBuiltinTypeName(base)) {
				return false;
			}
		}
		why = "expects " + written + ", but got " + actual;
		return true;
	}

	// A field's type for a message: `?Node`, `[]i64`, or the coarse stack type of a field that
	// tracks no type of its own
	std::string SemanticValidator::fieldTypeAsWritten(const std::string& structName, const std::string& fieldName,
			StackValueType type, const std::string& tracked) const {
		if (tracked.empty()) {
			return stackValueTypeToString(type);
		}
		return (isNullableField(typeBaseName(structName), fieldName) ? "?" : "") + tracked;
	}

	// Whether an i64 may be stored in a pointer field declared `declared`. It may be an address,
	// which a raw `ptr` takes; as a struct, an array or a function it is only a crash when the
	// field is read. A type parameter the construction leaves open takes any value.
	bool SemanticValidator::fieldTakesAddress(const std::string& structType, const std::string& declared) const {
		if (declared.empty() || resolveTypeAliasChain(declared) == "ptr") {
			return true;
		}
		if (!typeArgsOf(structType).empty()) {
			return false;
		}
		const auto* decl = findStructDeclaration(structType);
		return decl != nullptr &&
			   std::find(decl->typeParams().begin(), decl->typeParams().end(), declared) != decl->typeParams().end();
	}

	// Warns when a `switch` whose every arm names a variant of one enum leaves some variant
	// unhandled and has no `_` arm -- the arm was probably forgotten, and with no `_` nothing runs.
	//
	// A warning rather than an error, deliberately: an enum variant is an `i64`, and nothing tracks
	// that the value being switched on came from that enum, so this reads the author's intent off
	// the case labels rather than off a type. Inferred intent should not be fatal. If a real sum
	// type ever lands (R3) the subject would have a type and this could become an error.
	void SemanticValidator::checkEnumSwitchExhaustive(IAstNode* switchNode, const std::vector<AstNodeCase*>& cases) {
		std::string enumName;
		std::unordered_set<std::string> covered;
		for (const auto* caseNode : cases) {
			if (caseNode->isDefault()) {
				return; // a `_` arm handles whatever is left
			}
			IAstNode* label = caseNode->value();
			if (!label || label->type() != IAstNode::Type::SCOPED_IDENTIFIER) {
				return; // a literal or constant arm: this is not a switch over one enum
			}
			auto* scoped = static_cast<AstNodeScopedIdentifier*>(label);
			// `mod::Enum::Variant` is held as the scope `mod` and the name `Enum::Variant`
			const std::string fullName = scoped->scope() + "::" + scoped->name();
			const size_t variantSep = fullName.rfind("::");
			const std::string labelEnum = fullName.substr(0, variantSep);
			if (enumName.empty()) {
				enumName = labelEnum;
			} else if (enumName != labelEnum) {
				return; // arms from two different enums
			}
			covered.insert(fullName.substr(variantSep + 2));
		}
		if (enumName.empty()) {
			return;
		}
		auto it = mEnumVariants.find(enumName);
		if (it == mEnumVariants.end()) {
			// The scope is not a known enum -- a module constant, say.
			return;
		}
		// Two variants may share a value, and then one arm handles both
		std::unordered_set<std::string> coveredValues;
		for (const std::string& variant : covered) {
			if (const std::string* value = findScopedConstant(enumName, variant)) {
				coveredValues.insert(*value);
			}
		}
		std::vector<std::string> missing;
		for (const std::string& variant : it->second) {
			const std::string* value = findScopedConstant(enumName, variant);
			if (covered.count(variant) == 0 && (!value || coveredValues.count(*value) == 0)) {
				missing.push_back(variant);
			}
		}
		if (missing.empty()) {
			return;
		}
		std::string msg = "switch on enum '" + enumName + "' does not handle ";
		for (size_t i = 0; i < missing.size() && i < 4; i++) {
			if (i > 0) {
				msg += ", ";
			}
			msg += missing[i];
		}
		if (missing.size() > 4) {
			msg += " and " + std::to_string(missing.size() - 4) + " more";
		}
		msg += "; add the missing arm(s), or a '_' arm if that is deliberate";
		reportWarning(switchNode, msg.c_str());
	}

	std::string SemanticValidator::canonicalStructName(const std::string& written) const {
		// An alias is the type it names, so `[]Flag` unifies with `[]i64` when Flag is i64
		const std::string name = resolveTypeAliasChain(written);
		if (name.empty() || name.find("::") != std::string::npos || mDefinedStructs.count(name) > 0) {
			return name;
		}
		for (const auto& moduleEntry : mModuleStructs) {
			if (moduleEntry.second.find(name) != moduleEntry.second.end()) {
				return moduleEntry.first + "::" + name;
			}
		}
		return name;
	}

	std::optional<FunctionSignature> SemanticValidator::parseFnTypeString(const std::string& typeStr) const {
		const std::string resolved = resolveTypeAliasChain(typeStr);
		std::vector<std::string> ins, outs;
		if (!splitFnType(resolved, ins, outs)) {
			return std::nullopt;
		}
		FunctionSignature sig;
		// A stack variable at the bottom of a list is not a value; it is kept aside
		if (!ins.empty() && isStackVariableName(ins.front())) {
			sig.inputStackVariable = ins.front();
			ins.erase(ins.begin());
		}
		if (!outs.empty() && isStackVariableName(outs.front())) {
			sig.outputStackVariable = outs.front();
			outs.erase(outs.begin());
		}
		auto add = [&](const std::vector<std::string>& names, std::vector<StackValueType>& types,
						   std::unordered_map<size_t, std::string>& structTypes,
						   std::unordered_map<size_t, std::string>& typeNames) {
			for (size_t i = 0; i < names.size(); i++) {
				const std::string name = resolveTypeAliasChain(names[i]);
				StackValueType t = stringToStackValueType(name);
				types.push_back(t);
				typeNames[i] = name;
				if (t == StackValueType::PTR && name != "ptr") {
					structTypes[i] = name;
				}
			}
		};
		add(ins, sig.consumes, sig.parameterStructTypes, sig.parameterTypeNames);
		add(outs, sig.produces, sig.producesStructTypes, sig.producesTypeNames);
		return sig;
	}

	StackValueType SemanticValidator::resolveFieldType(const std::string& structType, const std::string& fieldName,
			std::string& fieldStructType, bool* unboundTypeParam) const {
		fieldStructType.clear();
		if (unboundTypeParam) {
			*unboundTypeParam = false;
		}
		std::string base = typeBaseName(structType);
		const auto* fields = lookupStructFieldTypes(base);
		if (fields == nullptr) {
			return StackValueType::UNKNOWN;
		}
		auto fieldIt = fields->find(fieldName);
		if (fieldIt == fields->end()) {
			return StackValueType::UNKNOWN;
		}
		StackValueType type = fieldIt->second;
		std::string declared;
		auto fstIt = mStructFieldStructTypes.find(base);
		if (fstIt == mStructFieldStructTypes.end()) {
			// Module structs may be registered under the unqualified name.
			size_t colon = base.rfind("::");
			if (colon != std::string::npos) {
				fstIt = mStructFieldStructTypes.find(base.substr(colon + 2));
			}
		}
		if (fstIt != mStructFieldStructTypes.end()) {
			auto nm = fstIt->second.find(fieldName);
			if (nm != fstIt->second.end()) {
				declared = nm->second;
			}
		}
		// Is the declared field type one of the struct's type parameters?
		AstNodeStructDeclaration* decl = nullptr;
		auto dIt = mStructDeclarations.find(base);
		if (dIt != mStructDeclarations.end()) {
			decl = dIt->second;
		} else {
			auto mIt = mModuleStructDeclarations.find(base);
			if (mIt != mModuleStructDeclarations.end()) {
				decl = mIt->second;
			}
		}
		if (decl != nullptr && !declared.empty()) {
			const auto& tps = decl->typeParams();
			auto tp = std::find(tps.begin(), tps.end(), declared);
			if (tp != tps.end()) {
				std::vector<std::string> args = typeArgsOf(structType);
				size_t index = static_cast<size_t>(tp - tps.begin());
				if (index < args.size()) {
					const std::string& arg = args[index];
					if (arg.compare(0, 2, "[]") == 0 || arg.compare(0, 3, "fn(") == 0) {
						fieldStructType = arg;
						return StackValueType::PTR;
					}
					StackValueType concrete = stringToStackValueType(typeBaseName(arg));
					if (concrete == StackValueType::INT || concrete == StackValueType::FLOAT ||
							concrete == StackValueType::D128 || concrete == StackValueType::STRING) {
						return concrete;
					}
					if (concrete == StackValueType::PTR || concrete == StackValueType::UNKNOWN) {
						fieldStructType = arg;
						return concrete;
					}
				}
				if (unboundTypeParam) {
					*unboundTypeParam = true;
				}
				fieldStructType = declared;
				return type;
			}
		}
		// `items:[]T` of an `Arr<i64>` is a `[]i64`
		fieldStructType = substituteTypeParams(declared, receiverTypeBindings(structType));
		return type;
	}

	// A named function and a lambda both start their body here. The two used to keep a loop
	// each, and they drifted: only the lambda's dropped a shadowed capture's struct type.
	void SemanticValidator::bindSignatureInputs(const std::vector<std::unique_ptr<IAstNode>>& params, bool bindParams,
			std::unordered_map<std::string, StackValueType>& localVariables, std::vector<StackValueType>& typeStack,
			std::vector<std::string>& structTypeStack) {
		for (const auto& paramNode : params) {
			AstNodeParameter* param = static_cast<AstNodeParameter*>(paramNode.get());
			if (!isValidTypeName(param->typeString())) {
				reportError(param, invalidTypeMessage(param->typeString(), parameterSuffix(param)).c_str());
			}
			SignatureType type = signatureType(param->typeString(), "");
			if (type.name == "ptr") {
				type.tracked = "ptr"; // raw memory, which a value of no known type need not be
			}
			if (bindParams && param->hasName()) {
				// Named input of a `def`: bound as a local variable
				localVariables[param->name()] = type.stack;
				if (type.tracked.empty()) {
					// A parameter shadows a capture of the same name, including its struct type.
					mLocalVariableStructTypes.erase(param->name());
				} else {
					mLocalVariableStructTypes[param->name()] = type.tracked;
				}
			} else {
				// `fn` input, or an unnamed one: stays on the stack
				typeStack.push_back(type.stack);
				structTypeStack.push_back(type.tracked);
			}
		}
	}

	namespace {
		constexpr const char* LEFT_IN_TEST_HINT =
				"a test must consume every value: check it with 'testing::assert_true', 'testing::assert_eq' or "
				"another assertion, or 'drop' it";
	} // namespace

	// Skipped when the end cannot be reached, each `return` being checked where it stands, or the
	// stack effect cannot be known (e.g. `read`).
	void SemanticValidator::checkBodyEnd(IAstNode* node, IAstNode* body, const std::vector<StackValueType>& typeStack,
			const std::vector<std::string>& structTypeStack) {
		if (!body || diverges(body) || mHasUnpredictableStack) {
			return;
		}
		if (mBody.kind == BodyContext::Kind::Test) {
			if (!typeStack.empty()) {
				const std::string errorMsg = mBody.label + " has no outputs, but its body leaves " +
											 std::to_string(typeStack.size()) + " value(s) on the stack";
				reportErrorWithHint(node, errorMsg.c_str(), LEFT_IN_TEST_HINT);
			}
			return;
		}
		checkOutputFloor(node);
		if (typeStack.size() != mBody.outputs->size()) {
			const std::string errorMsg = mBody.label + " declares " + std::to_string(mBody.outputs->size()) +
										 " output(s) but body leaves " + std::to_string(typeStack.size()) +
										 " value(s) on the stack";
			reportError(node, errorMsg.c_str());
			return;
		}
		checkOutputTypes(node, typeStack, structTypeStack);
	}

	void SemanticValidator::checkReturn(IAstNode* node, const std::vector<StackValueType>& typeStack,
			const std::vector<std::string>& structTypeStack) {
		if (mBody.unreachable || mHasUnpredictableStack) {
			return;
		}
		switch (mBody.kind) {
		case BodyContext::Kind::Unchecked:
			break;
		case BodyContext::Kind::Inferred:
			mBody.returns.push_back({node, typeStack, structTypeStack});
			break;
		case BodyContext::Kind::Defer:
			if (typeStack.size() != mBody.depth) {
				const long long effect = static_cast<long long>(typeStack.size()) - static_cast<long long>(mBody.depth);
				const std::string errorMsg = "'return' in a 'defer' ends the block, which must have zero net stack "
											 "effect, but changes stack by " +
											 std::to_string(effect);
				reportError(node, errorMsg.c_str());
			}
			break;
		case BodyContext::Kind::Test:
			if (!typeStack.empty()) {
				const std::string errorMsg = mBody.label + " has no outputs, but 'return' leaves " +
											 std::to_string(typeStack.size()) + " value(s) on the stack";
				reportErrorWithHint(node, errorMsg.c_str(), LEFT_IN_TEST_HINT);
			}
			break;
		case BodyContext::Kind::Declared: {
			checkOutputFloor(node);
			const size_t expected = mBody.outputs->size();
			if (typeStack.size() != expected) {
				const std::string errorMsg = "'return' in function expecting " + std::to_string(expected) +
											 " return value" + (expected == 1 ? "" : "s") + ", but stack has " +
											 std::to_string(typeStack.size());
				if (typeStack.size() > expected) {
					reportErrorWithHint(node, errorMsg.c_str(),
							"a 'return' must leave exactly the declared outputs: consume or drop the other values "
							"first");
				} else {
					reportError(node, errorMsg.c_str());
				}
				break;
			}
			checkOutputTypes(node, typeStack, structTypeStack);
			break;
		}
		}
	}

	void SemanticValidator::checkOutputFloor(const IAstNode* node) {
		if (mFloorStackVariable == mBody.outputStackVariable) {
			return;
		}
		const auto describe = [](const std::string& v) { return v.empty() ? std::string("its inputs") : v; };
		const std::string msg = mBody.label + " leaves the stack on " + describe(mFloorStackVariable) +
								", but declares its outputs on " + describe(mBody.outputStackVariable);
		reportError(node, msg.c_str());
	}

	void SemanticValidator::settleInferredReturns(
			IAstNode* body, std::vector<StackValueType>& typeStack, std::vector<std::string>& structTypeStack) {
		if (mHasUnpredictableStack || mBody.returns.empty()) {
			return;
		}
		if (diverges(body)) {
			typeStack = mBody.returns.front().typeStack;
			structTypeStack = mBody.returns.front().structTypeStack;
		}
		auto known = [](StackValueType type) {
			return type != StackValueType::ANY && type != StackValueType::UNKNOWN && type != StackValueType::TYPEVAR;
		};
		for (const auto& exit : mBody.returns) {
			if (exit.typeStack.size() != typeStack.size()) {
				const std::string msg = "'return' leaves " + std::to_string(exit.typeStack.size()) +
										" value(s) on the stack, but another way out of the 'fn { }' leaves " +
										std::to_string(typeStack.size()) + "; every way out has to leave the same";
				reportError(exit.node, msg.c_str());
				continue;
			}
			for (size_t i = 0; i < typeStack.size(); i++) {
				if (known(exit.typeStack[i]) && known(typeStack[i]) && exit.typeStack[i] != typeStack[i]) {
					const std::string msg = "'return' leaves a value of type " +
											std::string(stackValueTypeToString(exit.typeStack[i])) +
											" where another way out of the 'fn { }' leaves " +
											stackValueTypeToString(typeStack[i]) +
											"; every way out has to leave the same";
					reportError(exit.node, msg.c_str());
					break;
				}
			}
		}
	}

	static bool isOpenType(StackValueType type) {
		return type == StackValueType::ANY || type == StackValueType::UNKNOWN || type == StackValueType::TYPEVAR;
	}

	void SemanticValidator::checkOutputTypes(IAstNode* node, const std::vector<StackValueType>& typeStack,
			const std::vector<std::string>& structTypeStack) {
		const std::string& label = mBody.label;
		const bool nameOutputs = mBody.nameOutputs;
		const auto& outputs = *mBody.outputs;
		std::vector<CastDirection> checks(outputs.size());
		bool anyCheckNeeded = false;
		for (size_t i = 0; i < outputs.size(); i++) {
			const AstNodeParameter* outParam = static_cast<const AstNodeParameter*>(outputs[i].get());
			const StackValueType expectedType = stringToStackValueType(outParam->typeString());
			const StackValueType actualType = typeStack[i];
			if (isOpenType(expectedType)) {
				continue;
			}
			// Only the running program knows whether it is what the signature says
			if (isOpenType(actualType)) {
				checks[i] = anyCheck(expectedType, outParam->typeString());
				anyCheckNeeded = true;
				continue;
			}
			if (actualType != expectedType) {
				std::string errorMsg = label + " output " + std::to_string(i + 1);
				if (nameOutputs) {
					errorMsg += " ('" + outParam->name() + "')";
				}
				errorMsg += " expects ";
				errorMsg += stackValueTypeToString(expectedType);
				errorMsg += " but got ";
				errorMsg += stackValueTypeToString(actualType);
				reportError(node, errorMsg.c_str());
			} else if (actualType == StackValueType::PTR) {
				// Both are PTR — compare the pointer's real type structurally, with the function's
				// own type parameters as wildcards. Inside `fn map<T, U>(… -- r:[]U)` the result
				// is built from an empty `[]` literal, which is `[]any`: U is unbound in the body,
				// so it must accept that.
				const std::string& expectedStructType = outParam->typeString();
				const std::string actualStructType = (i < structTypeStack.size()) ? structTypeStack[i] : "";
				std::map<std::string, std::string> outBindings;
				std::string outWhy;
				auto canon = [this](const std::string& n) { return canonicalStructName(n); };
				const bool mismatch = !expectedStructType.empty() && !actualStructType.empty() &&
									  !unifyTypeName(expectedStructType, actualStructType, mCurrentTypeParams,
											  outBindings, mMergedModules, canon, outWhy);
				if (mismatch) {
					const std::string which = nameOutputs ? "'" + outParam->name() + "'" : std::to_string(i + 1);
					const std::string errorMsg = label + " output " + which + " expects type '" + expectedStructType +
												 "' but got '" + actualStructType + "'";
					reportTypeMismatch(node, errorMsg, expectedStructType, actualStructType);
				}
			}
		}
		// A body walked again, with nothing left to check, may be one that needed it before
		auto* site = dynamic_cast<ReturnSite*>(node);
		if (site && anyCheckNeeded && mInferringEffect == 0) {
			site->setResultCasts(checks);
		}
	}

	// Names starting with `_` are deliberately unused.
	void SemanticValidator::warnUnusedParams(
			const std::vector<std::unique_ptr<IAstNode>>& params, const IAstNode* body) {
		auto counts = [](const AstNodeParameter* param) { return param->hasName() && param->name()[0] != '_'; };
		std::unordered_set<std::string> paramNames;
		for (const auto& paramNode : params) {
			const AstNodeParameter* param = static_cast<const AstNodeParameter*>(paramNode.get());
			if (counts(param)) {
				paramNames.insert(param->name());
			}
		}
		if (!body || paramNames.empty()) {
			return;
		}
		std::unordered_set<std::string> refs;
		collectIdentifierRefs(body, refs, paramNames);
		for (const auto& paramNode : params) {
			const AstNodeParameter* param = static_cast<const AstNodeParameter*>(paramNode.get());
			if (counts(param) && refs.find(param->name()) == refs.end()) {
				reportWarning(param, ("Unused parameter '" + param->name() + "'").c_str());
			}
		}
	}

	void SemanticValidator::typeCheckFunction(IAstNode* node) {
		if (!node) {
			return;
		}

		if (node->type() == IAstNode::Type::STRUCT_DECLARATION) {
			typeCheckFieldDefaults(static_cast<AstNodeStructDeclaration*>(node));
			return;
		}

		// `var xs = [1 2]` or `var p = P { x = 1 }`: a literal outside any body
		if (node->type() == IAstNode::Type::GLOBAL_VAR_DECLARATION) {
			IAstNode* value = static_cast<AstNodeGlobalVar*>(node)->initializerNode();
			if (value && value->type() == IAstNode::Type::ARRAY_LITERAL) {
				auto* literal = static_cast<AstNodeArrayLiteral*>(value);
				if (literal->hasElementType()) {
					validateSizedArrayLiteral(literal);
					typeCheckArraySize(literal, {});
				} else {
					typeCheckArrayElements(literal, {});
				}
			} else if (value && value->type() == IAstNode::Type::STRUCT_CONSTRUCTION) {
				std::vector<StackValueType> typeStack;
				std::vector<std::string> structTypeStack;
				std::unordered_map<std::string, StackValueType> localVariables;
				typeCheckStructConstruction(value, typeStack, localVariables, structTypeStack);
			}
		}

		// A body that referenced a removed builtin has already been diagnosed. Its
		// stack simulation would be off by the removed op's effect from that point
		// on, so every downstream underflow/arity error would be noise pointing at
		// lines the user must not change. Skip the simulation, keep the real error.
		if (mBodiesWithRemovedBuiltins.count(node)) {
			return;
		}

		// Type check each function definition
		if (node->type() == IAstNode::Type::FUNCTION_DECLARATION) {
			AstNodeFunctionDeclaration* func = static_cast<AstNodeFunctionDeclaration*>(node);
			std::vector<StackValueType> typeStack;
			std::vector<std::string> structTypeStack;
			std::unordered_map<std::string, StackValueType> localVariables;

			// Set current type parameters for generic functions
			mCurrentTypeParams = func->typeParams();

			// The function's stack variables. The modelled stack stands on the input one: the
			// values below the named inputs, which the body may not look into.
			mCurrentStackVariables = func->stackVariables();
			mFloorStackVariable = func->inputStackVariable();
			mCurrentFunctionBody = func->body();
			checkStackVariableDeclarations(func);
			checkEntrySignature(func);

			// Clear local variable struct types for this function
			mLocalVariableStructTypes.clear();
			mSharedLocals.clear();

			// Initialize type stack with input parameters. They stay on the stack, and any
			// names they carry are documentation only, unless the function is `def`, which
			// binds them as local variables at entry.
			const bool bindParams = !func->isStack();
			bindSignatureInputs(func->inputParameters(), bindParams, localVariables, typeStack, structTypeStack);

			// Track whether current function is fallible (for panic validation)
			mCurrentFunctionFallible = func->throws();
			mBody = {};
			mBody.kind = BodyContext::Kind::Declared;
			mBody.label = "Function '" + func->name() + "'";
			mBody.nameOutputs = true;
			mBody.outputs = &func->outputParameters();
			mBody.outputStackVariable = func->outputStackVariable();
			// The variadic entry points consume values their signature does not declare -- the
			// pile `read` leaves below the frame, which nothing in the body names. Call sites
			// already treat them this way (see the same list in the SCOPED_IDENTIFIER case); the
			// bodies need it too, or their own loops read as consuming values that are not there.
			mHasUnpredictableStack = isVariadicStackConsumer(func->name(), mFilename);

			// For methods, register the receiver as a local variable (it's implicitly bound)
			if (func->hasReceiver()) {
				const std::string& receiverName = func->receiverName();
				localVariables[receiverName] = StackValueType::PTR;
				// With its type arguments: the fields of a `Box<i64>` are i64
				mLocalVariableStructTypes[receiverName] =
						func->receiverType() + typeArgListOf(func->receiverTypeParams());
			}

			// Type check the function body
			if (func->body()) {
				typeCheckBlock(func->body(), typeStack, localVariables, structTypeStack);
			}

			mFinalStackFunction = func->name();
			mFinalStackTypes = typeStack;
			mFinalStackStructTypes = structTypeStack;

			// Warn about unused named parameters. A `fn` name is documentation and
			// is never referenced by definition, so there is nothing to warn about.
			if (func->body() && bindParams) {
				warnUnusedParams(func->inputParameters(), func->body());
			}

			checkBodyEnd(func, func->body(), typeStack, structTypeStack);

			// Reset function state
			mCurrentFunctionFallible = false;
			mBody = {};

			// Clear type parameters after type checking
			mCurrentTypeParams.clear();
		}

		// Type check test declarations
		if (node->type() == IAstNode::Type::TEST_DECLARATION) {
			AstNodeTest* test = static_cast<AstNodeTest*>(node);
			std::vector<StackValueType> typeStack;
			std::vector<std::string> structTypeStack;
			std::unordered_map<std::string, StackValueType> localVariables;

			// Clear local variable struct types for this test
			mLocalVariableStructTypes.clear();
			mSharedLocals.clear();

			// Checked as a function with no inputs and no outputs, and nothing carried over from the
			// function checked before it
			mCurrentStackVariables.clear();
			mFloorStackVariable.clear();
			mCurrentFunctionBody = test->body();
			mHasUnpredictableStack = false;
			mBody = {};
			mBody.kind = BodyContext::Kind::Test;
			mBody.label = "Test '" + test->name() + "'";

			if (test->body()) {
				typeCheckBlock(test->body(), typeStack, localVariables, structTypeStack);
			}
			checkBodyEnd(test, test->body(), typeStack, structTypeStack);

			mBody = {};
		}

		// Recursively process children
		for (auto* child : node->children()) {
			typeCheckFunction(child);
		}
	}

	namespace {
		// The struct constructions one field default runs: which struct, and the construction that
		// gives some of its fields, null for `[n]T`, which gives none
		struct DefaultConstruction {
			std::string structName;
			const AstNodeStructConstruction* construct;
		};

		void collectDefaultConstructions(const IAstNode* node, std::vector<DefaultConstruction>& out) {
			if (!node) {
				return;
			}
			if (node->type() == IAstNode::Type::STRUCT_CONSTRUCTION) {
				auto* construct = static_cast<const AstNodeStructConstruction*>(node);
				out.push_back({construct->structName(), construct});
			} else if (node->type() == IAstNode::Type::ARRAY_LITERAL) {
				// `[]T` constructs nothing
				auto* literal = static_cast<const AstNodeArrayLiteral*>(node);
				if (literal->hasElementType() && !literal->elements().empty()) {
					out.push_back({literal->elementType(), nullptr});
				}
			}
			for (size_t i = 0; i < node->childCount(); i++) {
				collectDefaultConstructions(node->child(i), out);
			}
		}
	} // namespace

	// `start` is a field of the file being checked, whose names are in scope as written; a default
	// reached in a module is written in that module's names.
	void SemanticValidator::checkStructDefaultCycle(const AstNodeStructField* start) {
		std::vector<std::pair<const AstNodeStructField*, std::string>> pending{{start, ""}};
		std::unordered_set<const AstNodeStructField*> seen;
		while (!pending.empty()) {
			const auto [from, module] = pending.back();
			pending.pop_back();
			std::vector<DefaultConstruction> constructions;
			for (const auto& value : from->defaultValue()) {
				collectDefaultConstructions(value.get(), constructions);
			}
			for (const auto& [written, construct] : constructions) {
				const std::string name = typeBaseName(resolveTypeAliasChain(written));
				std::string key = module + "::" + name;
				if (module.empty() || !mModuleStructDeclarations.count(key)) {
					key = constructedStructKey(name);
				}
				const AstNodeStructDeclaration* decl = key.empty() ? nullptr : findStructDeclaration(key);
				if (!decl) {
					continue; // Reported as an unknown struct
				}
				std::unordered_set<std::string> given;
				if (construct) {
					for (const auto& init : construct->fieldInits()) {
						given.insert(init.fieldName);
					}
				}
				const size_t colon = key.rfind("::");
				const std::string declModule = colon == std::string::npos ? "" : key.substr(0, colon);
				for (const auto& field : decl->fields()) {
					if (!field->hasDefaultValue() || given.count(field->name())) {
						continue;
					}
					if (field.get() == start) {
						const std::string msg = "The default of field '" + start->name() + "' constructs a '" +
												decl->name() + "' that needs the same default, without end";
						reportError(start, msg.c_str());
						return;
					}
					if (seen.insert(field.get()).second) {
						pending.emplace_back(field.get(), declModule);
					}
				}
			}
		}
	}

	namespace {
		// Element type of an array literal, as a type *name* ("i64", "[]f64", "Point"), or an
		// empty string when the element alone does not say it: typeCheckArrayElements then goes
		// by the value the element leaves.
		std::string arrayElementTypeName(
				IAstNode* elem, const std::unordered_map<std::string, StackValueType>& localVariables) {
			if (elem == nullptr) {
				return "";
			}
			switch (elem->type()) {
			case IAstNode::Type::LITERAL: {
				auto* lit = static_cast<AstNodeLiteral*>(elem);
				switch (lit->literalType()) {
				case AstNodeLiteral::LiteralType::INTEGER:
				case AstNodeLiteral::LiteralType::BOOL:
					return "i64";
				case AstNodeLiteral::LiteralType::FLOAT:
					return "f64";
				case AstNodeLiteral::LiteralType::D128:
					return "d128";
				case AstNodeLiteral::LiteralType::STRING:
					return "str";
				default:
					return "";
				}
			}
			case IAstNode::Type::ARRAY_LITERAL: {
				auto* nested = static_cast<AstNodeArrayLiteral*>(elem);
				if (nested->hasElementType()) {
					return nested->declaredArrayType();
				}
				return "";
			}
			case IAstNode::Type::IDENTIFIER: {
				// A local's coarse stack type is enough for the scalar cases; for a pointer the
				// caller goes by the struct or array type the local carries.
				auto it = localVariables.find(static_cast<AstNodeIdentifier*>(elem)->name());
				if (it == localVariables.end()) {
					return "";
				}
				return qdTypeName(it->second, "", "");
			}
			default:
				return "";
			}
		}
	} // namespace

	bool SemanticValidator::pointeesDisagree(const std::string& a, const std::string& b) const {
		return !a.empty() && !b.empty() && !fieldTypesCompatible(a, b) && !fieldTypesCompatible(b, a);
	}

	bool SemanticValidator::pointeeWider(const std::string& a, const std::string& b) const {
		return !a.empty() && !b.empty() && fieldTypesCompatible(a, b) && !fieldTypesCompatible(b, a);
	}

	std::optional<SemanticValidator::TypeDisagreement> SemanticValidator::mergeStacks(
			std::vector<StackValueType>& typeStack, std::vector<std::string>& structTypeStack,
			const std::vector<StackValueType>& otherStack, const std::vector<std::string>& otherStructStack,
			bool mustKeep) const {
		auto named = [](StackValueType type, const std::string& structType) -> std::string {
			return qdTypeName(type, "_", structType.empty() || structType == "_" ? "ptr" : structType.c_str());
		};
		std::optional<TypeDisagreement> found;
		// By the distance from the top, which both kinds of stack are sure to agree on
		const size_t depth = std::min(typeStack.size(), otherStack.size());
		if (structTypeStack.size() < typeStack.size()) {
			structTypeStack.insert(structTypeStack.begin(), typeStack.size() - structTypeStack.size(), "");
		}
		for (size_t below = 0; below < depth; below++) {
			StackValueType& type = typeStack[typeStack.size() - 1 - below];
			std::string& structType = structTypeStack[structTypeStack.size() - 1 - below];
			const StackValueType otherType = otherStack[otherStack.size() - 1 - below];
			const std::string otherStruct = below < otherStructStack.size()
													? otherStructStack[otherStructStack.size() - 1 - below]
													: std::string();
			if (type == otherType && structType == otherStruct) {
				continue;
			}
			if (isOpenType(type) || isOpenType(otherType)) {
				// An `any` on either path stays one, which is checked where a definite type is wanted
				type = type == StackValueType::ANY || otherType == StackValueType::ANY ? StackValueType::ANY
																					   : StackValueType::UNKNOWN;
				structType.clear();
				continue;
			}
			const bool otherWider = type == otherType && pointeeWider(otherStruct, structType);
			if (type != otherType || pointeesDisagree(structType, otherStruct) || (mustKeep && otherWider)) {
				if (!found) {
					found = TypeDisagreement{named(type, structType), named(otherType, otherStruct),
							below == 0 ? "on top of the stack" : std::to_string(below) + " below the top of the stack"};
				}
				type = StackValueType::UNKNOWN; // said once, here
				structType.clear();
				continue;
			}
			// `null` and an empty `[]` take the type of what the other path leaves, and a `Box<i64>`
			// that is a `Box` on the other path is only known to be a `Box`
			if (structType.empty() || structType == "_" || isPartialArrayOf(structType, otherStruct) || otherWider) {
				structType = otherStruct;
			}
		}
		return found;
	}

	void SemanticValidator::popCondition(const IAstNode* node, const std::string& word,
			std::vector<StackValueType>& typeStack, std::vector<std::string>& structTypeStack) {
		const StackValueType type = typeStack.back();
		typeStack.pop_back();
		std::string structType;
		if (!structTypeStack.empty()) {
			structType = structTypeStack.back();
			structTypeStack.pop_back();
		}
		if (type != StackValueType::FLOAT && type != StackValueType::D128 && type != StackValueType::STRING &&
				type != StackValueType::PTR) {
			return;
		}
		const char* got = structType.empty() || structType == "_" ? "ptr" : structType.c_str();
		const std::string msg =
				"Type error in '" + word + "': expects an i64 condition, got " + qdTypeName(type, "", got);
		const char* other = type == StackValueType::PTR		 ? "null"
							: type == StackValueType::STRING ? "\"\""
							: type == StackValueType::D128	 ? "0.0d"
															 : "0.0";
		const std::string hint = std::string("compare it, which leaves an i64: '") + other + " != " + word + "'";
		reportErrorWithHint(node, msg.c_str(), hint.c_str());
	}

	// A loop body has to leave the stack exactly as it found it: the next iteration starts where
	// the last one ended, so a body with a non-zero effect makes the depth at the loop head a
	// function of the trip count, which is a runtime value.
	//
	// The exits are the other half. `for` can leave by running off the end of its range, at the
	// head depth, so each of its `break`s has to agree with that. `loop` has no fall-through exit,
	// so its `break`s are the only way out and they are what define the depth after the loop --
	// `0 loop { ... dup 10 gt if { drop break } ... }` carries a counter on the stack and drops it
	// on the way out, a net effect of -1 that is perfectly well defined. They only have to agree
	// with each other. A `continue` jumps back to the head, so it must be at the head depth in
	// both forms.
	//
	// Nothing checked any of this before. `loop` instead declared the whole enclosing function to
	// have an unpredictable stack, which switched off the declared-effect check, the if-arm
	// balance check and the defer-effect check for every function containing one -- most
	// non-trivial functions in the corpus, with `loop` at 182 uses and `while` gone. A
	// `( -- r:i64)` function whose loop body pushed an unconsumed value each iteration compiled
	// clean and returned with junk on the stack.
	void SemanticValidator::checkLoopStackEffect(IAstNode* body, const char* loopKeyword, bool exitsByFallthrough,
			std::vector<StackValueType>& typeStack, std::vector<std::string>& structTypeStack,
			const std::vector<StackValueType>& bodyEndStack, const std::vector<std::string>& bodyEndStructStack) {
		// Something in the body already defeated the model (an unresolved name, `read`, an FFI
		// call); its depth numbers are not evidence of anything.
		if (mHasUnpredictableStack || !body) {
			return;
		}

		const size_t headDepth = typeStack.size();
		const size_t bodyEndDepth = bodyEndStack.size();
		const std::vector<StackValueType> headStack = typeStack;
		const std::vector<std::string> headStructStack = structTypeStack;
		// Every way out of a `for`, no iteration at all among them, and what each leaves
		auto leavesFor = [&](const std::vector<StackValueType>& stack, const std::vector<std::string>& structs) {
			if (exitsByFallthrough) {
				mergeStacks(typeStack, structTypeStack, stack, structs);
			}
		};
		// What a way back to the head, or out of a `for`, leaves against what the loop started on.
		// The body was checked on what the head has, so a way back has to keep that.
		auto differsFromHead = [&](const std::vector<StackValueType>& stack, const std::vector<std::string>& structs,
									   bool goesBack) {
			std::vector<StackValueType> head = headStack;
			std::vector<std::string> headStructs = headStructStack;
			return mergeStacks(head, headStructs, stack, structs, goesBack);
		};

		auto describe = [](size_t depth, size_t against) {
			long long delta = static_cast<long long>(depth) - static_cast<long long>(against);
			std::string s = std::to_string(delta < 0 ? -delta : delta);
			s += " value";
			if (delta != 1 && delta != -1) {
				s += "s";
			}
			return s + (delta > 0 ? " deeper" : " shallower");
		};

		if (!diverges(body) && bodyEndDepth != headDepth) {
			std::string msg = std::string(loopKeyword) + " body leaves the stack " + describe(bodyEndDepth, headDepth) +
							  " than it found it; a loop body must leave the stack as it found it, since the "
							  "next iteration starts where the last one ended (bind what you are accumulating "
							  "to a named local instead)";
			reportErrorConditional(body, msg.c_str(), true);
		} else if (!diverges(body)) {
			if (const auto differs = differsFromHead(bodyEndStack, bodyEndStructStack, true)) {
				const std::string msg = std::string(loopKeyword) + " body leaves " + differs->theirs +
										" where it found " + differs->mine + ", " + differs->where +
										"; a loop body must leave the stack as it found it, since the next "
										"iteration starts where the last one ended";
				reportError(body, msg.c_str());
			}
			leavesFor(bodyEndStack, bodyEndStructStack);
		}

		// `break`, or the `while` / `until` that left on its flag
		auto exitWord = [](const IAstNode* node) -> std::string {
			if (node->type() == IAstNode::Type::CONDITIONAL_BREAK) {
				return static_cast<const AstNodeConditionalBreak*>(node)->keyword();
			}
			return "break";
		};

		const LoopJump* firstBreak = nullptr;
		std::vector<StackValueType> exitStack;
		std::vector<std::string> exitStructStack;
		for (const auto& jump : mLoopJumps) {
			// One that never runs leaves nothing, unless the whole loop is never reached
			if (jump.unreachable && !mBody.unreachable) {
				continue;
			}
			if (!jump.isBreak) {
				if (jump.typeStack.size() != headDepth) {
					std::string msg = std::string("'continue' leaves the stack ") +
									  describe(jump.typeStack.size(), headDepth) + " than the " + loopKeyword +
									  " head; 'continue' jumps back to the head, so it has to leave the stack "
									  "the way an iteration starts";
					reportErrorConditional(jump.node, msg.c_str(), true);
				} else if (const auto differs = differsFromHead(jump.typeStack, jump.structTypeStack, true)) {
					const std::string msg = "'continue' leaves " + differs->theirs + " where the " + loopKeyword +
											" head has " + differs->mine + ", " + differs->where +
											"; 'continue' jumps back to the head, so it has to leave the stack "
											"the way an iteration starts";
					reportError(jump.node, msg.c_str());
				}
				if (jump.typeStack.size() == headDepth) {
					leavesFor(jump.typeStack, jump.structTypeStack);
				}
				continue;
			}
			if (exitsByFallthrough) {
				if (jump.typeStack.size() != headDepth) {
					std::string msg = "'" + exitWord(jump.node) + "' leaves the stack " +
									  describe(jump.typeStack.size(), headDepth) + " than the " + loopKeyword +
									  " head; a '" + loopKeyword +
									  "' also exits by running off the end of its range, and what follows cannot "
									  "read a value whose presence depends on which way it left";
					reportErrorConditional(jump.node, msg.c_str(), true);
				} else {
					if (const auto differs = differsFromHead(jump.typeStack, jump.structTypeStack, false)) {
						const std::string msg = "'" + exitWord(jump.node) + "' leaves " + differs->theirs +
												" where the " + loopKeyword + " head has " + differs->mine + ", " +
												differs->where + "; a '" + loopKeyword +
												"' also exits by running off the end of its range, and what "
												"follows cannot read a value whose type depends on which way it left";
						reportError(jump.node, msg.c_str());
					}
					leavesFor(jump.typeStack, jump.structTypeStack);
				}
				continue;
			}
			if (!firstBreak) {
				firstBreak = &jump;
				exitStack = jump.typeStack;
				exitStructStack = jump.structTypeStack;
			} else if (jump.typeStack.size() != firstBreak->typeStack.size()) {
				std::string msg = "'" + exitWord(jump.node) + "' leaves the stack " +
								  describe(jump.typeStack.size(), firstBreak->typeStack.size()) + " than '" +
								  exitWord(firstBreak->node) +
								  "' in the same loop; every way out has to agree, since "
								  "what follows cannot read a value whose presence depends on which one ran";
				reportErrorConditional(jump.node, msg.c_str(), true);
			} else if (const auto differs =
							   mergeStacks(exitStack, exitStructStack, jump.typeStack, jump.structTypeStack)) {
				const std::string msg = "'" + exitWord(jump.node) + "' leaves " + differs->theirs +
										" where another way out of the same loop leaves " + differs->mine + ", " +
										differs->where +
										"; every way out has to agree, since what follows cannot read a value "
										"whose type depends on which one ran";
				reportError(jump.node, msg.c_str());
			}
		}

		// A `loop` leaves the stack the way its breaks did. With no break it never falls out at
		// all, so whatever the parent had still stands.
		if (!exitsByFallthrough && firstBreak) {
			typeStack = std::move(exitStack);
			structTypeStack = std::move(exitStructStack);
		}
	}

	// An anonymous function's body is a function body: it starts on its inputs, which a `def`
	// binds as locals the way it does a named function's, and what it leaves has to
	// match what its own signature declares. Nothing checked it before -- the case in
	// typeCheckBlock pushed a PTR and moved on, under a comment saying code generation would
	// validate the body, which it does not -- so `def (x:i64 -- r:i64) { 2 * }` compiled and
	// underflowed at run time where the identical body in a named function is a compile error.
	void SemanticValidator::typeCheckAnonymousFunction(AstNodeAnonymousFunction* anonFunc,
			const std::unordered_map<std::string, StackValueType>& enclosingLocals) {
		if (!anonFunc || !anonFunc->body()) {
			return;
		}
		// The same lambda can be reached more than once: a module's AST is validated again for
		// each importer, and a value can be walked both as a statement and as an initializer.
		if (!mCheckedAnonFunctions.insert(anonFunc).second) {
			return;
		}
		// Same reason typeCheckFunction skips these: past a removed builtin the simulation is
		// off by whatever the name used to push, and every error after it points at lines the
		// user must not change.
		if (mBodiesWithRemovedBuiltins.count(anonFunc->body()) || mBodiesWithRemovedBuiltins.count(anonFunc)) {
			return;
		}

		// Everything saved here belongs to the enclosing function, whose own walk is in progress
		// and resumes as soon as this one is done.
		auto savedStructTypes = mLocalVariableStructTypes;
		const bool savedFallible = mCurrentFunctionFallible;
		BodyContext savedBody = std::move(mBody);
		const bool savedUnpredictable = mHasUnpredictableStack;
		const bool savedInLoopBody = mInLoopBody;
		auto savedLoopJumps = mLoopJumps;
		auto savedPendingSig = mPendingFnSignature;
		const std::string savedFloor = mFloorStackVariable;
		const IAstNode* savedFunctionBody = mCurrentFunctionBody;

		mBody = {};
		mBody.kind = BodyContext::Kind::Declared;
		mBody.label = "Anonymous function";
		mBody.outputs = &anonFunc->outputParameters();
		// A lambda has no stack variables: its stack starts at its own inputs
		mFloorStackVariable.clear();
		mCurrentFunctionBody = anonFunc->body();
		// A lambda's own `!` is what makes its body fallible. Inheriting the enclosing function's
		// would let a `panic` inside a plain lambda pass validation and then be compiled by a
		// generator that knows the lambda cannot throw.
		mCurrentFunctionFallible = anonFunc->throws();
		mHasUnpredictableStack = false;
		// A lambda written inside a loop body is not itself a loop body: its stack starts at a
		// known depth, so its errors are evidence and are worth reporting.
		mInLoopBody = false;
		mLoopJumps.clear();
		mPendingFnSignature.reset();

		std::vector<StackValueType> typeStack;
		std::vector<std::string> structTypeStack;
		std::unordered_map<std::string, StackValueType> localVariables;

		// A captured variable keeps the type it has where it was captured. Its struct type is
		// already in mLocalVariableStructTypes, which is why that map is carried in rather than
		// cleared.
		for (const std::string& captured : anonFunc->capturedVariables()) {
			auto capturedIt = enclosingLocals.find(captured);
			localVariables[captured] =
					(capturedIt != enclosingLocals.end()) ? capturedIt->second : StackValueType::UNKNOWN;
		}

		LocalScope savedScope = enterClosure(anonFunc, enclosingLocals);

		auto restore = [&]() {
			leaveClosure(std::move(savedScope));
			mLocalVariableStructTypes = savedStructTypes;
			mCurrentFunctionFallible = savedFallible;
			mBody = std::move(savedBody);
			mHasUnpredictableStack = savedUnpredictable;
			mInLoopBody = savedInLoopBody;
			mLoopJumps = savedLoopJumps;
			mPendingFnSignature = savedPendingSig;
			mFloorStackVariable = savedFloor;
			mCurrentFunctionBody = savedFunctionBody;
		};

		if (!anonFunc->hasSignature()) {
			anonFunc->setInferredType(inferAnonymousFunctionType(anonFunc, localVariables));
			restore();
			return;
		}

		// Whether inputs are bound is carried by `def`, exactly as it is for a named function:
		// with it every input must be named and is bound as a local; without it they stay on the
		// stack and any names are documentation.
		const bool bindParams = !anonFunc->isStack();
		if (bindParams && anonFunc->inputParameters().empty()) {
			reportError(anonFunc, "'def' has no inputs to bind; write 'fn'");
		}
		// A named function's parameters get these checks when its signature is collected
		// (analyzeFunctionSignatures); a lambda has no signature collected, so they are made here.
		for (const auto& paramNode : anonFunc->inputParameters()) {
			AstNodeParameter* param = static_cast<AstNodeParameter*>(paramNode.get());
			if (bindParams && !param->hasName()) {
				std::string errorMsg = "Unnamed input parameter '" + param->typeString() +
									   "' in a 'def', which binds every input: name it ('value:" + param->typeString() +
									   "'), or write 'fn' to leave the arguments on the stack for the body to "
									   "work on";
				reportError(param, errorMsg.c_str());
			}
			if (param->hasName() && isReservedKeyword(param->name())) {
				std::string errorMsg =
						"'" + param->name() + "' is a reserved keyword and cannot be used as a parameter name";
				reportError(param, errorMsg.c_str());
			}
			const std::string sizedAnonParam = sizedIntTypeThroughAliases(param->typeString());
			if (!sizedAnonParam.empty()) {
				reportError(param, sizedTypeMisuseMessage(param->typeString(), sizedAnonParam, "a parameter").c_str());
			}
		}
		bindSignatureInputs(anonFunc->inputParameters(), bindParams, localVariables, typeStack, structTypeStack);
		for (const auto& paramNode : anonFunc->outputParameters()) {
			AstNodeParameter* param = static_cast<AstNodeParameter*>(paramNode.get());
			const std::string sizedAnonOutput = sizedIntTypeThroughAliases(param->typeString());
			if (!sizedAnonOutput.empty()) {
				reportError(
						param, sizedTypeMisuseMessage(param->typeString(), sizedAnonOutput, "a return value").c_str());
			}
			if (!isValidTypeName(param->typeString())) {
				std::string where;
				if (param->hasName()) {
					where = " in output '" + param->name() + "'";
				}
				reportError(param, invalidTypeMessage(param->typeString(), where).c_str());
			}
		}

		typeCheckBlock(anonFunc->body(), typeStack, localVariables, structTypeStack);

		checkBodyEnd(anonFunc, anonFunc->body(), typeStack, structTypeStack);

		// Unused named parameters, warned about the way a named function's are. In a `fn` the
		// names are documentation and are never referenced, so there is nothing to warn about.
		if (bindParams) {
			warnUnusedParams(anonFunc->inputParameters(), anonFunc->body());
		}

		restore();
	}

	// A `fn { }` has no signature: its effect is what its body does. The body is walked on k
	// inputs of unknown type, from k = 0 up, with its diagnostics held back, until it no longer
	// underflows. That k is how many inputs it takes -- the fewest that let it run, so the rest of
	// the stack is left to the implicit row of its type -- and a last walk on k inputs, reporting
	// as usual, gives what it leaves. An input's type is `_`, as is a result whose type the body
	// does not fix: a value passed through untouched, or one from arithmetic on an input.
	// Returns the `fn(...)` type, or "" when the effect cannot be known -- a body that calls a
	// function value of unknown type, as for any such call.
	std::string SemanticValidator::inferAnonymousFunctionType(
			AstNodeAnonymousFunction* anonFunc, const std::unordered_map<std::string, StackValueType>& locals) {
		// More than any body written by hand reaches; past it, the underflow is reported
		constexpr size_t maxInputs = 16;
		const auto checked = mCheckedAnonFunctions;
		const auto structTypes = mLocalVariableStructTypes;
		const bool enclosingUnderflow = mInferenceUnderflow;
		std::vector<StackValueType> typeStack;
		std::vector<std::string> structTypeStack;
		auto walk = [&](size_t inputs) {
			// Every walk starts from what the enclosing walk had. Lambdas inside are checked
			// again, so the reporting walk reports them.
			mCheckedAnonFunctions = checked;
			mLocalVariableStructTypes = structTypes;
			mHasUnpredictableStack = false;
			mLoopJumps.clear();
			mPendingFnSignature.reset();
			mInferenceUnderflow = false;
			mBody = {};
			mBody.kind = BodyContext::Kind::Inferred;
			typeStack.assign(inputs, StackValueType::UNKNOWN);
			structTypeStack.assign(inputs, "_");
			auto bodyLocals = locals;
			typeCheckBlock(anonFunc->body(), typeStack, bodyLocals, structTypeStack);
			settleInferredReturns(anonFunc->body(), typeStack, structTypeStack);
		};

		size_t inputs = 0;
		mInferringEffect++;
		for (walk(inputs); mInferenceUnderflow && inputs < maxInputs; walk(inputs)) {
			inputs++;
		}
		mInferringEffect--;
		const bool settled = !mInferenceUnderflow;
		walk(settled ? inputs : 0);
		mInferenceUnderflow = enclosingUnderflow;
		if (!settled || mHasUnpredictableStack) {
			return "";
		}

		auto typeName = [](StackValueType type, const std::string& structType) -> std::string {
			if (!structType.empty() && structType != "_" &&
					(type == StackValueType::PTR || type == StackValueType::TYPEVAR)) {
				return structType;
			}
			switch (type) {
			case StackValueType::INT:
				return "i64";
			case StackValueType::FLOAT:
				return "f64";
			case StackValueType::D128:
				return "d128";
			case StackValueType::STRING:
				return "str";
			case StackValueType::PTR:
				return "ptr";
			default:
				return "_";
			}
		};
		std::string type = "fn(";
		for (size_t i = 0; i < inputs; i++) {
			type += "_ ";
		}
		type += "--";
		for (size_t i = 0; i < typeStack.size(); i++) {
			type += " " + typeName(typeStack[i], i < structTypeStack.size() ? structTypeStack[i] : "");
		}
		return type + ")";
	}

	std::string SemanticValidator::fallibleRemedy() const {
		const IAstNode* owner = mCurrentFunctionBody ? mCurrentFunctionBody->parent() : nullptr;
		if (owner && owner->type() == IAstNode::Type::ANONYMOUS_FUNCTION &&
				!static_cast<const AstNodeAnonymousFunction*>(owner)->hasSignature()) {
			return "(a 'fn { }' cannot be fallible: give it a signature, 'fn (...)! { }')";
		}
		return "(add '!' to function signature)";
	}

	void SemanticValidator::checkAnonymousFunctionsWithin(
			IAstNode* node, const std::unordered_map<std::string, StackValueType>& enclosingLocals) {
		if (!node) {
			return;
		}
		if (node->type() == IAstNode::Type::ANONYMOUS_FUNCTION) {
			// Its own walk reaches anything nested inside it, with the right scope.
			typeCheckAnonymousFunction(static_cast<AstNodeAnonymousFunction*>(node), enclosingLocals);
			return;
		}
		for (auto* child : node->children()) {
			checkAnonymousFunctionsWithin(child, enclosingLocals);
		}
	}

	// `[n]T` has to name a type whose zero exists. The scalars and `ptr` always have one. A
	// struct has one when every field has a default, because the form means n distinct
	// `T {}` and that is exactly when `T {}` is legal -- which also puts the decision about
	// whether a type has a sensible zero on the struct's author rather than on the array. A
	// type parameter of the enclosing generic is erased, so its answer comes at run time from
	// an array that adopts its element type on first append.
	void SemanticValidator::validateSizedArrayLiteral(IAstNode* literal) {
		auto* lit = static_cast<AstNodeArrayLiteral*>(literal);
		const std::string& elem = lit->elementType();
		if (elem.empty()) {
			return;
		}

		if (isBuiltinTypeName(elem)) {
			return;
		}
		if (isTypeParamName(elem, mCurrentTypeParams)) {
			return;
		}

		// An array element type -- `[n][]i64`, `[n][][]Point` -- makes n empty arrays, and an
		// empty array constructs nothing, so there is no zero to ask the innermost type for.
		// What has to hold is that the type names something, which isValidTypeName answers by
		// recursing the same way the parser did to read it.
		if (elem.size() > 2 && elem[0] == '[' && elem[1] == ']') {
			if (!isValidTypeName(elem)) {
				std::string errorMsg = "Unknown element type \'";
				errorMsg += elem;
				errorMsg += "\' in array literal";
				reportError(lit, errorMsg.c_str());
			}
			return;
		}

		// `[n]fn(...)`: n slots for function values, empty until set. A `[]ptr` holds raw memory
		// only, so this is where a table of functions goes.
		if (elem.compare(0, 3, "fn(") == 0) {
			if (!isValidTypeName(elem)) {
				std::string errorMsg = "Unknown element type \'";
				errorMsg += elem;
				errorMsg += "\' in array literal";
				reportError(lit, errorMsg.c_str());
			}
			return;
		}

		const std::string resolved = resolveTypeAliasChain(elem);

		const auto* fieldTypes = lookupStructFieldTypes(resolved);
		if (fieldTypes == nullptr) {
			std::string errorMsg = "Unknown element type \'";
			errorMsg += elem;
			errorMsg += "\' in array literal";
			reportError(lit, errorMsg.c_str());
			return;
		}

		// With the size left out -- `[]Point` -- there are zero elements and nothing is ever
		// constructed, so the struct needs no zero. This is the form to reach for when a type
		// has no sensible default, and requiring one here would have made it unreachable. The
		// type still has to name something, which is why this sits below that check.
		if (lit->elements().empty()) {
			return;
		}

		// The tables hold a generic struct under its bare name, `G` for a `G<i64>`
		const size_t angle = resolved.find('<');
		const std::string base = resolved.substr(0, angle);
		std::string key = constructedStructKey(base);
		if (key.empty()) {
			key = base;
		}
		for (const std::string& field : missingFields(key, {})) {
			const std::string errorMsg = "Missing field '" + field + "' in struct construction '" + elem + "': '[n]" +
										 elem + "' builds n of them, so every field needs a default";
			reportError(lit, errorMsg.c_str());
		}
		if (angle != std::string::npos) {
			lit->setDefaultCasts(checkGenericDefaults(lit, elem, key, resolved.substr(angle), {}));
		}
	}

	void SemanticValidator::typeCheckBlock(IAstNode* node, std::vector<StackValueType>& typeStack,
			std::unordered_map<std::string, StackValueType>& localVariables,
			std::vector<std::string>& structTypeStack) {
		if (!node) {
			return;
		}

		// What follows a diverging statement never runs, up to the end of this block
		struct RestoreFlag {
			bool& flag;
			const bool saved;

			~RestoreFlag() {
				flag = saved;
			}
		} restoreUnreachable{mBody.unreachable, mBody.unreachable};

		// Process each child in the block (using index-based loop for peek-ahead access)
		for (size_t i = 0; i < node->childCount(); i++) {
			IAstNode* child = node->child(i);
			if (i > 0 && !mBody.unreachable && diverges(node->child(i - 1))) {
				mBody.unreachable = true;
			}
			if (!child) {
				continue;
			}
			if (mUndefinedNodes.count(child)) {
				typeStack.push_back(StackValueType::UNKNOWN);
				structTypeStack.push_back("");
				mHasUnpredictableStack = true;
				continue;
			}

			switch (child->type()) {
			case IAstNode::Type::LITERAL: {
				AstNodeLiteral* lit = static_cast<AstNodeLiteral*>(child);
				if (lit->literalType() == AstNodeLiteral::LiteralType::INTEGER) {
					std::string problem = integerLiteralProblem(lit->value());
					if (!problem.empty()) {
						reportError(lit, problem.c_str());
					}
				} else if (lit->literalType() == AstNodeLiteral::LiteralType::FLOAT) {
					std::string problem = floatLiteralProblem(lit->value());
					if (!problem.empty()) {
						reportError(lit, problem.c_str());
					}
				} else if (lit->literalType() == AstNodeLiteral::LiteralType::D128) {
					std::string problem = d128LiteralProblem(lit->value());
					if (!problem.empty()) {
						reportError(lit, problem.c_str());
					}
				}
				typeStack.push_back(getLiteralStackType(lit->literalType()));
				structTypeStack.push_back("");
				break;
			}

			case IAstNode::Type::ARRAY_LITERAL: {
				// Array literal pushes a pointer (array reference) onto the stack
				typeStack.push_back(StackValueType::PTR);
				// Infer the element type from the elements. They must all agree: a literal
				// array is one array, and the runtime adopts a single element type from the
				// first value that goes in (QD_ARRAY_TYPE_ANY), so a mixed literal is not a
				// thing that can be built. Anything undecidable lands on "[]any", which is
				// the permissive answer and matches an empty literal.
				AstNodeArrayLiteral* arrLit = static_cast<AstNodeArrayLiteral*>(child);
				// The `[size]T` form declares its element type, so there is nothing to infer:
				// what is inside the brackets is the size expression, not elements.
				if (arrLit->hasElementType()) {
					checkAnonymousFunctionsWithin(arrLit, localVariables);
					validateSizedArrayLiteral(arrLit);
					typeCheckArraySize(arrLit, localVariables);
					// By the type an alias stands for: what reads an element looks its struct up by name
					structTypeStack.push_back(resolveTypeAliasChain(arrLit->declaredArrayType()));
				} else {
					structTypeStack.push_back(typeCheckArrayElements(arrLit, localVariables));
				}
				break;
			}

			case IAstNode::Type::INSTRUCTION:
				typeCheckInstructionNode(child, node, i, typeStack, localVariables, structTypeStack);
				break;

			case IAstNode::Type::BLOCK: {
				// Recursively check nested blocks
				typeCheckBlock(child, typeStack, localVariables, structTypeStack);
				break;
			}

			case IAstNode::Type::IF_STATEMENT:
				typeCheckIf(child, typeStack, localVariables, structTypeStack);
				break;

			case IAstNode::Type::DEFER_STATEMENT:
				typeCheckDefer(child, typeStack, localVariables, structTypeStack);
				break;

			case IAstNode::Type::SWITCH_STATEMENT:
				typeCheckSwitch(child, typeStack, localVariables, structTypeStack);
				break;

			case IAstNode::Type::FOR_STATEMENT:
				typeCheckFor(child, i > 0 ? node->child(i - 1) : nullptr, typeStack, localVariables, structTypeStack);
				break;

			case IAstNode::Type::LOOP_STATEMENT: {
				std::vector<StackValueType> loopStack = typeStack;
				std::vector<std::string> loopStructStack = structTypeStack;

				bool wasInLoopBody = mInLoopBody;
				mInLoopBody = true;
				auto savedJumps = std::move(mLoopJumps);
				mLoopJumps.clear();
				AstNodeLoopStatement* loopStmt = static_cast<AstNodeLoopStatement*>(child);
				if (loopStmt->body()) {
					typeCheckNestedBlock(loopStmt->body(), loopStack, localVariables, loopStructStack);
				}
				// Applies the loop's effect: a `loop` leaves the stack the way its breaks did.
				checkLoopStackEffect(
						loopStmt->body(), "loop", false, typeStack, structTypeStack, loopStack, loopStructStack);
				mLoopJumps = std::move(savedJumps);
				mInLoopBody = wasInLoopBody;
				break;
			}

			case IAstNode::Type::LOCAL:
				typeCheckLocal(child, typeStack, localVariables, structTypeStack);
				break;

			case IAstNode::Type::STRUCT_CONSTRUCTION:
				typeCheckStructConstruction(child, typeStack, localVariables, structTypeStack);
				break;

			case IAstNode::Type::IDENTIFIER:
				typeCheckIdentifier(child, node, i, typeStack, localVariables, structTypeStack);
				break;

			case IAstNode::Type::FIELD_ACCESS:
				typeCheckFieldAccess(child, typeStack, structTypeStack);
				break;

			case IAstNode::Type::FIELD_SET:
				typeCheckFieldSet(child, typeStack, structTypeStack);
				break;

			case IAstNode::Type::SCOPED_IDENTIFIER:
				typeCheckScopedIdentifier(child, node, i, typeStack, structTypeStack);
				break;

			case IAstNode::Type::FUNCTION_POINTER_REFERENCE: {
				// Function pointer references push a pointer type onto the stack
				AstNodeFunctionPointerReference* fnRef = static_cast<AstNodeFunctionPointerReference*>(child);
				typeStack.push_back(StackValueType::PTR);
				// Look up the function's signature and build fn type string
				std::string fnTypeStr = "";
				auto sigIt = mFunctionSignatures.find(fnRef->functionName());
				if (sigIt != mFunctionSignatures.end()) {
					mPendingFnSignature = sigIt->second;
					fnTypeStr = buildFnTypeString(sigIt->second);
				}
				structTypeStack.push_back(fnTypeStr);
				break;
			}

			case IAstNode::Type::ANONYMOUS_FUNCTION: {
				// Anonymous functions push a function pointer onto the stack
				AstNodeAnonymousFunction* anonFunc = static_cast<AstNodeAnonymousFunction*>(child);
				shareCapturedLocals(anonFunc, node, i, localVariables);

				if (!anonFunc->hasSignature()) {
					// `fn { }`: the type is what its body turns out to do, so the body comes first
					typeCheckAnonymousFunction(anonFunc, localVariables);
					const std::string& inferred = anonFunc->inferredType();
					if (inferred.empty()) {
						mPendingFnSignature.reset();
					} else {
						mPendingFnSignature = parseFnTypeString(inferred);
					}
					typeStack.push_back(StackValueType::PTR);
					structTypeStack.push_back(inferred);
					break;
				}

				// Extract the function signature from input/output parameters, keeping each declared
				// type: built from the coarse stack types alone, `def(c:http::Ctx -- )` had the type
				// `fn(ptr --)` and matched no handler parameter
				FunctionSignature sig;
				for (const auto& paramNode : anonFunc->inputParameters()) {
					AstNodeParameter* param = static_cast<AstNodeParameter*>(paramNode.get());
					addSignatureInput(sig, param->typeString(), "");
				}
				for (const auto& paramNode : anonFunc->outputParameters()) {
					AstNodeParameter* param = static_cast<AstNodeParameter*>(paramNode.get());
					addSignatureOutput(sig, param->typeString(), "");
				}
				// `fn(...)` type strings cannot carry it, so a lambda's fallibility reaches the
				// call site only through the pending signature -- the same route a named
				// function's does via `&f`.
				sig.throws = anonFunc->throws();
				std::string fnTypeStr = buildFnTypeString(sig);

				// Store as pending signature for subsequent LOCAL or call
				mPendingFnSignature = sig;

				typeStack.push_back(StackValueType::PTR);
				structTypeStack.push_back(fnTypeStr);

				typeCheckAnonymousFunction(anonFunc, localVariables);
				break;
			}

			case IAstNode::Type::RETURN_STATEMENT: {
				checkReturn(child, typeStack, structTypeStack);
				// Stop processing this block — code after return is unreachable
				return;
			}

			case IAstNode::Type::CONDITIONAL_BREAK: {
				// `while` / `until` take the flag, then may leave the loop with the stack as it
				// stands after that -- an exit like any `break`, and checked as one. It does not
				// diverge: when the loop goes on, what follows runs on the same stack.
				const char* keyword = static_cast<AstNodeConditionalBreak*>(child)->keyword();
				if (typeStack.empty()) {
					reportErrorWithHint(child,
							(std::string("Type error in '") + keyword + "': Stack underflow (requires 1 flag)").c_str(),
							(std::string("push a condition before '") + keyword + "', e.g. 'i n < " + keyword + "'")
									.c_str());
					break;
				}
				popCondition(child, keyword, typeStack, structTypeStack);
				mLoopJumps.push_back({child, true, typeStack, structTypeStack, mBody.unreachable});
				break;
			}

			case IAstNode::Type::BREAK_STATEMENT:
			case IAstNode::Type::CONTINUE_STATEMENT: {
				// Record where this jump leaves the stack; the enclosing loop checks it against
				// the depth at the loop head. Processing continues rather than returning, so
				// anything written after the jump is still checked as it was before.
				mLoopJumps.push_back({child, child->type() == IAstNode::Type::BREAK_STATEMENT, typeStack,
						structTypeStack, mBody.unreachable});
				break;
			}

			default:
				// Other node types don't affect the type stack
				break;
			}
		}
	}

	// `!` or `?` on a builtin, a local, a constant, a global or a struct being built: none of them can fail, so there
	// is no error for the suffix to abort on or propagate
	template <typename Node>
	void SemanticValidator::rejectErrorSuffix(Node* node, const std::string& name) {
		if (node->abortOnError() || node->propagateOnError()) {
			const std::string op = node->abortOnError() ? "!" : "?";
			reportError(node, ("Cannot use '" + op + "' operator on '" + name + "': it is not fallible").c_str());
		}
	}

	// `!` and `?` only on a fallible callee, `?` only in a fallible caller, and no `if`,
	// `while` or `until` straight after a bare fallible call, whose status is 0 on success
	template <typename Call>
	void SemanticValidator::checkFallibleCall(Call* call, const FunctionSignature& sig, bool isMethod,
			const std::string& name, IAstNode* node, size_t i) {
		const std::string what = isMethod ? "method '" + name + "'" : "function '" + name + "'";
		if ((call->abortOnError() || call->propagateOnError()) && !sig.throws) {
			std::string errorMsg = std::string("Cannot use '") + (call->abortOnError() ? "!" : "?") + "' operator on " +
								   what + " which is not marked as fallible";
			if (!isMethod) {
				errorMsg += " (add '!' after signature)";
			}
			reportError(call, errorMsg.c_str());
		}
		if (call->propagateOnError() && !mCurrentFunctionFallible) {
			std::string errorMsg =
					"Cannot use '?' operator on " + what + ": enclosing function must be fallible " + fallibleRemedy();
			reportError(call, errorMsg.c_str());
		}
		if (sig.throws && !call->abortOnError() && !call->propagateOnError()) {
			mBareFallibleCalls[call] = name; // for a `when` or `unless` after it
			size_t next = i + 1;
			while (next < node->childCount() && node->child(next)->type() == IAstNode::Type::COMMENT) {
				next++;
			}
			checkStatusTestedDirectly(call, name, next < node->childCount() ? node->child(next) : nullptr);
		}
	}

	// A bare fallible call leaves a status that is `Ok` (0) on success and the error code on
	// failure, so an `if` straight after it would run its first arm when the call failed --
	// the opposite of what the same code meant when the status was a success flag -- and a
	// `while` would go on for as long as it fails. It is an error rather than a meaning: the
	// status is tested with `ok` or `fail` first. `next` is what follows the call.
	void SemanticValidator::checkStatusTestedDirectly(IAstNode* call, const std::string& name, const IAstNode* next) {
		std::string word = "if";
		std::string effect = "take its first arm when the call failed";
		std::string rest = " { ... }";
		if (next && next->type() == IAstNode::Type::CONDITIONAL_BREAK) {
			const auto* exit = static_cast<const AstNodeConditionalBreak*>(next);
			word = exit->keyword();
			effect = std::string("leave the loop when the call ") + (exit->breakWhen() ? "failed" : "succeeded");
			rest.clear();
		} else if (!next || next->type() != IAstNode::Type::IF_STATEMENT) {
			return;
		}
		const std::string msg = "'" + name + "' leaves a status that is 0 on success, so '" + word +
								"' straight after it would " + effect;
		const std::string hint = "test the status first: '" + name + " ok " + word + rest + "' or '" + name + " fail " +
								 word + rest + "'";
		reportErrorWithHint(call, msg.c_str(), hint.c_str());
	}

	// Whether a node leaves one value and takes none, so that what was on top before it is
	// right under that value after it
	bool SemanticValidator::onlyPushesOneValue(
			const IAstNode* node, const std::unordered_map<std::string, StackValueType>& localVariables) const {
		std::string name;
		switch (node->type()) {
		case IAstNode::Type::ANONYMOUS_FUNCTION:
		case IAstNode::Type::FUNCTION_POINTER_REFERENCE:
			return true;
		case IAstNode::Type::IDENTIFIER:
			name = static_cast<const AstNodeIdentifier*>(node)->name();
			if (localVariables.count(name)) {
				return true;
			}
			break;
		case IAstNode::Type::SCOPED_IDENTIFIER: {
			const auto* scoped = static_cast<const AstNodeScopedIdentifier*>(node);
			name = scoped->scope() + "::" + scoped->name();
			break;
		}
		default:
			return false;
		}
		if (mGlobalVarTypes.count(name)) {
			return true;
		}
		auto it = mFunctionSignatures.find(name);
		if (it == mFunctionSignatures.end()) {
			return false;
		}
		const FunctionSignature& sig = it->second;
		const bool bareFallible = mBareFallibleCalls.count(node) > 0; // leaves its status as well
		return sig.consumes.empty() && sig.produces.size() == 1 && !bareFallible && sig.inputStackVariable.empty() &&
			   sig.outputStackVariable.empty();
	}

	// `when` and `unless` read their condition as an `if` does, so one whose condition is the
	// status of a bare fallible call -- the call, then the function value -- is the same mistake
	void SemanticValidator::checkStatusTestedByCombinator(const std::string& combinator, IAstNode* block, size_t index,
			const std::unordered_map<std::string, StackValueType>& localVariables) {
		if ((combinator != "when" && combinator != "unless") || !block) {
			return;
		}
		// The node before the one at `index`, which it moves there, passing over comments
		auto previous = [&]() -> IAstNode* {
			while (index > 0) {
				IAstNode* before = block->child(--index);
				if (before->type() != IAstNode::Type::COMMENT) {
					return before;
				}
			}
			return nullptr;
		};
		IAstNode* functionValue = previous();
		IAstNode* call = previous();
		auto it = mBareFallibleCalls.find(call);
		if (it == mBareFallibleCalls.end() || !onlyPushesOneValue(functionValue, localVariables)) {
			return;
		}
		const std::string& name = it->second;
		std::string msg = "'" + name + "' leaves a status that is 0 on success, so '" + combinator +
						  "' on it would run its function value when the call " +
						  (combinator == "when" ? "failed" : "succeeded");
		std::string hint = "test the status first: '" + name + " ok fn { ... } " + combinator + "' or '" + name +
						   " fail fn { ... } " + combinator + "'";
		reportErrorWithHint(call, msg.c_str(), hint.c_str());
	}

	// A call's effect on the stack: its arguments off, its results on, and for a bare
	// fallible call the status the `if` or `switch` after it tests
	template <typename Call>
	void SemanticValidator::applyCallEffect(Call* call, const FunctionSignature& sig,
			const std::map<std::string, std::string>& typeBindings, const std::vector<std::string>& consumedStructTypes,
			std::vector<StackValueType>& typeStack, std::vector<std::string>& structTypeStack) {
		for (size_t j = 0; j < sig.consumes.size(); j++) {
			typeStack.pop_back();
			if (!structTypeStack.empty()) {
				structTypeStack.pop_back();
			}
		}
		pushCallResults(sig, typeBindings, consumedStructTypes, typeStack, structTypeStack);
		if (sig.throws && !call->abortOnError() && !call->propagateOnError()) {
			typeStack.push_back(StackValueType::INT); // Error status
			structTypeStack.push_back("");
		}
	}

	// The struct types of the top `count` values, bottom to top: what a result that passes
	// an argument's struct type through reads. Empty when the model is shallower.
	static std::vector<std::string> topStructTypes(const std::vector<std::string>& structTypeStack, size_t count) {
		if (count == 0 || structTypeStack.size() < count) {
			return {};
		}
		return {structTypeStack.end() - static_cast<std::ptrdiff_t>(count), structTypeStack.end()};
	}

	// A struct argument against what the function reads of it: the struct it declares, and
	// the fields its body reads with their types
	void SemanticValidator::checkParameterFields(const IAstNode* site, const FunctionSignature& sig,
			const std::string& name, const std::vector<StackValueType>& typeStack,
			const std::vector<std::string>& structTypeStack) {
		if (sig.parameterFieldAccess.empty()) {
			return;
		}
		// Build a mapping from struct type name to required fields
		// by matching parameterStructTypes to parameterFieldAccess
		std::unordered_map<std::string, const std::unordered_map<std::string, StackValueType>*>
				structTypeToRequiredFields;
		for (const auto& paramField : sig.parameterFieldAccess) {
			// Find the struct type for this parameter by scanning parameterStructTypes
			for (const auto& pst : sig.parameterStructTypes) {
				// We need to match by name somehow - check if the parameter name matches
				// Since we don't have direct name->index, we'll use struct type matching
				const std::string& expectedStructType = pst.second;
				// If this struct type hasn't been assigned required fields yet, assign them
				if (structTypeToRequiredFields.find(expectedStructType) == structTypeToRequiredFields.end()) {
					// Check if this param's field accesses match this struct type's fields
					const auto* structFieldPtr = lookupStructFieldTypes(expectedStructType);
					if (structFieldPtr != nullptr) {
						const auto& availableFields = *structFieldPtr;
						bool allFieldsMatch = true;
						for (const auto& reqField : paramField.second) {
							if (availableFields.find(reqField.first) == availableFields.end()) {
								allFieldsMatch = false;
								break;
							}
						}
						if (allFieldsMatch && !paramField.second.empty()) {
							structTypeToRequiredFields[expectedStructType] = &paramField.second;
						}
					}
				}
			}
		}

		// Validate each PTR parameter on the stack
		for (size_t j = 0; j < sig.consumes.size(); j++) {
			if (sig.consumes[j] == StackValueType::PTR) {
				size_t stackIdx = typeStack.size() - sig.consumes.size() + j;
				std::string actualStructType = "";
				if (stackIdx < structTypeStack.size()) {
					actualStructType = structTypeStack[stackIdx];
				}

				// Get expected struct type for this parameter index
				std::string expectedStructType = "";
				auto pstIt = sig.parameterStructTypes.find(j);
				if (pstIt != sig.parameterStructTypes.end()) {
					expectedStructType = pstIt->second;
				}

				// Validate struct type matches expectation. The declared type may hold type parameters,
				// `Box<T>`, which any argument fits here: whether the arguments agree on what T is
				// belongs to bindCallTypeParams, and so does a `Box` with none. Unifying lets a
				// `Box<i64>` pass as a `Box`, so the count is compared on its own.
				auto matches = [&]() {
					if (actualStructType == expectedStructType || lacksTypeArgs(expectedStructType, actualStructType)) {
						return true;
					}
					if (typeArgsOf(actualStructType).size() != typeArgsOf(expectedStructType).size()) {
						return false;
					}
					std::map<std::string, std::string> scratch;
					std::string why;
					auto canon = [this](const std::string& n) { return canonicalStructName(n); };
					return unifyTypeName(expectedStructType, actualStructType, sig.typeParams, scratch, mMergedModules,
							canon, why, true);
				};
				if (!expectedStructType.empty() && !actualStructType.empty() && !matches()) {
					std::string errorMsg = "Type error in function call '";
					errorMsg += name;
					errorMsg += "': Parameter ";
					errorMsg += std::to_string(j + 1);
					errorMsg += " expects struct '";
					errorMsg += expectedStructType;
					errorMsg += "', but got '";
					errorMsg += actualStructType;
					errorMsg += "'";
					reportError(site, errorMsg.c_str());
				}

				// Validate field requirements for this specific struct type
				if (!actualStructType.empty()) {
					auto reqFieldsIt = structTypeToRequiredFields.find(actualStructType);
					if (reqFieldsIt != structTypeToRequiredFields.end()) {
						const auto& requiredFields = *reqFieldsIt->second;
						const auto* structFieldPtr = lookupStructFieldTypes(actualStructType);
						if (structFieldPtr != nullptr) {
							const auto& availableFields = *structFieldPtr;

							for (const auto& requiredFieldEntry : requiredFields) {
								const std::string& requiredField = requiredFieldEntry.first;
								StackValueType expectedType = requiredFieldEntry.second;

								auto fieldIt = availableFields.find(requiredField);
								if (fieldIt == availableFields.end()) {
									std::string errorMsg = "Type error in function call '";
									errorMsg += name;
									errorMsg += "': Struct '";
									errorMsg += actualStructType;
									errorMsg += "' is missing required field '";
									errorMsg += requiredField;
									errorMsg += "'";
									reportError(site, errorMsg.c_str());
								} else {
									StackValueType actualType = fieldIt->second;
									if (actualType != expectedType && expectedType != StackValueType::UNKNOWN &&
											actualType != StackValueType::UNKNOWN) {
										if (!isImplicitCastAllowed(actualType, expectedType)) {
											std::string errorMsg = "Type error in function call '";
											errorMsg += name;
											errorMsg += "': Field '";
											errorMsg += requiredField;
											errorMsg += "' in struct '";
											errorMsg += actualStructType;
											errorMsg += "' has type ";
											errorMsg += stackValueTypeToString(actualType);
											errorMsg += ", but function expects ";
											errorMsg += stackValueTypeToString(expectedType);
											reportError(site, errorMsg.c_str());
										}
									}
								}
							}
						}
					}
				}
			}
		}
	}

	// Nothing calls the entry point but the start of the program, which has no values to give it
	// and none to take back. A module's own `main`, or one in an embedded script, is called by name
	// like any function, so only a program's file is checked.
	void SemanticValidator::checkEntrySignature(AstNodeFunctionDeclaration* func) {
		const bool isEntry = func->name() == "main" || (mFreestandingMode && func->name() == "_start");
		if (!isEntry || mIsModuleFile || func->hasReceiver()) {
			return;
		}
		if (!func->inputParameters().empty() || !func->inputStackVariable().empty()) {
			reportErrorWithHint(func,
					("Function '" + func->name() + "' is where the program starts, and cannot have inputs").c_str(),
					mFreestandingMode ? "nothing supplies them"
									  : "nothing supplies them; read the command line with 'os::args'");
		}
		if (!func->outputParameters().empty() || !func->outputStackVariable().empty()) {
			reportErrorWithHint(func,
					("Function '" + func->name() + "' is where the program starts, and cannot have outputs").c_str(),
					mFreestandingMode ? "nothing receives them"
									  : "nothing receives them; set the exit code with 'os::exit'");
		}
	}

	// The rules for a function's stack variables: each one used is declared and each one declared
	// is used, and a fallible function has none -- its failure exit truncates the stack to a depth
	// it computes from its parameters, and a stack variable has no depth until the call.
	void SemanticValidator::checkStackVariableDeclarations(AstNodeFunctionDeclaration* func) {
		std::vector<std::string> used;
		auto note = [&](const std::string& v) {
			if (!v.empty() && std::find(used.begin(), used.end(), v) == used.end()) {
				used.push_back(v);
			}
		};
		note(func->inputStackVariable());
		note(func->outputStackVariable());
		auto scan = [&](const std::vector<std::unique_ptr<IAstNode>>& params) {
			for (const auto& paramNode : params) {
				const std::string& t = static_cast<AstNodeParameter*>(paramNode.get())->typeString();
				for (size_t i = t.find(".."); i != std::string::npos; i = t.find("..", i + 2)) {
					size_t j = i + 2;
					while (j < t.size() && (std::isalnum(static_cast<unsigned char>(t[j])) || t[j] == '_')) {
						j++;
					}
					note(t.substr(i, j - i));
				}
			}
		};
		scan(func->inputParameters());
		scan(func->outputParameters());

		const auto& declared = func->stackVariables();
		for (const auto& v : used) {
			if (std::find(declared.begin(), declared.end(), v) == declared.end()) {
				reportErrorWithHint(func, ("Stack variable '" + v + "' is not declared").c_str(),
						("declare it with the type parameters: '" + func->name() + "<" + v + ">'").c_str());
			}
		}
		for (const auto& v : declared) {
			if (std::find(used.begin(), used.end(), v) == used.end()) {
				reportError(func, ("Stack variable '" + v + "' is declared but not used").c_str());
			}
		}
		if (func->throws() && (!func->inputStackVariable().empty() || !func->outputStackVariable().empty())) {
			reportError(func, ("Function '" + func->name() +
									  "' is fallible and reaches into its caller's stack; a fallible function "
									  "cannot have stack variables")
									  .c_str());
		}
	}

	// A call on the stack variable the function stands on -- the caller's own `..a` -- takes
	// everything above it and moves the floor to the call's output variable
	bool SemanticValidator::applyFloorCall(IAstNode* site, const std::string& name, const std::string& in,
			const std::string& out, size_t fixedInputs, const std::vector<StackValueType>& typeStack) {
		if (in != mFloorStackVariable) {
			const std::string here = mFloorStackVariable.empty() ? "no stack variable" : mFloorStackVariable;
			reportError(
					site, ("'" + name + "' works on the stack under " + in + ", but the stack here stands on " + here)
								  .c_str());
			mHasUnpredictableStack = true;
			return false;
		}
		if (typeStack.size() != fixedInputs) {
			reportError(site, ("'" + name + "' takes everything above " + in + ", but " +
									  std::to_string(typeStack.size() - std::min(typeStack.size(), fixedInputs)) +
									  " more value(s) are on the stack above it")
									  .c_str());
			mHasUnpredictableStack = true;
			return false;
		}
		if (in != out && site->parent() != mCurrentFunctionBody) {
			reportError(site, ("'" + name + "' changes the stack from " + in + " to " + out +
									  ", which can only happen at the top level of the function's body")
									  .c_str());
			mHasUnpredictableStack = true;
			return false;
		}
		mFloorStackVariable = out;
		return true;
	}

	// How far below its own arguments a call with stack variables reaches. After the arguments
	// bound the stack variables, the call's input and output variables either come out the same
	// implicit one -- the part of the stack it does not touch, so they cancel and what is left
	// are some values taken and left below the arguments -- or the caller's own, on which the
	// call stands.
	bool SemanticValidator::applyStackReach(IAstNode* site, IAstNode* block, const std::string& name,
			const FunctionSignature& sig, const std::map<std::string, std::string>& bindings,
			std::vector<StackValueType>& typeStack, std::vector<std::string>& structTypeStack, bool& reachesBelow,
			size_t& belowCount, std::vector<std::string>& belowOutputs) {
		(void)block;
		auto renamed = [&](const std::string& v) {
			return v.empty() ? v : renameCalleeStackVariables(v, sig.stackVariables);
		};
		StackList in = resolveStackList(StackList{renamed(sig.inputStackVariable), {}}, bindings);
		StackList out = resolveStackList(StackList{renamed(sig.outputStackVariable), {}}, bindings);
		auto unbound = [&](const StackList& l) { return l.variable.compare(0, 3, "..^") == 0; };
		if (unbound(in) || unbound(out)) {
			const std::string v = ".." + (unbound(in) ? in.variable : out.variable).substr(3);
			reportError(
					site, ("'" + name + "' needs to know how many values " + v + " is, and no function argument says")
								  .c_str());
			mHasUnpredictableStack = true;
			return false;
		}
		const size_t fixedInputs = sig.consumes.size();
		if (in.variable == out.variable && isBindableStackVariable(in.variable)) {
			// Cancelled: some values taken from below the arguments and some left there
			if (typeStack.size() < fixedInputs + in.types.size()) {
				reportError(site, ("Type error in function call '" + name + "': Stack underflow (requires " +
										  std::to_string(fixedInputs + in.types.size()) + " values, have " +
										  std::to_string(typeStack.size()) + ")")
										  .c_str());
				mHasUnpredictableStack = true;
				return false;
			}
			const size_t at = typeStack.size() - fixedInputs - in.types.size();
			auto canon = [this](const std::string& n) { return canonicalStructName(n); };
			for (size_t k = 0; k < in.types.size(); k++) {
				std::string actual = structTypeStack.size() > at + k ? structTypeStack[at + k] : std::string();
				if (actual.empty()) {
					actual = qdTypeName(typeStack[at + k], "", "");
				}
				std::map<std::string, std::string> scratch = bindings;
				std::string why;
				if (!unifyTypeName(in.types[k], actual, sig.typeParams, scratch, mMergedModules, canon, why)) {
					reportError(
							site, ("Type error in function call '" + name + "': below its arguments " + why).c_str());
					mHasUnpredictableStack = true;
					return false;
				}
			}
			reachesBelow = true;
			belowCount = in.types.size();
			belowOutputs = out.types;
			return true;
		}
		if (!in.types.empty() || !out.types.empty() || isBindableStackVariable(in.variable) ||
				isBindableStackVariable(out.variable)) {
			reportError(site, ("The reach of '" + name + "' into the stack cannot be known here: it takes " +
									  stackListText(in) + " and leaves " + stackListText(out))
									  .c_str());
			mHasUnpredictableStack = true;
			return false;
		}
		// The caller's own stack variable: the call stands on it
		return applyFloorCall(site, name, in.variable, out.variable, fixedInputs, typeStack);
	}

	// A call of a function, by bare or qualified name: its arguments against its
	// parameters, then its effect on the stack
	template <typename Call>
	void SemanticValidator::typeCheckFunctionCall(Call* call, const FunctionSignature& sig, const std::string& name,
			IAstNode* node, size_t i, std::vector<StackValueType>& typeStack,
			std::vector<std::string>& structTypeStack) {
		checkFallibleCall(call, sig, false, name, node, i);

		if (typeStack.size() < sig.consumes.size()) {
			std::string errorMsg = "Type error in function call '" + name + "': Stack underflow (requires " +
								   std::to_string(sig.consumes.size()) + " values, have " +
								   std::to_string(typeStack.size()) + ")";
			reportError(call, errorMsg.c_str());
			return;
		}

		std::vector<CastDirection> paramCasts(sig.consumes.size(), CastDirection::NONE);
		for (size_t j = 0; j < sig.consumes.size(); j++) {
			const size_t stackIdx = typeStack.size() - sig.consumes.size() + j;
			paramCasts[j] = argumentCast(call, "function call", name, j + 1, sig, j, typeStack[stackIdx]);
		}
		call->setParameterCasts(paramCasts);

		checkParameterFields(call, sig, name, typeStack, structTypeStack);

		// Struct, array and fn-pointer arguments, binding generic type parameters
		std::map<std::string, std::string> typeBindings;
		bindCallTypeParams(sig, typeStack, structTypeStack, paramCasts, call, name, typeBindings);

		const bool consumesPtrParam =
				std::find(sig.consumes.begin(), sig.consumes.end(), StackValueType::PTR) != sig.consumes.end();

		// Stack variables: how far below its arguments the call reaches, fixed by its
		// function-value arguments
		bool reachesBelow = false;
		size_t belowCount = 0;
		std::vector<std::string> belowOutputs;
		if (!sig.inputStackVariable.empty() || !sig.outputStackVariable.empty()) {
			if (!applyStackReach(call, node, name, sig, typeBindings, typeStack, structTypeStack, reachesBelow,
						belowCount, belowOutputs)) {
				return;
			}
		}

		applyCallEffect(call, sig, typeBindings, topStructTypes(structTypeStack, sig.consumes.size()), typeStack,
				structTypeStack);

		// What the call left below its own results replaces what it took from there
		if (reachesBelow) {
			const size_t at = typeStack.size() - sig.produces.size() - belowCount;
			typeStack.erase(typeStack.begin() + static_cast<std::ptrdiff_t>(at),
					typeStack.begin() + static_cast<std::ptrdiff_t>(at + belowCount));
			structTypeStack.erase(structTypeStack.begin() + static_cast<std::ptrdiff_t>(at),
					structTypeStack.begin() + static_cast<std::ptrdiff_t>(at + belowCount));
			for (size_t k = 0; k < belowOutputs.size(); k++) {
				const std::string type = substituteTypeParams(belowOutputs[k], typeBindings);
				const StackValueType kind = stringToStackValueType(type);
				typeStack.insert(typeStack.begin() + static_cast<std::ptrdiff_t>(at + k), kind);
				structTypeStack.insert(structTypeStack.begin() + static_cast<std::ptrdiff_t>(at + k),
						kind == StackValueType::PTR || kind == StackValueType::TYPEVAR ? type : std::string());
			}
		}

		// A pending function signature belongs to a function pointer argument, so it goes
		// with one: kept, it would be taken for the signature of a returned function pointer.
		// A function that returns a closure without taking one keeps it.
		if (consumesPtrParam) {
			mPendingFnSignature.reset();
		}
	}

	// A method that is not `pub` is its module's own. A program's struct, or one of a file merged
	// into it, has no module.
	void SemanticValidator::checkMethodVisible(
			const IAstNode* call, const std::string& structType, const std::string& method) {
		const size_t scopeEnd = structType.find("::");
		if (scopeEnd == std::string::npos) {
			return;
		}
		const std::string module = structType.substr(0, scopeEnd);
		// A program's directory may have the module's name without being the module
		const bool isOwn = (mIsModuleFile && module == mCurrentPackage) || mMergedModules.count(module) > 0;
		if (!isOwn && !mStructMethods[structType][method]) {
			reportPrivateFunction(call, module, method);
		}
	}

	template <typename Call>
	bool SemanticValidator::typeCheckMethodCall(Call* call, IAstNode* node, size_t i,
			std::vector<StackValueType>& typeStack, std::vector<std::string>& structTypeStack) {
		const std::string& name = call->name();

		// Any struct on the stack with a method of this name gives the signature, and with it
		// where the receiver has to be
		std::string registeredStructType;
		const size_t searchLimit = std::min(structTypeStack.size(), typeStack.size());
		for (size_t idx = searchLimit; idx > 0 && registeredStructType.empty(); idx--) {
			if (!structTypeStack[idx - 1].empty()) {
				registeredStructType = findMethodStructType(structTypeStack[idx - 1], name);
			}
			if constexpr (std::is_same_v<Call, AstNodeInstruction>) {
				// The name is a builtin's too, so it is the method only with the receiver in its
				// place: a struct elsewhere on the stack does not stop `arr 5 append`
				auto sigIt = mFunctionSignatures.find(registeredStructType + "::" + name);
				if (sigIt == mFunctionSignatures.end() || sigIt->second.consumes.size() != typeStack.size() - idx + 1) {
					registeredStructType.clear();
				}
			}
		}
		if (registeredStructType.empty()) {
			return false;
		}
		auto methodSigIt = mFunctionSignatures.find(registeredStructType + "::" + name);
		if (methodSigIt == mFunctionSignatures.end()) {
			return false;
		}
		const FunctionSignature& sig = methodSigIt->second;

		checkFallibleCall(call, sig, true, name, node, i);

		// The receiver goes first, its arguments above it: `v idx elem set!`
		const size_t additionalParams = sig.consumes.size() > 0 ? sig.consumes.size() - 1 : 0;
		if (typeStack.size() <= additionalParams) {
			std::string errorMsg = "Type error in method call '";
			errorMsg += name;
			errorMsg += "': Stack underflow (requires receiver + ";
			errorMsg += std::to_string(additionalParams);
			errorMsg += " values)";
			reportError(call, errorMsg.c_str());
			return true;
		}
		const size_t receiverStackIdx = typeStack.size() - 1 - additionalParams;
		std::string receiverStructType;
		if (receiverStackIdx < structTypeStack.size()) {
			std::string actualRegisteredType = findMethodStructType(structTypeStack[receiverStackIdx], name);
			if (!actualRegisteredType.empty()) {
				receiverStructType = structTypeStack[receiverStackIdx];
				registeredStructType = actualRegisteredType;
			}
		}
		if (receiverStructType.empty()) {
			std::string errorMsg = "Method call '";
			errorMsg += name;
			errorMsg += "': receiver must be pushed first, then ";
			errorMsg += std::to_string(additionalParams);
			errorMsg += " parameter(s) on top (e.g., 'receiver";
			for (size_t p = 0; p < additionalParams; p++) {
				errorMsg += " param";
			}
			errorMsg += " ";
			errorMsg += name;
			errorMsg += "')";
			reportError(call, errorMsg.c_str());
			return true;
		}

		checkMethodVisible(call, registeredStructType, name);

		// Arguments, the receiver at index 0 skipped
		std::vector<CastDirection> paramCasts(sig.consumes.size(), CastDirection::NONE);
		for (size_t j = 1; j < sig.consumes.size() && receiverStackIdx + j < typeStack.size(); j++) {
			paramCasts[j] = argumentCast(call, "method call", name, j, sig, j, typeStack[receiverStackIdx + j]);
		}
		call->setParameterCasts(paramCasts);

		checkReceiverTypeArgs(call, name, sig, receiverStructType);

		// The receiver's type arguments bind the method's type parameters
		applyCallEffect(call, sig, methodTypeBindings(sig, receiverStructType),
				topStructTypes(structTypeStack, sig.consumes.size()), typeStack, structTypeStack);

		// For code generation: the generic type registered the method, which names its function
		call->setIsMethodCall(true);
		call->setReceiverType(registeredStructType);
		call->setMethodInputParamCount(additionalParams);
		call->setMethodReceiverPositionFromTop(additionalParams);
		if constexpr (std::is_same_v<Call, AstNodeInstruction>) {
			// An identifier's callee is looked up by name; an instruction's is resolved here
			call->setCalleeFallible(sig.throws);
		}
		return true;
	}

	void SemanticValidator::typeCheckInstructionNode(IAstNode* child, IAstNode* node, size_t i,
			std::vector<StackValueType>& typeStack, std::unordered_map<std::string, StackValueType>& localVariables,
			std::vector<std::string>& structTypeStack) {
		AstNodeInstruction* instr = static_cast<AstNodeInstruction*>(child);
		const std::string& instrName = instr->name();

		// Check if instruction name shadows a local variable - if so, treat as variable reference
		auto localIt = localVariables.find(instrName);
		if (localIt != localVariables.end()) {
			rejectErrorSuffix(instr, instrName);
			noteDeferredRead(instrName, localIt->second);
			// Push the local variable's type onto the stack (variable shadowing)
			typeStack.push_back(localIt->second);
			if (localIt->second == StackValueType::PTR) {
				auto structTypeIt = mLocalVariableStructTypes.find(instrName);
				if (structTypeIt != mLocalVariableStructTypes.end()) {
					structTypeStack.push_back(structTypeIt->second);
				} else {
					structTypeStack.push_back("");
				}
			} else {
				structTypeStack.push_back("");
			}
			return;
		}

		// A method named like a builtin, such as `len`
		if (typeCheckMethodCall(instr, node, i, typeStack, structTypeStack)) {
			return;
		}

		// `call` is the one builtin that can fail, which depends on what it calls: checkBuiltinCall
		if (instrName != "call") {
			rejectErrorSuffix(instr, instrName);
		}

		// A literal zero *integer* divisor is knowable now, and reaching it at run time
		// is a fatal error that kills the process. Report it here instead, the way C,
		// Go and Rust all do. Only the immediately preceding literal is examined --
		// this is a peephole check, not constant propagation, so `0 -> z x z /`
		// still fails at run time.
		//
		// Floats are deliberately excluded: `x 0.0 /` is a defined IEEE 754 operation
		// yielding +/-infinity (or NaN for 0.0/0.0), not an error. The integer rule had
		// been applied to them, which made the language contradict itself -- the inlined
		// float path emits a bare fdiv and produces `inf`, so `1.0 0.0 d` through a
		// typed function already returned infinity while `1.0 z /` on a local killed the
		// process.
		if ((instrName == "/" || instrName == "%") && i > 0) {
			IAstNode* prev = node->child(i - 1);
			if (prev != nullptr && prev->type() == IAstNode::Type::LITERAL) {
				auto* lit = static_cast<AstNodeLiteral*>(prev);
				const std::string& text = lit->value();
				const bool zeroInt = lit->literalType() == AstNodeLiteral::LiteralType::INTEGER && text == "0";
				if (zeroInt) {
					std::string errorMsg = "Division by zero in '";
					errorMsg += instrName;
					errorMsg += "': the divisor is the literal ";
					errorMsg += text;
					reportError(child, errorMsg.c_str());
				}
			}
		}

		if (findCombinator(instrName)) {
			typeCheckCombinator(instr, node, i, typeStack, localVariables, structTypeStack);
			return;
		}

		// Fall back to builtin instruction handling
		typeCheckInstruction(child, instrName.c_str(), typeStack, structTypeStack);
	}

	void SemanticValidator::typeCheckIf(IAstNode* child, std::vector<StackValueType>& typeStack,
			std::unordered_map<std::string, StackValueType>& localVariables,
			std::vector<std::string>& structTypeStack) {
		// Check that stack has a condition value
		if (typeStack.empty()) {
			reportErrorWithHint(child, "Type error in 'if': Stack underflow (requires 1 condition value)",
					"push a condition before 'if', e.g. 'x 0 > if { ... }'");
			return;
		}
		popCondition(child, "if", typeStack, structTypeStack);

		// Analyze branches to track stack effects
		AstNodeIfStatement* ifStmt = static_cast<AstNodeIfStatement*>(child);
		IAstNode* thenBody = ifStmt->thenBody();
		IAstNode* elseBody = ifStmt->elseBody();

		if (thenBody && elseBody) {
			// Analyze then branch
			std::vector<StackValueType> thenStack = typeStack;
			std::vector<std::string> thenStructStack = structTypeStack;
			typeCheckNestedBlock(thenBody, thenStack, localVariables, thenStructStack);

			// Analyze else branch
			std::vector<StackValueType> elseStack = typeStack;
			std::vector<std::string> elseStructStack = structTypeStack;
			typeCheckNestedBlock(elseBody, elseStack, localVariables, elseStructStack);

			// A diverging arm never reaches the merge point and contributes no stack effect.
			bool thenDiverges = diverges(thenBody);
			bool elseDiverges = diverges(elseBody);

			if (thenDiverges && elseDiverges) {
				// Both arms diverge -- nothing reaches the code after the `if`.
			} else if (thenDiverges) {
				typeStack = elseStack;
				structTypeStack = elseStructStack;
			} else if (elseDiverges) {
				typeStack = thenStack;
				structTypeStack = thenStructStack;
			} else if (thenStack.size() != elseStack.size()) {
				// The arms leave the stack at different depths, so whatever follows reads a
				// value whose identity depends on which arm ran -- and codegen silently
				// truncates to the shallower arm. Only report when the model is trustworthy:
				// mHasUnpredictableStack means something in this function consumed an amount
				// its signature does not describe, so the effects were computed from a model
				// already known to be wrong.
				if (!mHasUnpredictableStack) {
					std::string msg = "if/else arms leave the stack at different depths (then: " +
									  std::to_string(thenStack.size()) +
									  " value(s), else: " + std::to_string(elseStack.size()) +
									  "); both arms must leave the same depth, since whatever follows "
									  "reads a value whose identity would otherwise depend on which arm ran";
					reportError(child, msg.c_str());
				}
				// Use the then (success) arm as authoritative.
				typeStack = thenStack;
				structTypeStack = thenStructStack;
			} else {
				// Balanced arms: the stack after the `if` is what either arm left, including
				// any values the arms changed in place. Keeping the pre-`if` types here was what
				// made `x if { -> s  s parse } else { ... }` report the *input's* type as the
				// function's output.
				typeStack = thenStack;
				structTypeStack = thenStructStack;
				const auto differs = mergeStacks(typeStack, structTypeStack, elseStack, elseStructStack);
				if (differs && !mHasUnpredictableStack) {
					const std::string msg = "if/else arms leave different types " + differs->where +
											" (then: " + differs->mine + ", else: " + differs->theirs +
											"); both arms must leave the same types, since whatever follows reads "
											"a value whose type would otherwise depend on which arm ran";
					reportError(child, msg.c_str());
				}
			}
		} else if (thenBody) {
			std::vector<StackValueType> thenStack = typeStack;
			std::vector<std::string> thenStructStack = structTypeStack;
			typeCheckNestedBlock(thenBody, thenStack, localVariables, thenStructStack);

			if (!diverges(thenBody) && !mHasUnpredictableStack && thenStack.size() != typeStack.size()) {
				// An `if` with no `else` is an `if` whose other arm is empty, so the same rule
				// applies: the arm has to leave the stack as it found it. This used to be
				// unconstrained, on the reasoning that the enclosing function's declared effect
				// would govern -- but the arm's effect was never applied to the model, so that
				// check ran against a stack that pretended the arm did nothing. A body could
				// leave values behind and nothing anywhere reported it, which is how fourteen
				// guards in `ct` came to push their error message onto the stack as data and
				// fall through into the code they were guarding.
				const long long delta =
						static_cast<long long>(thenStack.size()) - static_cast<long long>(typeStack.size());
				std::string msg = "'if' without an 'else' leaves the stack " +
								  std::to_string(delta < 0 ? -delta : delta) + " value" +
								  ((delta == 1 || delta == -1) ? "" : "s") + (delta > 0 ? " deeper" : " shallower") +
								  " than it found it; the arm may not run, so what follows cannot "
								  "read a value whose presence depends on it";
				reportErrorWithHint(child, msg.c_str(),
						"consume what the arm produces inside it, or add an 'else' arm that leaves "
						"the same depth");
			}
			// The pre-`if` stack stands: the arm is neutral, or the error above was reported.
			if (!diverges(thenBody) && thenStack.size() == typeStack.size()) {
				const auto differs = mergeStacks(typeStack, structTypeStack, thenStack, thenStructStack);
				if (differs && !mHasUnpredictableStack) {
					const std::string msg = "'if' without an 'else' turns " + differs->mine + " into " +
											differs->theirs + ", " + differs->where +
											"; the arm may not run, so what follows cannot read a value whose "
											"type depends on it";
					reportErrorWithHint(child, msg.c_str(),
							"leave the types the arm found, or add an 'else' arm that leaves the same ones");
				}
			}
		}
	}

	void SemanticValidator::typeCheckDefer(IAstNode* child, std::vector<StackValueType>& typeStack,
			std::unordered_map<std::string, StackValueType>& localVariables,
			std::vector<std::string>& structTypeStack) {
		// Defer blocks must have zero net stack effect
		size_t stackSizeBefore = typeStack.size();
		std::vector<StackValueType> stackBefore = typeStack;
		std::vector<std::string> structStackBefore = structTypeStack;

		// Type check the defer body, whose locals end with it
		BodyContext savedBody = std::move(mBody);
		mBody = {};
		mBody.kind = BodyContext::Kind::Defer;
		mBody.depth = stackSizeBefore;
		mBody.unreachable = savedBody.unreachable;
		const bool savedInDefer = mInDefer;
		mInDefer = true;
		bool reachesEnd = true;
		for (auto* deferChild : child->children()) {
			if (deferChild && deferChild->type() == IAstNode::Type::BLOCK) {
				typeCheckNestedBlock(deferChild, typeStack, localVariables, structTypeStack);
				reachesEnd = reachesEnd && !diverges(deferChild);
			}
		}
		mBody = std::move(savedBody);
		mInDefer = savedInDefer;

		int deferEffect = static_cast<int>(typeStack.size()) - static_cast<int>(stackSizeBefore);
		if (deferEffect != 0 && reachesEnd && !mHasUnpredictableStack) {
			std::string errorMsg = "Stack effect error in 'defer': block must have zero net stack effect, but "
								   "changes stack by ";
			errorMsg += std::to_string(deferEffect);
			reportError(child, errorMsg.c_str());
		}

		// The code after the `defer` runs before its block does, on the stack as it was
		typeStack = std::move(stackBefore);
		structTypeStack = std::move(structStackBefore);
	}

	// The type of the value a case label stands for, UNKNOWN when it cannot be told
	StackValueType SemanticValidator::caseLabelType(IAstNode* label) const {
		if (label->type() == IAstNode::Type::LITERAL) {
			return getLiteralStackType(static_cast<AstNodeLiteral*>(label)->literalType());
		}
		if (label->type() == IAstNode::Type::IDENTIFIER) {
			auto constIt = mConstantValues.find(static_cast<AstNodeIdentifier*>(label)->name());
			return constIt != mConstantValues.end() ? getConstantType(constIt->second) : StackValueType::UNKNOWN;
		}
		if (label->type() == IAstNode::Type::SCOPED_IDENTIFIER) {
			const auto* scoped = static_cast<AstNodeScopedIdentifier*>(label);
			return scopedConstantType(scoped->scope(), scoped->name()).value_or(StackValueType::UNKNOWN);
		}
		return StackValueType::UNKNOWN;
	}

	// Whether a case label is an integer 0, by whatever name: it matches a null as well
	bool SemanticValidator::isZeroLabel(const IAstNode* label) const {
		if (label->type() == IAstNode::Type::LITERAL) {
			const auto* lit = static_cast<const AstNodeLiteral*>(label);
			return lit->literalType() == AstNodeLiteral::LiteralType::BOOL
						   ? predefinedConstantValue(lit->value()) == 0
						   : caseValueKey(lit->value()) == caseValueKey("0");
		}
		const std::string* value = findLabelConstant(label);
		return value && caseValueKey(*value) == caseValueKey("0");
	}

	void SemanticValidator::typeCheckSwitch(IAstNode* child, std::vector<StackValueType>& typeStack,
			std::unordered_map<std::string, StackValueType>& localVariables,
			std::vector<std::string>& structTypeStack) {
		// Check that stack has a value to switch on
		if (typeStack.empty()) {
			reportErrorWithHint(child, "Type error in 'switch': Stack underflow (requires 1 value to match)",
					"push a value before 'switch', e.g. 'x switch { case 1 { ... } }'");
			return;
		}
		// Pop the switch value
		const StackValueType scrutineeType = typeStack.back();
		typeStack.pop_back();
		std::string scrutineeName = stackValueTypeToString(scrutineeType);
		if (!structTypeStack.empty()) {
			if (scrutineeType == StackValueType::PTR && !structTypeStack.back().empty()) {
				scrutineeName = structTypeStack.back();
			}
			structTypeStack.pop_back();
		}

		// Analyze all case branches to track stack effects
		AstNodeSwitchStatement* switchStmt = static_cast<AstNodeSwitchStatement*>(child);
		const auto& cases = switchStmt->cases();

		// A label matches only a value of its own type. One of another type could never be
		// taken -- 1.5 and 1.5d are different numbers -- and the program would say nothing
		// about it. The exception is a 0, which matches a null.
		auto isConcrete = [](StackValueType type) {
			return type == StackValueType::INT || type == StackValueType::FLOAT || type == StackValueType::D128 ||
				   type == StackValueType::STRING || type == StackValueType::PTR;
		};
		for (const auto* caseNode : cases) {
			IAstNode* label = caseNode->value();
			if (caseNode->isDefault() || label == nullptr) {
				continue;
			}
			if (label->type() != IAstNode::Type::LITERAL && !findLabelConstant(label)) {
				// A name nothing defines was reported when it was looked up
				if (!mUndefinedNodes.count(label)) {
					reportError(label, "A case label must be a literal, a constant or an enum variant");
				}
				continue;
			}
			const StackValueType labelType = caseLabelType(label);
			if (!isConcrete(scrutineeType) || !isConcrete(labelType) || labelType == scrutineeType ||
					(scrutineeType == StackValueType::PTR && isZeroLabel(label))) {
				continue;
			}
			const std::string labelName = stackValueTypeToString(labelType);
			const std::string msg = "Type error in 'switch': the case label is " + labelName +
									" but the value switched on is " + scrutineeName;
			std::string hint = "a label of type " + labelName + " matches only a value of that type";
			if (scrutineeType == StackValueType::PTR) {
				hint = "the only labels a pointer can match are 'null' and '0'";
			} else if (labelType == StackValueType::PTR) {
				hint = "'null' matches only a null pointer";
			} else if (scrutineeType == StackValueType::D128) {
				hint = "write the label as a d128: '1.5d'";
			}
			reportErrorWithHint(label, msg.c_str(), hint.c_str());
		}

		checkEnumSwitchExhaustive(child, cases);

		bool hasDefault = false;
		// The first non-diverging arm fixes the depth the others must match.
		bool haveReference = false;
		int referenceEffect = 0;
		std::vector<StackValueType> referenceStack;
		std::vector<std::string> referenceStructStack;
		bool allDiverge = true;
		bool armsDisagree = false;
		int disagreeingEffect = 0;
		std::optional<TypeDisagreement> armTypes;

		for (const auto* caseNode : cases) {
			if (caseNode->isDefault()) {
				hasDefault = true;
			}
			IAstNode* caseBody = caseNode->body();
			if (!caseBody) {
				continue;
			}

			std::vector<StackValueType> caseStack = typeStack;
			std::vector<std::string> caseStructStack = structTypeStack;
			size_t base = caseStack.size();
			typeCheckNestedBlock(caseBody, caseStack, localVariables, caseStructStack);
			int caseEffect = static_cast<int>(caseStack.size()) - static_cast<int>(base);

			if (diverges(caseBody)) {
				continue;
			}
			allDiverge = false;

			if (!haveReference) {
				haveReference = true;
				referenceEffect = caseEffect;
				referenceStack = caseStack;
				referenceStructStack = caseStructStack;
			} else if (caseEffect != referenceEffect && !armsDisagree) {
				armsDisagree = true;
				disagreeingEffect = caseEffect;
			} else if (caseEffect == referenceEffect) {
				const auto differs = mergeStacks(referenceStack, referenceStructStack, caseStack, caseStructStack);
				if (!armTypes) {
					armTypes = differs;
				}
			}
		}

		// The same rule as for `if`/`else`: every arm that reaches the merge point must leave
		// the stack at the same depth. Without a `_` arm the switch may match nothing, so
		// the arms must additionally leave it at the depth it had before the switch.
		if (!mHasUnpredictableStack && !allDiverge) {
			if (armsDisagree) {
				std::string msg = "switch arms leave different numbers of values on the stack (" +
								  std::to_string(referenceEffect) + " and " + std::to_string(disagreeingEffect) +
								  "); every arm must leave the same number, since whatever follows reads a "
								  "value whose identity would otherwise depend on which arm ran";
				reportError(child, msg.c_str());
			} else if (!hasDefault && haveReference && referenceEffect != 0) {
				std::string msg = "switch without a '_' arm changes the stack by " + std::to_string(referenceEffect) +
								  "; when no arm matches nothing runs, so the arms must leave the stack "
								  "as they found it (add a '_' arm with the same effect, or balance the arms)";
				reportError(child, msg.c_str());
			} else if (armTypes) {
				const std::string msg = "switch arms leave different types " + armTypes->where + " (" + armTypes->mine +
										" and " + armTypes->theirs +
										"); every arm must leave the same types, since whatever follows reads a "
										"value whose type would otherwise depend on which arm ran";
				reportError(child, msg.c_str());
			}
		}
		if (!hasDefault && haveReference && referenceEffect == 0) {
			// It may match nothing, and then the stack is the one it found
			const auto differs = mergeStacks(referenceStack, referenceStructStack, typeStack, structTypeStack);
			if (differs && !mHasUnpredictableStack) {
				const std::string msg = "switch without a '_' arm turns " + differs->theirs + " into " + differs->mine +
										", " + differs->where +
										"; when no arm matches nothing runs, so the arms must leave the types "
										"they found (or add a '_' arm that leaves the same ones)";
				reportError(child, msg.c_str());
			}
		}
		if (haveReference && (hasDefault || referenceEffect == 0)) {
			// Balanced arms: what follows sees what an arm left, in-place changes included.
			typeStack = referenceStack;
			structTypeStack = referenceStructStack;
		}
	}

	// Whether `node` is a literal zero, `0` or `0.0`
	static bool isLiteralZero(const IAstNode* node) {
		if (node == nullptr || node->type() != IAstNode::Type::LITERAL) {
			return false;
		}
		const auto* lit = static_cast<const AstNodeLiteral*>(node);
		if (lit->literalType() == AstNodeLiteral::LiteralType::INTEGER) {
			int64_t value = 0;
			return parseIntegerLiteral(lit->value(), value) && value == 0;
		}
		// One too small for an f64 is zero as well: it is the value the loop would step by
		return lit->literalType() == AstNodeLiteral::LiteralType::FLOAT &&
			   std::strtod(lit->value().c_str(), nullptr) == 0.0;
	}

	// `previous` is what stands before the `for` in its block, or null: the step, if it is a literal
	void SemanticValidator::typeCheckFor(IAstNode* child, const IAstNode* previous,
			std::vector<StackValueType>& typeStack, std::unordered_map<std::string, StackValueType>& localVariables,
			std::vector<std::string>& structTypeStack) {
		// For loops: pop 3 values (start, end, step), type check body with iterator variable
		AstNodeForStatement* forStmt = static_cast<AstNodeForStatement*>(child);

		// Where something took or left an unknown number of values, the depth here is not evidence;
		// the generated code checks it then
		if (typeStack.size() < 3) {
			reportErrorConditionalWithHint(child,
					"Type error in 'for': Stack underflow (requires 3 values: start, end and step)",
					"push all three before 'for', e.g. '0 10 1 for i { ... }'", !mHasUnpredictableStack);
		}

		// The bounds are i64 or f64. One f64 among them makes the loop count in f64, and an i64
		// beside it widens, as in arithmetic; one of unknown type leaves the iterator's unknown.
		size_t integers = 0;
		bool anyFloat = false;
		for (const char* bound : {"step", "end", "start"}) {
			if (typeStack.empty()) {
				break;
			}
			const StackValueType type = typeStack.back();
			typeStack.pop_back();
			std::string structType;
			if (!structTypeStack.empty()) {
				structType = structTypeStack.back();
				structTypeStack.pop_back();
			}
			integers += type == StackValueType::INT ? 1 : 0;
			anyFloat = anyFloat || type == StackValueType::FLOAT;
			if (type == StackValueType::STRING || type == StackValueType::PTR || type == StackValueType::D128) {
				const bool named = !structType.empty() && structType != "_";
				const std::string msg = std::string("Type error in 'for': the ") + bound +
										" must be an i64 or an f64, got " +
										qdTypeName(type, "", named ? structType.c_str() : "ptr");
				reportErrorWithHint(child, msg.c_str(), "'for' takes a start, an end and a step, all numbers");
			}
		}
		const StackValueType iteratorType = anyFloat		? StackValueType::FLOAT
											: integers == 3 ? StackValueType::INT
															: StackValueType::UNKNOWN;

		// As for a literal zero divisor: what is certain to fail at run time is said here
		if (isLiteralZero(previous)) {
			reportErrorWithHint(child, "The step of 'for' is the literal 0, so the loop would never end",
					"count up with a positive step or down with a negative one; 'loop' repeats without an end");
		}

		// Type check body with a copy of the state (loop body effects are complex with break/continue)
		std::vector<StackValueType> loopStack = typeStack;
		std::vector<std::string> loopStructStack = structTypeStack;

		const std::string& iterName = forStmt->iteratorName();
		// What an outer variable of the same name was does not describe the iterator
		auto outerStructType = mLocalVariableStructTypes.extract(iterName);
		auto outerFnSignature = mLocalVariableFnSignatures.extract(iterName);
		auto outerShared = mSharedLocals.extract(iterName);

		// Type check the body with error suppression (marks method calls without reporting type errors)
		// This is necessary because loop bodies can have complex stack effects that are hard to analyze
		bool wasInLoopBody = mInLoopBody;
		mInLoopBody = true;
		auto savedJumps = std::move(mLoopJumps);
		mLoopJumps.clear();
		if (forStmt->body()) {
			const std::pair<std::string, StackValueType> iterator(iterName, iteratorType);
			typeCheckNestedBlock(forStmt->body(), loopStack, localVariables, loopStructStack, &iterator);
		}
		checkLoopStackEffect(forStmt->body(), "for", true, typeStack, structTypeStack, loopStack, loopStructStack);
		mLocalVariableStructTypes.erase(iterName);
		mLocalVariableStructTypes.insert(std::move(outerStructType));
		mLocalVariableFnSignatures.erase(iterName);
		mLocalVariableFnSignatures.insert(std::move(outerFnSignature));
		mSharedLocals.erase(iterName);
		mSharedLocals.insert(std::move(outerShared));
		mLoopJumps = std::move(savedJumps);
		mInLoopBody = wasInLoopBody;
	}

	void SemanticValidator::typeCheckNestedBlock(IAstNode* body, std::vector<StackValueType>& typeStack,
			const std::unordered_map<std::string, StackValueType>& entryLocals,
			std::vector<std::string>& structTypeStack, const std::pair<std::string, StackValueType>* iterator) {
		std::unordered_map<std::string, StackValueType> locals = entryLocals;
		const auto savedOuter = mOuterLocals;
		const auto savedIterators = mIteratorNames;
		for (const auto& [name, type] : entryLocals) {
			// `-> i` for an iterator makes a new local, so there is nothing outside to keep
			if (!mIteratorNames.count(name)) {
				mOuterLocals.try_emplace(name, type);
			}
		}
		if (iterator) {
			locals[iterator->first] = iterator->second;
			mOuterLocals.erase(iterator->first);
			mIteratorNames.insert(iterator->first);
		}

		typeCheckBlock(body, typeStack, locals, structTypeStack);

		mOuterLocals = savedOuter;
		mIteratorNames = savedIterators;
	}

	SemanticValidator::LocalScope SemanticValidator::enterClosure(const AstNodeAnonymousFunction* anonFunc,
			const std::unordered_map<std::string, StackValueType>& enclosingLocals) {
		LocalScope saved{std::move(mOuterLocals), std::move(mSharedLocals), std::move(mIteratorNames), mInDefer};
		mOuterLocals.clear();
		mSharedLocals.clear();
		mIteratorNames.clear();
		mInDefer = false;
		for (const std::string& name : anonFunc->capturedVariables()) {
			// An iterator is captured by value
			if (saved.iteratorNames.count(name)) {
				mIteratorNames.insert(name);
			} else if (auto it = enclosingLocals.find(name); it != enclosingLocals.end()) {
				mOuterLocals.emplace(name, it->second);
			}
		}
		return saved;
	}

	void SemanticValidator::leaveClosure(LocalScope&& saved) {
		mOuterLocals = std::move(saved.outerLocals);
		mSharedLocals = std::move(saved.sharedLocals);
		mIteratorNames = std::move(saved.iteratorNames);
		mInDefer = saved.inDefer;
	}

	void SemanticValidator::shareCapturedLocals(const AstNodeAnonymousFunction* anonFunc, const IAstNode* block,
			size_t index, const std::unordered_map<std::string, StackValueType>& localVariables) {
		// One a combinator or `call` right after it runs is gone before any later store
		size_t next = index + 1;
		while (next < block->childCount() && block->child(next) &&
				block->child(next)->type() == IAstNode::Type::ANONYMOUS_FUNCTION) {
			next++;
		}
		if (!mInDefer && next < block->childCount() && block->child(next) &&
				block->child(next)->type() == IAstNode::Type::INSTRUCTION) {
			const std::string& name = static_cast<const AstNodeInstruction*>(block->child(next))->name();
			const Combinator* combinator = findCombinator(name);
			const size_t runs = combinator ? combinator->functionValues : (name == "call" ? 1 : 0);
			if (next - index <= runs && !localVariables.count(name)) {
				return;
			}
		}
		for (const std::string& name : anonFunc->capturedVariables()) {
			auto it = localVariables.find(name);
			if (it != localVariables.end() && !mIteratorNames.count(name)) {
				mSharedLocals.try_emplace(name, it->second);
			}
		}
	}

	void SemanticValidator::noteDeferredRead(const std::string& name, StackValueType type) {
		if (mInDefer && mOuterLocals.count(name)) {
			mSharedLocals.try_emplace(name, type);
		}
	}

	bool SemanticValidator::storeKeepsLocalType(const AstNodeLocal* local, const std::string& name, StackValueType type,
			const std::vector<std::string>& structTypeStack,
			const std::unordered_map<std::string, StackValueType>& localVariables, StackValueType& checkedAs) {
		if (mGlobalVarTypes.count(name)) {
			return true; // checked against its declared type
		}
		const auto outer = mOuterLocals.find(name);
		const bool isNew = !localVariables.count(name) || mIteratorNames.erase(name) > 0;
		if (isNew && outer == mOuterLocals.end()) {
			mSharedLocals.erase(name);
			return true;
		}
		const auto shared = mSharedLocals.find(name);
		if (outer == mOuterLocals.end() && shared == mSharedLocals.end()) {
			return true;
		}
		const StackValueType held = outer != mOuterLocals.end() ? outer->second : shared->second;
		if (isOpenType(held)) {
			return true;
		}
		if (isOpenType(type)) {
			checkedAs = held;
			return true;
		}
		const std::string valueStruct = structTypeStack.empty() ? "" : structTypeStack.back();
		const auto heldIt = mLocalVariableStructTypes.find(name);
		const std::string heldStruct = heldIt != mLocalVariableStructTypes.end() ? heldIt->second : "";
		// A `Box` is no `Box<i64>`, which is what the code that reads the local elsewhere takes it for
		if (held == type && (type != StackValueType::PTR || (!pointeesDisagree(heldStruct, valueStruct) &&
																	!pointeeWider(valueStruct, heldStruct)))) {
			return true;
		}
		auto named = [](StackValueType valueType, const std::string& structType) {
			return qdTypeName(valueType, "_", structType.empty() || structType == "_" ? "ptr" : structType.c_str());
		};
		const std::string was = named(held, heldStruct);
		const std::string got = named(type, valueStruct);
		if (outer != mOuterLocals.end()) {
			const std::string msg = "Type error in '-> " + name + "': the local is " + was +
									" outside this block, but the value is " + got;
			const std::string hint = "code outside the block reads it as " + was +
									 "; convert the value, or bind it to a local of another name";
			reportErrorWithHint(local, msg.c_str(), hint.c_str());
		} else {
			const std::string msg = "Type error in '-> " + name + "': a closure or a 'defer' uses the local as " + was +
									", but the value is " + got;
			reportErrorWithHint(local, msg.c_str(), "bind the value to a local of another name");
		}
		return false;
	}

	void SemanticValidator::typeCheckLocal(IAstNode* child, std::vector<StackValueType>& typeStack,
			std::unordered_map<std::string, StackValueType>& localVariables,
			std::vector<std::string>& structTypeStack) {
		// Handle local variable declaration: pop value from stack and store
		// Supports multiple assignment: -> a b c pops 3 values
		// Special case: -> _ discards the value (like drop)
		AstNodeLocal* local = static_cast<AstNodeLocal*>(child);
		const std::vector<std::string>& varNames = local->names();

		// Process each variable name (in order: first name gets top of stack)
		for (size_t nameIndex = 0; nameIndex < varNames.size(); nameIndex++) {
			const std::string& varName = varNames[nameIndex];
			// Special case: _ is discard (drop), not a variable
			if (varName == "_") {
				// Check if stack is empty
				if (typeStack.empty()) {
					reportError(local, "Type error in discard '-> _': Stack underflow (no value to discard)");
					continue;
				}
				// Pop the value type from the stack but don't store it
				typeStack.pop_back();
				if (!structTypeStack.empty()) {
					structTypeStack.pop_back();
				}
				continue;
			}

			// Check if variable name shadows a function
			if (mDefinedFunctions.find(varName) != mDefinedFunctions.end()) {
				std::string errorMsg = "Local variable '";
				errorMsg += varName;
				errorMsg += "' shadows function with same name";
				reportError(local, errorMsg.c_str());
				continue;
			}

			// Check if stack is empty
			if (typeStack.empty()) {
				std::string errorMsg = "Type error in local variable '";
				errorMsg += varName;
				errorMsg += "': Stack underflow (no value to store)";
				reportError(local, errorMsg.c_str());
				continue;
			}

			// Pop the value type from the stack and store it as the variable's type
			StackValueType varType = typeStack.back();
			typeStack.pop_back();
			StackValueType checkedAs = StackValueType::UNKNOWN;
			if (!storeKeepsLocalType(local, varName, varType, structTypeStack, localVariables, checkedAs)) {
				// Said once, here: what follows sees the type the local had
				if (!structTypeStack.empty()) {
					structTypeStack.pop_back();
				}
				continue;
			}

			// Only the running program knows whether the value has the type the local must keep: it
			// checks that, and the local is still what it was. A combinator's body is walked once
			// for each value it runs on, and one walk that needs the check is enough.
			if (checkedAs != StackValueType::UNKNOWN) {
				if (mInferringEffect == 0) {
					const auto held = mLocalVariableStructTypes.find(varName);
					const bool typed = held != mLocalVariableStructTypes.end() && held->second != "_";
					local->setStoreCheck(nameIndex, anyCheck(checkedAs, typed ? held->second : ""));
				}
				localVariables[varName] = checkedAs;
				if (!structTypeStack.empty()) {
					structTypeStack.pop_back();
				}
				mPendingFnSignature.reset();
				continue;
			}

			// An `any` global takes every value and is read back as `any`: a call in between may
			// have stored another type
			if (auto globalIt = mGlobalVarTypes.find(varName);
					globalIt != mGlobalVarTypes.end() && resolveTypeAliasChain(globalIt->second) == "any") {
				if (!structTypeStack.empty()) {
					structTypeStack.pop_back();
				}
				mPendingFnSignature.reset();
				continue;
			}

			// `-> name` for a global is a store, and the global keeps its declared type: it is
			// read back as that, not as what was stored. A value of unknown type is checked
			// when the program runs.
			if (auto globalIt = mGlobalVarTypes.find(varName); globalIt != mGlobalVarTypes.end()) {
				const std::string declared = resolveTypeAliasChain(globalIt->second);
				const StackValueType expected = stringToStackValueType(declared);
				const std::string actualType = structTypeStack.empty() ? "" : structTypeStack.back();
				if (isOpenType(varType) && mInferringEffect == 0) {
					local->setStoreCheck(nameIndex, anyCheck(expected, declared));
				}
				const bool definite = varType != StackValueType::ANY && varType != StackValueType::UNKNOWN &&
									  varType != StackValueType::TYPEVAR && expected != StackValueType::ANY &&
									  expected != StackValueType::UNKNOWN && expected != StackValueType::TYPEVAR;
				const bool widens = varType == StackValueType::INT && expected == StackValueType::D128;
				// Structs, arrays and function values are all pointers, told apart by the type they
				// carry. `null` carries none, and a `ptr` global takes any pointer.
				const bool otherPointee = varType == StackValueType::PTR && expected == StackValueType::PTR &&
										  declared != "ptr" && !actualType.empty() && !isCurrentTypeParam(actualType) &&
										  !isPartialArrayOf(actualType, declared) &&
										  !fieldTypesCompatible(declared, actualType, {});
				if ((definite && varType != expected && !widens) || otherPointee) {
					const std::string got = !actualType.empty() ? actualType : stackValueTypeToString(varType);
					reportTypeMismatch(local,
							"Type error in '-> " + varName + "': the global is " + globalIt->second +
									", but the value is " + got,
							declared, actualType);
				}
				if (!structTypeStack.empty()) {
					structTypeStack.pop_back();
				}
				mPendingFnSignature.reset();
				continue;
			}
			localVariables[varName] = varType;

			// If it's a PTR type, also store which struct type it is (if any)
			if (varType == StackValueType::PTR && !structTypeStack.empty()) {
				std::string structType = structTypeStack.back();
				structTypeStack.pop_back();
				// `null` and an empty `[]` stored in a block leave the type the local has outside it
				auto heldType = mLocalVariableStructTypes.find(varName);
				const bool untyped = structType.empty() || structType == "_";
				const bool outer = mOuterLocals.count(varName) > 0;
				const bool hasHeld = heldType != mLocalVariableStructTypes.end();
				const bool keepsOuter = outer && hasHeld && (untyped || isPartialArrayOf(structType, heldType->second));
				// Nor does a `Box<i64>` make one of a `Box` local: the block may not run, and a closure
				// or a `defer` may store another `Box`
				const bool keepsWider = (outer || mSharedLocals.count(varName)) && hasHeld &&
										pointeeWider(heldType->second, structType);
				if (!keepsOuter && !keepsWider) {
					mLocalVariableStructTypes[varName] = structType;
				}
				static bool debug = std::getenv("QUADC_DEBUG_MERGE") != nullptr;
				if (debug) {
					std::cerr << "[DEBUG TC] Store -> " << varName << " with struct type: " << structType << std::endl;
				}

				// If there's a pending function signature, store it with this variable
				if (mPendingFnSignature.has_value()) {
					mLocalVariableFnSignatures[varName] = mPendingFnSignature.value();
					mPendingFnSignature.reset();
				}
			} else if (!structTypeStack.empty()) {
				structTypeStack.pop_back();
			}
		}
	}

	// What storing a value of type `actual` in a field declared `expected` converts: a
	// field holds its declared type's representation, whatever was pushed
	CastDirection SemanticValidator::fieldCast(
			StackValueType actual, StackValueType expected, const std::string& type) const {
		if (actual == StackValueType::ANY) {
			return anyCheck(expected, type);
		}
		if (actual == StackValueType::INT && expected == StackValueType::FLOAT) {
			return CastDirection::INT_TO_FLOAT;
		}
		if (actual == StackValueType::FLOAT && expected == StackValueType::INT) {
			return CastDirection::FLOAT_TO_INT;
		}
		if (actual == StackValueType::INT && expected == StackValueType::D128) {
			return CastDirection::INT_TO_D128;
		}
		return CastDirection::NONE;
	}

	namespace {
		// The nodes of a field initializer or of an array's size, or one array element, as a
		// block, so that they are checked as any other code is. It owns nothing; the node they
		// are written in does.
		class ExpressionBlock : public IAstNode {
		public:
			ExpressionBlock(IAstNode* owner, const std::vector<std::unique_ptr<IAstNode>>& nodes) : mOwner(owner) {
				for (const auto& node : nodes) {
					mNodes.push_back(node.get());
				}
			}

			ExpressionBlock(IAstNode* literal, IAstNode* element) : mOwner(literal), mNodes{element} {
			}

			Type type() const override {
				return Type::BLOCK;
			}

			size_t childCount() const override {
				return mNodes.size();
			}

			IAstNode* child(size_t index) const override {
				return index < mNodes.size() ? mNodes[index] : nullptr;
			}

			IAstNode* parent() const override {
				return mOwner;
			}

			void setParent(IAstNode*) override {
			}

			size_t line() const override {
				return mOwner->line();
			}

			size_t column() const override {
				return mOwner->column();
			}

			void setPosition(size_t, size_t) override {
			}

		private:
			IAstNode* mOwner;
			std::vector<IAstNode*> mNodes;
		};
	}

	void SemanticValidator::typeCheckStructConstruction(IAstNode* child, std::vector<StackValueType>& typeStack,
			std::unordered_map<std::string, StackValueType>& localVariables,
			std::vector<std::string>& structTypeStack) {
		// `Name { field = expr ... }`
		AstNodeStructConstruction* construct = static_cast<AstNodeStructConstruction*>(child);
		const std::string& name = construct->structName();

		const std::string lookupKey = constructedStructKey(name);
		if (lookupKey.empty()) {
			// An undefined struct, reported where references are resolved. Its fields are not
			// checked, but the functions written in them are.
			checkAnonymousFunctionsWithin(construct, localVariables);
		} else {
			std::unordered_set<std::string> providedFields;
			for (size_t index = 0; index < construct->fieldInits().size(); index++) {
				providedFields.insert(construct->fieldInits()[index].fieldName);
				typeCheckFieldInit(construct, lookupKey, index, localVariables);
			}
			for (const std::string& field : missingFields(lookupKey, providedFields)) {
				const std::string errorMsg = "Missing field '" + field + "' in struct construction '" + name + "'";
				reportError(construct, errorMsg.c_str());
			}
			construct->setDefaultCasts(checkGenericDefaults(
					construct, name, lookupKey, typeArgListOf(construct->typeArgs()), providedFields));
		}

		// An instantiated generic keeps its arguments (`Box<i64>`) so that its fields resolve
		// to concrete types later
		const std::string typeArgSuffix = typeArgListOf(construct->typeArgs());
		typeStack.push_back(StackValueType::PTR);
		// The qualified name, which methods resolve by
		structTypeStack.push_back((lookupKey.empty() ? qualifiedModuleStructName(name) : lookupKey) + typeArgSuffix);
	}

	// The key the tables hold a constructed struct under: its own name for a struct of this
	// file, the qualified one for a module's. Empty when no struct has the name.
	std::string SemanticValidator::constructedStructKey(const std::string& name) const {
		if (mStructDeclarations.count(name) || mModuleStructDeclarations.count(name)) {
			return name;
		}
		if (name.find("::") != std::string::npos) {
			return "";
		}
		for (const auto& [moduleName, structs] : mModuleStructs) {
			if (structs.count(name) && mModuleStructDeclarations.count(moduleName + "::" + name)) {
				return moduleName + "::" + name;
			}
		}
		return "";
	}

	// A struct a module defines, by its qualified name; any other name as it is
	std::string SemanticValidator::qualifiedModuleStructName(const std::string& name) const {
		if (name.find("::") == std::string::npos) {
			for (const auto& [moduleName, structs] : mModuleStructs) {
				auto it = structs.find(name);
				if (it != structs.end() && it->second) {
					return moduleName + "::" + name;
				}
			}
		}
		return name;
	}

	// One `field = expr`: the field exists, and its expression, checked on a stack of its
	// own, leaves one value the field can hold
	void SemanticValidator::typeCheckFieldInit(AstNodeStructConstruction* construct, const std::string& lookupKey,
			size_t index, const std::unordered_map<std::string, StackValueType>& localVariables) {
		const StructFieldInit& fieldInit = construct->fieldInits()[index];
		const std::string& name = construct->structName();
		const std::string& fieldName = fieldInit.fieldName;

		StackValueType expectedType = StackValueType::UNKNOWN;
		const bool fieldExists = fieldTypeOrReport(construct, lookupKey, fieldName, expectedType);
		std::vector<StackValueType> valueTypes;
		std::vector<std::string> valueStructTypes;
		const bool countable =
				typeCheckExpression(construct, fieldInit.valueNodes, localVariables, valueTypes, valueStructTypes);
		if (!fieldExists) {
			return;
		}
		if (valueTypes.size() != 1) {
			// The values go onto the stack the struct is built from, so one too many is taken
			// for another field, and one too few takes what was already there
			if (countable) {
				std::string errorMsg = "Field '" + fieldName + "' in struct construction '" + name +
									   "' must be given one value, but its expression leaves " +
									   std::to_string(valueTypes.size());
				reportError(construct, errorMsg.c_str());
			}
			return;
		}
		construct->setFieldCast(
				index, checkFieldValue(construct, "struct construction '" + name + "'",
							   lookupKey + typeArgListOf(construct->typeArgs()), fieldName, expectedType,
							   valueTypes.back(), valueStructTypes.empty() ? "" : valueStructTypes.back()));
	}

	// `field:type = value` in a declaration: the default runs wherever the struct is built
	// without the field, so it is held to what a value given there is
	void SemanticValidator::typeCheckFieldDefaults(AstNodeStructDeclaration* structDecl) {
		const auto* fieldTypes = lookupStructFieldTypes(structDecl->name());
		const std::vector<std::string> enclosingTypeParams = std::move(mCurrentTypeParams);
		mCurrentTypeParams = structDecl->typeParams();
		for (const auto& field : structDecl->fields()) {
			if (!field->hasDefaultValue()) {
				continue;
			}
			std::vector<StackValueType> valueTypes;
			std::vector<std::string> valueStructTypes;
			const bool countable =
					typeCheckExpression(field.get(), field->defaultValue(), {}, valueTypes, valueStructTypes);
			checkStructDefaultCycle(field.get());
			if (valueTypes.size() != 1) {
				if (countable) {
					const std::string errorMsg = "The default of field '" + field->name() + "' in struct '" +
												 structDecl->name() + "' must be one value, but it leaves " +
												 std::to_string(valueTypes.size());
					reportError(field.get(), errorMsg.c_str());
				}
				continue;
			}
			if (fieldTypes == nullptr) {
				continue;
			}
			if (auto it = fieldTypes->find(field->name()); it != fieldTypes->end()) {
				field->setDefaultCast(checkFieldValue(field.get(), "struct declaration '" + structDecl->name() + "'",
						structDecl->name(), field->name(), it->second, valueTypes.back(),
						valueStructTypes.empty() ? "" : valueStructTypes.back()));
			}
		}
		mCurrentTypeParams = enclosingTypeParams;
	}

	// The declared type of a field the struct under `structKey` has. Reports a field it
	// lacks, which is false.
	bool SemanticValidator::fieldTypeOrReport(const AstNodeStructConstruction* construct, const std::string& structKey,
			const std::string& fieldName, StackValueType& fieldType) {
		// The field tables rather than the declaration, which for a module's struct may be gone
		const auto* fieldTypes = lookupStructFieldTypes(structKey);
		if (fieldTypes != nullptr) {
			if (auto it = fieldTypes->find(fieldName); it != fieldTypes->end()) {
				fieldType = it->second;
				return true;
			}
		}
		std::string errorMsg = "Unknown field '" + fieldName + "' in struct '" + construct->structName() + "'";
		if (fieldTypes != nullptr) {
			std::string suggestion = findSimilarNameInMap(fieldName, *fieldTypes);
			if (!suggestion.empty()) {
				errorMsg += "; did you mean '" + suggestion + "'?";
			}
		}
		reportError(construct, errorMsg.c_str());
		return false;
	}

	// `[size]T` takes its size from the top of the stack: a value more is left under the
	// array, and one short takes what was already there.
	void SemanticValidator::typeCheckArraySize(
			AstNodeArrayLiteral* lit, const std::unordered_map<std::string, StackValueType>& localVariables) {
		// The size left out, as in `[]i64`, is zero
		if (lit->elements().empty()) {
			return;
		}
		std::vector<StackValueType> types;
		std::vector<std::string> structTypes;
		if (!typeCheckExpression(lit, lit->elements(), localVariables, types, structTypes)) {
			return;
		}
		const std::string prefix = "The size in '[n]" + lit->elementType() + "' must be one i64, but its expression ";
		if (types.size() != 1) {
			reportError(lit, (prefix + "leaves " + std::to_string(types.size()) + " values").c_str());
			return;
		}
		const StackValueType type = types.back();
		if (type == StackValueType::FLOAT || type == StackValueType::D128 || type == StackValueType::STRING ||
				type == StackValueType::PTR) {
			const std::string& structType = structTypes.back();
			const std::string got = qdTypeName(type, "", structType.empty() ? "ptr" : structType.c_str());
			reportError(lit, (prefix + "leaves a value of type " + got).c_str());
		}
	}

	// An expression written inside `owner`, checked as code on an empty stack: what it binds or
	// leaves pending belongs to it. False when what it leaves cannot be counted.
	bool SemanticValidator::typeCheckExpression(IAstNode* owner, const std::vector<std::unique_ptr<IAstNode>>& nodes,
			const std::unordered_map<std::string, StackValueType>& localVariables,
			std::vector<StackValueType>& valueTypes, std::vector<std::string>& valueStructTypes) {
		ExpressionBlock value(owner, nodes);
		std::unordered_map<std::string, StackValueType> scope = localVariables;
		const auto savedPendingSig = mPendingFnSignature;
		const bool savedUnpredictable = mHasUnpredictableStack;
		const size_t errorsBefore = mErrorCount;
		mHasUnpredictableStack = false;
		typeCheckBlock(&value, valueTypes, scope, valueStructTypes);
		const bool countable = !mHasUnpredictableStack && mErrorCount == errorsBefore;
		mHasUnpredictableStack = mHasUnpredictableStack || savedUnpredictable;
		mPendingFnSignature = savedPendingSig;
		return countable;
	}

	namespace {
		// An array element as the source writes it, for a message. Empty for a kind of node
		// that always pushes its value or that has a body of its own.
		std::string arrayElementSpelling(const IAstNode* element) {
			switch (element->type()) {
			case IAstNode::Type::IDENTIFIER:
				return static_cast<const AstNodeIdentifier*>(element)->name();
			case IAstNode::Type::SCOPED_IDENTIFIER: {
				const auto* scoped = static_cast<const AstNodeScopedIdentifier*>(element);
				return scoped->scope() + "::" + scoped->name();
			}
			case IAstNode::Type::INSTRUCTION: {
				const auto* instr = static_cast<const AstNodeInstruction*>(element);
				return instr->hasTypeParam() ? instr->name() + "<" + instr->typeParam() + ">" : instr->name();
			}
			case IAstNode::Type::FIELD_ACCESS:
				return "<<" + static_cast<const AstNodeFieldAccess*>(element)->fieldName();
			case IAstNode::Type::FIELD_SET:
				return ">>" + static_cast<const AstNodeFieldSet*>(element)->fieldName();
			case IAstNode::Type::LOCAL:
				return "-> " + static_cast<const AstNodeLocal*>(element)->name();
			default:
				return "";
			}
		}
	}

	// `[a b c]`: every node between the brackets is one element, appended as soon as it has
	// run, so each has to leave one value by itself. One that takes a value finds the array
	// there instead of the element before it: `[i cast<str>]` cast the array.
	//
	// Returns the type of the literal: "[]i64", "[][]f64", "[]Point", "[]any" when the elements do
	// not agree on one or it cannot be decided, or "[]_" when no element's type is known yet, as in
	// `fn { -> e [e] }`. `_` matches any type. An element whose type is not known is taken to agree
	// with the others, since the array holds one type: `[e 1]` is a "[]i64".
	std::string SemanticValidator::typeCheckArrayElements(
			AstNodeArrayLiteral* literal, const std::unordered_map<std::string, StackValueType>& localVariables) {
		const auto savedPendingSig = mPendingFnSignature;
		const bool savedUnpredictable = mHasUnpredictableStack;
		const auto savedLoopJumps = mLoopJumps;
		std::vector<StackValueType> types;
		std::vector<std::string> structTypes;
		std::unordered_map<std::string, StackValueType> scope = localVariables;

		std::string elementType;
		bool agreed = !literal->elements().empty();
		auto noteElementType = [&](const std::string& name) {
			// `[[1] [e]]`: what is known of either is the type of both
			if (isPartialArrayOf(name, elementType)) {
				return;
			}
			if (name.empty() || (!elementType.empty() && name != elementType && !isPartialArrayOf(elementType, name))) {
				agreed = false;
			}
			elementType = name;
		};

		for (const auto& element : literal->elements()) {
			ExpressionBlock value(literal, element.get());
			auto walk = [&]() {
				types.clear();
				structTypes.clear();
				mHasUnpredictableStack = false;
				typeCheckBlock(&value, types, scope, structTypes);
			};

			const std::string spelling = arrayElementSpelling(element.get());
			if (!spelling.empty()) {
				// Walked once with its diagnostics held back: an underflow here is reported as
				// what it is, an element that is not a value of its own
				const bool enclosingUnderflow = mInferenceUnderflow;
				mInferenceUnderflow = false;
				mInferringEffect++;
				walk();
				mInferringEffect--;
				const bool takesValue = mInferenceUnderflow;
				mInferenceUnderflow = enclosingUnderflow;
				if (takesValue) {
					const std::string message = "'" + spelling +
												"' in an array literal takes a value from the stack, but each element "
												"must leave one value by itself";
					reportErrorWithHint(
							element.get(), message.c_str(), "compute the element first and bind it: 'value -> x  [x]'");
					agreed = false;
					continue;
				}
			}

			const size_t errorsBefore = mErrorCount;
			walk();
			if (types.size() != 1 && !mHasUnpredictableStack && mErrorCount == errorsBefore) {
				const std::string message = (spelling.empty() ? "An element" : "'" + spelling + "'") +
											std::string(spelling.empty() ? " of" : " in") +
											" an array literal must leave one value, but it leaves " +
											std::to_string(types.size());
				reportError(element.get(), message.c_str());
			}

			if (mHasUnpredictableStack || (types.size() == 1 && types.back() == StackValueType::UNKNOWN)) {
				continue;
			}
			std::string name = arrayElementTypeName(element.get(), localVariables);
			if (element->type() == IAstNode::Type::STRUCT_CONSTRUCTION && structTypes.size() == 1) {
				// By the type it leaves, `Box<i64>` and not `Box`, as a local bound to it has
				name = structTypes.back();
			} else if (name.empty() && types.size() == 1 && !mHasUnpredictableStack) {
				// A constant, an enum variant, a call, or a local or global holding a struct or an
				// array. Any other pointer, a raw one or a function value, leaves it undecided.
				const std::string& pointee = structTypes.back();
				const bool known = pointee.starts_with("[]") || isStructTypeName(pointee);
				name = qdTypeName(types.back(), "", known ? pointee.c_str() : "");
			}
			// `[[2]A [2]L]` holds two of the same type when A is an alias of L
			noteElementType(resolveTypeAliasChain(name));
		}

		// The literal leaves one array whatever its elements did
		mLoopJumps = savedLoopJumps;
		mHasUnpredictableStack = savedUnpredictable;
		mPendingFnSignature = savedPendingSig;
		if (!agreed) {
			return "[]any";
		}
		return "[]" + (elementType.empty() ? "_" : elementType);
	}

	// The struct or type parameter a field of the struct under `structKey` declares, empty
	// for a field of a value type
	std::string SemanticValidator::fieldStructType(const std::string& structKey, const std::string& fieldName) const {
		if (auto it = mStructFieldStructTypes.find(structKey); it != mStructFieldStructTypes.end()) {
			if (auto fieldIt = it->second.find(fieldName); fieldIt != it->second.end()) {
				return fieldIt->second;
			}
		}
		return "";
	}

	// A value stored into a field of a struct being built, by name or by position: an error
	// when the field cannot hold it, and the cast the store needs. `where` names the
	// construction or declaration for a message.
	CastDirection SemanticValidator::checkFieldValue(const IAstNode* site, const std::string& where,
			const std::string& structType, const std::string& fieldName, StackValueType expectedType,
			StackValueType actualType, const std::string& actualStructType) {
		std::string expectedStructType = fieldStructType(typeBaseName(structType), fieldName);
		const std::map<std::string, std::string> bindings = receiverTypeBindings(structType);
		const bool boundTypeParam = bindings.count(expectedStructType) > 0;
		// `f:fn(T -- T)` of an `F<i64>` is a `fn(i64 -- i64)`
		expectedStructType = substituteTypeParams(expectedStructType, bindings);
		// A field of a type parameter takes whatever it is given
		if ((!expectedStructType.empty() && isCurrentTypeParam(expectedStructType)) ||
				actualType == StackValueType::UNKNOWN || expectedType == StackValueType::UNKNOWN) {
			return CastDirection::NONE;
		}
		if (boundTypeParam) {
			// `v:T` of a `Box<str>` is a `str`, whatever the declaration recorded for a T
			expectedType = stringToStackValueType(expectedStructType);
			if (expectedType == StackValueType::ANY || expectedType == StackValueType::UNKNOWN) {
				return CastDirection::NONE;
			}
			if (expectedType != StackValueType::PTR) {
				expectedStructType.clear();
			}
		}
		const CastDirection cast = fieldCast(actualType, expectedType, expectedStructType);
		// An i64 widens to a d128 exactly, and an `any` is checked when it is stored, as
		// for an argument
		if ((actualType == StackValueType::INT && expectedType == StackValueType::D128) ||
				actualType == StackValueType::ANY) {
			return cast;
		}
		const std::string prefix = where + ": Field '" + fieldName + "' ";
		if (actualType != expectedType) {
			const bool addressAsValue =
					expectedType == StackValueType::PTR && !fieldTakesAddress(structType, expectedStructType);
			if (!isImplicitCastAllowed(actualType, expectedType) || addressAsValue) {
				std::string errorMsg =
						"Type error in " + prefix + "expects " +
						fieldTypeAsWritten(structType, fieldName, expectedType, expectedStructType) + ", but got " +
						(actualStructType.empty() ? stackValueTypeToString(actualType) : actualStructType);
				reportError(site, errorMsg.c_str());
			} else if (shouldWarnImplicitCast(actualType, expectedType)) {
				std::string warnMsg = "Implicit cast in " + prefix + "expects " + stackValueTypeToString(expectedType) +
									  ", but got " + stackValueTypeToString(actualType);
				reportWarning(site, warnMsg.c_str());
			}
		} else if (std::string why;
				fieldValueRejected(structType, fieldName, expectedStructType, actualStructType, why)) {
			// Both are the coarse type the field declared, so what separates them is the
			// pointer's real type. Structural rather than by string: `fn( -- f64)` and the
			// `fn(-- f64)` buildFnTypeString emits are the same type, and so are `Point` and
			// `mod::Point`.
			reportTypeMismatch(site, "Type error in " + prefix + why, expectedStructType, actualStructType);
		}
		return cast;
	}

	namespace {
		// An array literal with no name in it, which means the same in any module
		bool onlyLiterals(const IAstNode* node) {
			if (node->type() == IAstNode::Type::LITERAL) {
				return true;
			}
			if (node->type() != IAstNode::Type::ARRAY_LITERAL) {
				return false;
			}
			const auto* literal = static_cast<const AstNodeArrayLiteral*>(node);
			if (literal->hasElementType() && !isBuiltinTypeName(literal->elementType())) {
				return false;
			}
			return std::all_of(literal->elements().begin(), literal->elements().end(),
					[](const auto& element) { return onlyLiterals(element.get()); });
		}
	}

	// The fields of the struct under `lookupKey` that are neither provided nor have a default
	std::vector<std::string> SemanticValidator::missingFields(
			const std::string& lookupKey, const std::unordered_set<std::string>& providedFields) const {
		const auto* fieldTypes = lookupStructFieldTypes(lookupKey);
		if (fieldTypes == nullptr) {
			return {};
		}
		// In declaration order so the diagnostics do not follow the hash table's iteration
		// order; alphabetical when no declaration is at hand
		std::optional<std::vector<std::string>> ordered = declaredFieldOrder(lookupKey);
		if (!ordered || ordered->size() != fieldTypes->size()) {
			ordered.emplace();
			for (const auto& fieldEntry : *fieldTypes) {
				ordered->push_back(fieldEntry.first);
			}
			std::sort(ordered->begin(), ordered->end());
		}
		auto defaultsIt = mStructFieldsWithDefaults.find(lookupKey);
		std::erase_if(*ordered, [&](const std::string& field) {
			return providedFields.count(field) > 0 ||
				   (defaultsIt != mStructFieldsWithDefaults.end() && defaultsIt->second.count(field) > 0);
		});
		return *ordered;
	}

	// `Box<str> {}` for a `struct Box<T> { v:T = 9 }`: the declaration takes any default for a
	// T, so one the construction uses is checked here, against the type arguments
	std::unordered_map<std::string, CastDirection> SemanticValidator::checkGenericDefaults(const IAstNode* site,
			const std::string& writtenName, const std::string& lookupKey, const std::string& typeArgs,
			const std::unordered_set<std::string>& providedFields) {
		std::unordered_map<std::string, CastDirection> casts;
		const AstNodeStructDeclaration* decl = typeArgs.empty() ? nullptr : findStructDeclaration(lookupKey);
		const auto* fieldTypes = lookupStructFieldTypes(lookupKey);
		if (decl == nullptr || fieldTypes == nullptr) {
			return casts;
		}
		const std::string structType = lookupKey + typeArgs;
		const auto bindings = receiverTypeBindings(structType);
		const size_t colon = lookupKey.rfind("::");
		const std::string module = colon == std::string::npos ? "" : lookupKey.substr(0, colon);
		for (const auto& field : decl->fields()) {
			const std::string declared = fieldStructType(lookupKey, field->name());
			auto typeIt = fieldTypes->find(field->name());
			if (!field->hasDefaultValue() || providedFields.count(field->name()) || typeIt == fieldTypes->end() ||
					substituteTypeParams(declared, bindings) == declared) {
				continue;
			}
			// The default may name the parameter as well, `xs:[]T = []T`
			std::string valueStructType;
			const StackValueType valueType = fieldDefaultType(field.get(), module, valueStructType);
			casts[field->name()] = checkFieldValue(site, "struct construction '" + writtenName + "'", structType,
					field->name(), typeIt->second, valueType, substituteTypeParams(valueStructType, bindings));
		}
		return casts;
	}

	// The type of the value a field's default leaves. `module` is the one that declares the
	// struct, empty for this file: a default's names are that module's. UNKNOWN when they
	// cannot be resolved from here.
	StackValueType SemanticValidator::fieldDefaultType(
			const AstNodeStructField* field, const std::string& module, std::string& structType) {
		structType.clear();
		const auto& nodes = field->defaultValue();
		if (nodes.size() != 1) {
			return StackValueType::UNKNOWN;
		}
		IAstNode* value = nodes.front().get();
		if (!module.empty() && value->type() != IAstNode::Type::LITERAL) {
			std::string name;
			if (value->type() == IAstNode::Type::IDENTIFIER) {
				name = static_cast<AstNodeIdentifier*>(value)->name();
			} else if (value->type() == IAstNode::Type::SCOPED_IDENTIFIER) {
				const auto* scoped = static_cast<AstNodeScopedIdentifier*>(value);
				name = scoped->scope() + "::" + scoped->name();
			} else if (!onlyLiterals(value)) {
				return StackValueType::UNKNOWN;
			}
			if (!name.empty()) {
				// The module's own name first, then one it qualifies with a module it uses
				std::vector<std::string> candidates{module + "::" + name};
				if (name.find("::") != std::string::npos) {
					candidates.push_back(name);
				}
				for (const std::string& candidate : candidates) {
					const size_t split = candidate.rfind("::");
					if (const auto type = scopedConstantType(candidate.substr(0, split), candidate.substr(split + 2))) {
						return *type;
					}
					auto sigIt = mFunctionSignatures.find(candidate);
					if (sigIt != mFunctionSignatures.end() && sigIt->second.produces.size() == 1) {
						auto stIt = sigIt->second.producesStructTypes.find(0);
						if (stIt != sigIt->second.producesStructTypes.end()) {
							structType = stIt->second;
						}
						return sigIt->second.produces.front();
					}
				}
				return StackValueType::UNKNOWN;
			}
		}

		// What is wrong with the default itself is reported at its declaration
		std::vector<StackValueType> types;
		std::vector<std::string> structTypes;
		mInferringEffect++;
		const bool countable = typeCheckExpression(value->parent(), nodes, {}, types, structTypes);
		mInferringEffect--;
		if (!countable || types.size() != 1) {
			return StackValueType::UNKNOWN;
		}
		structType = structTypes.empty() ? "" : structTypes.back();
		return types.back();
	}

	std::vector<std::string> SemanticValidator::fieldNames(const AstNodeStructDeclaration* structDecl) {
		std::vector<std::string> names;
		for (const auto& field : structDecl->fields()) {
			names.push_back(field->name());
		}
		return names;
	}

	std::vector<CastDirection> SemanticValidator::typeCheckPositionalConstruction(const IAstNode* site,
			const std::string& writtenName, const std::string& structKey, const std::vector<std::string>* fieldOrder,
			const std::string& pushedType, std::vector<StackValueType>& typeStack,
			std::vector<std::string>& structTypeStack) {
		std::vector<CastDirection> casts;
		if (fieldOrder != nullptr) {
			const size_t fieldCount = fieldOrder->size();
			if (typeStack.size() < fieldCount) {
				std::string errorMsg = "Type error in struct construction '" + writtenName +
									   "': Stack underflow (requires " + std::to_string(fieldCount) +
									   (fieldCount == 1 ? " value, have " : " values, have ") +
									   std::to_string(typeStack.size()) + ")";
				reportError(site, errorMsg.c_str());
			} else if (const auto* fieldTypes = lookupStructFieldTypes(structKey)) {
				// Fields are in declaration order, consumed bottom to top
				casts.assign(fieldCount, CastDirection::NONE);
				for (size_t fi = 0; fi < fieldCount; fi++) {
					const size_t stackIdx = typeStack.size() - fieldCount + fi;
					const std::string& fieldName = (*fieldOrder)[fi];
					auto fieldTypeIt = fieldTypes->find(fieldName);
					if (fieldTypeIt == fieldTypes->end()) {
						continue;
					}
					casts[fi] = checkFieldValue(site, "struct construction '" + writtenName + "'", structKey, fieldName,
							fieldTypeIt->second, typeStack[stackIdx],
							stackIdx < structTypeStack.size() ? structTypeStack[stackIdx] : "");
				}
			}
			for (size_t fi = 0; fi < fieldCount && !typeStack.empty(); fi++) {
				typeStack.pop_back();
				if (!structTypeStack.empty()) {
					structTypeStack.pop_back();
				}
			}
		}
		typeStack.push_back(StackValueType::PTR);
		structTypeStack.push_back(pushedType);
		return casts;
	}

	void SemanticValidator::typeCheckIdentifier(IAstNode* child, IAstNode* node, size_t i,
			std::vector<StackValueType>& typeStack, std::unordered_map<std::string, StackValueType>& localVariables,
			std::vector<std::string>& structTypeStack) {
		AstNodeIdentifier* ident = static_cast<AstNodeIdentifier*>(child);
		const std::string& name = ident->name();

		if (auto localIt = localVariables.find(name); localIt != localVariables.end()) {
			rejectErrorSuffix(ident, name);
			noteDeferredRead(name, localIt->second);
			pushLocalVariable(name, localIt->second, typeStack, structTypeStack);
			return;
		}
		if (auto constIt = mConstantValues.find(name); constIt != mConstantValues.end()) {
			rejectErrorSuffix(ident, name);
			typeStack.push_back(getConstantType(constIt->second));
			structTypeStack.push_back("");
			return;
		}
		// A module-level `var`, carrying its struct type so that a following `<<field` resolves
		if (auto globalIt = mGlobalVarTypes.find(name); globalIt != mGlobalVarTypes.end()) {
			rejectErrorSuffix(ident, name);
			// A struct, array or function value carries its type, as a local's does, so what
			// reads it -- `<<field`, `each`, `call` -- is checked against it
			const std::string type = resolveTypeAliasChain(globalIt->second);
			const bool isFn = type.rfind("fn(", 0) == 0;
			const bool carriesType = isFn || type.rfind("[]", 0) == 0 || isStructTypeName(type);
			typeStack.push_back(stringToStackValueType(type));
			structTypeStack.push_back(carriesType ? type : "");
			if (isFn) {
				mPendingFnSignature = parseFnTypeString(type);
			} else {
				mPendingFnSignature.reset();
			}
			return;
		}
		// Positional construction, `x y Point`
		if (const std::string structKey = positionalStructKey(name); !structKey.empty()) {
			rejectErrorSuffix(ident, name);
			const std::optional<std::vector<std::string>> fieldOrder = declaredFieldOrder(structKey);
			const std::string built = structKey + ident->constructedTypeArgs();
			ident->setParameterCasts(typeCheckPositionalConstruction(
					ident, name, built, fieldOrder ? &*fieldOrder : nullptr, built, typeStack, structTypeStack));
			return;
		}
		if (typeCheckMethodCall(ident, node, i, typeStack, structTypeStack)) {
			return;
		}
		if (auto sigIt = mFunctionSignatures.find(name); sigIt != mFunctionSignatures.end()) {
			typeCheckFunctionCall(ident, sigIt->second, name, node, i, typeStack, structTypeStack);
		} else {
			// Not a local, not a method, not a user function: unresolved, so its stack
			// effect is unknown and the function-level checks cannot be trusted.
			// This must stay inside the else: placed after the block it ran for every
			// call, which switched off the arity, if-arm and defer checks in any
			// function that called anything.
			reportNoSuchMethod(ident, name, typeStack, structTypeStack);
			mHasUnpredictableStack = true;
		}
	}

	void SemanticValidator::reportNoSuchMethod(const IAstNode* call, const std::string& name,
			const std::vector<StackValueType>& typeStack, const std::vector<std::string>& structTypeStack) {
		const bool isMethod = std::any_of(mStructMethods.begin(), mStructMethods.end(),
				[&](const auto& entry) { return entry.second.count(name) > 0; });
		// The body of a `fn { }` is walked on fewer values than it runs on
		if (!isMethod || mHasUnpredictableStack || mBody.kind == BodyContext::Kind::Inferred || typeStack.empty() ||
				structTypeStack.size() != typeStack.size()) {
			return;
		}
		std::string receiver; // the topmost struct
		for (size_t idx = typeStack.size(); idx > 0; idx--) {
			const std::string& type = structTypeStack[idx - 1];
			if (isOpenType(typeStack[idx - 1]) ||
					(typeStack[idx - 1] == StackValueType::PTR && (type.empty() || type == "_"))) {
				return; // may be a receiver, for all that is known
			}
			if (receiver.empty() && typeStack[idx - 1] == StackValueType::PTR && isStructTypeName(type)) {
				receiver = type;
			}
		}
		const std::string why = receiver.empty() ? "there is no struct on the stack"
												 : "struct '" + receiver + "' has no method of that name";
		reportError(call, ("Type error in method call '" + name + "': " + why).c_str());
	}

	// A local's type, and for a pointer the struct it holds and the signature of the
	// function it may hold, which a following `call` checks against
	void SemanticValidator::pushLocalVariable(const std::string& name, StackValueType type,
			std::vector<StackValueType>& typeStack, std::vector<std::string>& structTypeStack) {
		typeStack.push_back(type);
		if (type != StackValueType::PTR) {
			structTypeStack.push_back("");
			return;
		}
		auto structTypeIt = mLocalVariableStructTypes.find(name);
		structTypeStack.push_back(structTypeIt != mLocalVariableStructTypes.end() ? structTypeIt->second : "");
		if (auto fnSigIt = mLocalVariableFnSignatures.find(name); fnSigIt != mLocalVariableFnSignatures.end()) {
			mPendingFnSignature = fnSigIt->second;
		} else {
			// Whatever an earlier function value left pending is not this one's: `fn { 2 + } f
			// call` used to call `f` with the lambda's signature.
			mPendingFnSignature.reset();
		}
	}

	// The struct `x y Name` builds: one of this file, or an imported module's by its bare
	// name, under its qualified one. Empty when no struct has the name.
	std::string SemanticValidator::positionalStructKey(const std::string& name) const {
		if (mDefinedStructs.count(name) || (name.find("::") != std::string::npos && isStructTypeName(name))) {
			return name;
		}
		// Once a `break` that sent the identifier on to the call checks, which found no
		// function and took it for an unresolved one
		for (const auto& [moduleName, structs] : mModuleStructs) {
			if (auto structIt = structs.find(name); structIt != structs.end() && structIt->second) {
				return moduleName + "::" + name;
			}
		}
		return "";
	}

	// A struct's fields in the order its declaration gives them; none when no declaration
	// is at hand
	std::optional<std::vector<std::string>> SemanticValidator::declaredFieldOrder(const std::string& structKey) const {
		if (auto it = mStructDeclarations.find(structKey); it != mStructDeclarations.end()) {
			return fieldNames(it->second);
		}
		if (auto it = mModuleStructDeclarations.find(structKey); it != mModuleStructDeclarations.end()) {
			return fieldNames(it->second);
		}
		return std::nullopt;
	}

	void SemanticValidator::typeCheckFieldAccess(
			IAstNode* child, std::vector<StackValueType>& typeStack, std::vector<std::string>& structTypeStack) {
		// `struct <<field`: pop the struct, push the field. The struct's type is what its
		// producer left on the struct-type stack -- a local, a call, a construction, `as`,
		// or a previous `<<` of a struct-typed field -- so nothing here needs to know what
		// the operand *was*, only what it is.
		AstNodeFieldAccess* fieldAccess = static_cast<AstNodeFieldAccess*>(child);
		const std::string& fieldName = fieldAccess->fieldName();

		if (typeStack.empty()) {
			std::string msg = "Type error in field access '<<" + fieldName + "': Stack underflow (requires a struct)";
			reportErrorWithHint(fieldAccess, msg.c_str(), "push the struct first, e.g. 'p <<x'");
			typeStack.push_back(StackValueType::UNKNOWN);
			structTypeStack.push_back("");
			return;
		}
		StackValueType operandType = typeStack.back();
		std::string structType = structTypeStack.empty() ? "" : structTypeStack.back();
		typeStack.pop_back();
		if (!structTypeStack.empty()) {
			structTypeStack.pop_back();
		}

		StackValueType fieldType = StackValueType::UNKNOWN;
		std::string fieldStructType;
		const auto* knownFields = structType.empty() ? nullptr : lookupStructFieldTypes(structType);
		if (operandType == StackValueType::INT || operandType == StackValueType::FLOAT ||
				operandType == StackValueType::D128 || operandType == StackValueType::STRING) {
			std::string msg = "Type error in field access '<<" + fieldName + "': the value on the stack is " +
							  stackValueTypeToString(operandType) + ", not a struct";
			reportError(fieldAccess, msg.c_str());
			fieldType = StackValueType::ANY;
		} else if (knownFields != nullptr) {
			// Code generation has only hints about what is on the stack, and a struct that came
			// in as a `fn` input and was `dup`ed has left none
			fieldAccess->setStructType(structType);
			auto fieldIt = knownFields->find(fieldName);
			if (fieldIt != knownFields->end()) {
				fieldType = resolveFieldType(structType, fieldName, fieldStructType);
			} else {
				std::string msg = "Type error in field access '<<" + fieldName + "': Struct '" + structType +
								  "' has no field named '" + fieldName + "'";
				std::string suggestion = findSimilarNameInMap(fieldName, *knownFields);
				if (!suggestion.empty()) {
					msg += "; did you mean '" + suggestion + "'?";
				}
				reportError(fieldAccess, msg.c_str());
				fieldType = StackValueType::ANY;
			}
		} else {
			// An untyped pointer, or a value of a type only the running program knows: the first
			// struct with a field of this name supplies the type.
			fieldAccess->setChecksOperand();
			bool found = false;
			for (const auto& structEntry : mStructFieldTypes) {
				auto it = structEntry.second.find(fieldName);
				if (it != structEntry.second.end()) {
					fieldType = it->second;
					found = true;
					break;
				}
			}
			if (!found) {
				std::unordered_set<std::string> allFields;
				for (const auto& structEntry : mStructFieldTypes) {
					for (const auto& field : structEntry.second) {
						allFields.insert(field.first);
					}
				}
				std::string msg = "Type error in field access '<<" + fieldName + "': no struct has a field named '" +
								  fieldName + "'";
				std::string suggestion = findSimilarName(fieldName, allFields);
				if (!suggestion.empty()) {
					msg += "; did you mean '" + suggestion + "'?";
				}
				reportError(fieldAccess, msg.c_str());
				fieldType = StackValueType::ANY;
			}
		}
		typeStack.push_back(fieldType);
		structTypeStack.push_back(fieldStructType);
	}

	void SemanticValidator::typeCheckFieldSet(
			IAstNode* child, std::vector<StackValueType>& typeStack, std::vector<std::string>& structTypeStack) {
		// `struct value >>field`: pop the value, check the field against the struct beneath
		// it, and leave the struct on the stack for chaining.
		AstNodeFieldSet* fieldSet = static_cast<AstNodeFieldSet*>(child);
		const std::string& fieldName = fieldSet->fieldName();

		if (typeStack.size() < 2) {
			std::string msg =
					"Type error in field set '>>" + fieldName + "': Stack underflow (requires struct and value)";
			reportErrorWithHint(fieldSet, msg.c_str(), "push the struct, then the value, e.g. 'p 42 >>x'");
			if (!typeStack.empty()) {
				typeStack.pop_back();
				if (!structTypeStack.empty()) {
					structTypeStack.pop_back();
				}
			}
			return;
		}
		std::string structType =
				structTypeStack.size() >= 2 ? structTypeStack[structTypeStack.size() - 2] : std::string();
		StackValueType valueType = typeStack.back();
		const StackValueType operandType = typeStack[typeStack.size() - 2];
		const auto* knownFields = structType.empty() ? nullptr : lookupStructFieldTypes(structType);
		if (operandType == StackValueType::INT || operandType == StackValueType::FLOAT ||
				operandType == StackValueType::D128 || operandType == StackValueType::STRING) {
			std::string msg = "Type error in field set '>>" + fieldName +
							  "': the value under the top of the stack is " + stackValueTypeToString(operandType) +
							  ", not a struct";
			reportError(fieldSet, msg.c_str());
		} else if (knownFields != nullptr) {
			fieldSet->setStructType(structType);
			auto fieldIt = knownFields->find(fieldName);
			if (fieldIt == knownFields->end()) {
				std::string msg = "Field '" + fieldName + "' does not exist in struct '" + structType + "'";
				std::string suggestion = findSimilarNameInMap(fieldName, *knownFields);
				if (!suggestion.empty()) {
					msg += "; did you mean '" + suggestion + "'?";
				}
				reportError(fieldSet, msg.c_str());
			} else {
				std::string fieldOwnType;
				bool genericField = false;
				StackValueType expected = resolveFieldType(structType, fieldName, fieldOwnType, &genericField);
				if (!genericField && !fieldOwnType.empty()) {
					genericField = isCurrentTypeParam(fieldOwnType);
				}
				if (!genericField) {
					fieldSet->setCast(fieldCast(valueType, expected, fieldOwnType));
				}
				bool checkable = !genericField && expected != StackValueType::ANY &&
								 expected != StackValueType::UNKNOWN && expected != StackValueType::TYPEVAR &&
								 valueType != StackValueType::ANY && valueType != StackValueType::UNKNOWN &&
								 valueType != StackValueType::TYPEVAR;
				// An i64 widens to a d128 exactly, as an argument does
				const bool widens = valueType == StackValueType::INT && expected == StackValueType::D128;
				const bool addressAsValue =
						expected == StackValueType::PTR && !fieldTakesAddress(structType, fieldOwnType);
				if (checkable && valueType != expected && !widens &&
						(!isImplicitCastAllowed(valueType, expected) || addressAsValue)) {
					std::string msg = "Type error in field set '>>" + fieldName + "': field '" + fieldName +
									  "' of struct '" + structType + "' is " +
									  fieldTypeAsWritten(structType, fieldName, expected,
											  addressAsValue ? fieldOwnType : std::string()) +
									  ", but the value is " + stackValueTypeToString(valueType);
					reportError(fieldSet, msg.c_str());
				} else if (checkable && valueType == expected && expected == StackValueType::PTR) {
					// Both are pointers, which is where the coarse compare above stops. The
					// field's own type is what separates them, and `>>field` is a definite
					// assignment like a struct construction, so it gets the same rule.
					std::string why;
					const std::string valueStructType =
							structTypeStack.empty() ? std::string() : structTypeStack.back();
					if (fieldValueRejected(structType, fieldName, fieldOwnType, valueStructType, why)) {
						std::string msg = "Type error in field set '>>" + fieldName + "': field '" + fieldName +
										  "' of struct '" + structType + "' " + why;
						reportTypeMismatch(fieldSet, msg, fieldOwnType, valueStructType);
					}
				}
			}
		} else {
			fieldSet->setChecksOperand();
			bool fieldFound = false;
			for (const auto& structEntry : mStructFieldTypes) {
				if (structEntry.second.find(fieldName) != structEntry.second.end()) {
					fieldFound = true;
					break;
				}
			}
			if (!fieldFound) {
				std::unordered_set<std::string> allFields;
				for (const auto& structEntry : mStructFieldTypes) {
					for (const auto& field : structEntry.second) {
						allFields.insert(field.first);
					}
				}
				std::string msg = "Type error in field set '>>" + fieldName + "': no struct has a field named '" +
								  fieldName + "'";
				std::string suggestion = findSimilarName(fieldName, allFields);
				if (!suggestion.empty()) {
					msg += "; did you mean '" + suggestion + "'?";
				}
				reportError(fieldSet, msg.c_str());
			}
		}

		// Pop the value; the struct stays.
		typeStack.pop_back();
		if (!structTypeStack.empty()) {
			structTypeStack.pop_back();
		}
	}

	void SemanticValidator::typeCheckScopedIdentifier(IAstNode* child, IAstNode* node, size_t i,
			std::vector<StackValueType>& typeStack, std::vector<std::string>& structTypeStack) {
		AstNodeScopedIdentifier* scoped = static_cast<AstNodeScopedIdentifier*>(child);

		// Resolve sb::append_any at type-check time based on the type stack
		// This is generated by $"..." string interpolation
		// Use mResolvedInterpolations to only resolve each node once
		if (scoped->scope() == "sb" && scoped->name() == "append_any" &&
				mResolvedInterpolations.find(scoped) == mResolvedInterpolations.end()) {
			mResolvedInterpolations.insert(scoped);
			// An integer has a path of its own that builds the digits in place. Anything
			// else goes through cast<str>: sending an f64 to append_int died on the
			// first `mod` it reached.
			if (!typeStack.empty() && typeStack.back() == StackValueType::STRING) {
				scoped->setName("append");
			} else if (!typeStack.empty() && typeStack.back() == StackValueType::INT) {
				scoped->setName("append_int");
			} else {
				scoped->setName("append_value");
			}
		}

		const std::string& moduleName = scoped->scope();
		const std::string& functionName = scoped->name();
		const std::string qualifiedName = moduleName + "::" + functionName;

		// Imported C functions and variadic stdlib functions may have signatures
		// that don't reflect all consumed values. Mark stack as unpredictable.
		if (mImportedLibraryFunctions.find(qualifiedName) != mImportedLibraryFunctions.end() ||
				qualifiedName == "fmt::printf" || qualifiedName == "fmt::sprintf" || qualifiedName == "fmt::fprintf") {
			mHasUnpredictableStack = true;
		}

		if (typeCheckScopedConstant(moduleName, functionName, typeStack, structTypeStack)) {
			rejectErrorSuffix(scoped, qualifiedName);
			return;
		}

		// Positional construction of a module's struct, `x y mod::Point`
		auto moduleStructsIt = mModuleStructs.find(moduleName);
		if (moduleStructsIt != mModuleStructs.end()) {
			auto structIt = moduleStructsIt->second.find(functionName);
			if (structIt != moduleStructsIt->second.end() && structIt->second) {
				rejectErrorSuffix(scoped, qualifiedName);
				// Its field order from the tables, since the AST node may be invalid
				auto structFieldOrderIt = mStructFieldOrder.find(qualifiedName);
				const std::string built = qualifiedName + scoped->constructedTypeArgs();
				scoped->setParameterCasts(typeCheckPositionalConstruction(scoped, qualifiedName, built,
						structFieldOrderIt != mStructFieldOrder.end() ? &structFieldOrderIt->second : nullptr, built,
						typeStack, structTypeStack));
				return;
			}
		}

		if (typeCheckExplicitMethodCall(scoped, node, i, typeStack, structTypeStack) ||
				typeCheckModuleMethodCall(scoped, node, i, typeStack, structTypeStack)) {
			return;
		}

		auto sigIt = mFunctionSignatures.find(qualifiedName);
		if (sigIt != mFunctionSignatures.end()) {
			// A private function that a public method of the same name got past checkScopedRef
			const auto& functions = mModuleFunctions[moduleName];
			const auto& methods = mModuleMethods[moduleName];
			const auto funcIt = functions.find(functionName);
			const auto methodIt = methods.find(functionName);
			if (moduleName != mCurrentPackage && funcIt != functions.end() && !funcIt->second &&
					methodIt != methods.end() && methodIt->second) {
				reportPrivateFunction(scoped, moduleName, functionName);
			}
			typeCheckFunctionCall(scoped, sigIt->second, qualifiedName, node, i, typeStack, structTypeStack);
		} else if (const std::string owner = moduleMethodOwner(moduleName, functionName); !owner.empty()) {
			// A method of one of the module's structs, with no receiver where it would want one.
			// Let through, it was compiled as a guess at which method was meant, and the guess
			// rolled a receiver out of whatever was on the stack.
			auto methodSigIt = mFunctionSignatures.find(owner + "::" + functionName);
			const size_t params = methodSigIt != mFunctionSignatures.end() && !methodSigIt->second.consumes.empty()
										  ? methodSigIt->second.consumes.size() - 1
										  : 0;
			std::string errorMsg = "Method call '" + qualifiedName + "': a '" + owner +
								   "' must be pushed first, then " + std::to_string(params) +
								   " parameter(s) on top (e.g., 'receiver";
			for (size_t p = 0; p < params; p++) {
				errorMsg += " param";
			}
			errorMsg += " " + qualifiedName + "')";
			reportError(scoped, errorMsg.c_str());
			mHasUnpredictableStack = true;
		} else {
			// Signature not found: the module was not loaded or analysed, so the stack
			// effect is unknown. Inside the else for the same reason as the IDENTIFIER case.
			mHasUnpredictableStack = true;
		}
	}

	// The struct of `module` that has a method `name`, by its qualified name; empty if none does
	std::string SemanticValidator::moduleMethodOwner(const std::string& module, const std::string& name) const {
		const std::string prefix = module + "::";
		for (const auto& [structType, methods] : mStructMethods) {
			if (structType.compare(0, prefix.size(), prefix) == 0 && methods.count(name)) {
				return structType;
			}
		}
		return "";
	}

	// The type of `scope::name` as a constant or an enum variant: nothing when it is neither
	std::optional<StackValueType> SemanticValidator::scopedConstantType(
			const std::string& scope, const std::string& name) const {
		const std::string qualifiedName = scope + "::" + name;

		if (auto it = mConstantValues.find(qualifiedName); it != mConstantValues.end()) {
			// An enum variant, or a constant of this file by its qualified name
			return getConstantType(it->second);
		}
		if (mImportedLibraries.count(scope) && mConstantValues.count(name)) {
			// Self-qualified module constant. `time.qd` declares
			// `import "libtime.a" as "time"` and reads its own `pub const Millisecond` as
			// `time::Millisecond`; the constant is registered under the bare name. Guarded
			// on the scope being an FFI namespace so this cannot swallow a genuinely
			// unresolved `othermodule::Name`.
			return getConstantType(mConstantValues.at(name));
		}
		if (auto moduleIt = mModuleConstants.find(scope);
				moduleIt != mModuleConstants.end() && moduleIt->second.count(name)) {
			auto valueIt = mModuleConstantValues.find(qualifiedName);
			return valueIt != mModuleConstantValues.end() ? getConstantType(valueIt->second) : StackValueType::UNKNOWN;
		}
		return std::nullopt;
	}

	// `scope::name` as a constant or an enum variant: false when it is neither
	bool SemanticValidator::typeCheckScopedConstant(const std::string& scope, const std::string& name,
			std::vector<StackValueType>& typeStack, std::vector<std::string>& structTypeStack) {
		const std::optional<StackValueType> type = scopedConstantType(scope, name);
		if (!type) {
			return false;
		}
		typeStack.push_back(*type);
		structTypeStack.push_back("");
		return true;
	}

	// `Type::method`, the receiver on top of the stack and the arguments under it: false,
	// with nothing done, when the scope is no struct with that method
	bool SemanticValidator::typeCheckExplicitMethodCall(AstNodeScopedIdentifier* scoped, IAstNode* node, size_t i,
			std::vector<StackValueType>& typeStack, std::vector<std::string>& structTypeStack) {
		const std::string& typeName = scoped->scope();
		const std::string& methodName = scoped->name();
		auto methodsIt = mStructMethods.find(typeName);
		if (methodsIt == mStructMethods.end() || !methodsIt->second.count(methodName)) {
			return false;
		}
		const std::string qualifiedName = typeName + "::" + methodName;
		auto sigIt = mFunctionSignatures.find(qualifiedName);
		if (sigIt == mFunctionSignatures.end()) {
			return false;
		}
		const FunctionSignature& sig = sigIt->second;

		std::string receiverStructType;
		if (!typeStack.empty() && typeStack.back() == StackValueType::PTR && !structTypeStack.empty()) {
			receiverStructType = structTypeStack.back();
		}
		if (!receiverStructType.empty() && typeBaseName(receiverStructType) != typeName) {
			std::string errorMsg = "Type error: Explicit method call '" + qualifiedName +
								   "' expects receiver of type '" + typeName + "' but stack top is '" +
								   receiverStructType + "'";
			reportError(scoped, errorMsg.c_str());
		} else if (!receiverStructType.empty()) {
			checkReceiverTypeArgs(scoped, methodName, sig, receiverStructType);
		}

		checkFallibleCall(scoped, sig, true, methodName, node, i);

		const size_t additionalParams = sig.consumes.size() > 0 ? sig.consumes.size() - 1 : 0;
		if (typeStack.size() < 1 + additionalParams) {
			std::string errorMsg = "Type error in method call '" + methodName +
								   "': Stack underflow (requires receiver + " + std::to_string(additionalParams) +
								   " values)";
			reportError(scoped, errorMsg.c_str());
			return true;
		}

		// The stack holds [arg1 .. argN receiver] and the signature [receiver arg1 .. argN]
		std::vector<CastDirection> paramCasts(sig.consumes.size(), CastDirection::NONE);
		for (size_t j = 1; j < sig.consumes.size(); j++) {
			const size_t stackIdx = typeStack.size() - sig.consumes.size() + (j - 1);
			paramCasts[j - 1] = argumentCast(scoped, "method call", methodName, j, sig, j, typeStack[stackIdx]);
		}
		scoped->setParameterCasts(paramCasts);

		applyCallEffect(scoped, sig, methodTypeBindings(sig, receiverStructType), {}, typeStack, structTypeStack);

		scoped->setIsMethodCall(true);
		scoped->setMethodInputParamCount(additionalParams);
		scoped->setMethodReceiverPositionFromTop(0);
		return true;
	}

	// `module::method` on a struct of that module, the receiver under its arguments, as
	// `sb::append` on a StringBuilder: false, with nothing done, when no struct of the
	// module sits on the stack where a method of that name would want its receiver
	bool SemanticValidator::typeCheckModuleMethodCall(AstNodeScopedIdentifier* scoped, IAstNode* node, size_t i,
			std::vector<StackValueType>& typeStack, std::vector<std::string>& structTypeStack) {
		const std::string& moduleName = scoped->scope();
		const std::string& methodName = scoped->name();
		for (size_t searchDepth = 0; searchDepth < typeStack.size(); searchDepth++) {
			const size_t stackIdx = typeStack.size() - 1 - searchDepth;
			if (typeStack[stackIdx] != StackValueType::PTR || stackIdx >= structTypeStack.size() ||
					structTypeStack[stackIdx].empty()) {
				continue;
			}
			const std::string& receiverStructType = structTypeStack[stackIdx];

			const bool isModuleStruct = receiverStructType.rfind(moduleName + "::", 0) == 0 ||
										mStructMethods.count(moduleName + "::" + receiverStructType) ||
										mStructMethods.count(receiverStructType);
			if (!isModuleStruct) {
				continue;
			}

			std::string registeredStructType = findMethodStructType(receiverStructType, methodName);
			if (registeredStructType.empty() && receiverStructType.find("::") == std::string::npos &&
					!mDefinedStructs.count(typeBaseName(receiverStructType))) {
				registeredStructType = findMethodStructType(moduleName + "::" + receiverStructType, methodName);
			}
			if (registeredStructType.empty()) {
				continue;
			}
			auto sigIt = mFunctionSignatures.find(registeredStructType + "::" + methodName);
			if (sigIt == mFunctionSignatures.end()) {
				continue;
			}
			const FunctionSignature& sig = sigIt->second;

			// The receiver goes first, its arguments above it
			const size_t additionalParams = sig.consumes.size() > 0 ? sig.consumes.size() - 1 : 0;
			if (searchDepth != additionalParams) {
				continue;
			}

			// A private method is not what a call from outside the module means when a public function
			// has the name. When only another struct's method is public, the call is an error.
			if (moduleName != mCurrentPackage && !mStructMethods[registeredStructType][methodName]) {
				const auto& functions = mModuleFunctions[moduleName];
				if (const auto funcIt = functions.find(methodName); funcIt != functions.end() && funcIt->second) {
					continue;
				}
				if (mModuleMethods[moduleName][methodName]) {
					reportPrivateFunction(scoped, moduleName, methodName);
				}
			}

			checkFallibleCall(scoped, sig, true, methodName, node, i);

			std::vector<CastDirection> paramCasts(sig.consumes.size(), CastDirection::NONE);
			for (size_t j = 1; j < sig.consumes.size(); j++) {
				paramCasts[j] = argumentCast(scoped, "method call", methodName, j, sig, j, typeStack[stackIdx + j]);
			}
			scoped->setParameterCasts(paramCasts);

			// Copied, since applying the call pops the slot it names
			const std::string receiver = receiverStructType;
			checkReceiverTypeArgs(scoped, methodName, sig, receiver);
			applyCallEffect(scoped, sig, methodTypeBindings(sig, receiver),
					topStructTypes(structTypeStack, sig.consumes.size()), typeStack, structTypeStack);

			scoped->setIsMethodCall(true);
			scoped->setReceiverType(registeredStructType);
			scoped->setMethodInputParamCount(additionalParams);
			scoped->setMethodReceiverPositionFromTop(additionalParams);
			return true;
		}
		return false;
	}

	// typeCheckInstruction and typeCheckInstructionInternal are in semantic_validator_instructions.cc

} // namespace Qd
