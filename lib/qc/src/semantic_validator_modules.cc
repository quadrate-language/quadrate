#include <algorithm>
#include <chrono>
#include <climits>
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
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>
#include <unordered_set>
#include <utility>

namespace Qd {

#include "semantic_validator_internal.h"

	// Check if a type string is a known struct name (local or imported)
	// Supports both unqualified names (Response) and qualified names (http::Response)

	// Every source file of a module directory, under one namespace: the files quadc compiles
	void SemanticValidator::loadModuleDirectory(const std::string& moduleDir, const std::string& moduleName) {
		mModuleDirectories[moduleName] = moduleDir;
		// The files are equal: one may name an alias that a later one declares
		std::vector<ParsedModuleAst> files;
		for (const auto& qdFile : moduleFiles(moduleDir)) {
			std::ifstream file(qdFile);
			if (file.good() && !mParsedModuleAsts.count(qdFile)) {
				std::stringstream buffer;
				buffer << file.rdbuf();
				ParsedModuleAst parsed = parseModuleFile(buffer.str(), qdFile);
				if (parsed.root) {
					collectModuleTypeAliases(parsed.root, moduleName, false, qdFile);
					files.push_back(std::move(parsed));
				}
			}
		}
		for (const ParsedModuleAst& parsed : files) {
			loadAliasedModules(parsed.root, moduleName, false, moduleDir);
			const FileScope scope(*this, parsed.filePath, parsed.source);
			expandAliasTargets(parsed.root, moduleName, false, moduleName);
		}
		// What a file of the module uses is another module, complete before this one goes on
		std::vector<RegisteredModuleFile>* const outer = std::exchange(mRegisteredModuleFiles, nullptr);
		collectParsedModules(moduleName, std::move(files), false);
		mRegisteredModuleFiles = outer;
	}

	ParsedModuleAst SemanticValidator::parseModuleFile(const std::string& source, const std::string& filePath) {
		// Timing helper - only active when QUADC_TIMING is set
		static const bool timing = std::getenv("QUADC_TIMING") != nullptr;
		const auto start = std::chrono::steady_clock::now();
		ParsedModuleAst parsed;
		parsed.ast = std::make_unique<Ast>();
		parsed.ast->setAllowUnsetEnv(mAllowUnsetEnv);
		parsed.root = parsed.ast->generate(source.c_str(), false, filePath.c_str());
		if (timing) {
			const auto elapsed = std::chrono::steady_clock::now() - start;
			std::cerr << "[TIMING]     parseModule/astGenerate: "
					  << std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count() << "ms (" << filePath
					  << ")" << std::endl;
		}
		parsed.source = source;
		parsed.filePath = filePath;
		if (parsed.ast->hasErrors()) {
			mModuleParseFailed = true;
			const FileScope scope(*this, parsed.filePath, parsed.source);
			for (const ErrorInfo& error : parsed.ast->getErrors()) {
				reportErrorAt(error.line, error.column, error.message.c_str(), nullptr);
			}
		}
		return parsed;
	}

