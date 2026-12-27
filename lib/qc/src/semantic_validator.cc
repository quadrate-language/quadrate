#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <quadrate/qc/ast.h>
#include <quadrate/qc/ast_node.h>
#include <quadrate/qc/ast_node_anonymous_function.h>
#include <quadrate/qc/ast_node_array_literal.h>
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
#include <quadrate/qc/ast_node_struct_construction.h>
#include <quadrate/qc/ast_node_switch.h>
#include <quadrate/qc/ast_node_test.h>
#include <quadrate/qc/ast_node_use.h>
#include <quadrate/qc/colors.h>
#include <quadrate/qc/instructions.h>
#include <quadrate/qc/module_resolver.h>
#include <quadrate/qc/numeric_literal.h>
#include <quadrate/qc/semantic_validator.h>
#include <quadrate/qc/string_literal.h>
#include <quadrate/qc/unused_locals.h>
#include <unordered_set>

namespace Qd {

#include "semantic_validator_internal.h"

	SemanticValidator::SemanticValidator()
		: mFilename(nullptr), mErrorCount(0), mWarningCount(0), mWerror(false), mIsModuleFile(false),
		  mStoreErrors(false), mCurrentFunctionFallible(false), mInLoopBody(false), mHasUnpredictableStack(false),
		  mSource(nullptr) {
	}

	const std::unordered_map<std::string, StackValueType>* SemanticValidator::lookupStructFieldTypes(
			const std::string& fullTypeName) const {
		// An instantiated generic (`Box<i64>`) has the fields of its declaration (`Box`); the
		// arguments only matter for the fields' types, which resolveFieldType handles.
		size_t angle = fullTypeName.find('<');
		std::string typeName = angle == std::string::npos ? fullTypeName : fullTypeName.substr(0, angle);
		// First try direct lookup (works for local structs and qualified names)
		auto it = mStructFieldTypes.find(typeName);
		if (it != mStructFieldTypes.end()) {
			return &it->second;
		}

		// If the type is unqualified (no ::), try finding it in imported modules
		if (typeName.find("::") == std::string::npos) {
			// Check if any module has this struct
			for (const auto& modulePair : mModuleStructs) {
				const std::string& moduleName = modulePair.first;
				const auto& moduleStructs = modulePair.second;
				if (moduleStructs.find(typeName) != moduleStructs.end()) {
					// Found it in a module, try qualified lookup
					std::string qualifiedName = moduleName + "::" + typeName;
					auto qualIt = mStructFieldTypes.find(qualifiedName);
					if (qualIt != mStructFieldTypes.end()) {
						return &qualIt->second;
					}
				}
			}
		}

		return nullptr;
	}

	// Check if a type string is a known struct name (local or imported)
	// Supports both unqualified names (Response) and qualified names (http::Response)

	bool SemanticValidator::isStructTypeName(const std::string& typeStr) const {
		// Extract base type if generic (e.g., Box<T> -> Box)
		std::string baseName = typeStr;
		size_t anglePos = typeStr.find('<');
		if (anglePos != std::string::npos) {
			baseName = typeStr.substr(0, anglePos);
		}

		// Check for qualified name (module::StructName)
		size_t colonPos = baseName.find("::");
		if (colonPos != std::string::npos) {
			std::string moduleName = baseName.substr(0, colonPos);
			std::string structName = baseName.substr(colonPos + 2);
			// Check if the module exists and has this struct
			auto moduleIt = mModuleStructs.find(moduleName);
			if (moduleIt != mModuleStructs.end()) {
				const auto& structs = moduleIt->second;
				if (structs.find(structName) != structs.end()) {
					return true;
				}
			}
			return false;
		}

		// Check local structs
		if (mDefinedStructs.find(baseName) != mDefinedStructs.end()) {
			return true;
		}
		// Check imported module structs (unqualified name)
		for (const auto& moduleEntry : mModuleStructs) {
			const auto& structs = moduleEntry.second;
			if (structs.find(baseName) != structs.end()) {
				return true;
			}
		}
		return false;
	}

	// What to say about a type name the validator does not recognise. A qualified name gets a
	// diagnostic about the qualifier: "Valid types are: i64, f64, str, ptr, any, or a struct
	// name" reads as "another module's struct cannot be named here", which is not true and cost
	// a reader a day's detour into working around a limitation that does not exist.
	// `sb::StringBuilder` is a perfectly good parameter type; what is missing is the `use`.
	std::string SemanticValidator::invalidTypeMessage(const std::string& typeStr, const std::string& where) const {
		// A generic whose own name is known is at fault for one of its arguments: name that one
		if (const size_t angle = typeStr.find('<');
				angle != std::string::npos && angle > 0 && isStructTypeName(typeStr.substr(0, angle))) {
			for (std::string arg : typeArgsOf(typeStr)) {
				while (isArrayTypeName(arg)) {
					arg.erase(0, 2);
				}
				if (!isValidTypeName(arg)) {
					return invalidTypeMessage(arg, where);
				}
			}
		}
		size_t colon = typeStr.rfind("::");
		if (colon != std::string::npos && colon > 0) {
			std::string moduleName = typeStr.substr(0, colon);
			std::string typeName = typeStr.substr(colon + 2);
			if (mImportedModules.find(moduleName) == mImportedModules.end()) {
				return "Unknown type '" + typeStr + "'" + where + ": module '" + moduleName +
					   "' not imported. Add 'use " + moduleName + "' to name its types";
			}
			return "Unknown type '" + typeStr + "'" + where + ": module '" + moduleName + "' has no type named '" +
				   typeName + "'";
		}
		return "Invalid type '" + typeStr + "'" + where +
			   ". Valid types are: i64, f64, d128, str, ptr, any, bool, or a struct name";
	}

	bool SemanticValidator::isValidTypeName(const std::string& typeStr) const {
		// Primitives, sized integers (memory widths, an i64 on the stack) and built-in aliases
		if (isBuiltinTypeName(typeStr)) {
			return true;
		}
		// Array types: []i64, []f64, []str, []StructName
		if (typeStr.size() > 2 && typeStr[0] == '[' && typeStr[1] == ']') {
			return isValidTypeName(typeStr.substr(2));
		}
		// Function pointer types: fn(i64 -- i64), fn(i64 i64 -- i64), fn(i64 --), etc.
		if (typeStr.size() > 3 && typeStr.substr(0, 3) == "fn(") {
			return true; // Detailed validation of inner types happens at call sites
		}
		// Type aliases
		if (mTypeAliases.find(typeStr) != mTypeAliases.end()) {
			return true;
		}
		// Type parameters (for generic functions)
		for (const auto& typeParam : mCurrentTypeParams) {
			if (typeStr == typeParam) {
				return true;
			}
		}

		// Check for generic types like Box<T> or Pair<T, U>
		size_t anglePos = typeStr.find('<');
		if (anglePos != std::string::npos) {
			// Extract base type
			std::string baseType = typeStr.substr(0, anglePos);
			// Base type must be a valid struct name
			if (!isStructTypeName(baseType)) {
				return false;
			}
			if (typeStr.back() != '>') {
				return false;
			}
			// Each type argument must be a valid type (recursive); typeArgsOf splits only on
			// top-level commas, so nested generics like Map<K, Pair<A, B>> stay intact
			for (const auto& arg : typeArgsOf(typeStr)) {
				if (!arg.empty() && !isValidTypeName(arg)) {
					return false;
				}
			}
			return true;
		}

		// Struct types
		return isStructTypeName(typeStr);
	}

