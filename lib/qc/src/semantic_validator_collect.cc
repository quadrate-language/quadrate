#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <quadrate/qc/ast.h>
#include <quadrate/qc/ast_node.h>
#include <quadrate/qc/ast_node_anonymous_function.h>
#include <quadrate/qc/ast_node_conditional_break.h>
#include <quadrate/qc/ast_node_constant.h>
#include <quadrate/qc/ast_node_defer.h>
#include <quadrate/qc/ast_node_enum.h>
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
#include <quadrate/qc/ast_node_parameter.h>
#include <quadrate/qc/ast_node_scoped.h>
#include <quadrate/qc/ast_node_struct.h>
#include <quadrate/qc/ast_node_switch.h>
#include <quadrate/qc/ast_node_test.h>
#include <quadrate/qc/ast_node_type_alias.h>
#include <quadrate/qc/ast_node_use.h>
#include <quadrate/qc/instructions.h>
#include <quadrate/qc/module_resolver.h>
#include <quadrate/qc/numeric_literal.h>
#include <quadrate/qc/semantic_validator.h>
#include <quadrate/qc/string_literal.h>
#include <unordered_set>

namespace Qd {

#include "semantic_validator_internal.h"

	// Check if a type string is a known struct name (local or imported)
	// Supports both unqualified names (Response) and qualified names (http::Response)

	bool SemanticValidator::checkDeclName(const IAstNode* node, const std::string& name, const std::string& usedAs) {
		if (!isReservedKeyword(name)) {
			return true;
		}
		reportError(node, ("'" + name + "' is a reserved keyword and cannot be used as " + usedAs).c_str());
		return false;
	}

	// A method is dispatched on its receiver before the builtin is tried, so one named `drop`
	// would change what `drop` does to a caller's struct. It may take a builtin's name only where
	// the builtin means nothing on a struct, as `len` does not.
	bool SemanticValidator::checkMethodNotBuiltinName(const AstNodeFunctionDeclaration* func) {
		const std::string& name = func->name();
		if (!isBuiltInInstruction(name.c_str())) {
			return true;
		}
		const std::string& structType = func->receiverType();
		const std::string start = "'" + name + "' is a builtin, and a method of '" + structType + "' ";
		const MethodNameBuiltin* builtin = findMethodNameBuiltin(name);
		if (builtin == nullptr) {
			reportError(func, (start + "cannot take its name: '" + name + "' on a '" + structType +
									  "' would run the method instead of the builtin")
									  .c_str());
			return false;
		}
		const size_t inputs = func->inputParameters().size();
		if (inputs < builtin->operands && static_cast<int>(inputs) != builtin->anyTypeAt) {
			return true;
		}
		reportError(func, (start + "with " + std::to_string(inputs) + (inputs == 1 ? " input" : " inputs") +
								  " cannot take its name: its receiver would be where a struct may stand when the "
								  "builtin runs, so '" +
								  name + "' would run the method instead of the builtin")
								  .c_str());
		return false;
	}

	// `_` is the default label of a `switch` and, as a word, an error, so a declaration by that name
	// could not be used. `-> _` and `for _` stay: they say the value is not wanted.
	bool SemanticValidator::checkNotPlaceholderName(
			const IAstNode* node, const std::string& name, const std::string& usedAs) {
		if (name != "_") {
			return true;
		}
		reportError(node, ("'_' is the default label of a 'switch' and cannot be used as " + usedAs).c_str());
		return false;
	}

	void SemanticValidator::checkParameterNames(const AstNodeFunctionDeclaration* func) {
		for (const auto* params : {&func->inputParameters(), &func->outputParameters()}) {
			for (const auto& paramNode : *params) {
				const auto* param = static_cast<const AstNodeParameter*>(paramNode.get());
				if (param->hasName()) {
					checkDeclName(param, param->name(), "a parameter name");
				}
			}
		}
	}

	// A reserved word names nothing. The bare name of such a function, constant, struct, enum or var
	// would always run the builtin. A module's function, constant, struct or enum is used qualified,
	// `mem::free`, so it may share a builtin's name. A module's var is read by its bare name, and a
	// method is called by its own wherever it is. A type alias is checkTypeAliases's.
	bool SemanticValidator::checkUsableName(const IAstNode* node) {
		if (node->type() == IAstNode::Type::FUNCTION_DECLARATION) {
			const auto* func = static_cast<const AstNodeFunctionDeclaration*>(node);
			if (func->hasReceiver()) {
				return checkDeclName(func, func->name(), "a function name") &&
					   checkNotPlaceholderName(func, func->name(), "a method name") && checkMethodNotBuiltinName(func);
			}
		}
		std::string name;
		const char* usedAs = nullptr;
		const char* why = nullptr;
		if (node->type() == IAstNode::Type::FUNCTION_DECLARATION) {
			name = static_cast<const AstNodeFunctionDeclaration*>(node)->name();
			usedAs = "a function name";
			why = "a function cannot take its name: a call to it would run the builtin";
		} else if (node->type() == IAstNode::Type::CONSTANT_DECLARATION) {
			name = static_cast<const AstNodeConstant*>(node)->name();
			usedAs = "a constant name";
			why = "a constant cannot take its name: a read of it would run the builtin";
		} else if (node->type() == IAstNode::Type::GLOBAL_VAR_DECLARATION) {
			name = static_cast<const AstNodeGlobalVar*>(node)->name();
			usedAs = "a var name";
			why = "a var cannot take its name: a read of it would run the builtin";
		} else if (node->type() == IAstNode::Type::STRUCT_DECLARATION) {
			name = static_cast<const AstNodeStructDeclaration*>(node)->name();
			usedAs = "a struct name";
			why = "a struct cannot take its name: constructing one would run the builtin";
		} else if (node->type() == IAstNode::Type::ENUM_DECLARATION) {
			name = static_cast<const AstNodeEnumDeclaration*>(node)->name();
			usedAs = "an enum name";
			why = "an enum cannot take its name: a read of a variant would run the builtin";
		} else {
			return true;
		}
		if (!checkDeclName(node, name, usedAs) || !checkNotPlaceholderName(node, name, usedAs)) {
			return false;
		}
		if (mIsModuleFile && node->type() != IAstNode::Type::GLOBAL_VAR_DECLARATION) {
			return true;
		}
		if (!isBuiltInInstruction(name.c_str())) {
			return true;
		}
		reportError(node, ("'" + name + "' is a builtin, and " + why).c_str());
		return false;
	}

	void SemanticValidator::collectDefinitions(IAstNode* node) {
		if (!node) {
			return;
		}

		bool walkChildren = true;
		switch (node->type()) {
		case IAstNode::Type::FUNCTION_DECLARATION:
			walkChildren = collectFunctionDefinition(static_cast<AstNodeFunctionDeclaration*>(node));
			break;
		case IAstNode::Type::CONSTANT_DECLARATION:
			walkChildren = collectConstantDefinition(static_cast<AstNodeConstant*>(node));
			break;
		case IAstNode::Type::GLOBAL_VAR_DECLARATION:
			walkChildren = collectGlobalVarDefinition(static_cast<AstNodeGlobalVar*>(node));
			break;
		case IAstNode::Type::ENUM_DECLARATION:
			walkChildren = collectEnumDefinition(static_cast<AstNodeEnumDeclaration*>(node));
			break;
		case IAstNode::Type::STRUCT_DECLARATION:
			walkChildren = collectStructDefinition(static_cast<AstNodeStructDeclaration*>(node));
			break;
		case IAstNode::Type::TEST_DECLARATION:
			walkChildren = collectTestDefinition(static_cast<AstNodeTest*>(node));
			break;
		case IAstNode::Type::USE_STATEMENT:
			collectUseStatement(static_cast<AstNodeUse*>(node));
			break;
		case IAstNode::Type::IMPORT_STATEMENT:
			collectImportStatement(static_cast<AstNodeImport*>(node));
			break;
		default:
			break;
		}
		if (!walkChildren) {
			return;
		}

		// Recursively process children
		for (auto* child : node->children()) {
			collectDefinitions(child);
		}
	}

	// A function declaration goes into the symbol table
	bool SemanticValidator::collectFunctionDefinition(AstNodeFunctionDeclaration* func) {
		if (!checkUsableName(func)) {
			return false;
		}

		checkParameterNames(func);

		// Whether an input is bound to a local is carried by `def`, rather than `fn`, not by
		// whether someone wrote a name. With it every input must be named, since each is
		// bound; without it the values stay on the stack and the names are documentation,
		// so naming some and not others is merely partial documentation and is allowed. A
		// receiver is bound either way.
		if (!func->isStack()) {
			if (func->inputParameters().empty()) {
				std::string errorMsg =
						"'def " + func->name() + "' has no inputs to bind; write 'fn " + func->name() + "'";
				reportError(func, errorMsg.c_str());
			}
			for (const auto& paramNode : func->inputParameters()) {
				AstNodeParameter* param = static_cast<AstNodeParameter*>(paramNode.get());
				if (!param->hasName()) {
					std::string errorMsg = "Unnamed input parameter '" + param->typeString() + "' in 'def " +
										   func->name() +
										   "', which binds every input: name it ('value:" + param->typeString() +
										   "'), or write 'fn " + func->name() +
										   "' to leave the arguments "
										   "on the stack for the body to work on";
					reportError(param, errorMsg.c_str());
				}
			}
		}

		// Handle struct methods (functions with receiver)
		if (func->hasReceiver()) {
			std::string structType = func->receiverType();
			std::string methodName = func->name();

			// Check that the receiver struct type exists
			if (mDefinedStructs.find(structType) == mDefinedStructs.end()) {
				if (reportNonStructAlias(func, structType)) {
					return false;
				}
				std::string errorMsg = "Method receiver type '" + structType + "' is not a defined struct";
				reportError(func, errorMsg.c_str());
				return false;
			}

			// Check for duplicate method
			if (mStructMethods.count(structType) && mStructMethods[structType].count(methodName)) {
				std::string errorMsg =
						"Duplicate method definition: '" + methodName + "' for struct '" + structType + "'";
				reportError(func, errorMsg.c_str());
				return false;
			}

			// Register the method
			mStructMethods[structType][methodName] = func->isPublic();
			mStructMethodDecls[structType][methodName] = func;

			// Also register with mangled name for code generation lookup
			std::string mangledName = structType + "::" + methodName;
			mDefinedFunctions.insert(mangledName);
			return false;
		}

		// Check for duplicate function name
		if (mDefinedFunctions.find(func->name()) != mDefinedFunctions.end()) {
			std::string errorMsg = "Duplicate function definition: '" + func->name() + "'";
			reportError(func, errorMsg.c_str());
			return false;
		}

		// Check for conflict with struct name
		if (mDefinedStructs.find(func->name()) != mDefinedStructs.end()) {
			std::string errorMsg = "Function '" + func->name() + "' conflicts with struct name";
			reportError(func, errorMsg.c_str());
			return false;
		}

		// Check for conflict with constant name
		if (mDefinedConstants.find(func->name()) != mDefinedConstants.end()) {
			std::string errorMsg = "Function '" + func->name() + "' conflicts with constant name";
			reportError(func, errorMsg.c_str());
			return false;
		}

		if (conflictsWithGlobalVar(func, func->name(), "Function")) {
			return false;
		}

		mDefinedFunctions.insert(func->name());
		return true;
	}