	void SemanticValidator::loadModuleDefinitions(const std::string& moduleName, const std::string& currentPackage,
			bool reportErrors, const std::string& importerDirectory) {
		// Check for circular dependency
		for (size_t i = 0; i < mModuleDependencyChain.size(); i++) {
			if (mModuleDependencyChain[i] == moduleName) {
				// Found circular dependency - build error message showing the cycle
				std::string errorMsg = "Circular module dependency detected: ";
				for (size_t j = i; j < mModuleDependencyChain.size(); j++) {
					errorMsg += mModuleDependencyChain[j];
					errorMsg += " -> ";
				}
				errorMsg += moduleName;
				reportError(errorMsg.c_str());
				return;
			}
		}

		// Check if we've already loaded this specific file (prevent duplicate loads)
		if (mLoadedModuleFiles.count(moduleName)) {
			return;
		}
		mLoadedModuleFiles.insert(moduleName);

		// Add to dependency chain
		mModuleDependencyChain.push_back(moduleName);

		// RAII-style cleanup: ensure we pop from dependency chain when function exits
		struct ChainGuard {
			std::vector<std::string>& chain;

			ChainGuard(std::vector<std::string>& c) : chain(c) {
			}

			~ChainGuard() {
				if (!chain.empty()) {
					chain.pop_back();
				}
			}
		} guard(mModuleDependencyChain);

		// Check if this is a direct file import (ends with .qd)
		bool isDirectFile = moduleName.size() >= 3 && moduleName.substr(moduleName.size() - 3) == ".qd";

		std::string effectiveModuleName;
		// Track if this is a local file import that should merge into main namespace
		bool mergeIntoMain = false;
		if (isDirectFile) {
			// For .qd file imports from top-level files, derive package name from filename
			// For intra-module imports (inside a module's USE statements), use the current package name
			// We detect intra-module imports by checking:
			//   - mIsModuleFile: we're compiling a module.qd directly
			//   - mModuleDependencyChain not empty: we're processing nested imports from within a module
			//     (the chain contains module names, not just directory-derived package names)
			// Note: currentPackage alone is not sufficient because it's also set from directory names
			// The dependency chain already includes the current module (added by guard above),
			// so we check if size > 1 to see if there's a parent module context
			// quadc re-validates every imported .qd outside the main file's directory on its
			// own, with isModuleFile set. A `use` written directly in that file is the same
			// statement the main-file pass reads, so it has to mean the same thing: the file
			// gets a namespace from its own name and its definitions come into scope
			// unqualified. Treating it as an intra-module import instead collapsed it into the
			// enclosing directory's package, so `use "../ffi/sdl.qd"` left `sdl::Init` with no
			// known stack effect and every call to it reported a bogus underflow — in that pass
			// only. Nested imports (chain > 1) keep the old intra-module behaviour.
			bool isRootOfModulePass = mIsModuleFile && mModuleDependencyChain.size() == 1;
			bool isIntraModuleImport = (mIsModuleFile || mModuleDependencyChain.size() > 1) && !isRootOfModulePass;
			if (!isIntraModuleImport) {
				effectiveModuleName = getPackageFromModuleName(moduleName);
				mergeIntoMain = true; // Mark for merging into main namespace
			} else {
				// Check if the importing module was itself merged - if so, propagate merge status
				// This allows transitive .qd file imports from merged modules to also be merged
				if (mMergedModules.count(currentPackage) > 0) {
					effectiveModuleName = getPackageFromModuleName(moduleName);
					mergeIntoMain = true; // Transitive merge
				} else {
					// Regular intra-module import - use the current package name
					effectiveModuleName = currentPackage;
				}
			}
		} else {
			effectiveModuleName = moduleName;
		}

		Qd::ModuleSearch search;
		search.sourceDir = mProgramDirectory.empty() ? mSourceDirectory : mProgramDirectory;
		search.includePaths = mIncludePaths;
		search.versionPins = mModuleVersionPins;

		if (isDirectFile) {
			// A file is found beside the file that wrote the `use` first, then beside the module
			// that file belongs to. The importer's own directory has to come first: a file
			// reached as `use "qd/r_sky.qd"` from a main file one level up writes
			// `use "tables.qd"` meaning its sibling, not a `tables.qd` next to main.
			const std::string parentDir =
					mModuleDirectories.count(currentPackage) ? mModuleDirectories[currentPackage] : mSourceDirectory;
			search.sourceDir = importerDirectory.empty() ? parentDir : importerDirectory;
			search.fileSearchDirs = {parentDir};
			const std::string path = findModuleFile(moduleName, search);
			if (!path.empty()) {
				std::ifstream file(path);
				std::stringstream buffer;
				buffer << file.rdbuf();
				parseModuleAndCollectFunctions(effectiveModuleName, buffer.str(), path, mergeIntoMain);
				return;
			}
		} else {
			const Qd::ModuleLocation location = findModule(moduleName, search);
			if (!location.ambiguous.empty()) {
				if (reportErrors) {
					const std::string packages = packagesDirectory();
					std::string errorMsg = "Ambiguous module '" + moduleName +
										   "': multiple installed packages claim this namespace.\n"
										   "Use full path import to disambiguate:\n";
					for (const auto& claim : location.ambiguous) {
						std::string relative = std::filesystem::path(claim).lexically_relative(packages).string();
						errorMsg += "  use " + relative.substr(0, relative.find('@')) + "\n";
					}
					reportError(errorMsg.c_str());
				}
				return;
			}
			if (!location.directory.empty()) {
				// A full-path import's words go under the namespace its qd.json declares
				if (location.namespaceName != moduleName) {
					mImportedModules.insert(location.namespaceName);
				}
				loadModuleDirectory(location.directory, location.namespaceName);
				return;
			}
		}

		// Module file doesn't exist anywhere
		// Only report error if reportErrors is true (top-level import from user code)
		// Nested imports from other modules silently skip (might be found via different paths)
		if (reportErrors) {
			if (isDirectFile) {
				std::string errorMsg = "File '";
				errorMsg += moduleName;
				errorMsg += "': No such file or directory";
				reportError(errorMsg.c_str());
			} else {
				// A directory of that name with no .qd files in it is found but not a module
				bool foundDirectoryWithoutModuleFile = false;
				std::string directoryPath;
				std::vector<std::string> candidates = {mSourceDirectory + "/" + moduleName};
				for (const auto& root : moduleRoots()) {
					candidates.push_back(root + "/" + moduleName);
				}
				for (const auto& candidate : candidates) {
					std::error_code ec;
					if (std::filesystem::is_directory(candidate, ec)) {
						foundDirectoryWithoutModuleFile = true;
						directoryPath = candidate;
						break;
					}
				}

				std::string errorMsg;
				if (foundDirectoryWithoutModuleFile) {
					errorMsg = "Module '";
					errorMsg += moduleName;
					errorMsg += "' directory found at '";
					errorMsg += directoryPath;
					errorMsg += "', but it does not contain any .qd files.\n";
					errorMsg += "Module directories must contain at least one .qd file.\n";
					errorMsg += "Either create '";
					errorMsg += directoryPath;
					errorMsg += "/";
					errorMsg += moduleName;
					errorMsg += ".qd' or use a direct file import like: use \"";
					errorMsg += moduleName;
					errorMsg += "/filename.qd\"";
				} else {
					errorMsg = "Module '";
					errorMsg += moduleName;
					errorMsg += "' not found in any search path";
				}
				reportError(errorMsg.c_str());
			}
		}
	}