	bool SemanticValidator::isCurrentTypeParam(const std::string& typeStr) const {
		// Check if it's an explicit type parameter in the current function
		for (const auto& typeParam : mCurrentTypeParams) {
			if (typeStr == typeParam) {
				return true;
			}
		}

		// Heuristic: if it's a single uppercase letter (or short uppercase name) and NOT a known struct,
		// treat it as a type parameter. This handles struct type params like T, U, V when they
		// appear in generic struct fields but the current function only uses a subset of them.
		if (!typeStr.empty() && typeStr.length() <= 2) {
			bool allUpper = true;
			for (char c : typeStr) {
				if (!std::isupper(static_cast<unsigned char>(c))) {
					allUpper = false;
					break;
				}
			}
			if (allUpper) {
				// It's a short uppercase identifier - check if it's NOT a known struct
				if (mDefinedStructs.find(typeStr) == mDefinedStructs.end()) {
					// Check module structs too
					bool isKnownStruct = false;
					for (const auto& moduleEntry : mModuleStructs) {
						if (moduleEntry.second.find(typeStr) != moduleEntry.second.end()) {
							isKnownStruct = true;
							break;
						}
					}
					if (!isKnownStruct) {
						return true; // Treat as type parameter
					}
				}
			}
		}

		return false;
	}

	StackValueType SemanticValidator::getConstantType(const std::string& value) const {
		if (value.empty()) {
			return StackValueType::UNKNOWN;
		}

		// Check if it's a string literal (starts and ends with quotes)
		if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
			return StackValueType::STRING;
		}

		if (isD128LiteralText(value)) {
			return StackValueType::D128;
		}

		// A point or an exponent makes it a float
		if (isFloatLiteralText(value)) {
			return StackValueType::FLOAT;
		}