	// A constant declaration goes into the symbol table
	bool SemanticValidator::collectConstantDefinition(AstNodeConstant* constant) {
		if (!checkUsableName(constant)) {
			return false;
		}

		// Check for duplicate constant name
		// Skip this check if the constant was pre-collected from main file (for sibling namespace support),
		// or if the name so far only came from a merged file import - this file declaring it too is a
		// shadow, not a redefinition. The name is dropped from that set here so a second declaration
		// in this file still reports.
		// The files of a module are equal, and none shadows another's.
		const bool isPreCollected = mPreCollectedConstants.erase(constant->name()) > 0;
		const auto merged = mMergedDeclarations.find(constant->name());
		const bool inModuleSibling = mNamespaceIsModule && merged != mMergedDeclarations.end() &&
									 merged->second.kind == IAstNode::Type::CONSTANT_DECLARATION &&
									 merged->second.file != canonicalFile(mFilename);
		if (inModuleSibling) {
			reportError(constant, ("Duplicate constant definition: '" + constant->name() + "'").c_str());
			return false;
		}
		if (mMergedImportedConstants.erase(constant->name()) == 0 &&
				mDefinedConstants.find(constant->name()) != mDefinedConstants.end() && !isPreCollected) {
			std::string errorMsg = "Duplicate constant definition: '" + constant->name() + "'";
			reportError(constant, errorMsg.c_str());
			return false;
		}

		// Check for conflict with struct name
		if (mDefinedStructs.find(constant->name()) != mDefinedStructs.end()) {
			std::string errorMsg = "Constant '" + constant->name() + "' conflicts with struct name";
			reportError(constant, errorMsg.c_str());
			return false;
		}

		// Check for conflict with function name
		if (mDefinedFunctions.find(constant->name()) != mDefinedFunctions.end()) {
			std::string errorMsg = "Constant '" + constant->name() + "' conflicts with function name";
			reportError(constant, errorMsg.c_str());
			return false;
		}

		if (conflictsWithGlobalVar(constant, constant->name(), "Constant")) {
			return false;
		}

		// A const is stored as written and every tier re-reads that text, so a literal
		// that will not read has to be caught here: downstream it turns into a silent
		// zero (or, before this check existed, an "Invalid integer constant" from the
		// code generator with no line number on it).
		const std::string literalProblem = numericLiteralProblem(constant->value());
		if (!literalProblem.empty()) {
			reportError(constant, literalProblem.c_str());
		}

		mDefinedConstants.insert(constant->name());
		mConstantValues[constant->name()] = constant->value();
		return true;
	}

	// The other way round, a `var` after what it shares its name with, is collectGlobalVarDefinition's
	bool SemanticValidator::conflictsWithGlobalVar(const IAstNode* node, const std::string& name, const char* kind) {
		if (!mDefinedGlobalVars.count(name)) {
			return false;
		}
		reportError(node, (std::string(kind) + " '" + name + "' conflicts with a var's name").c_str());
		return true;
	}

	std::string SemanticValidator::canonicalFile(const char* file) {
		const std::string written = file ? file : "";
		std::error_code ec;
		const auto canonical = std::filesystem::weakly_canonical(written, ec);
		return ec ? written : canonical.string();
	}

	// Records where a `var` is declared; false, reported, when another one has its name. A file can be
	// loaded twice, by a `use` and as a sibling, and the second copy of a declaration is no duplicate.
	bool SemanticValidator::noteGlobalVar(const AstNodeGlobalVar* varNode) {
		const std::string file = canonicalFile(mFilename);
		const auto [first, isNew] = mGlobalVarDeclarations.try_emplace(varNode->name(), file, varNode->parent());
		if (isNew || (first->second.first == file && first->second.second != varNode->parent())) {
			return true;
		}
		reportError(varNode, ("Duplicate var definition: '" + varNode->name() + "'").c_str());
		return false;
	}

	bool SemanticValidator::isMergedStruct(const std::string& name) const {
		const auto merged = mMergedDeclarations.find(name);
		return merged != mMergedDeclarations.end() && merged->second.kind == IAstNode::Type::STRUCT_DECLARATION &&
			   merged->second.file != canonicalFile(mFilename);
	}