	void SemanticValidator::parseModuleAndCollectFunctions(
			const std::string& moduleName, const std::string& source, const std::string& filePath, bool mergeIntoMain) {
		// Skip if already cached (prevents double-parsing of sibling files), or given to the validator
		if (mParsedModuleAsts.count(filePath) > 0 || mNamespacePaths.count(filePath) > 0) {
			return;
		}

		ParsedModuleAst parsed = parseModuleFile(source, filePath);
		if (!parsed.root) {
			// Failed to parse - skip silently
			return;
		}
		collectModuleTypeAliases(parsed.root, moduleName, mergeIntoMain, filePath);
		std::vector<ParsedModuleAst> files;
		files.push_back(std::move(parsed));
		collectParsedModules(moduleName, std::move(files), mergeIntoMain);
	}

	void SemanticValidator::collectParsedModules(
			const std::string& moduleName, std::vector<ParsedModuleAst>&& files, bool mergeIntoMain) {
		std::vector<RegisteredModuleFile> registered;
		const bool isOutermost = mRegisteredModuleFiles == nullptr;
		if (isOutermost) {
			mRegisteredModuleFiles = &registered;
		}
		for (ParsedModuleAst& parsed : files) {
			registerParsedModule(moduleName, std::move(parsed), mergeIntoMain);
		}
		// A file brought in by a `use "file.qd"` is left to the load that reached it
		if (isOutermost) {
			mRegisteredModuleFiles = nullptr;
			if (stopsAtParseErrors()) {
				return;
			}
			for (const RegisteredModuleFile& file : registered) {
				analyzeRegisteredModule(file);
			}
		}
	}

	void SemanticValidator::registerParsedModule(
			const std::string& moduleName, ParsedModuleAst&& parsed, bool mergeIntoMain) {
		// The cache keeps the AST for the module loop, and is what says the file is loaded: another
		// file of the module may have brought it in with a `use`
		const std::string filePath = parsed.filePath;
		const auto [cached, added] = mParsedModuleAsts.try_emplace(filePath, std::move(parsed));
		if (!added) {
			return;
		}
		// Track parsing order for dependency-aware type checking
		mParsedModuleOrder.push_back(filePath);
		// A nested load may rehash the map, which leaves its elements where they are
		const std::string& source = cached->second.source;
		IAstNode* moduleAstRoot = cached->second.root;

		// Track this module as merged BEFORE processing nested imports
		// This allows nested .qd file imports to check if their importer was merged
		if (mergeIntoMain) {
			mMergedModules.insert(moduleName);
		}

		// Process USE statements in the module first (to load .qd file imports)
		// We need to recursively collect definitions, including from imported .qd files
		std::string moduleDirectory;
		if (!filePath.empty()) {
			moduleDirectory = std::filesystem::path(filePath).parent_path().string();
		}
		for (auto* child : moduleAstRoot->children()) {
			if (child && child->type() == IAstNode::Type::USE_STATEMENT) {
				AstNodeUse* use = static_cast<AstNodeUse*>(child);
				// Recursively load this module/file with the current module as context
				// Pass false for reportErrors since this is a nested import
				loadModuleDefinitions(use->module(), moduleName, false, moduleDirectory);
			}
		}

		{
			const FileScope scope(*this, filePath, source);
			const std::string ownModule = mergeIntoMain ? "" : moduleName;
			expandAliasTargets(moduleAstRoot, moduleName, mergeIntoMain, ownModule);
			const ModuleAliasScope aliases(*this, moduleName, mergeIntoMain);
			const std::unordered_set<std::string> imports = fileImports(moduleAstRoot);
			AliasExpansion expansion{imports, ownModule, false};
			expandAliases(moduleAstRoot, expansion);
			registerModuleDefinitions(moduleName, moduleAstRoot, mergeIntoMain);
		}
		mRegisteredModuleFiles->push_back({moduleName, &cached->second, mergeIntoMain});
	}

	void SemanticValidator::analyzeRegisteredModule(const RegisteredModuleFile& file) {
		const std::string& moduleName = file.moduleName;
		IAstNode* moduleAstRoot = file.parsed->root;

		// Collect public imported functions from the module
		std::unordered_map<std::string, ImportedFunctionInfo> moduleImports;
		collectModuleImportedFunctions(moduleAstRoot, moduleName, moduleImports);

		// A bare name the module declares itself is its own function, and so is module::name
		for (const std::string& name : mModuleOwnFunctions[moduleName]) {
			moduleImports.erase(name);
		}

		// ... and reject the module's own bodies calling them without the module name.
		checkModuleUnqualifiedImportCalls(moduleAstRoot, moduleName, moduleImports);

		// Store the collected imported functions
		if (mModuleImportedFunctions.find(moduleName) != mModuleImportedFunctions.end()) {
			// Merge: add new imported functions to existing map
			for (const auto& imp : moduleImports) {
				mModuleImportedFunctions[moduleName][imp.first] = imp.second;
			}
		} else {
			// Create new entry
			mModuleImportedFunctions[moduleName] = moduleImports;
		}

		// Analyze function signatures for module functions
		// We use a simplified analysis since we don't need iterative convergence for modules
		const FileScope scope(*this, file.parsed->filePath, file.parsed->source);
		const ModuleAliasScope aliases(*this, moduleName, file.mergeIntoMain);
		if (!file.mergeIntoMain) {
			qualifyStructFieldTypes(moduleAstRoot, moduleName);
		}
		analyzeModuleFunctionSignatures(moduleAstRoot, moduleName, file.mergeIntoMain);
		checkTypeArgumentCounts(moduleAstRoot, file.mergeIntoMain ? "" : moduleName);
	}