		// Otherwise it's an integer
		return StackValueType::INT;
	}

	// Errors inside a loop body used to be suppressed wholesale, because a loop body's stack
	// effect was not modelled and the numbers could not be trusted. It is modelled now -- the
	// body is checked against the entry stack and required to be neutral -- so the suppression
	// only still applies where the model is genuinely broken: `read`, an FFI call, an unresolved
	// name, or one of the variadic entry points that consumes the pile `read` left. Keeping it
	// unconditional is what hid R7, an unbalanced `if` inside a loop, from the frontend entirely.
	bool SemanticValidator::suppressingLoopBodyErrors() const {
		return mInLoopBody && mHasUnpredictableStack;
	}

	void SemanticValidator::reportError(const char* message) {
		reportErrorConditional(message, !suppressingLoopBodyErrors());
	}

	static bool isUnknownOperandError(const char* message) {
		return message != nullptr && std::strstr(message, "got unknown") != nullptr;
	}

	void SemanticValidator::reportError(const IAstNode* node, const char* message) {
		if (isUnknownOperandError(message)) {
			return;
		}
		reportErrorConditional(node, message, !suppressingLoopBodyErrors());
	}

	void SemanticValidator::reportErrorWithHint(const IAstNode* node, const char* message, const char* hint) {
		reportErrorConditionalWithHint(node, message, hint, !suppressingLoopBodyErrors());
	}

	void SemanticValidator::reportTypeMismatch(
			const IAstNode* node, const std::string& message, const std::string& expected, const std::string& actual) {
		if (!lacksTypeArgs(expected, actual)) {
			reportError(node, message.c_str());
			return;
		}
		std::string hint = "write the type arguments where it is constructed or declared";
		// `Box<T>` of the called function means nothing to the caller
		if (isValidTypeName(expected)) {
			hint += ": '" + expected + "'";
		}
		reportErrorWithHint(node, message.c_str(), hint.c_str());
	}

	void SemanticValidator::reportErrorConditional(const char* message, bool shouldReport) {
		reportErrorConditional(nullptr, message, shouldReport);
	}

	void SemanticValidator::reportErrorConditional(const IAstNode* node, const char* message, bool shouldReport) {
		reportErrorConditionalWithHint(node, message, nullptr, shouldReport);
	}

	void SemanticValidator::reportErrorConditionalWithHint(
			const IAstNode* node, const char* message, const char* hint, bool shouldReport) {
		if (!shouldReport || isUnknownOperandError(message)) {
			return;
		}
		if (mInferringEffect > 0) {
			mInferenceUnderflow = mInferenceUnderflow || std::strstr(message, "underflow") != nullptr;
			return;
		}

		reportErrorAt(node ? node->line() : 0, node ? node->column() : 0, message, hint);
	}

	void SemanticValidator::reportErrorAt(size_t line, size_t column, const char* message, const char* hint) {
		// Create a key for deduplication: file:line:column:message
		std::string errorKey = std::string(mFilename ? mFilename : "") + ":";
		errorKey += std::to_string(line) + ":" + std::to_string(column) + ":" + message;

		// Skip if we've already reported this exact error
		if (mReportedErrors.find(errorKey) != mReportedErrors.end()) {
			return;
		}
		mReportedErrors.insert(errorKey);

		mErrorCount++;

		if (mStoreErrors) {
			ErrorInfo err;
			err.line = line;
			err.column = column;
			err.message = message;
			err.file = mFilename ? mFilename : "";
			if (hint) {
				err.message += " (hint: ";
				err.message += hint;
				err.message += ")";
			}
			mStoredErrors.push_back(err);
		} else {
			// GCC/Clang style: filename:line:column: error: message
			if (mFilename && line > 0) {
				std::cerr << Colors::bold() << displayFilename() << ":" << line << ":" << column << ":"
						  << Colors::reset() << " ";
			} else if (mFilename) {
				std::cerr << Colors::bold() << displayFilename() << ":" << Colors::reset() << " ";
			}
			std::cerr << Colors::bold() << Colors::red() << "error:" << Colors::reset() << " ";
			std::cerr << Colors::bold() << message << Colors::reset() << std::endl;

			// Print source context if available
			if (mSource && line > 0) {
				printSourceContext(line, column);
			}

			// Print hint if provided
			if (hint) {
				std::cerr << Colors::cyan() << "  hint:" << Colors::reset() << " " << hint << std::endl;
			}
		}
	}

	void SemanticValidator::printSourceContext(size_t line, size_t column) {
		if (!mSource || line == 0) {
			return;
		}

		// Find the line in the source
		size_t currentLine = 1;
		const char* lineStart = mSource;
		const char* ptr = mSource;

		while (*ptr != '\0' && currentLine < line) {
			if (*ptr == '\n') {
				currentLine++;
				lineStart = ptr + 1;
			}
			ptr++;
		}

		// Find line end
		const char* lineEnd = lineStart;
		while (*lineEnd != '\0' && *lineEnd != '\n') {
			lineEnd++;
		}

		// Print line number gutter and source line
		std::cerr << Colors::cyan() << "    " << line << " | " << Colors::reset();
		std::cerr.write(lineStart, lineEnd - lineStart);
		std::cerr << std::endl;

		// Print caret pointer
		std::cerr << Colors::cyan() << "      | " << Colors::reset();
		for (size_t i = 1; i < column; i++) {
			std::cerr << " ";
		}
		std::cerr << Colors::green() << "^" << Colors::reset() << std::endl;
	}

	void SemanticValidator::reportWarning(const IAstNode* node, const char* message) {
		if (mInferringEffect > 0) {
			return;
		}
		// A file the program only uses, installed by quadpm or with the toolchain, is not the
		// user's to fix
		if ((mIsModuleFile || mCheckingMergedFile) && mFilename && isInstalledFile(mFilename)) {
			return;
		}
		// If werror is enabled, treat warnings as errors
		if (mWerror) {
			reportError(node, message);
			return;
		}

		// Suppress warnings outside the requested lines (for REPL incremental compilation)
		if (mWarningFirstLine > 0 && node &&
				(mCheckingMergedFile || node->line() < mWarningFirstLine || node->line() > mWarningLastLine)) {
			return;
		}

		// Once each: a function value written in place before a combinator has its body walked
		// twice, on its own and where it runs
		const std::string position = (node ? std::to_string(node->line()) + ":" + std::to_string(node->column()) + ":"
										   : std::string("0:0:")) +
									 message;
		if (!mReportedErrors.insert("warning:" + std::string(mFilename ? mFilename : "") + ":" + position).second) {
			return;
		}
		if (mSharedWarnings && mFilename) {
			std::error_code ec;
			const std::string file = std::filesystem::weakly_canonical(mFilename, ec).string();
			if (!mSharedWarnings->insert((ec ? mFilename : file) + ":" + position).second) {
				return;
			}
		}

		// GCC/Clang style: filename:line:column: warning: message
		if (mFilename && node) {
			std::cerr << Colors::bold() << displayFilename() << ":" << node->line() << ":" << node->column() << ":"
					  << Colors::reset() << " ";
		} else if (mFilename) {
			std::cerr << Colors::bold() << displayFilename() << ":" << Colors::reset() << " ";
		}
		std::cerr << Colors::bold() << Colors::magenta() << "warning:" << Colors::reset() << " ";
		std::cerr << Colors::bold() << message << Colors::reset() << std::endl;

		// Print source context if available
		if (mSource && node) {
			printSourceContext(node->line(), node->column());
		}
		mWarningCount++;
	}

	void SemanticValidator::resetState(const char* filename, bool isModuleFile, bool werror) {
		mErrorCount = 0;
		mModuleParseFailed = false;
		mWarningCount = 0;
		mWerror = werror;
		mFilename = filename;
		mIsModuleFile = isModuleFile;
		mDefinedFunctions.clear();
		mFunctionSignatures.clear();
		mImportedModules.clear();
		mImportedLibraries.clear();
		mImportedLibraryFunctions.clear();
		mImportedFunctionNames.clear();
		mLoadedModuleFiles.clear();
		mModuleFunctions.clear();
		mModuleMethods.clear();
		mModuleOwnFunctions.clear();
		mMergedDeclarations.clear();
		mModuleTypeAliases.clear();
		mModuleAliases.clear();
		mAliasDeclarations.clear();
		mAliasCycles.clear();
		mModuleImportedFunctions.clear();
		mModuleLibraries.clear();
		mReportedErrors.clear();
		// Keyed by AST node, and this validator outlives the AST it was last given: a freed node's
		// address could come back as a new one's and silently suppress its check.
		mCheckedAnonFunctions.clear();
		mCallSiteSignatures.clear();
		mBareFallibleCalls.clear();

		// Extract source directory and package name from filename
		if (filename) {
			std::string fullPath(filename);
			size_t lastSlash = fullPath.find_last_of('/');
			if (lastSlash != std::string::npos) {
				mSourceDirectory = fullPath.substr(0, lastSlash);

				// Extract package name from directory structure
				// If file is math_utils/module.qd, package is "math_utils"
				// If file is just main.qd, package is "main"
				size_t secondLastSlash = mSourceDirectory.find_last_of('/');
				if (secondLastSlash != std::string::npos) {
					mCurrentPackage = mSourceDirectory.substr(secondLastSlash + 1);
				} else {
					// File is in current directory, use "main" as default
					mCurrentPackage = "main";
				}
			} else {
				mSourceDirectory = ".";
				mCurrentPackage = "main";
			}
		} else {
			mSourceDirectory = ".";
			mCurrentPackage = "main";
		}
	}

	void SemanticValidator::preCollectMainDefinitions(IAstNode* program) {
		if (mSiblingFiles.empty() && mNamespaceFiles.empty()) {
			return;
		}

		static bool debugSibling = std::getenv("QUADC_DEBUG_SIBLING") != nullptr;

		if (debugSibling) {
			std::cerr << "[DEBUG SIBLING] Pass 0: Pre-collecting main file definitions" << std::endl;
		}

		// Collect structs from main file
		std::unordered_map<std::string, bool> mainStructs;
		collectModuleStructs(program, mainStructs);
		for (const auto& s : mainStructs) {
			mDefinedStructs.insert(s.first);
			mPreCollectedStructs.insert(s.first); // Track for duplicate check bypass
		}

		// Collect struct field types and declarations
		collectModuleStructFieldTypes(program, "main", true);

		// Collect constants from main file
		std::unordered_map<std::string, bool> mainConstants;
		collectModuleConstants(program, mainConstants);
		for (const auto& c : mainConstants) {
			mDefinedConstants.insert(c.first);
			mPreCollectedConstants.insert(c.first); // Track for duplicate check bypass
		}
		collectModuleConstantValues(program, "main", true);

		// Note: We don't collect functions in pass 0 because collectDefinitions()
		// will add them later and includes duplicate checking. Functions are not needed
		// for type resolution in sibling files - only structs and constants are.

		if (debugSibling) {
			std::cerr << "[DEBUG SIBLING] After pass 0, mDefinedStructs: ";
			for (const auto& s : mDefinedStructs) {
				std::cerr << s << " ";
			}
			std::cerr << std::endl;
		}
	}

	std::vector<std::pair<std::string, const ParsedModuleAst*>> SemanticValidator::loadSiblingFiles() {
		static bool debugSibling = std::getenv("QUADC_DEBUG_SIBLING") != nullptr;

		if (debugSibling && !mSiblingFiles.empty()) {
			std::cerr << "[DEBUG SIBLING] Loading " << mSiblingFiles.size()
					  << " sibling files (pass 1: collect definitions)" << std::endl;
		}

		// Pass 1: Parse all siblings and collect definitions first
		// Sort so files with likely struct definitions (shorter names) come first
		std::vector<std::string> sortedSiblings = mSiblingFiles;
		std::sort(sortedSiblings.begin(), sortedSiblings.end(), [](const std::string& a, const std::string& b) {
			// Prefer files named after types (shorter, common patterns)
			std::filesystem::path pa(a), pb(b);
			return pa.stem().string() < pb.stem().string();
		});

		// The aliases of every sibling come before any definition, which may name one of a later file
		std::vector<ParsedModuleAst> parsedSiblings;
		for (const auto& siblingFile : sortedSiblings) {
			std::ifstream ifs(siblingFile);
			if (ifs) {
				const std::string source((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
				ParsedModuleAst parsed = parseModuleFile(source, siblingFile);
				if (parsed.root) {
					collectModuleTypeAliases(parsed.root, "main", true, siblingFile);
					parsedSiblings.push_back(std::move(parsed));
				}
			}
		}

		if (stopsAtParseErrors()) {
			return {};
		}

		for (const ParsedModuleAst& sibling : parsedSiblings) {
			const std::filesystem::path path(sibling.filePath);
			loadAliasedModules(sibling.root, path.stem().string(), false, path.parent_path().string());
			const FileScope scope(*this, sibling.filePath, sibling.source);
			expandAliasTargets(sibling.root, "main", true, "");
		}

		std::vector<std::pair<std::string, const ParsedModuleAst*>> siblingAsts;
		for (ParsedModuleAst& sibling : parsedSiblings) {
			const std::string siblingFile = sibling.filePath;
			IAstNode* moduleAstRoot = sibling.root;
			std::filesystem::path p(siblingFile);
			std::string moduleName = p.stem().string();

			if (debugSibling) {
				std::cerr << "[DEBUG SIBLING]   Pass 1: " << siblingFile << " as " << moduleName << std::endl;
			}

			// Track this module as merged
			mMergedModules.insert(moduleName);

			// Process USE statements from sibling files to load imported modules
			// This ensures modules like 'math' are available when analyzing sibling code
			for (auto* child : moduleAstRoot->children()) {
				if (child && child->type() == IAstNode::Type::USE_STATEMENT) {
					AstNodeUse* use = static_cast<AstNodeUse*>(child);
					if (debugSibling) {
						std::cerr << "[DEBUG SIBLING]     Processing use: " << use->module() << std::endl;
					}
					// Load the module if not already loaded
					if (mImportedModules.find(use->module()) == mImportedModules.end()) {
						loadModuleDefinitions(use->module(), moduleName, false,
								std::filesystem::path(siblingFile).parent_path().string());
					}
				}
			}

			// What an imported module gets besides this is for its `import` blocks, and is left
			// out on purpose: those functions are looked up by module name, and a sibling is
			// not used through one. Its own calls of them are checked by checkMergedFile.
			{
				const FileScope scope(*this, siblingFile, sibling.source);
				const std::unordered_set<std::string> imports = fileImports(moduleAstRoot);
				AliasExpansion expansion{imports, "", false};
				expandAliases(moduleAstRoot, expansion);
				registerModuleDefinitions(moduleName, moduleAstRoot, true);
			}

			// Cache the AST and source for pass 2 and type checking in pass 3c
			ParsedModuleAst& parsed = mParsedModuleAsts[siblingFile];
			parsed = std::move(sibling);
			// Add to parse order so type checking happens in Pass 3c
			mParsedModuleOrder.push_back(siblingFile);

			siblingAsts.push_back({moduleName, &parsed});
		}

		if (debugSibling && !mSiblingFiles.empty()) {
			std::cerr << "[DEBUG SIBLING] After pass 1, mDefinedStructs: ";
			for (const auto& s : mDefinedStructs) {
				std::cerr << s << " ";
			}
			std::cerr << std::endl;
		}

		return siblingAsts;
	}

	void SemanticValidator::loadNamespaceFiles() {
		mNamespacePaths.clear();
		if (mNamespaceFiles.empty()) {
			return;
		}
		const auto addPath = [this](const std::string& path) {
			std::error_code ec;
			const std::string canonical = std::filesystem::weakly_canonical(path, ec).string();
			mNamespacePaths.insert(ec ? path : canonical);
		};
		if (mFilename) {
			addPath(mFilename);
		}
		// Every alias comes before any definition, which may name one of a later file
		for (const ParsedModuleAst& file : mNamespaceFiles) {
			addPath(file.filePath);
			collectModuleTypeAliases(file.root, "main", true, file.filePath);
		}
		for (const ParsedModuleAst& file : mNamespaceFiles) {
			const std::filesystem::path path(file.filePath);
			loadAliasedModules(file.root, path.stem().string(), false, path.parent_path().string());
			const FileScope scope(*this, file.filePath, file.source);
			expandAliasTargets(file.root, "main", true, "");
		}
		for (const ParsedModuleAst& file : mNamespaceFiles) {
			const std::string moduleName = std::filesystem::path(file.filePath).stem().string();
			mMergedModules.insert(moduleName);
			for (auto* child : file.root->children()) {
				if (child && child->type() == IAstNode::Type::USE_STATEMENT) {
					loadModuleDefinitions(static_cast<AstNodeUse*>(child)->module(), moduleName, false,
							std::filesystem::path(file.filePath).parent_path().string());
				}
			}
			const FileScope scope(*this, file.filePath, file.source);
			const std::unordered_set<std::string> imports = fileImports(file.root);
			AliasExpansion expansion{imports, "", false};
			expandAliases(file.root, expansion);
			registerModuleDefinitions(moduleName, file.root, true);
			mRegisteredModuleFiles->push_back({moduleName, &file, true});
		}
	}

	void SemanticValidator::inferSignatures(IAstNode* program) {
		// Use iterative analysis until signatures converge (fixed point)
		static const int MAX_SIGNATURE_ANALYSIS_ITERATIONS = 100; // Prevent infinite loops in signature inference
		bool signaturesChanged = true;
		int iteration = 0;

		while (signaturesChanged && iteration < MAX_SIGNATURE_ANALYSIS_ITERATIONS) {
			signaturesChanged = false;

			// Store old signatures to detect changes
			auto oldSignatures = mFunctionSignatures;

			// Re-analyze all functions with current signatures
			analyzeFunctionSignatures(program);

			// Check if any signatures changed
			for (const auto& pair : mFunctionSignatures) {
				auto oldIt = oldSignatures.find(pair.first);
				if (oldIt == oldSignatures.end() || oldIt->second.produces.size() != pair.second.produces.size()) {
					signaturesChanged = true;
					break;
				}
				// Check if types differ
				for (size_t i = 0; i < pair.second.produces.size(); i++) {
					if (oldIt->second.produces[i] != pair.second.produces[i]) {
						signaturesChanged = true;
						break;
					}
				}
				if (signaturesChanged) {
					break;
				}
			}

			iteration++;
		}

		// Warn if we didn't converge
		if (iteration >= MAX_SIGNATURE_ANALYSIS_ITERATIONS) {
			std::cerr << Colors::bold() << Colors::magenta() << "Warning: " << Colors::reset()
					  << "Function signature analysis did not converge after " << MAX_SIGNATURE_ANALYSIS_ITERATIONS
					  << " iterations. Type checking may be incomplete." << std::endl;
		}
	}

	// Reference validation runs here too, not just on the main file. Without it an undefined name
	// - or a removed builtin - in a used sibling compiles silently and only shows up as a runtime
	// abort.
	//
	// The import tables hold the main file's imports; a merged file's own `use` lines were loaded
	// during the sibling pass, and its `import` blocks declared, but deliberately never added to
	// them. Bring both into scope for the duration of this file's checks so its qualified calls are
	// not misreported as missing imports, then take them back out again.
	void SemanticValidator::checkMergedFile(IAstNode* root) {
		// Merged declarations are used by their bare names, but never pass through collectDefinitions
		for (const auto* child : root->children()) {
			if (!child) {
				continue;
			}
			if (checkUsableName(child) && child->type() == IAstNode::Type::FUNCTION_DECLARATION) {
				checkParameterNames(static_cast<const AstNodeFunctionDeclaration*>(child));
			}
		}

		const auto savedLibraries = mImportedLibraries;
		const auto savedLibraryFunctions = mImportedLibraryFunctions;
		std::vector<std::string> scopedImports;
		std::unordered_set<std::string> ownEnums; // checkEnum compares these with the imports
		for (const auto* child : root->children()) {
			if (child && child->type() == IAstNode::Type::ENUM_DECLARATION) {
				ownEnums.insert(static_cast<const AstNodeEnumDeclaration*>(child)->name());
			}
		}
		// The signature each imported function's name had before, if any
		std::unordered_map<std::string, std::optional<FunctionSignature>> savedSignatures;

		for (auto* child : root->children()) {
			if (!child) {
				continue;
			}
			if (child->type() == IAstNode::Type::USE_STATEMENT) {
				const std::string& used = static_cast<AstNodeUse*>(child)->module();
				for (const std::string& n : {used, getPackageFromModuleName(used)}) {
					if (mImportedModules.insert(n).second) {
						scopedImports.push_back(n);
						if (mDefinedEnums.count(n) && !ownEnums.count(n)) {
							reportError(child, ("Module '" + n + "' conflicts with the enum '" + n +
													   "' of another file: '" + n + "::' could mean either")
													   .c_str());
						}
					}
				}
			} else if (child->type() == IAstNode::Type::IMPORT_STATEMENT) {
				auto* import = static_cast<AstNodeImport*>(child);
				for (const auto& func : import->functions()) {
					const std::string name = import->namespaceName() + "::" + func->name;
					auto it = mFunctionSignatures.find(name);
					savedSignatures.try_emplace(
							name, it != mFunctionSignatures.end() ? std::optional(it->second) : std::nullopt);
				}
				collectImportStatement(import);
			}
		}

		AliasExpansion expansion{mImportedModules, "", true};
		expandAliases(root, expansion);
		checkTypeAliases(root);
		validateReferences(root);
		for (const std::string& n : scopedImports) {
			mImportedModules.erase(n);
		}
		checkGlobalInitializers(root);
		// The `import` blocks stay in scope: a call of an imported function is typed from them
		typeCheckFunction(root);
		warnUnusedLocals(root);

		mImportedLibraries = savedLibraries;
		mImportedLibraryFunctions = savedLibraryFunctions;
		for (auto& [name, signature] : savedSignatures) {
			if (signature) {
				mFunctionSignatures[name] = std::move(*signature);
			} else {
				mFunctionSignatures.erase(name);
			}
		}
	}

	void SemanticValidator::warnUnusedLocals(const IAstNode* root) {
		const auto isGlobal = [this](const std::string& name) { return mDefinedGlobalVars.count(name) > 0; };
		std::vector<UnusedBinding> unused = findUnusedBindings(root, isGlobal);
		// warnUnusedParams has reported the parameters
		std::erase_if(unused, [](const UnusedBinding& binding) { return binding.isParameter; });
		for (const UnusedBinding& binding : unused) {
			reportWarning(binding.node, ("Unused local variable '" + binding.name + "'").c_str());
		}
	}

	void SemanticValidator::typeCheckMergedModules() {
		static bool debug = std::getenv("QUADC_DEBUG_MERGE") != nullptr;
		mCheckingMergedFile = true;
		for (const auto& filePath : mParsedModuleOrder) {
			// Skip standard library modules (they're in share/quadrate, dist/share/quadrate, or data/quadrate on Haiku)
			if (filePath.find("share/quadrate/") != std::string::npos ||
					filePath.find("data/quadrate/") != std::string::npos) {
				continue;
			}

			// Extract module name from filepath for checking against mMergedModules
			// E.g., "/path/to/physics.qd" -> "physics"
			std::string moduleName;
			size_t lastSlash = filePath.find_last_of('/');
			size_t nameStart = (lastSlash != std::string::npos) ? lastSlash + 1 : 0;
			if (filePath.size() > nameStart + 3 && filePath.substr(filePath.size() - 3) == ".qd") {
				moduleName = filePath.substr(nameStart, filePath.size() - nameStart - 3);
			}

			// Only type-check modules that are merged into main namespace
			if (!moduleName.empty() && mMergedModules.count(moduleName) > 0) {
				if (debug) {
					std::cerr << "[DEBUG] Type checking merged module: " << moduleName << " (" << filePath << ")"
							  << std::endl;
					// Dump relevant state for debugging
					std::cerr << "[DEBUG]   mDefinedStructs: ";
					for (const auto& s : mDefinedStructs) {
						std::cerr << s << " ";
					}
					std::cerr << std::endl;
					std::cerr << "[DEBUG]   mStructFieldTypes keys: ";
					for (const auto& p : mStructFieldTypes) {
						std::cerr << p.first << " ";
					}
					std::cerr << std::endl;
					std::cerr << "[DEBUG]   mStructFieldStructTypes keys: ";
					for (const auto& p : mStructFieldStructTypes) {
						std::cerr << p.first << "[";
						for (const auto& f : p.second) {
							std::cerr << f.first << ":" << f.second << " ";
						}
						std::cerr << "] ";
					}
					std::cerr << std::endl;
				}

				// Type check this merged module's AST
				auto astIt = mParsedModuleAsts.find(filePath);
				if (astIt != mParsedModuleAsts.end() && astIt->second.root) {
					// Set filename/source context so errors point to the sibling file
					const FileScope scope(*this, astIt->second.filePath, astIt->second.source);
					checkMergedFile(astIt->second.root);
				}
			}
		}
		mCheckingMergedFile = false;
	}

	size_t SemanticValidator::validate(IAstNode* program, const char* filename, bool isModuleFile, bool werror) {
		// Timing helper - only active when QUADC_TIMING is set
		static bool timing = std::getenv("QUADC_TIMING") != nullptr;
		auto timeLast = std::chrono::steady_clock::now();
		auto printTiming = [&](const char* label) {
			if (timing) {
				auto now = std::chrono::steady_clock::now();
				auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - timeLast).count();
				std::cerr << "[TIMING]   semantic/" << label << ": " << ms << "ms" << std::endl;
				timeLast = now;
			}
		};

		resetState(filename, isModuleFile, werror);

		// Directory-based namespace: load sibling files as merged modules
		// This makes symbols from sibling files available without explicit imports
		//
		// Three-pass approach to handle dependencies between sibling files:
		// Sibling pass 0: Collect definitions from main file first (so siblings can reference main file types)
		// Sibling pass 1: Parse all siblings and collect definitions (structs, functions)
		// Sibling pass 2: Validate function signatures (requires all types to be known)
		//
		// The signatures of the siblings, and of a file that a `use "file.qd"` brings in, wait until
		// everything is collected: they may name a struct of any file of the namespace.
		std::vector<RegisteredModuleFile> registered;
		mRegisteredModuleFiles = &registered;
		collectModuleTypeAliases(program, "main", true, filename ? filename : "");
		if (!mSiblingFiles.empty() || !mNamespaceFiles.empty()) {
			loadAliasedModules(program, mCurrentPackage, !mIsModuleFile);
			expandAliasTargets(program, "main", true, "");
		}
		preCollectMainDefinitions(program);
		const auto siblings = loadSiblingFiles();
		if (stopsAtParseErrors()) {
			mRegisteredModuleFiles = nullptr;
			return mErrorCount;
		}
		loadNamespaceFiles();

		// The modules come first: a type written anywhere in the file may be an alias of one
		for (auto* child : program->children()) {
			if (child && child->type() == IAstNode::Type::USE_STATEMENT) {
				collectUseStatement(static_cast<AstNodeUse*>(child));
			}
		}
		if (stopsAtParseErrors()) {
			mRegisteredModuleFiles = nullptr;
			return mErrorCount;
		}
		expandAliasTargets(program, "main", true, "");
		// A merged file's struct may name an alias of a file loaded after it, whose fields were then
		// recorded as of an unknown struct: record them again, now that every alias is known
		for (const auto& [moduleName, parsed] : siblings) {
			const FileScope scope(*this, parsed->filePath, parsed->source);
			collectModuleStructFieldTypes(parsed->root, moduleName, true);
		}
		for (const RegisteredModuleFile& file : registered) {
			if (file.mergeIntoMain) {
				const FileScope scope(*this, file.parsed->filePath, file.parsed->source);
				collectModuleStructFieldTypes(file.parsed->root, file.moduleName, true);
			}
		}
		{
			AliasExpansion expansion{mImportedModules, "", false};
			expandAliases(program, expansion);
		}

		// Pass 1: Collect all function definitions
		collectDefinitions(program);
		{
			AliasExpansion expansion{mImportedModules, "", true};
			expandAliases(program, expansion);
		}
		checkTypeAliases(program);
		mRegisteredModuleFiles = nullptr;
		for (const auto& [moduleName, parsed] : siblings) {
			const FileScope scope(*this, parsed->filePath, parsed->source);
			analyzeModuleFunctionSignatures(parsed->root, moduleName, true);
			checkTypeArgumentCounts(parsed->root, "");
		}
		for (const RegisteredModuleFile& file : registered) {
			analyzeRegisteredModule(file);
		}
		printTiming("collectDefinitions");

		checkTypeArgumentCounts(program, "");

		// Pass 2: Validate all references
		validateReferences(program);
		printTiming("validateReferences");

		// Pass 3a: Analyze function signatures (stack effects)
		inferSignatures(program);
		printTiming("analyzeFunctionSignatures");

		// Pass 3b: Type check using function signatures
		checkGlobalInitializers(program);
		typeCheckFunction(program);
		warnUnusedLocals(program);

		// Pass 3c: Type check merged module functions
		// Merged modules (local file imports that merge into main namespace) need
		// full type checking so that method calls get properly marked for the code generator.
		// We iterate in parsing order (stored in mParsedModuleOrder) which is dependency-aware:
		// modules that define structs are parsed before modules that use them.
		typeCheckMergedModules();
		printTiming("typeCheck");

		return mErrorCount;
	}

	bool SemanticValidator::isNumericType(StackValueType type) const {
		return type == StackValueType::INT || type == StackValueType::FLOAT;
	}

	std::string SemanticValidator::resolveTypeAliasChain(const std::string& typeStr) const {
		// No cycle is left in the table: breakAliasCycles
		std::string resolved = typeStr;
		for (auto alias = mTypeAliases.find(resolved); alias != mTypeAliases.end();
				alias = mTypeAliases.find(resolved)) {
			resolved = alias->second;
		}
		if (const std::string_view builtin = builtinTypeAliasTarget(resolved); !builtin.empty()) {
			resolved = builtin;
		}
		// `[]Flag` is `[]i64` when Flag is: the element resolves as a type of its own
		if (isArrayTypeName(resolved)) {
			resolved = "[]" + resolveTypeAliasChain(resolved.substr(2));
		}
		return resolved;
	}

	// Every builder of a signature -- a function or an `import` declaration, in the program or in
	// a module -- maps declared types here. Four builders each used to keep a mapping of their
	// own, and they drifted: one sent `i8` to `any`, one made `bool` a pointer, one dropped arrays.
	SemanticValidator::SignatureType SemanticValidator::signatureType(
			const std::string& written, const std::string& qualifyIn) const {
		SignatureType out;
		out.name = resolveTypeAliasChain(expandTypeAliases(written, mTypeAliases, mCurrentTypeParams));
		out.stack = stringToStackValueType(out.name);
		out.name = qualifyOwnStructs(out.name, qualifyIn, mCurrentTypeParams);
		if (out.stack == StackValueType::PTR &&
				(isStructTypeName(out.name) || isArrayTypeName(out.name) || out.name.compare(0, 3, "fn(") == 0)) {
			out.tracked = out.name;
		}
		return out;
	}

	std::string SemanticValidator::qualifyOwnStructs(
			const std::string& type, const std::string& moduleName, const std::vector<std::string>& typeParams) const {
		const auto structs = mModuleStructs.find(moduleName);
		if (moduleName.empty() || structs == mModuleStructs.end()) {
			return type;
		}
		return mapTypeNames(type, [&](const std::string& name, bool) {
			const bool own = structs->second.count(name) > 0 && !isTypeParamName(name, typeParams);
			return own ? moduleName + "::" + name : name;
		});
	}

	void SemanticValidator::addSignatureInput(
			FunctionSignature& sig, const std::string& written, const std::string& qualifyIn) const {
		const size_t index = sig.consumes.size();
		SignatureType type = signatureType(written, qualifyIn);
		sig.consumes.push_back(type.stack);
		sig.parameterTypeNames[index] = type.name;
		if (!type.tracked.empty()) {
			sig.parameterStructTypes[index] = type.tracked;
		}
	}

	void SemanticValidator::addSignatureOutput(
			FunctionSignature& sig, const std::string& written, const std::string& qualifyIn) const {
		const size_t index = sig.produces.size();
		SignatureType type = signatureType(written, qualifyIn);
		sig.produces.push_back(type.stack);
		sig.producesTypeNames[index] = type.name;
		if (!type.tracked.empty()) {
			sig.producesStructTypes[index] = type.tracked;
		}
	}

	std::string SemanticValidator::sizedIntTypeThroughAliases(const std::string& typeStr) const {
		const std::string resolved = resolveTypeAliasChain(typeStr);
		return isSizedIntType(resolved) ? resolved : std::string();
	}

	StackValueType SemanticValidator::stringToStackValueType(const std::string& typeStr) const {
		// Resolve type aliases first
		const std::string aliasTarget = resolveTypeAliasChain(typeStr);
		if (aliasTarget != typeStr) {
			return stringToStackValueType(aliasTarget);
		}
		// Array types: []i64, []f64, etc. - all map to PTR on the stack
		if (typeStr.size() > 2 && typeStr[0] == '[' && typeStr[1] == ']') {
			return StackValueType::PTR;
		}
		// Function pointer types: fn(i64 -- i64) - map to PTR on the stack
		if (typeStr.size() > 3 && typeStr.substr(0, 3) == "fn(") {
			return StackValueType::PTR;
		}
		if (typeStr == "i64") {
			return StackValueType::INT;
		}
		// An input or result of an inferred `fn { }` whose type its body does not fix
		if (typeStr == "_") {
			return StackValueType::UNKNOWN;
		}
		// Sized integer types promote to i64 on the stack.
		if (isSizedIntTypeName(typeStr)) {
			return StackValueType::INT;
		}
		if (typeStr == "f64") {
			return StackValueType::FLOAT;
		}
		if (typeStr == "d128") {
			return StackValueType::D128;
		}
		if (typeStr == "str") {
			return StackValueType::STRING;
		}
		if (typeStr == "ptr" || isNullableTypeName(typeStr)) {
			return StackValueType::PTR;
		}
		// Check if this is a type parameter (for generic functions)
		for (const auto& typeParam : mCurrentTypeParams) {
			if (typeStr == typeParam) {
				return StackValueType::TYPEVAR;
			}
		}
		// Check if this is a struct type
		if (isStructTypeName(typeStr)) {
			return StackValueType::PTR;
		}
		return StackValueType::ANY;
	}

	std::string SemanticValidator::findStructTypeByFields(
			const std::unordered_map<std::string, StackValueType>& accessedFields) const {
		if (accessedFields.empty()) {
			return "";
		}

		std::string matchingStruct;

		// Check all known struct definitions
		for (const auto& structPair : mStructFieldTypes) {
			const std::string& structName = structPair.first;
			const auto& structFields = structPair.second;

			bool allFieldsMatch = true;

			// Check if this struct has all the accessed fields (by name only, since types may be ambiguous)
			for (const auto& accessPair : accessedFields) {
				const std::string& fieldName = accessPair.first;

				// Find field in struct definition
				auto fieldIt = structFields.find(fieldName);

				if (fieldIt == structFields.end()) {
					// Field doesn't exist in this struct
					allFieldsMatch = false;
					break;
				}
			}

			if (allFieldsMatch) {
				if (matchingStruct.empty()) {
					matchingStruct = structName;
				} else {
					// Multiple structs match - ambiguous, return empty
					return "";
				}
			}
		}

		return matchingStruct;
	}

	std::string SemanticValidator::findMethodStructType(
			const std::string& concreteType, const std::string& methodName) const {
		// First try direct lookup
		auto it = mStructMethods.find(concreteType);
		if (it != mStructMethods.end() && it->second.count(methodName)) {
			return concreteType;
		}

		// Extract base type (e.g., "Box" from "Box<i64>" or "ct::Box<i64>")
		std::string baseType = concreteType;
		std::string modulePrefix;

		// Check for module prefix
		size_t colonPos = concreteType.find("::");
		size_t anglePos = concreteType.find('<');
		if (colonPos != std::string::npos && (anglePos == std::string::npos || colonPos < anglePos)) {
			modulePrefix = concreteType.substr(0, colonPos + 2);
			baseType = concreteType.substr(colonPos + 2);
		}

		// Remove generic args from base type
		anglePos = baseType.find('<');
		if (anglePos != std::string::npos) {
			baseType = baseType.substr(0, anglePos);
		}

		// A bare name is the program's own struct when it has one, and never a module's then. A
		// qualified one is that bare struct only where the module shares the program's names.
		const std::string module = modulePrefix.empty() ? "" : modulePrefix.substr(0, modulePrefix.size() - 2);
		const bool isOwnStruct = modulePrefix.empty() && mDefinedStructs.count(baseType) > 0;
		const bool sharesNames =
				mMergedModules.count(module) > 0 || (mIsModuleFile && module == mCurrentPackage) || module == "main";

		// Search for generic variants that have this method
		// Look for patterns like "BaseType<T>", "module::BaseType<T>", "BaseType<T, U>", etc.
		// Two-pass search: first look for exact prefix match, then fallback to any match
		std::string fallbackMatch;

		for (const auto& pair : mStructMethods) {
			const std::string& registeredType = pair.first;
			const auto& methods = pair.second;

			// Check if this type has the method
			if (methods.count(methodName) == 0) {
				continue;
			}

			// Check if registeredType matches our base type pattern
			std::string registeredBase = registeredType;
			std::string registeredPrefix;

			// Extract prefix from registered type
			size_t regColonPos = registeredType.find("::");
			size_t regAnglePos = registeredType.find('<');
			if (regColonPos != std::string::npos && (regAnglePos == std::string::npos || regColonPos < regAnglePos)) {
				registeredPrefix = registeredType.substr(0, regColonPos + 2);
				registeredBase = registeredType.substr(regColonPos + 2);
			}

			// Remove generic args from registered base
			regAnglePos = registeredBase.find('<');
			if (regAnglePos != std::string::npos) {
				registeredBase = registeredBase.substr(0, regAnglePos);
			}

			// Check if bases match
			if (registeredBase != baseType) {
				continue;
			}

			// Exact prefix match - return immediately
			if (!modulePrefix.empty() && modulePrefix == registeredPrefix) {
				return registeredType;
			}

			// Fallback: if we have a module prefix but registered doesn't (or vice versa)
			// Store as fallback but keep looking for exact match
			const bool sameStruct = registeredPrefix.empty() ? modulePrefix.empty() || sharesNames
															 : modulePrefix.empty() && !isOwnStruct;
			if (fallbackMatch.empty() && sameStruct) {
				fallbackMatch = registeredType;
			}
		}

		return fallbackMatch;
	}

	// A global that holds an array or a function value starts with one of its type: an array
	// literal, `[]i64` or `[10]i64`, or `&name`. Checked once every signature is known, since
	// the function an initializer names may be declared after it.
	void SemanticValidator::checkGlobalInitializers(IAstNode* program) {
		for (size_t i = 0; i < program->childCount(); i++) {
			IAstNode* child = program->child(i);
			if (!child || child->type() != IAstNode::Type::GLOBAL_VAR_DECLARATION) {
				continue;
			}
			auto* var = static_cast<AstNodeGlobalVar*>(child);
			const std::string type = resolveTypeAliasChain(var->typeName());
			const std::string prefix = "Global '" + var->name() + "' is " + var->typeName();
			IAstNode* init = var->initializerNode();
			const bool givenArray = init && init->type() == IAstNode::Type::ARRAY_LITERAL;
			const bool givenFn = init && init->type() == IAstNode::Type::FUNCTION_POINTER_REFERENCE;
			if (type.rfind("[]", 0) == 0) {
				if (!givenArray) {
					reportError(var, (prefix + ": initialize it with an array literal, such as " + type + " or [10]" +
											 type.substr(2))
											 .c_str());
					continue;
				}
				const std::string& element = static_cast<AstNodeArrayLiteral*>(init)->elementType();
				if (!element.empty() && resolveTypeAliasChain("[]" + element) != type) {
					reportError(var, (prefix + ", but its initializer makes a []" + element).c_str());
				}
			} else if (type.rfind("fn(", 0) == 0) {
				if (!givenFn) {
					reportError(var, (prefix + ": initialize it with a function, '&name'").c_str());
					continue;
				}
				const std::string& fnName = static_cast<AstNodeFunctionPointerReference*>(init)->functionName();
				auto sigIt = mFunctionSignatures.find(fnName);
				if (sigIt == mFunctionSignatures.end()) {
					reportError(var, (prefix + ", but there is no function named '" + fnName + "'").c_str());
					continue;
				}
				const std::optional<FunctionSignature> declared = parseFnTypeString(type);
				if (declared && (declared->consumes != sigIt->second.consumes ||
										declared->produces != sigIt->second.produces)) {
					reportError(var, (prefix + ", and '" + fnName + "' takes or leaves something else").c_str());
				}
			} else if ((givenArray || givenFn) && type != "any") {
				reportError(var, (prefix + ", which cannot hold " + (givenArray ? "an array" : "a function")).c_str());
			} else if (var->hasExplicitType()) {
				checkGlobalValue(var);
			}
		}
	}

	// A global that holds none of those starts with a value of its declared type. An i64 widens to an
	// f64 or a d128, as an argument does; 0 is a null `ptr`.
	void SemanticValidator::checkGlobalValue(AstNodeGlobalVar* var) {
		const std::string type = resolveTypeAliasChain(var->typeName());
		if (type == "any" || !isValidTypeName(type)) {
			return; // Holds any value, or was reported where it was declared
		}
		const StackValueType expected = stringToStackValueType(type);
		std::string given;
		bool fits = false;
		const IAstNode* init = var->initializerNode();
		if (init && init->type() == IAstNode::Type::STRUCT_CONSTRUCTION) {
			given = static_cast<const AstNodeStructConstruction*>(init)->structName();
			const std::string wanted = canonicalStructName(typeBaseName(type));
			const std::string made = canonicalStructName(given);
			fits = made == wanted || structTypesMatch(made, wanted, mMergedModules);
			if (fits) {
				// `Box<i64>` is no `Box<str>`
				given += typeArgListOf(static_cast<const AstNodeStructConstruction*>(init)->typeArgs());
				fits = fieldTypesCompatible(type, given, {});
			}
		} else if (var->sourceExpr() == "null") {
			given = "null";
			fits = expected == StackValueType::PTR;
		} else {
			const std::string value = var->value();
			const StackValueType actual = getConstantType(value);
			given = qdTypeName(actual, "", "ptr");
			int64_t integer = 0;
			if (actual != StackValueType::INT) {
				fits = actual == expected;
			} else if (expected == StackValueType::PTR) {
				fits = type == "ptr" && parseIntegerLiteral(value, integer) && integer == 0;
			} else {
				fits = expected != StackValueType::STRING;
			}
		}
		if (!fits) {
			reportTypeMismatch(var,
					"Global '" + var->name() + "' is " + var->typeName() + ", but its initializer is " + given, type,
					given);
		}
	}

} // namespace Qd