	// The collect functions compare the program's own declarations with every other. This compares
	// those of the merged files with each other, by the same rules.
	void SemanticValidator::noteMergedDeclarations(const IAstNode* root) {
		const std::string file = canonicalFile(mFilename);
		for (size_t i = 0; i < root->childCount(); i++) {
			const IAstNode* child = root->child(i);
			if (!child) {
				continue;
			}
			const IAstNode::Type kind = child->type();
			std::string name;
			std::string key;
			std::string label;
			if (kind == IAstNode::Type::FUNCTION_DECLARATION) {
				const auto* func = static_cast<const AstNodeFunctionDeclaration*>(child);
				name = func->name();
				key = func->hasReceiver() ? func->receiverType() + "::" + name : name;
				label = "function";
			} else if (kind == IAstNode::Type::CONSTANT_DECLARATION) {
				key = name = static_cast<const AstNodeConstant*>(child)->name();
				label = "constant";
			} else if (kind == IAstNode::Type::STRUCT_DECLARATION) {
				key = name = static_cast<const AstNodeStructDeclaration*>(child)->name();
				label = "struct";
			} else if (kind == IAstNode::Type::GLOBAL_VAR_DECLARATION) {
				key = name = static_cast<const AstNodeGlobalVar*>(child)->name();
				label = "var";
			} else if (kind == IAstNode::Type::ENUM_DECLARATION) {
				name = static_cast<const AstNodeEnumDeclaration*>(child)->name();
				key = "enum " + name; // read as `E::A`, so it shares its name with none but enums
				label = "enum";
			} else {
				continue;
			}

			const auto [first, isNew] =
					mMergedDeclarations.try_emplace(key, MergedDeclaration{kind, label, file, root});
			// A file can be loaded twice, by a `use` and as a sibling: its copy declares nothing new
			if (isNew || (first->second.file == file && first->second.root != root)) {
				continue;
			}
			const std::string quoted = "'" + name + "'";
			if (first->second.kind != kind) {
				label[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(label[0])));
				reportError(child, (label + " " + quoted + " conflicts with " + first->second.label + " name").c_str());
			} else if (kind == IAstNode::Type::GLOBAL_VAR_DECLARATION) {
				continue; // noteGlobalVar, which knows the program's own too
			} else if (kind == IAstNode::Type::CONSTANT_DECLARATION && mIsModuleFile && !mNamespaceIsModule &&
					   first->second.root != root) {
				continue; // one may be the program's, which may shadow another file's
			} else if (key.find("::") != std::string::npos) {
				const auto* func = static_cast<const AstNodeFunctionDeclaration*>(child);
				reportError(
						child, ("Duplicate method definition: " + quoted + " for struct '" + func->receiverType() + "'")
									   .c_str());
			} else {
				reportError(child, ("Duplicate " + label + " definition: " + quoted).c_str());
			}
		}
	}

	// Module-level mutable `var`. Collected here so identifier resolution
	// can accept both reads (`counter`) and writes (`-> counter`) without
	// reporting "Undefined identifier".
	bool SemanticValidator::collectGlobalVarDefinition(AstNodeGlobalVar* varNode) {
		if (!checkUsableName(varNode)) {
			return false;
		}
		if (!noteGlobalVar(varNode)) {
			return false;
		}
		// Another copy of this file is loaded already
		if (mDefinedGlobalVars.count(varNode->name())) {
			return false;
		}
		if (mDefinedConstants.count(varNode->name()) || mDefinedFunctions.count(varNode->name()) ||
				mDefinedStructs.count(varNode->name())) {
			std::string errorMsg = "'" + varNode->name() + "' conflicts with an existing declaration";
			reportError(varNode, errorMsg.c_str());
			return false;
		}
		const std::string& typeName = varNode->typeName();
		const std::string sizedGlobal = sizedIntTypeThroughAliases(typeName);
		if (!sizedGlobal.empty()) {
			reportError(varNode, sizedTypeMisuseMessage(typeName, sizedGlobal, "a module global").c_str());
			return false;
		}
		if (!isValidTypeName(typeName)) {
			std::string errorMsg = "Unknown type '" + typeName + "' for var";
			reportError(varNode, errorMsg.c_str());
			return false;
		}
		const std::string initializerProblem = numericLiteralProblem(varNode->value());
		if (!initializerProblem.empty()) {
			reportError(varNode, initializerProblem.c_str());
		}
		mDefinedGlobalVars.insert(varNode->name());
		mGlobalVarTypes[varNode->name()] = typeName;
		return true;
	}

	// An enum declaration registers its variants as scoped constants
	bool SemanticValidator::collectEnumDefinition(AstNodeEnumDeclaration* enumDecl) {
		if (!checkUsableName(enumDecl)) {
			return false;
		}

		if (mDefinedEnums.find(enumDecl->name()) != mDefinedEnums.end()) {
			std::string errorMsg = "Duplicate enum definition: '" + enumDecl->name() + "'";
			reportError(enumDecl, errorMsg.c_str());
			return false;
		}

		mDefinedEnums.insert(enumDecl->name());
		std::vector<std::string>& variantNames = mEnumVariants[enumDecl->name()];
		variantNames.clear();
		for (const auto& variant : enumDecl->variants()) {
			std::string scopedName = enumDecl->name() + "::" + variant.name;
			mConstantValues[scopedName] = std::to_string(variant.value);
			variantNames.push_back(variant.name);
		}
		return true;
	}

	// A struct declaration goes into the symbol table along with its field types
	bool SemanticValidator::collectStructDefinition(AstNodeStructDeclaration* structDecl) {
		if (!checkUsableName(structDecl)) {
			return false;
		}

		// Check for duplicate struct name
		// Skip this check if the struct was pre-collected from main file (for sibling namespace support),
		// once: a second declaration in this file still reports, and so does one of a merged file
		const bool isPreCollected = mPreCollectedStructs.erase(structDecl->name()) > 0;
		if ((!isPreCollected || isMergedStruct(structDecl->name())) &&
				mDefinedStructs.find(structDecl->name()) != mDefinedStructs.end()) {
			std::string errorMsg = "Duplicate struct definition: '" + structDecl->name() + "'";
			reportError(structDecl, errorMsg.c_str());
			return false;
		}

		// Check for conflict with function name
		if (mDefinedFunctions.find(structDecl->name()) != mDefinedFunctions.end()) {
			std::string errorMsg = "Struct '" + structDecl->name() + "' conflicts with function name";
			reportError(structDecl, errorMsg.c_str());
			return false;
		}

		// Check for conflict with constant name
		if (mDefinedConstants.find(structDecl->name()) != mDefinedConstants.end()) {
			std::string errorMsg = "Struct '" + structDecl->name() + "' conflicts with constant name";
			reportError(structDecl, errorMsg.c_str());
			return false;
		}

		if (conflictsWithGlobalVar(structDecl, structDecl->name(), "Struct")) {
			return false;
		}

		mDefinedStructs.insert(structDecl->name());
		mStructDeclarations[structDecl->name()] = structDecl;

		return collectStructFields(structDecl, {structDecl->name()}, "");
	}

	// A test declaration goes into the symbol table
	bool SemanticValidator::collectTestDefinition(AstNodeTest* test) {
		if (!checkDeclName(test, test->name(), "a test name")) {
			return false;
		}

		// Check for duplicate test name
		if (mDefinedTests.find(test->name()) != mDefinedTests.end()) {
			std::string errorMsg = "Duplicate test definition: '" + test->name() + "'";
			reportError(test, errorMsg.c_str());
			return false;
		}

		mDefinedTests.insert(test->name());
		return true;
	}

	// A use statement adds the module to the imported modules and loads its definitions
	void SemanticValidator::collectUseStatement(AstNodeUse* use) {
		std::string moduleName = use->module();

		// Freestanding mode: only `bits`, `limits`, and the safe
		// subset of `mem` (alloc/realloc/free are excluded at link
		// time when libmem-freestanding.a is used) are usable.
		// Everything else allocates or calls libc. User .qd file
		// imports (containing `/` or `.qd`) are allowed since the
		// user controls what those files contain.
		if (mFreestandingMode) {
			bool isUserImport = moduleName.find('/') != std::string::npos ||
								(moduleName.size() > 3 && moduleName.substr(moduleName.size() - 3) == ".qd");
			if (!isUserImport && moduleName != "bits" && moduleName != "limits" && moduleName != "mem" &&
					moduleName != "sys") {
				std::string err = "module '" + moduleName +
								  "' is not available in --freestanding mode "
								  "(allocates or depends on libc)";
				reportError(use, err.c_str());
			}
		}

		mImportedModules.insert(moduleName);

		// For file imports, also register the derived namespace.
		// This allows "use "calculator.qd"" to work with "calculator::function".
		// A module file being validated on its own needs this too: `use "../ffi/sdl.qd"`
		// is what puts `sdl::` in scope, and the main-file pass already registers exactly
		// these two names for the same file (see the scopedImports block in pass 3c).
		// Leaving it out here made every qualified call in a module that imports an FFI
		// wrapper by path fail with "Module 'sdl' not imported" in that pass alone.
		std::string packageName = getPackageFromModuleName(moduleName);
		if (packageName != moduleName) {
			mImportedModules.insert(packageName);
		}

		// Only report errors for missing modules if this is the main entry point (not a module file)
		loadModuleDefinitions(moduleName, mCurrentPackage, !mIsModuleFile);
	}

	// An import statement registers the library functions it declares
	void SemanticValidator::collectImportStatement(AstNodeImport* import) {
		mImportedLibraries[import->namespaceName()] = import->library();
		// Register all imported functions as namespace::function
		for (const auto& func : import->functions()) {
			std::string qualifiedName = import->namespaceName() + "::" + func->name;
			mImportedLibraryFunctions.insert(qualifiedName);
			mImportedFunctionNames.try_emplace(func->name, qualifiedName);

			// Also register function signature for type checking
			FunctionSignature sig;

			for (const auto& param : func->inputParameters) {
				addSignatureInput(sig, param->typeString(), "");
			}
			for (const auto& param : func->outputParameters) {
				addSignatureOutput(sig, param->typeString(), "");
			}

			sig.throws = func->throws;
			mFunctionSignatures[qualifiedName] = sig;
		}
	}

	void SemanticValidator::markBodyWithRemovedBuiltin(const IAstNode* node) {
		// Walk out to the enclosing function or test. Everything from the removed
		// name onwards is simulated against a stack that is missing its effect, so
		// the whole body's stack reasoning is unusable, not just the one line.
		for (const IAstNode* n = node; n != nullptr; n = n->parent()) {
			if (n->type() == IAstNode::Type::FUNCTION_DECLARATION || n->type() == IAstNode::Type::TEST_DECLARATION) {
				mBodiesWithRemovedBuiltins.insert(n);
				return;
			}
		}
	}

	void SemanticValidator::validateReferences(IAstNode* node) {
		std::unordered_set<std::string> localVariables;
		std::unordered_set<std::string> iteratorNames;
		validateReferencesInternal(node, localVariables, iteratorNames);
	}

	// A lambda's named parameters, which are its own and never a capture of the same name.
	// Taken for one, the body read the outer variable in place of its argument.
	static std::unordered_set<std::string> lambdaParameterNames(AstNodeAnonymousFunction* anonFunc) {
		std::unordered_set<std::string> names;
		for (const auto& paramNode : anonFunc->inputParameters()) {
			const auto* param = static_cast<const AstNodeParameter*>(paramNode.get());
			if (param->hasName()) {
				names.insert(param->name());
			}
		}
		return names;
	}

	// The statements that open a scope of their own: `for`, `loop`, `switch`, and an `if`'s
	// branches and a block. Each body is visited with a copy of the enclosing locals, so a name
	// bound inside does not leak out, and a `for` adds its iterator. With loopMarkers, a `loop`
	// or `switch` also adds a placeholder iterator, which is how `break` and the like tell
	// whether they sit in a loop. Returns false, having visited nothing, for any other node.
	// visit(child, locals, iterators) walks one child in the scope it is given.
	template <typename Visit>
	static bool walkScoped(IAstNode* node, const std::unordered_set<std::string>& locals,
			std::unordered_set<std::string>& iterators, bool loopMarkers, Visit&& visit) {
		switch (node->type()) {
		case IAstNode::Type::FOR_STATEMENT: {
			std::unordered_set<std::string> childIterators = iterators;
			childIterators.erase("__defer__");
			childIterators.insert(static_cast<AstNodeForStatement*>(node)->iteratorName());
			std::unordered_set<std::string> forLocals = locals;
			for (auto* child : node->children()) {
				visit(child, forLocals, childIterators);
			}
			return true;
		}
		case IAstNode::Type::LOOP_STATEMENT:
		case IAstNode::Type::SWITCH_STATEMENT: {
			std::unordered_set<std::string> loopLocals = locals;
			if (!loopMarkers) {
				for (auto* child : node->children()) {
					visit(child, loopLocals, iterators);
				}
				return true;
			}
			// The two are told apart because `while` and `until` need a loop, not just a switch
			std::unordered_set<std::string> childIterators = iterators;
			if (node->type() == IAstNode::Type::LOOP_STATEMENT) {
				childIterators.erase("__defer__");
				childIterators.insert("__loop__");
			} else {
				childIterators.insert("__switch__");
			}
			for (auto* child : node->children()) {
				visit(child, loopLocals, childIterators);
			}
			return true;
		}
		case IAstNode::Type::IF_STATEMENT: {
			AstNodeIfStatement* ifStmt = static_cast<AstNodeIfStatement*>(node);
			if (ifStmt->thenBody()) {
				std::unordered_set<std::string> thenLocals = locals;
				visit(ifStmt->thenBody(), thenLocals, iterators);
			}
			if (ifStmt->elseBody()) {
				std::unordered_set<std::string> elseLocals = locals;
				visit(ifStmt->elseBody(), elseLocals, iterators);
			}
			return true;
		}
		case IAstNode::Type::BLOCK: {
			std::unordered_set<std::string> blockLocals = locals;
			for (auto* child : node->children()) {
				visit(child, blockLocals, iterators);
			}
			return true;
		}
		default:
			return false;
		}
	}

	void SemanticValidator::validateReferencesInternal(IAstNode* node, std::unordered_set<std::string>& localVariables,
			std::unordered_set<std::string>& iteratorNames) {
		if (!node) {
			return;
		}

		switch (node->type()) {
		case IAstNode::Type::ENUM_DECLARATION:
			checkEnum(static_cast<AstNodeEnumDeclaration*>(node));
			return;
		case IAstNode::Type::LOCAL:
			// Insert all names (supports multiple assignment: -> a b c)
			for (const std::string& name : static_cast<AstNodeLocal*>(node)->names()) {
				checkDeclName(node, name, "a variable name");
				// A store into a global declares no local, which a lambda would then capture
				if (!mDefinedGlobalVars.count(name)) {
					localVariables.insert(name);
				}
			}
			return;
		case IAstNode::Type::FOR_STATEMENT: {
			const auto* loop = static_cast<const AstNodeForStatement*>(node);
			AstNodeIdentifier position(loop->iteratorName());
			position.setPosition(loop->iteratorLine(), loop->iteratorColumn());
			checkDeclName(&position, loop->iteratorName(), "an iterator name");
			break; // Its body is walked below
		}
		case IAstNode::Type::BREAK_STATEMENT:
		case IAstNode::Type::CONTINUE_STATEMENT:
		case IAstNode::Type::CONDITIONAL_BREAK:
			checkLoopControlRef(node, iteratorNames);
			return;
		case IAstNode::Type::DEFER_STATEMENT: {
			// Marks the loops around it as out of reach of a `break`, until a loop inside it
			std::unordered_set<std::string> deferIterators = iteratorNames;
			deferIterators.insert("__defer__");
			for (auto* child : node->children()) {
				validateReferencesInternal(child, localVariables, deferIterators);
			}
			return;
		}
		case IAstNode::Type::STRUCT_DECLARATION:
			checkStructFieldTypes(static_cast<AstNodeStructDeclaration*>(node));
			// The defaults name what the declaration can see, never a local of a function that
			// constructs the struct
			for (const auto& field : static_cast<AstNodeStructDeclaration*>(node)->fields()) {
				for (const auto& value : field->defaultValue()) {
					std::unordered_set<std::string> locals;
					std::unordered_set<std::string> iterators;
					validateReferencesInternal(value.get(), locals, iterators);
				}
			}
			return;
		case IAstNode::Type::SWITCH_STATEMENT:
			// Its body is walked as a scope below
			checkSwitchCases(static_cast<AstNodeSwitchStatement*>(node));
			break;
		case IAstNode::Type::IDENTIFIER:
			if (checkIdentifierRef(static_cast<AstNodeIdentifier*>(node), localVariables, iteratorNames)) {
				return;
			}
			break;
		case IAstNode::Type::FUNCTION_POINTER_REFERENCE:
			checkFunctionPointerRef(static_cast<AstNodeFunctionPointerReference*>(node));
			break;
		case IAstNode::Type::STRUCT_CONSTRUCTION:
			if (checkStructConstructionRef(
						static_cast<AstNodeStructConstruction*>(node), localVariables, iteratorNames)) {
				return;
			}
			break;
		case IAstNode::Type::SCOPED_IDENTIFIER:
			checkScopedRef(static_cast<AstNodeScopedIdentifier*>(node));
			break;
		case IAstNode::Type::FUNCTION_DECLARATION:
			validateFunctionRefs(static_cast<AstNodeFunctionDeclaration*>(node), localVariables);
			return;
		case IAstNode::Type::ANONYMOUS_FUNCTION:
			validateAnonymousFunctionRefs(static_cast<AstNodeAnonymousFunction*>(node), localVariables, iteratorNames);
			return;
		default:
			break;
		}

		auto visit = [this](IAstNode* child, std::unordered_set<std::string>& locals,
							 std::unordered_set<std::string>& iterators) {
			validateReferencesInternal(child, locals, iterators);
		};
		if (walkScoped(node, localVariables, iteratorNames, true, visit)) {
			return;
		}

		// Recursively process children
		for (auto* child : node->children()) {
			validateReferencesInternal(child, localVariables, iteratorNames);
		}
	}

	// `break`, `continue`, `while` and `until` act on the innermost loop. A `switch` is not one
	// -- a `break` in it leaves the loop around it -- so a switch with no loop around it is not
	// enough. Accepting it there compiled to nothing: the jump had no loop to go to. Nor can a
	// `defer` leave the loop around it: it runs when the iteration is already over.
	void SemanticValidator::checkLoopControlRef(IAstNode* node, const std::unordered_set<std::string>& iteratorNames) {
		bool inLoop = false;
		for (const auto& name : iteratorNames) {
			inLoop = inLoop || (name != "__switch__" && name != "__defer__");
		}
		const bool inDefer = iteratorNames.count("__defer__") > 0;
		if (inLoop && !inDefer) {
			return;
		}
		std::string keyword = node->type() == IAstNode::Type::BREAK_STATEMENT ? "break"
							  : node->type() == IAstNode::Type::CONTINUE_STATEMENT
									  ? "continue"
									  : static_cast<AstNodeConditionalBreak*>(node)->keyword();
		if (inLoop) {
			reportErrorWithHint(node, ("'" + keyword + "' in a 'defer' cannot act on the loop around it").c_str(),
					"a 'defer' runs when the iteration is already over; to skip the rest of it, use an 'if'");
			return;
		}
		const char* example = node->type() == IAstNode::Type::BREAK_STATEMENT	   ? "loop { done if { break } }"
							  : node->type() == IAstNode::Type::CONTINUE_STATEMENT ? "loop { skip if { continue } }"
							  : node->type() == IAstNode::Type::CONDITIONAL_BREAK &&
											  static_cast<AstNodeConditionalBreak*>(node)->breakWhen()
									  ? "loop { done until }"
									  : "loop { i n < while }";
		reportErrorWithHint(node, ("'" + keyword + "' not within a loop").c_str(),
				("'" + keyword + "' acts on the innermost 'loop' or 'for'; a 'switch' is not a loop, e.g. '" + example +
						"'")
						.c_str());
	}

	// Struct field types have to name valid types
	void SemanticValidator::checkStructFieldTypes(AstNodeStructDeclaration* structDecl) {
		// The struct's own type parameters are types wherever they stand in a field's:
		// `[]T`, `Box<T>`
		const std::vector<std::string> enclosingTypeParams = std::move(mCurrentTypeParams);
		mCurrentTypeParams = structDecl->typeParams();

		for (auto* child : structDecl->children()) {
			if (child && child->type() == IAstNode::Type::STRUCT_FIELD) {
				AstNodeStructField* field = static_cast<AstNodeStructField*>(child);
				const std::string& typeName = field->typeName();

				// Skip validation for generic type parameters (e.g., T in struct Box<T>)
				if (std::find(mCurrentTypeParams.begin(), mCurrentTypeParams.end(), typeName) !=
						mCurrentTypeParams.end()) {
					continue;
				}

				// Check for qualified type names (e.g., vec2::Vec2). The brackets come off
				// first: `[]vec2::Vec2` names the same type `vec2::Vec2` does, and looking
				// for the "::" before peeling them read the module name as "[]vec2" and told
				// the author to `use []vec2`.
				std::string namedType = withoutNullable(typeName);
				while (isArrayTypeName(namedType)) {
					namedType.erase(0, 2);
				}
				// A function type is no name to look up, whatever its inputs and outputs name
				if (namedType.compare(0, 3, "fn(") == 0) {
					continue;
				}
				// A generic is looked up without its arguments, which are types of their own
				const bool hasTypeArgs = namedType.find('<') != std::string::npos;
				const std::string fullType = namedType;
				namedType = typeBaseName(namedType);
				if (hasTypeArgs && isStructTypeName(namedType)) {
					const size_t scopeEnd = namedType.find("::");
					if (scopeEnd == std::string::npos || field->typeFromAlias() ||
							mImportedModules.count(namedType.substr(0, scopeEnd))) {
						if (!isValidTypeName(fullType)) {
							reportError(field,
									invalidTypeMessage(fullType, " in struct field '" + field->name() + "'").c_str());
						}
						continue;
					}
				}
				size_t colonPos = namedType.find("::");
				if (colonPos != std::string::npos) {
					std::string moduleName = namedType.substr(0, colonPos);
					std::string structTypeName = namedType.substr(colonPos + 2);

					// Check if the module is imported
					if (!field->typeFromAlias() && mImportedModules.find(moduleName) == mImportedModules.end()) {
						std::string errorMsg = "Module '" + moduleName + "' not imported for field type '" + typeName +
											   "'. Add 'use " + moduleName + "' to use this type";
						reportError(field, errorMsg.c_str());
					} else {
						// Check if the struct exists in the module
						auto moduleIt = mModuleStructs.find(moduleName);
						if (moduleIt == mModuleStructs.end() ||
								moduleIt->second.find(structTypeName) == moduleIt->second.end()) {
							std::string errorMsg =
									"Struct '" + structTypeName + "' not found in module '" + moduleName + "'";
							// Suggest a similar struct name from the module
							if (moduleIt != mModuleStructs.end()) {
								std::string suggestion = findSimilarNameInMap(structTypeName, moduleIt->second);
								if (!suggestion.empty()) {
									errorMsg += "; did you mean '" + suggestion + "'?";
								}
							}
							reportError(field, errorMsg.c_str());
						}
					}
				} else {
					// Unqualified type - check if it's a primitive or a known struct
					const std::string baseTypeName = withoutNullable(typeName);

					// Type aliases - valid
					if (mTypeAliases.find(baseTypeName) != mTypeAliases.end() ||
							!builtinTypeAliasTarget(baseTypeName).empty()) {
						continue;
					}

					// Array types: []T - validate the element type
					if (baseTypeName.size() > 2 && baseTypeName[0] == '[' && baseTypeName[1] == ']') {
						std::string elemType = baseTypeName.substr(2);
						if (!isValidTypeName(elemType)) {
							std::string errorMsg =
									"Unknown element type '" + elemType + "' in array field '" + field->name() + "'";
							reportError(field, errorMsg.c_str());
						}
						continue;
					}

					// A field cannot be `any`: it holds one value of one type, which is what a
					// generic struct's type parameter is for
					if (!isBuiltinTypeName(baseTypeName) || baseTypeName == "any") {
						// Not a primitive - check if it's a known struct
						// Check in local structs (mDefinedStructs)
						bool found = mDefinedStructs.find(baseTypeName) != mDefinedStructs.end();

						// Check in module structs (for sibling files)
						if (!found) {
							for (const auto& moduleEntry : mModuleStructs) {
								if (moduleEntry.second.find(baseTypeName) != moduleEntry.second.end()) {
									found = true;
									break;
								}
							}
						}

						if (!found) {
							std::string errorMsg =
									"Unknown type '" + typeName + "' in struct field '" + field->name() + "'";
							// Try to find similar names
							std::string suggestion = findSimilarName(baseTypeName, mDefinedStructs);
							if (!suggestion.empty()) {
								errorMsg += "; did you mean '" + suggestion + "'?";
							}
							reportError(field, errorMsg.c_str());
						}
					}
				}
			}
		}
		mCurrentTypeParams = enclosingTypeParams;
	}

	// A switch needs at least one case and no case value twice
	// An enum's variants, and its name against the others written before a `::` or a `{`. A function,
	// constant or `var` may share the name: none of them stands where an enum's does.
	void SemanticValidator::checkEnum(const AstNodeEnumDeclaration* enumDecl) {
		const std::string& name = enumDecl->name();
		if (mDefinedStructs.count(name)) {
			reportError(enumDecl, ("Enum '" + name + "' conflicts with struct name").c_str());
		}
		if (mImportedModules.count(name) || mImportedLibraries.count(name)) {
			reportError(enumDecl, ("Enum '" + name + "' conflicts with the imported module '" + name + "': '" + name +
										  "::' could mean either")
										  .c_str());
		}
		std::unordered_set<std::string> seen;
		bool overflowed = false;
		for (const auto& variant : enumDecl->variants()) {
			AstNodeIdentifier position(variant.name);
			position.setPosition(variant.line, variant.column);
			if (!seen.insert(variant.name).second) {
				reportError(&position, ("Duplicate variant '" + variant.name + "' in enum '" + name + "'").c_str());
			}
			if (variant.overflows && !overflowed) {
				overflowed = true; // the ones after it have the same cause
				reportError(&position, ("Enum variant '" + variant.name +
											   "' has no value: the one before it has the largest an i64 can hold")
											   .c_str());
			}
		}
	}

	// A `def` binds each input to its name, so of two with one name only the last could be read. A
	// `_` is never read.
	void SemanticValidator::checkDistinctInputs(const std::vector<std::unique_ptr<IAstNode>>& inputs,
			const std::string& receiver, const std::string& declaration) {
		std::unordered_set<std::string> seen{receiver};
		for (const auto& input : inputs) {
			const auto* param = static_cast<const AstNodeParameter*>(input.get());
			if (param->hasName() && param->name() != "_" && !seen.insert(param->name()).second) {
				reportError(param, ("Duplicate input '" + param->name() + "' in '" + declaration +
										   "', which binds every input to its name")
										   .c_str());
			}
		}
	}

	void SemanticValidator::checkSwitchCases(AstNodeSwitchStatement* switchStmt) {
		if (switchStmt->cases().empty()) {
			reportError(switchStmt, "Switch statement must have at least one case");
		}

		// Each value, and the label that first gave it
		std::unordered_map<std::string, std::string> seenValues;
		bool hasDefault = false;
		for (const auto* caseNode : switchStmt->cases()) {
			const IAstNode* label = caseNode->value();
			if (caseNode->isDefault()) {
				if (hasDefault) {
					reportError(caseNode, "Duplicate default case '_' in switch statement");
				}
				hasDefault = true;
			}
			if (caseNode->isDefault() || !label) {
				continue;
			}

			std::string key;
			std::string written;
			if (label->type() == IAstNode::Type::LITERAL) {
				const auto* lit = static_cast<const AstNodeLiteral*>(label);
				written = literalCaseLabel(lit);
				if (lit->literalType() == AstNodeLiteral::LiteralType::BOOL) {
					key = caseValueKey(std::to_string(predefinedConstantValue(lit->value())));
				} else if (lit->literalType() == AstNodeLiteral::LiteralType::NULL_PTR) {
					key = caseValueKey("0"); // a 0 label matches a null too
				} else {
					key = caseValueKey(lit->value());
				}
			} else if (const std::string* value = findLabelConstant(label)) {
				key = caseValueKey(*value);
				written = label->type() == IAstNode::Type::IDENTIFIER
								  ? static_cast<const AstNodeIdentifier*>(label)->name()
								  : static_cast<const AstNodeScopedIdentifier*>(label)->scope() +
											"::" + static_cast<const AstNodeScopedIdentifier*>(label)->name();
			} else {
				continue; // names no constant, which is reported elsewhere
			}

			const auto [first, isNew] = seenValues.try_emplace(key, written);
			if (!isNew) {
				std::string errorMsg = "Duplicate case value '" + written + "' in switch statement";
				if (first->second != written) {
					errorMsg += ": it equals the earlier '" + first->second + "'";
				}
				reportError(caseNode, errorMsg.c_str());
			}
		}
	}

	// The value, as written, of the constant or enum variant a case label names; null if it
	// names none
	const std::string* SemanticValidator::findLabelConstant(const IAstNode* label) const {
		if (label->type() == IAstNode::Type::IDENTIFIER) {
			auto it = mConstantValues.find(static_cast<const AstNodeIdentifier*>(label)->name());
			return it != mConstantValues.end() ? &it->second : nullptr;
		}
		if (label->type() == IAstNode::Type::SCOPED_IDENTIFIER) {
			const auto* scoped = static_cast<const AstNodeScopedIdentifier*>(label);
			return findScopedConstant(scoped->scope(), scoped->name());
		}
		return nullptr;
	}

	const std::string* SemanticValidator::findScopedConstant(const std::string& scope, const std::string& name) const {
		const std::string qualifiedName = scope + "::" + name;
		if (auto it = mConstantValues.find(qualifiedName); it != mConstantValues.end()) {
			return &it->second;
		}
		// A module's own constant, qualified with a name that is also its `import` namespace
		if (mImportedLibraries.count(scope)) {
			if (auto it = mConstantValues.find(name); it != mConstantValues.end()) {
				return &it->second;
			}
		}
		auto it = mModuleConstantValues.find(qualifiedName);
		return it != mModuleConstantValues.end() ? &it->second : nullptr;
	}

	// An identifier is a function call or a local variable reference. Returns true when it
	// resolves to something, or reports what is wrong with it.
	bool SemanticValidator::checkIdentifierRef(AstNodeIdentifier* ident,
			const std::unordered_set<std::string>& localVariables,
			const std::unordered_set<std::string>& iteratorNames) {
		const char* name = ident->name().c_str();

		// A for loop iterator, a local variable or a built-in instruction
		if (iteratorNames.count(name) > 0 || localVariables.find(name) != localVariables.end() ||
				isBuiltInInstruction(name)) {
			return true;
		}

		// A defined function or a defined constant
		if (mDefinedFunctions.find(name) != mDefinedFunctions.end() ||
				mDefinedConstants.find(name) != mDefinedConstants.end()) {
			return true;
		}

		// Inside a module file, a function pulled in by an intra-module `use "other.qd"` is
		// referenced without a prefix — it shares the module's namespace. Those land in
		// mModuleFunctions under the current package rather than in mDefinedFunctions, so
		// resolve against them too. Guarded on mIsModuleFile: in a main file an unqualified
		// name must not silently reach into an imported module.
		if (mIsModuleFile) {
			auto pkg = mModuleFunctions.find(mCurrentPackage);
			if (pkg != mModuleFunctions.end() && pkg->second.count(name) > 0) {
				return true;
			}
		}

		// A module-level mutable `var`, or a defined struct (for struct construction)
		if (mDefinedGlobalVars.find(name) != mDefinedGlobalVars.end() ||
				mDefinedStructs.find(name) != mDefinedStructs.end()) {
			return true;
		}

		// A struct from an imported module (must be public)
		for (const auto& moduleEntry : mModuleStructs) {
			const auto& structs = moduleEntry.second;
			if (structs.find(name) != structs.end() && structs.at(name)) {
				return true;
			}
		}

		// `1 Q` for an alias `Q` of another module's struct, whose name the alias has been replaced by
		if (const size_t scopeEnd = ident->name().rfind("::");
				scopeEnd != std::string::npos && isStructTypeName(ident->name())) {
			const std::string module = ident->name().substr(0, scopeEnd);
			const std::string structName = ident->name().substr(scopeEnd + 2);
			if (!mModuleStructs[module][structName]) {
				reportPrivateStruct(ident, module, structName);
			}
			return true;
		}

		// A method name on any struct (type checking will verify the receiver)
		for (const auto& structEntry : mStructMethods) {
			if (structEntry.second.count(name)) {
				return true;
			}
		}

		if (reportUnqualifiedImport(ident, ident->name())) {
			return true;
		}

		// Removed builtins report what happened rather than "undefined identifier",
		// which would otherwise suggest a typo or a missing variable declaration.
		if (const RemovedInstruction* removed = findRemovedInstruction(name)) {
			reportError(ident, removedInstructionMessage(*removed).c_str());
			markBodyWithRemovedBuiltin(ident);
			return true;
		}

		// A removed keyword is not a typo either - it is a name that used to mean
		// something. Say what it meant before the fuzzy matcher guesses.
		if (const char* removedNote = removedKeywordMessage(name)) {
			reportError(ident, removedNote);
			return true;
		}

		// An input of a function that leaves its inputs on the stack, named in its body
		if (auto unbound = mUnboundParameters.find(name); unbound != mUnboundParameters.end()) {
			reportErrorWithHint(ident,
					("'" + std::string(name) + "' is an input of " + unbound->second +
							", which leaves its inputs on the stack rather than binding them")
							.c_str(),
					"write 'def' instead of 'fn' to bind the inputs to their names");
			mUndefinedNodes.insert(ident);
			return true;
		}

		// Not found - report error with suggestion
		std::string errorMsg = "Undefined identifier '";
		errorMsg += name;
		errorMsg += "'";
		// Check local variables for similar names first
		std::string suggestion = findSimilarName(name, localVariables);
		if (suggestion.empty()) {
			suggestion = findSimilarFunctionName(name, mDefinedFunctions);
		}
		if (!suggestion.empty()) {
			errorMsg += "; did you mean '" + suggestion + "'?";
		} else {
			errorMsg += "; to declare a variable, use: value -> ";
			errorMsg += name;
		}
		reportError(ident, errorMsg.c_str());
		mUndefinedNodes.insert(ident);
		return false;
	}

	// Code generation knows an imported function by its qualified name alone. A bare one used to be
	// let through, and compiled to no call at all: `s upper` left `s` as it was.
	bool SemanticValidator::reportUnqualifiedImport(IAstNode* node, const std::string& name) {
		auto it = mImportedFunctionNames.find(name);
		if (it == mImportedFunctionNames.end()) {
			return false;
		}
		reportError(node,
				("'" + name + "' is an imported library function and must be called as '" + it->second + "'").c_str());
		mUndefinedNodes.insert(node);
		return true;
	}

	// A function pointer reference has to name a defined function
	void SemanticValidator::checkFunctionPointerRef(AstNodeFunctionPointerReference* funcPtr) {
		const char* name = funcPtr->functionName().c_str();
		if (mDefinedFunctions.find(name) != mDefinedFunctions.end()) {
			return;
		}

		if (reportUnqualifiedImport(funcPtr, funcPtr->functionName())) {
			return;
		}

		// A removed builtin is not a typo - say so before the fuzzy matcher
		// gets a chance to point at an unrelated op with a different effect.
		if (const RemovedInstruction* removed = findRemovedInstruction(name)) {
			reportError(funcPtr, removedInstructionMessage(*removed).c_str());
			markBodyWithRemovedBuiltin(funcPtr);
			return;
		}

		// Not found - report error with suggestion
		std::string errorMsg = "Undefined function '";
		errorMsg += name;
		errorMsg += "' in function pointer reference";
		std::string suggestion = findSimilarFunctionName(name, mDefinedFunctions);
		if (!suggestion.empty()) {
			errorMsg += "; did you mean '" + suggestion + "'?";
		}
		reportError(funcPtr, errorMsg.c_str());
		mUndefinedNodes.insert(funcPtr);
	}

	// A struct construction (StructName { field: value ... }) has to name a struct it can see.
	// Returns true when it is handled, its field initializers included.
	bool SemanticValidator::checkStructConstructionRef(AstNodeStructConstruction* construct,
			std::unordered_set<std::string>& localVariables, std::unordered_set<std::string>& iteratorNames) {
		const std::string& structName = construct->structName();

		bool validStruct = false;

		// Check if struct name is qualified (e.g., "vec2::Vec2")
		size_t colonPos = structName.find("::");
		if (colonPos != std::string::npos) {
			// Qualified name - extract module and struct parts
			std::string moduleName = structName.substr(0, colonPos);
			std::string unqualifiedName = structName.substr(colonPos + 2);

			// Check if module exists and has this struct
			auto moduleIt = mModuleStructs.find(moduleName);
			if (moduleIt != mModuleStructs.end()) {
				const auto& structs = moduleIt->second;
				auto structIt = structs.find(unqualifiedName);
				if (structIt != structs.end()) {
					if (!structIt->second) {
						// Struct exists but is private - report visibility error
						reportPrivateStruct(construct, moduleName, unqualifiedName);
						return true;
					}
					validStruct = true;
				}
			}
		} else {
			// Unqualified name - defined locally, or a public struct from an imported module
			validStruct = mDefinedStructs.find(structName) != mDefinedStructs.end();
			if (!validStruct) {
				for (const auto& moduleEntry : mModuleStructs) {
					const auto& structs = moduleEntry.second;
					if (structs.find(structName) != structs.end() && structs.at(structName)) {
						validStruct = true;
						break;
					}
				}
			}
		}

		if (validStruct) {
			std::unordered_set<std::string> given;
			for (const auto& fieldInit : construct->fieldInits()) {
				if (!given.insert(fieldInit.fieldName).second) {
					reportError(construct, ("Field '" + fieldInit.fieldName +
												   "' is given twice in struct construction '" + structName + "'")
												   .c_str());
				}
			}
			// Validate field initializer expressions
			for (const auto& fieldInit : construct->fieldInits()) {
				for (const auto& valueNode : fieldInit.valueNodes) {
					validateReferencesInternal(valueNode.get(), localVariables, iteratorNames);
				}
			}
			return true;
		}

		if (reportNonStructAlias(construct, structName)) {
			return false;
		}

		// Not found - report error with suggestion
		std::string errorMsg = "Undefined struct '";
		errorMsg += structName;
		errorMsg += "'";
		std::string suggestion = findSimilarName(structName, mDefinedStructs);
		if (!suggestion.empty()) {
			errorMsg += "; did you mean '" + suggestion + "'?";
		}
		reportError(construct, errorMsg.c_str());
		return false;
	}

	void SemanticValidator::reportPrivateFunction(
			const IAstNode* node, const std::string& module, const std::string& name) {
		reportError(node, ("Function '" + name + "' in module '" + module +
								  "' is private and cannot be accessed from outside the module. Mark it as 'pub fn' "
								  "to export it.")
								  .c_str());
	}

	// A scoped identifier: an enum variant (TokenType::Int), a library function (std::printf)
	// or a module's function, constant or struct (math::sqrt)
	void SemanticValidator::checkScopedRef(AstNodeScopedIdentifier* scoped) {
		const std::string& scopeName = scoped->scope();
		const std::string& functionName = scoped->name();
		std::string qualifiedName = scopeName + "::" + functionName;

		// Check if this is an enum variant (e.g., TokenType::Int)
		if (mDefinedEnums.find(scopeName) != mDefinedEnums.end()) {
			if (mConstantValues.find(qualifiedName) != mConstantValues.end()) {
				return; // Valid enum variant
			}
			std::string errorMsg = "Unknown variant '";
			errorMsg += functionName;
			errorMsg += "' in enum '";
			errorMsg += scopeName;
			errorMsg += "'";
			reportError(scoped, errorMsg.c_str());
			return;
		}

		// Check if this is an imported library function (e.g., std::printf)
		if (mImportedLibraryFunctions.find(qualifiedName) != mImportedLibraryFunctions.end()) {
			return;
		}

		// Check if this is an imported library namespace (even if function not declared)
		if (mImportedLibraries.find(scopeName) != mImportedLibraries.end()) {
			// A module may qualify a reference with its own name, and that name can also be
			// the namespace of an `import` block in the same file: `math.qd` declares
			// `import "libmath.a" as "math"` and calls its own `pub fn abs` as `math::abs`;
			// `time.qd` declares `import "libtime.a" as "time"` and reads its own
			// `pub const Millisecond` as `time::Millisecond`. Resolve against the module's
			// own definitions before rejecting. Only fires when a name is both an FFI
			// namespace and a locally defined function or constant, which is exactly this
			// case. Getting this wrong also cascades: an unresolved `time::Millisecond` left
			// nothing on the stack, so the following `/` reported a spurious underflow.
			// The function may also come from another file's `import` block of the namespace.
			if (mDefinedFunctions.find(functionName) != mDefinedFunctions.end() ||
					mDefinedConstants.find(functionName) != mDefinedConstants.end() ||
					mImportedFunctionNames.find(functionName) != mImportedFunctionNames.end()) {
				return;
			}
			// It's a library namespace, but function wasn't declared in import
			std::string errorMsg = "Function '";
			errorMsg += functionName;
			errorMsg += "' not declared in library import '";
			errorMsg += scopeName;
			errorMsg += "'";
			reportError(scoped, errorMsg.c_str());
			return;
		}

		// Check if the module was imported
		if (!scoped->fromAlias() && mImportedModules.find(scopeName) == mImportedModules.end()) {
			std::string errorMsg = "Module '";
			errorMsg += scopeName;
			errorMsg += "' not imported. Add 'use ";
			errorMsg += scopeName;
			errorMsg += "' to use this module";
			reportError(scoped, errorMsg.c_str());
			mUndefinedNodes.insert(scoped);
			return;
		}

		// Check if this is a constant (constants take precedence over functions)
		auto constIt = mModuleConstants.find(scopeName);
		if (constIt != mModuleConstants.end()) {
			const auto& constants = constIt->second;
			auto constantIt = constants.find(functionName);
			if (constantIt != constants.end()) {
				// Check if the constant is public
				if (!constantIt->second) {
					std::string errorMsg = "Constant '";
					errorMsg += functionName;
					errorMsg += "' in module '";
					errorMsg += scopeName;
					errorMsg += "' is private and cannot be accessed from outside the module. Mark it as 'pub "
								"const' to export it.";
					reportError(scoped, errorMsg.c_str());
				}
				return;
			}
		}

		// If the module is not in mModuleFunctions, loadModuleDefinitions failed, and that was
		// likely already reported
		auto moduleIt = mModuleFunctions.find(scopeName);
		if (moduleIt == mModuleFunctions.end()) {
			return;
		}

		// Check if the module has a function or a method of the name, and that one is public. When only
		// one of them is, the type checker sees which the call means.
		const auto& functions = moduleIt->second;
		const auto& methods = mModuleMethods[scopeName];
		const auto funcIt = functions.find(functionName);
		const auto methodIt = methods.find(functionName);
		if (funcIt != functions.end() || methodIt != methods.end()) {
			if (!(funcIt != functions.end() && funcIt->second) && !(methodIt != methods.end() && methodIt->second)) {
				reportPrivateFunction(scoped, scopeName, functionName);
			}
			return;
		}

		// If not found as a function, check if it's a struct
		auto moduleStructsIt = mModuleStructs.find(scopeName);
		if (moduleStructsIt != mModuleStructs.end()) {
			const auto& structs = moduleStructsIt->second;
			auto structIt = structs.find(functionName);
			if (structIt != structs.end()) {
				// Check if the struct is public
				if (!structIt->second) {
					reportPrivateStruct(scoped, scopeName, functionName);
				}
				return;
			}
		}

		// A public imported function
		auto moduleImportsIt = mModuleImportedFunctions.find(scopeName);
		if (moduleImportsIt != mModuleImportedFunctions.end() &&
				moduleImportsIt->second.find(functionName) != moduleImportsIt->second.end()) {
			return;
		}

		// sb::append_any is a compiler-generated call from $"..." string interpolation
		// It's resolved at codegen time to sb::append or sb::append_int
		if (scopeName == "sb" && functionName == "append_any") {
			return;
		}

		std::string errorMsg = "Function, constant, or struct '";
		errorMsg += functionName;
		errorMsg += "' not found in module '";
		errorMsg += scopeName;
		errorMsg += "'";
		// Try to suggest a similar name from the module
		std::string suggestion = findSimilarNameInMap(functionName, functions);
		if (suggestion.empty()) {
			suggestion = findSimilarNameInMap(functionName, methods);
		}
		if (!suggestion.empty()) {
			errorMsg += "; did you mean '" + suggestion + "'?";
		}
		reportError(scoped, errorMsg.c_str());
		mUndefinedNodes.insert(scoped);
	}

	// A function declaration's body is a new scope. Parameters must be explicitly bound with
	// -> before use
	void SemanticValidator::validateFunctionRefs(
			AstNodeFunctionDeclaration* func, const std::unordered_set<std::string>& localVariables) {
		if (!func->isStack()) {
			checkDistinctInputs(func->inputParameters(), func->receiverName(), "def " + func->name());
		}
		std::unordered_set<std::string> funcLocalVariables = localVariables;
		std::unordered_set<std::string> funcIterators; // Empty - no iterators in function scope by default

		// For methods, the receiver is implicitly bound as a local variable
		if (func->hasReceiver()) {
			funcLocalVariables.insert(func->receiverName());
		}

		// Input parameters are bound as local variables when the function is `def`.
		// Otherwise the names are documentation and are not in scope, which is what leaves
		// the body free to bind a local of the same name with `->`.
		auto savedUnbound = std::move(mUnboundParameters);
		mUnboundParameters.clear();
		for (const auto& paramNode : func->inputParameters()) {
			AstNodeParameter* param = static_cast<AstNodeParameter*>(paramNode.get());
			if (!param->hasName()) {
				continue;
			}
			if (func->isStack()) {
				mUnboundParameters[param->name()] = "'" + func->name() + "'";
			} else {
				funcLocalVariables.insert(param->name());
			}
		}

		// Process function body
		for (auto* child : func->children()) {
			validateReferencesInternal(child, funcLocalVariables, funcIterators);
		}
		mUnboundParameters = std::move(savedUnbound);
	}

	// An anonymous function's body is a new scope, holding its parameters and the variables
	// it captures from the enclosing scope
	void SemanticValidator::validateAnonymousFunctionRefs(AstNodeAnonymousFunction* anonFunc,
			const std::unordered_set<std::string>& localVariables,
			const std::unordered_set<std::string>& iteratorNames) {
		if (!anonFunc->isStack()) {
			checkDistinctInputs(anonFunc->inputParameters(), "", "def");
		}
		// A new scope for the anonymous function, holding its own parameters
		std::unordered_set<std::string> anonLocals = lambdaParameterNames(anonFunc);
		std::unordered_set<std::string> anonIterators;

		// A `for` iterator is in scope for the body but is tracked in iteratorNames rather than
		// in localVariables, so passing localVariables alone as the outer scope meant a closure
		// referring to the iterator captured nothing and the name came back undefined. The
		// placeholder loop/switch marker is not a real binding and is left out.
		std::unordered_set<std::string> outerScope = localVariables;
		for (const auto& iterName : iteratorNames) {
			if (iterName != "__loop__" && iterName != "__switch__" && iterName != "__defer__") {
				outerScope.insert(iterName);
			}
		}

		// Collect captured variables by walking the body
		collectCapturedVariables(anonFunc->body(), anonLocals, anonIterators, outerScope, anonFunc);

		// Now validate the body with captured variables added to the local scope
		// This ensures undefined references are properly reported
		std::unordered_set<std::string> validatedLocals;
		for (const auto& captured : anonFunc->capturedVariables()) {
			validatedLocals.insert(captured);
		}

		// Named parameters are bound as local variables in a `def` -- the same rule
		// a named function follows.
		auto savedUnbound = std::move(mUnboundParameters);
		mUnboundParameters.clear();
		for (const auto& paramNode : anonFunc->inputParameters()) {
			AstNodeParameter* param = static_cast<AstNodeParameter*>(paramNode.get());
			if (!param->hasName()) {
				continue;
			}
			if (anonFunc->isStack()) {
				mUnboundParameters[param->name()] = "this anonymous function";
				anonLocals.erase(param->name()); // until the body binds the name itself
			} else {
				validatedLocals.insert(param->name());
			}
		}

		// Note: anonLocals already contains variables defined with -> in the body
		validatedLocals.insert(anonLocals.begin(), anonLocals.end());

		// Validate the body
		validateReferencesInternal(anonFunc->body(), validatedLocals, anonIterators);
		mUnboundParameters = std::move(savedUnbound);
	}

	void SemanticValidator::collectCapturedVariables(IAstNode* node, std::unordered_set<std::string>& localVariables,
			std::unordered_set<std::string>& iteratorNames, const std::unordered_set<std::string>& outerScopeVariables,
			AstNodeAnonymousFunction* anonFunc) {
		if (!node) {
			return;
		}

		// Handle local variable definition (->)
		if (node->type() == IAstNode::Type::LOCAL) {
			AstNodeLocal* local = static_cast<AstNodeLocal*>(node);
			for (const auto& name : local->names()) {
				if (!mDefinedGlobalVars.count(name)) {
					localVariables.insert(name);
				}
			}
			return;
		}

		auto capture = [&](const std::string& name) {
			const auto& captures = anonFunc->capturedVariables();
			if (outerScopeVariables.count(name) &&
					std::find(captures.begin(), captures.end(), name) == captures.end()) {
				anonFunc->addCapturedVariable(name);
			}
		};

		// A variable that shares a builtin's name is the variable, inside a lambda as outside
		// one, and the parser makes an instruction of the name either way
		if (node->type() == IAstNode::Type::INSTRUCTION) {
			const std::string& name = static_cast<AstNodeInstruction*>(node)->name();
			if (!localVariables.count(name) && !iteratorNames.count(name)) {
				capture(name);
			}
			return;
		}

		// Handle identifier references - this is where we detect captures
		if (node->type() == IAstNode::Type::IDENTIFIER) {
			AstNodeIdentifier* ident = static_cast<AstNodeIdentifier*>(node);
			const std::string& name = ident->name();

			// The anonymous function's own variable or iterator
			if (localVariables.count(name) || iteratorNames.count(name)) {
				return;
			}

			// In the outer scope: a captured variable, also when a constant, function or struct
			// has the name, since the variable hides those inside a lambda as outside one
			capture(name);

			// Otherwise it names a definition, or nothing - which is reported by validateReferencesInternal
			return;
		}

		// Scoped statements: for (with its iterator), loop, switch, if and blocks
		auto visit = [&](IAstNode* child, std::unordered_set<std::string>& locals,
							 std::unordered_set<std::string>& iterators) {
			collectCapturedVariables(child, locals, iterators, outerScopeVariables, anonFunc);
		};
		if (walkScoped(node, localVariables, iteratorNames, false, visit)) {
			return;
		}

		// A nested anonymous function captures from this one's scope and from further out. What
		// it takes from further out, this one has to capture too, to have it to hand on: the
		// nested closure's environment is built here, from what this function can see.
		if (node->type() == IAstNode::Type::ANONYMOUS_FUNCTION) {
			AstNodeAnonymousFunction* nestedAnon = static_cast<AstNodeAnonymousFunction*>(node);
			std::unordered_set<std::string> nestedLocals = lambdaParameterNames(nestedAnon);
			std::unordered_set<std::string> nestedIterators;
			std::unordered_set<std::string> combinedOuter = outerScopeVariables;
			combinedOuter.insert(localVariables.begin(), localVariables.end());
			combinedOuter.insert(iteratorNames.begin(), iteratorNames.end());
			collectCapturedVariables(nestedAnon->body(), nestedLocals, nestedIterators, combinedOuter, nestedAnon);
			for (const std::string& name : nestedAnon->capturedVariables()) {
				const auto& captures = anonFunc->capturedVariables();
				if (!localVariables.count(name) && !iteratorNames.count(name) && outerScopeVariables.count(name) &&
						std::find(captures.begin(), captures.end(), name) == captures.end()) {
					anonFunc->addCapturedVariable(name);
				}
			}
			return;
		}

		// Recursively process children
		for (auto* child : node->children()) {
			collectCapturedVariables(child, localVariables, iteratorNames, outerScopeVariables, anonFunc);
		}
	}

	void SemanticValidator::analyzeFunctionSignatures(IAstNode* node) {
		if (!node) {
			return;
		}

		// Each function's signature, from what it declares
		if (node->type() == IAstNode::Type::FUNCTION_DECLARATION) {
			AstNodeFunctionDeclaration* func = static_cast<AstNodeFunctionDeclaration*>(node);

			// Set current type parameters for generic functions
			mCurrentTypeParams = func->typeParams();

			// The parameters' names, for the field accesses below, and their types checked
			std::vector<std::string> paramNames;
			for (const auto& paramNode : func->inputParameters()) {
				AstNodeParameter* param = static_cast<AstNodeParameter*>(paramNode.get());
				paramNames.push_back(param->name());

				// Validate type name
				std::string typeStr = param->typeString();
				const std::string sizedParam = sizedIntTypeThroughAliases(typeStr);
				if (!sizedParam.empty()) {
					reportError(param, sizedTypeMisuseMessage(typeStr, sizedParam, "a parameter").c_str());
				}
				if (!isValidTypeName(typeStr)) {
					reportError(param, invalidTypeMessage(typeStr, parameterSuffix(param)).c_str());
				}
			}

			// Store the signature with input parameters as consumes
			FunctionSignature sig;

			// Build consumes list from input parameters
			for (size_t paramIdx = 0; paramIdx < func->inputParameters().size(); paramIdx++) {
				AstNodeParameter* param = static_cast<AstNodeParameter*>(func->inputParameters()[paramIdx].get());
				std::string typeStr = param->typeString();

				// Validate type name
				const std::string sizedConsumed = sizedIntTypeThroughAliases(typeStr);
				if (!sizedConsumed.empty()) {
					reportError(param, sizedTypeMisuseMessage(typeStr, sizedConsumed, "a parameter").c_str());
				}
				if (!isValidTypeName(typeStr)) {
					reportError(param, invalidTypeMessage(typeStr, parameterSuffix(param)).c_str());
				}

				addSignatureInput(sig, typeStr, "");
			}

			// Validate declared output parameter types
			for (const auto& paramNode : func->outputParameters()) {
				AstNodeParameter* param = static_cast<AstNodeParameter*>(paramNode.get());
				std::string typeStr = param->typeString();

				// Validate type name
				const std::string sizedOutput = sizedIntTypeThroughAliases(typeStr);
				if (!sizedOutput.empty()) {
					reportError(param, sizedTypeMisuseMessage(typeStr, sizedOutput, "a return value").c_str());
				}
				if (!isValidTypeName(typeStr)) {
					reportError(param, invalidTypeMessage(typeStr, parameterSuffix(param)).c_str());
				}
			}

			// Collect which fields are accessed on each parameter
			if (func->body()) {
				collectParameterFieldAccesses(func->body(), paramNames, sig.parameterFieldAccess);
			}

			// Infer struct types from field access patterns, for parameters that did not
			// declare one. A declared type always wins: the inference reads every field
			// mentioned in the body, including fields of *other* structs reached through a
			// call, so it happily concludes that `fn f(re:Nfa …)` whose body does
			// `re idx state_at <<kind` takes a State -- the struct that has `kind`. That
			// overwrote the declared Nfa and every call site was then rejected for passing
			// the type the signature actually asks for.
			for (size_t paramIdx = 0; paramIdx < paramNames.size(); paramIdx++) {
				if (sig.parameterStructTypes.find(paramIdx) != sig.parameterStructTypes.end()) {
					continue;
				}
				const std::string& paramName = paramNames[paramIdx];
				auto fieldAccessIt = sig.parameterFieldAccess.find(paramName);

				if (fieldAccessIt != sig.parameterFieldAccess.end()) {
					const auto& accessedFields = fieldAccessIt->second;

					// Try to find a unique struct that has all accessed fields
					std::string matchingStruct = findStructTypeByFields(accessedFields);
					if (!matchingStruct.empty()) {
						sig.parameterStructTypes[paramIdx] = matchingStruct;
					}
				}
			}

			// Build produces list from declared output parameters
			// Always use declared params — body analysis is unreliable for control flow
			for (const auto& paramNode : func->outputParameters()) {
				addSignatureOutput(sig, static_cast<AstNodeParameter*>(paramNode.get())->typeString(), "");
			}
			sig.throws = func->throws();
			sig.typeParams = mCurrentTypeParams;
			sig.stackVariables = func->stackVariables();
			sig.inputStackVariable = func->inputStackVariable();
			sig.outputStackVariable = func->outputStackVariable();
			for (const auto& tp : receiverTypeParamNames(func)) {
				// `Box<i64>` declares no type parameter
				if (!tp.empty() &&
						std::find(sig.typeParams.begin(), sig.typeParams.end(), tp) == sig.typeParams.end()) {
					sig.typeParams.push_back(tp);
				}
			}

			// For methods, use mangled name and insert receiver at beginning of consumes
			// Receiver is at stack top, validation code expects consumes[0] = receiver
			if (func->hasReceiver()) {
				// Insert receiver at front of consumes (index 0)
				sig.consumes.insert(sig.consumes.begin(), StackValueType::PTR);
				sig.receiverTypeParams = receiverTypeParamNames(func);
				sig.receiverTypeName = func->receiverType() + typeArgListOf(func->receiverTypeParams());

				// Shift all existing parameterStructTypes indices by +1
				std::unordered_map<size_t, std::string> newParamStructTypes;
				for (const auto& entry : sig.parameterStructTypes) {
					newParamStructTypes[entry.first + 1] = entry.second;
				}
				newParamStructTypes[0] = func->receiverType();
				sig.parameterStructTypes = std::move(newParamStructTypes);
				std::unordered_map<size_t, std::string> newParamTypeNames;
				for (const auto& entry : sig.parameterTypeNames) {
					newParamTypeNames[entry.first + 1] = entry.second;
				}
				newParamTypeNames[0] = func->receiverType();
				sig.parameterTypeNames = std::move(newParamTypeNames);

				// Use mangled name for methods
				std::string mangledName = func->receiverType() + "::" + func->name();
				mFunctionSignatures[mangledName] = sig;
			} else {
				mFunctionSignatures[func->name()] = sig;
			}

			// Clear type parameters after processing function
			mCurrentTypeParams.clear();
		}

		// Recursively process children
		for (auto* child : node->children()) {
			analyzeFunctionSignatures(child);
		}
	}

	void SemanticValidator::collectParameterFieldAccesses(IAstNode* node, const std::vector<std::string>& paramNames,
			std::unordered_map<std::string, std::unordered_map<std::string, StackValueType>>& fieldAccesses) {
		if (!node) {
			return;
		}

		// Track which local variables come from which parameters (via ->)
		std::unordered_map<std::string, std::string> localToParam; // local var name -> parameter name

		// Helper to recursively collect with local variable tracking
		// Records `<<field` reads whose operand is a parameter (or a local bound from one). The
		// operand is the identifier node just before the field access in the same block; a read
		// through anything else (a call, a chained access) says nothing about a parameter.
		auto recordAccess = [&](const std::string& varName, const std::string& fieldName) {
			StackValueType fieldType = StackValueType::UNKNOWN;
			for (const auto& structEntry : mStructFieldTypes) {
				auto it = structEntry.second.find(fieldName);
				if (it != structEntry.second.end()) {
					fieldType = it->second;
					break;
				}
			}
			if (std::find(paramNames.begin(), paramNames.end(), varName) != paramNames.end()) {
				fieldAccesses[varName][fieldName] = fieldType;
				return;
			}
			auto localIt = localToParam.find(varName);
			if (localIt != localToParam.end()) {
				fieldAccesses[localIt->second][fieldName] = fieldType;
				return;
			}
			// Unknown provenance: attribute to the first parameter, as before (a heuristic).
			if (!paramNames.empty()) {
				fieldAccesses[paramNames[0]][fieldName] = fieldType;
			}
		};

		std::function<void(IAstNode*)> collectRecursive = [&](IAstNode* n) {
			if (!n) {
				return;
			}
			for (size_t i = 0; i < n->childCount(); i++) {
				IAstNode* c = n->child(i);
				if (!c) {
					continue;
				}
				if (c->type() == IAstNode::Type::FIELD_ACCESS && i > 0) {
					IAstNode* prev = n->child(i - 1);
					if (prev && prev->type() == IAstNode::Type::IDENTIFIER) {
						recordAccess(static_cast<AstNodeIdentifier*>(prev)->name(),
								static_cast<AstNodeFieldAccess*>(c)->fieldName());
					}
				} else if (c->type() == IAstNode::Type::LOCAL) {
					// Simplified tracking: locals are assumed to be bound from the first parameter.
					AstNodeLocal* local = static_cast<AstNodeLocal*>(c);
					if (!paramNames.empty()) {
						for (const std::string& name : local->names()) {
							localToParam[name] = paramNames[0];
						}
					}
				}
				collectRecursive(c);
			}
		};

		collectRecursive(node);
	}

} // namespace Qd