	void SemanticValidator::qualifyStructFieldTypes(const IAstNode* root, const std::string& moduleName) {
		for (size_t i = 0; i < root->childCount(); i++) {
			const IAstNode* child = root->child(i);
			if (!child || child->type() != IAstNode::Type::STRUCT_DECLARATION) {
				continue;
			}
			const auto* decl = static_cast<const AstNodeStructDeclaration*>(child);
			const auto fields = mStructFieldStructTypes.find(moduleName + "::" + decl->name());
			if (fields == mStructFieldStructTypes.end()) {
				continue;
			}
			for (auto& [field, type] : fields->second) {
				type = qualifyOwnStructs(type, moduleName, decl->typeParams());
			}
		}
	}

	void SemanticValidator::registerModuleDefinitions(
			const std::string& moduleName, IAstNode* root, bool mergeIntoMain) {
		if (mergeIntoMain) {
			noteMergedDeclarations(root);
		}
		// A module can be several files, each adding to the same entries. The entry is created even
		// when the file defines nothing: its absence means the module failed to load.
		auto& ownFunctions = mModuleOwnFunctions[moduleName];
		for (auto* child : root->children()) {
			if (child && child->type() == IAstNode::Type::FUNCTION_DECLARATION) {
				auto* func = static_cast<AstNodeFunctionDeclaration*>(child);
				if (!func->hasReceiver()) {
					ownFunctions.insert(func->name());
				}
			}
		}
		std::unordered_map<std::string, bool> functions;
		collectModuleFunctions(root, ownFunctions, functions);
		auto& moduleFunctions = mModuleFunctions[moduleName];
		for (const auto& [name, isPublic] : functions) {
			moduleFunctions[name] = isPublic;
		}

		std::unordered_map<std::string, bool> constants;
		collectModuleConstants(root, constants);
		auto& moduleConstants = mModuleConstants[moduleName];
		for (const auto& [name, isPublic] : constants) {
			moduleConstants[name] = isPublic;
			if (mergeIntoMain) {
				mDefinedConstants.insert(name);
				// Lets the program shadow the constant. No effect for a directory sibling: the
				// program's constants are all in mPreCollectedConstants then, which allows the same.
				mMergedImportedConstants.insert(name);
			}
		}
		collectModuleConstantValues(root, moduleName, mergeIntoMain);

		std::unordered_map<std::string, bool> structs;
		collectModuleStructs(root, structs);
		auto& moduleStructs = mModuleStructs[moduleName];
		for (const auto& [name, isPublic] : structs) {
			moduleStructs[name] = isPublic;
			if (mergeIntoMain) {
				mDefinedStructs.insert(name);
			}
		}
		collectModuleStructFieldTypes(root, moduleName, mergeIntoMain);

		// Merged functions, enums and `var`s are used by their bare names, with no module:: prefix.
		// An `import` block's functions are not: they keep the namespace the block gives them.
		if (mergeIntoMain) {
			for (auto* child : root->children()) {
				if (!child) {
					continue;
				}
				if (child->type() == IAstNode::Type::FUNCTION_DECLARATION) {
					// A method goes by its mangled name, as in the program's own file: its bare name is
					// free for a function, constant or local.
					auto* func = static_cast<AstNodeFunctionDeclaration*>(child);
					mDefinedFunctions.insert(
							func->hasReceiver() ? func->receiverType() + "::" + func->name() : func->name());
				} else if (child->type() == IAstNode::Type::IMPORT_STATEMENT) {
					auto* import = static_cast<AstNodeImport*>(child);
					for (const auto& func : import->functions()) {
						mImportedFunctionNames.try_emplace(func->name, import->namespaceName() + "::" + func->name);
					}
				} else if (child->type() == IAstNode::Type::ENUM_DECLARATION) {
					mDefinedEnums.insert(static_cast<AstNodeEnumDeclaration*>(child)->name());
				} else if (child->type() == IAstNode::Type::GLOBAL_VAR_DECLARATION) {
					auto* varNode = static_cast<AstNodeGlobalVar*>(child);
					if (!noteGlobalVar(varNode)) {
						continue;
					}
					mDefinedGlobalVars.insert(varNode->name());
					mGlobalVarTypes[varNode->name()] = varNode->typeName();
				}
			}
		}

		collectModuleMethods(root, moduleName, mergeIntoMain);
	}

	void SemanticValidator::collectModuleFunctions(IAstNode* node, const std::unordered_set<std::string>& ownFunctions,
			std::unordered_map<std::string, bool>& functions) {
		if (!node) {
			return;
		}

		// If this is a function declaration, add it with its visibility. A method is not one, and
		// may share a function's name: collectModuleMethods has those.
		if (node->type() == IAstNode::Type::FUNCTION_DECLARATION) {
			AstNodeFunctionDeclaration* func = static_cast<AstNodeFunctionDeclaration*>(node);
			if (!func->hasReceiver()) {
				functions[func->name()] = func->isPublic();
			}
		}
		// If this is an import statement, add imported functions, except where the module's own
		// function has the name
		else if (node->type() == IAstNode::Type::IMPORT_STATEMENT) {
			AstNodeImport* import = static_cast<AstNodeImport*>(node);
			const auto& importedFuncs = import->functions();
			for (const auto& func : importedFuncs) {
				if (ownFunctions.count(func->name) == 0) {
					functions[func->name] = func->isPublic;
				}
			}
		}

		// Recursively process children
		for (auto* child : node->children()) {
			collectModuleFunctions(child, ownFunctions, functions);
		}
	}

	void SemanticValidator::collectModuleConstants(IAstNode* node, std::unordered_map<std::string, bool>& constants) {
		if (!node) {
			return;
		}

		// If this is a constant declaration, add it with its visibility
		if (node->type() == IAstNode::Type::CONSTANT_DECLARATION) {
			AstNodeConstant* constNode = static_cast<AstNodeConstant*>(node);
			constants[constNode->name()] = constNode->isPublic();
		}

		// If this is an enum declaration, add variants as scoped constants
		if (node->type() == IAstNode::Type::ENUM_DECLARATION) {
			AstNodeEnumDeclaration* enumNode = static_cast<AstNodeEnumDeclaration*>(node);
			for (const auto& variant : enumNode->variants()) {
				std::string scopedName = enumNode->name() + "::" + variant.name;
				constants[scopedName] = enumNode->isPublic();
			}
		}

		// Recursively process children
		for (auto* child : node->children()) {
			collectModuleConstants(child, constants);
		}
	}

	void SemanticValidator::collectModuleStructs(IAstNode* node, std::unordered_map<std::string, bool>& structs) {
		if (!node) {
			return;
		}

		// If this is a struct declaration, add it with its visibility
		if (node->type() == IAstNode::Type::STRUCT_DECLARATION) {
			AstNodeStructDeclaration* structNode = static_cast<AstNodeStructDeclaration*>(node);
			structs[structNode->name()] = structNode->isPublic();
		}

		// Recursively process children
		for (auto* child : node->children()) {
			collectModuleStructs(child, structs);
		}
	}

	void SemanticValidator::collectModuleMethods(IAstNode* node, const std::string& moduleName, bool mergeIntoMain) {
		if (!node) {
			return;
		}

		// If this is a function declaration with a receiver, it's a struct method
		if (node->type() == IAstNode::Type::FUNCTION_DECLARATION) {
			AstNodeFunctionDeclaration* func = static_cast<AstNodeFunctionDeclaration*>(node);
			if (func->hasReceiver()) {
				std::string structType = func->receiverType();
				std::string methodName = func->name();
				bool isPublic = func->isPublic();

				// Register in mStructMethods with qualified struct type
				// so method resolution works: "moduleName::StructType" -> methodName -> isPublic
				std::string qualifiedStructType = moduleName + "::" + structType;
				mStructMethods[qualifiedStructType][methodName] = isPublic;
				mStructMethodDecls[qualifiedStructType][methodName] = func;

				// A merged file's struct goes by its bare name too. Another module's does not: the
				// program may have a struct of that name.
				if (mergeIntoMain) {
					mStructMethods[structType][methodName] = isPublic;
					mStructMethodDecls[structType][methodName] = func;
				}

				bool& anyPublic = mModuleMethods[moduleName][methodName];
				anyPublic = anyPublic || isPublic;
			}
		}

		// Recursively process children
		for (auto* child : node->children()) {
			collectModuleMethods(child, moduleName, mergeIntoMain);
		}
	}

	void SemanticValidator::collectModuleStructFieldTypes(
			IAstNode* node, const std::string& moduleName, bool mergeIntoMain) {
		if (!node) {
			return;
		}

		// If this is a struct declaration, collect its field types and store the declaration
		if (node->type() == IAstNode::Type::STRUCT_DECLARATION) {
			AstNodeStructDeclaration* structDecl = static_cast<AstNodeStructDeclaration*>(node);
			// Use qualified key for module structs (e.g., "vec2::Vec2")
			std::string qualifiedName = moduleName + "::" + structDecl->name();
			std::string unqualifiedName = structDecl->name();
			mModuleStructDeclarations[qualifiedName] = structDecl;
			// For local file imports that merge into main namespace, also register with unqualified name
			if (mergeIntoMain) {
				mModuleStructDeclarations[unqualifiedName] = structDecl;
				// Also register in mStructDeclarations for direct unqualified lookup
				mStructDeclarations[unqualifiedName] = structDecl;
			}
			std::vector<std::string> keys{qualifiedName};
			// For local file imports that merge into main namespace, also register with unqualified name
			if (mergeIntoMain) {
				keys.push_back(unqualifiedName);
			}
			// Sibling files that merge into main share its namespace, so their names stay as written
			const std::string qualifyIn = moduleName != "main" && !mergeIntoMain ? moduleName : std::string();
			if (!collectStructFields(structDecl, keys, qualifyIn)) {
				return;
			}
		}

		// Recursively process children
		for (auto* child : node->children()) {
			collectModuleStructFieldTypes(child, moduleName, mergeIntoMain);
		}
	}

	bool SemanticValidator::collectStructFields(
			AstNodeStructDeclaration* structDecl, const std::vector<std::string>& keys, const std::string& qualifyIn) {
		std::unordered_map<std::string, StackValueType> fieldTypes;
		std::vector<std::string> fieldOrder;
		std::unordered_set<std::string> seenFieldNames;
		const auto& structTypeParams = structDecl->typeParams();

		// The program's structs are recorded before its sibling files' aliases are known, and again
		// after: nothing of what a field was first taken for may stay
		for (const auto& key : keys) {
			mStructFieldStructTypes.erase(key);
			mStructNullableFields.erase(key);
			mStructFieldsWithDefaults.erase(key);
		}

		for (const auto& field : structDecl->fields()) {
			if (isReservedKeyword(field->name())) {
				std::string errorMsg = "'" + field->name() +
									   "' is a reserved keyword and cannot be used as a field name in struct '" +
									   structDecl->name() + "'";
				reportError(field.get(), errorMsg.c_str());
				return false;
			}
			if (!seenFieldNames.insert(field->name()).second) {
				std::string errorMsg =
						"Duplicate field name '" + field->name() + "' in struct '" + structDecl->name() + "'";
				reportError(field.get(), errorMsg.c_str());
				return false;
			}
			fieldOrder.push_back(field->name());

			const std::string typeName =
					resolveTypeAliasChain(expandTypeAliases(field->typeName(), mTypeAliases, structTypeParams));
			const auto qualify = [&](const std::string& name) {
				return qualifyIn.empty() || name.find("::") != std::string::npos ? name : qualifyIn + "::" + name;
			};
			StackValueType fieldType = StackValueType::UNKNOWN;
			std::string tracked;
			bool isNullableField = false;
			const bool isOwnTypeParam = isTypeParamName(typeName, structTypeParams);
			if (typeName == "f64") {
				fieldType = StackValueType::FLOAT;
			} else if (typeName == "d128") {
				fieldType = StackValueType::D128;
			} else if (typeName == "i64" || isSizedIntTypeName(typeName)) {
				// Sized integer fields widen to INT on the stack: their size lives in memory
				fieldType = StackValueType::INT;
			} else if (typeName == "str") {
				fieldType = StackValueType::STRING;
			} else if (isNullableTypeName(typeName)) {
				// `next:?Node` holds a Node or `null`: a pointer on the stack, and what is read
				// out of it is a Node. Dropping the name is what left a method call on
				// `n <<next` unresolvable.
				fieldType = StackValueType::PTR;
				tracked = qualify(withoutNullable(typeName));
				isNullableField = true;
			} else if (typeName == "ptr") {
				// A plain `ptr` field used to record no type at all, which left the field
				// unchecked: `struct C { data:ptr }` accepted `C { data = [1 2 3] }`, and the
				// array then reached every raw-buffer function through `c <<data`. Recording
				// it makes the field say what it is, so the same rule a declared `ptr`
				// parameter gets applies here.
				fieldType = StackValueType::PTR;
				tracked = "ptr";
			} else if (isArrayTypeName(typeName) || typeName.compare(0, 3, "fn(") == 0) {
				fieldType = StackValueType::PTR;
				tracked = typeName;
			} else if (isOwnTypeParam || looksLikeStructType(typeName)) {
				// An unqualified struct name in a module is that module's struct: "ControlPoint" in
				// module "spline" is "spline::ControlPoint". Not so a struct's own type parameter --
				// qualifying `U` in `struct Pair<T, U>` to `ct::U` stopped it being recognised as a
				// parameter, and constructing a `Pair<i64, str>` was rejected with "Field 'second'
				// expects ct::U, but got string".
				fieldType = StackValueType::PTR;
				tracked = isOwnTypeParam ? typeName : qualify(typeName);
			}
			fieldTypes[field->name()] = fieldType;

			for (const auto& key : keys) {
				if (!tracked.empty()) {
					mStructFieldStructTypes[key][field->name()] = tracked;
				}
				if (isNullableField) {
					mStructNullableFields[key].insert(field->name());
				}
				if (field->hasDefaultValue()) {
					mStructFieldsWithDefaults[key].insert(field->name());
				}
			}
		}
		for (const auto& key : keys) {
			mStructFieldTypes[key] = fieldTypes;
			mStructFieldOrder[key] = fieldOrder;
		}
		return true;
	}

	void SemanticValidator::collectModuleImportedFunctions(IAstNode* node, const std::string& moduleName,
			std::unordered_map<std::string, ImportedFunctionInfo>& imports) {
		if (!node) {
			return;
		}

		// If this is an import statement, collect public imported functions
		if (node->type() == IAstNode::Type::IMPORT_STATEMENT) {
			AstNodeImport* import = static_cast<AstNodeImport*>(node);
			const std::string& library = import->library();
			const std::string& importNamespace = import->namespaceName();
			mModuleLibraries[moduleName].insert(library);

			for (const auto& func : import->functions()) {
				if (func->isPublic) {
					ImportedFunctionInfo info;
					info.library = library;
					info.importNamespace = importNamespace;
					info.cFunctionName = func->name;
					info.throws = func->throws;
					imports[func->name] = info;
				}
			}
		}

		// Recursively process children
		for (auto* child : node->children()) {
			collectModuleImportedFunctions(child, moduleName, imports);
		}
	}

	// Reports a bare reference to one of this module's own imported functions.
	//
	// Inside the module that declares the import, `c is_digit` reads as the natural spelling,
	// but it does not resolve to the import. Nothing modelled its stack effect, so the call
	// left an extra value behind: `c is_digit if { ... }` in unicode.qd consumed that instead
	// of the result and always took the true branch, and digit_value answered 17 for 'A'
	// rather than -1. No diagnostic, wrong data.
	//
	// The module's own bodies are not run through typeCheckBlock when a program imports it,
	// which is why this is a walk of its own rather than a case in the type checker. It is a
	// purely syntactic match: only a name declared in this module's import block counts, and
	// the qualified form is a SCOPED_IDENTIFIER, so it never matches here.
	void SemanticValidator::checkModuleUnqualifiedImportCalls(IAstNode* node, const std::string& moduleName,
			const std::unordered_map<std::string, ImportedFunctionInfo>& imports) {
		if (!node || imports.empty()) {
			return;
		}

		// An import block declares the names; it does not call them.
		if (node->type() == IAstNode::Type::IMPORT_STATEMENT) {
			return;
		}

		if (node->type() == IAstNode::Type::IDENTIFIER || node->type() == IAstNode::Type::INSTRUCTION) {
			const std::string& name = (node->type() == IAstNode::Type::IDENTIFIER)
											  ? static_cast<AstNodeIdentifier*>(node)->name()
											  : static_cast<AstNodeInstruction*>(node)->name();
			if (imports.find(name) != imports.end()) {
				// Reported without a node, on the file being compiled: the position belongs to the
				// module's source, so the module and line go in the text instead.
				std::string err = "in module '";
				err += moduleName;
				err += "' (line ";
				err += std::to_string(node->line());
				err += "): '";
				err += name;
				err += "' is imported by that module and must be called as '";
				err += moduleName;
				err += "::";
				err += name;
				err += "'. An unqualified call does not resolve to the import, and leaves the stack wrong "
					   "rather than failing";
				reportError(err.c_str());
			}
		}

		for (auto* child : node->children()) {
			checkModuleUnqualifiedImportCalls(child, moduleName, imports);
		}
	}

	void SemanticValidator::collectModuleConstantValues(
			IAstNode* node, const std::string& moduleName, bool mergeIntoMain) {
		if (!node) {
			return;
		}

		// If this is a constant declaration, store its value
		if (node->type() == IAstNode::Type::CONSTANT_DECLARATION) {
			AstNodeConstant* constNode = static_cast<AstNodeConstant*>(node);
			std::string qualifiedName = moduleName + "::" + constNode->name();
			mModuleConstantValues[qualifiedName] = constNode->value();
			// For local file imports that merge into main namespace, also register with unqualified name
			if (mergeIntoMain) {
				mModuleConstantValues[constNode->name()] = constNode->value();
				// Also register in mConstantValues for direct unqualified lookup
				mConstantValues[constNode->name()] = constNode->value();
			}
		}

		// If this is an enum declaration, store variant values
		if (node->type() == IAstNode::Type::ENUM_DECLARATION) {
			AstNodeEnumDeclaration* enumNode = static_cast<AstNodeEnumDeclaration*>(node);
			// A case label inside the module spells the enum bare; one outside spells it
			// module-qualified. Record both so the exhaustiveness check finds it either way.
			std::vector<std::string>& bare = mEnumVariants[enumNode->name()];
			std::vector<std::string>& qualified = mEnumVariants[moduleName + "::" + enumNode->name()];
			bare.clear();
			qualified.clear();
			for (const auto& variant : enumNode->variants()) {
				std::string scopedName = enumNode->name() + "::" + variant.name;
				std::string qualifiedName = moduleName + "::" + scopedName;
				mModuleConstantValues[qualifiedName] = std::to_string(variant.value);
				bare.push_back(variant.name);
				qualified.push_back(variant.name);
				if (mergeIntoMain) {
					mModuleConstantValues[scopedName] = std::to_string(variant.value);
					mConstantValues[scopedName] = std::to_string(variant.value);
				}
			}
		}

		// Recursively process children
		for (auto* child : node->children()) {
			collectModuleConstantValues(child, moduleName, mergeIntoMain);
		}
	}

	void SemanticValidator::analyzeModuleFunctionSignatures(
			IAstNode* node, const std::string& moduleName, bool mergeIntoMain) {
		if (!node) {
			return;
		}

		// Each function's signature, from what it declares
		if (node->type() == IAstNode::Type::FUNCTION_DECLARATION) {
			AstNodeFunctionDeclaration* func = static_cast<AstNodeFunctionDeclaration*>(node);

			// Set current type params for generic functions
			mCurrentTypeParams = func->typeParams();
			// Also include receiver type params if this is a method on a generic struct
			if (func->hasReceiverTypeParams()) {
				for (const auto& tp : func->receiverTypeParams()) {
					// Only add if not already in type params
					if (std::find(mCurrentTypeParams.begin(), mCurrentTypeParams.end(), tp) ==
							mCurrentTypeParams.end()) {
						mCurrentTypeParams.push_back(tp);
					}
				}
			}

			for (const auto& paramNode : func->inputParameters()) {
				AstNodeParameter* param = static_cast<AstNodeParameter*>(paramNode.get());
				if (!isValidTypeName(param->typeString())) {
					reportError(param, invalidTypeMessage(param->typeString(), parameterSuffix(param)).c_str());
				}
			}

			// Store the signature with qualified name: moduleName::functionName
			FunctionSignature sig;
			// An unqualified struct name in a module's signature is that module's struct, unless
			// the module is merged into the program, where the names stay as the program sees them
			const std::string qualifyIn = (moduleName == "main" || mergeIntoMain) ? "" : moduleName;

			// Build consumes list from input parameters
			for (size_t i = 0; i < func->inputParameters().size(); i++) {
				AstNodeParameter* param = static_cast<AstNodeParameter*>(func->inputParameters()[i].get());
				addSignatureInput(sig, param->typeString(), qualifyIn);
			}

			// Build produces list: prefer declared output parameters, fall back to body analysis
			// Using declared outputs is more reliable for functions with complex control flow
			if (!func->outputParameters().empty()) {
				for (size_t i = 0; i < func->outputParameters().size(); i++) {
					AstNodeParameter* param = static_cast<AstNodeParameter*>(func->outputParameters()[i].get());
					addSignatureOutput(sig, param->typeString(), qualifyIn);
				}
			}
			// A function that declares no outputs produces nothing. The residual of the isolated
			// body analysis used to be substituted here, and for any body with a loop, `switch`,
			// `if` or an unmodelled call that residual was the function's own *inputs* -- so
			// `bytes::fill` was registered as producing four values.
			sig.throws = func->throws();
			sig.typeParams = mCurrentTypeParams;
			sig.stackVariables = func->stackVariables();
			sig.inputStackVariable = func->inputStackVariable();
			sig.outputStackVariable = func->outputStackVariable();

			// For methods, include receiver as implicit first parameter and use mangled name
			if (func->hasReceiver()) {
				// Insert receiver as first consumed parameter
				sig.consumes.insert(sig.consumes.begin(), StackValueType::PTR);
				sig.receiverTypeParams = receiverTypeParamNames(func);
				std::vector<std::string> typeParams = func->typeParams();
				typeParams.insert(typeParams.end(), sig.receiverTypeParams.begin(), sig.receiverTypeParams.end());
				sig.receiverTypeName = qualifyOwnStructs(
						func->receiverType() + typeArgListOf(func->receiverTypeParams()), qualifyIn, typeParams);
				// Track receiver struct type (shift other indices)
				std::unordered_map<size_t, std::string> newParamStructTypes;
				for (const auto& entry : sig.parameterStructTypes) {
					newParamStructTypes[entry.first + 1] = entry.second;
				}
				std::string receiverType = func->receiverType();
				if (receiverType.find("::") == std::string::npos) {
					// For "main" namespace or merged modules, keep unqualified
					if (moduleName == "main" || mergeIntoMain) {
						newParamStructTypes[0] = receiverType;
					} else {
						newParamStructTypes[0] = moduleName + "::" + receiverType;
					}
				} else {
					newParamStructTypes[0] = receiverType;
				}
				sig.parameterStructTypes = newParamStructTypes;
				std::unordered_map<size_t, std::string> newParamTypeNames;
				for (const auto& entry : sig.parameterTypeNames) {
					newParamTypeNames[entry.first + 1] = entry.second;
				}
				newParamTypeNames[0] = newParamStructTypes[0];
				sig.parameterTypeNames = std::move(newParamTypeNames);

				// Use mangled name: moduleName::StructType::methodName
				std::string qualifiedName = moduleName + "::" + func->receiverType() + "::" + func->name();
				mFunctionSignatures[qualifiedName] = sig;

				// Also register with unqualified struct type, as collectModuleMethods does
				std::string unqualifiedName = func->receiverType() + "::" + func->name();
				if (mergeIntoMain) {
					mFunctionSignatures[unqualifiedName] = sig;
				}
			} else {
				std::string qualifiedName = moduleName + "::" + func->name();
				mFunctionSignatures[qualifiedName] = sig;

				// Also register with unqualified name for intra-module function calls
				// This allows functions within the same module to call each other
				// without qualifying the name (e.g., 'is_unreserved' instead of 'uri::is_unreserved')
				mFunctionSignatures[func->name()] = sig;
			}

			// Clear type params after processing function
			mCurrentTypeParams.clear();
		}
		// Analyze imported functions and register them with the module's namespace
		else if (node->type() == IAstNode::Type::IMPORT_STATEMENT) {
			AstNodeImport* import = static_cast<AstNodeImport*>(node);
			const auto& importedFuncs = import->functions();

			for (const auto& func : importedFuncs) {
				FunctionSignature sig;

				// Build consumes list from input parameters
				for (size_t i = 0; i < func->inputParameters.size(); i++) {
					AstNodeParameter* param = func->inputParameters[i].get();
					const std::string& typeStr = param->typeString();

					// Validate type name
					if (!isValidTypeName(typeStr)) {
						reportError(param, invalidTypeMessage(typeStr, parameterSuffix(param)).c_str());
					}

					addSignatureInput(sig, typeStr, mergeIntoMain ? "" : moduleName);
				}

				// Build produces list from output parameters
				for (size_t i = 0; i < func->outputParameters.size(); i++) {
					AstNodeParameter* param = func->outputParameters[i].get();
					const std::string& typeStr = param->typeString();

					// Validate type name
					if (!isValidTypeName(typeStr)) {
						reportError(param, invalidTypeMessage(typeStr, parameterSuffix(param)).c_str());
					}

					addSignatureOutput(sig, typeStr, mergeIntoMain ? "" : moduleName);
				}

				// Store the signature with qualified name: moduleName::functionName
				// This allows imported functions to be called with the module's namespace,
				// unless the module's own function has the name.
				sig.throws = func->throws;
				if (mModuleOwnFunctions[moduleName].count(func->name) == 0) {
					mFunctionSignatures[moduleName + "::" + func->name] = sig;
				}
			}
		}

		// Recursively process children
		for (auto* child : node->children()) {
			analyzeModuleFunctionSignatures(child, moduleName, mergeIntoMain);
		}
	}

} // namespace Qd
