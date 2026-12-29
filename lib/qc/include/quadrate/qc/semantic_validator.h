#ifndef QD_QC_SEMANTIC_VALIDATOR_H
#define QD_QC_SEMANTIC_VALIDATOR_H

#include "ast.h"
#include "ast_types.h"
#include "type_names.h"
#include <cctype>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace Qd {

	class IAstNode;
	class AstNodeAnonymousFunction;
	class AstNodeFunctionDeclaration;
	class AstNodeLocal;
	class AstNodeScopedIdentifier;
	struct StructFieldInit;

	// Stack value type for type checking
	enum class StackValueType {
		INT,
		FLOAT,
		D128, // IEEE 754 decimal128; an i64 widens to it exactly, an f64 does not mix
		STRING,
		PTR,	 // For function pointers
		ANY,	 // For operations that accept any type
		UNKNOWN, // For unresolved types
		TYPEVAR	 // For generic type variables (T, U, etc.)
	};

	// Information about an imported C function exposed by a module
	struct ImportedFunctionInfo {
		std::string library;		 // e.g., "libglut.so"
		std::string importNamespace; // e.g., "native" - the namespace used within the module
		std::string cFunctionName;	 // The actual C function name
		bool throws;				 // Whether the function can throw errors
	};

	// Cached parsed module AST
	struct ParsedModuleAst {
		std::unique_ptr<Ast> ast;
		IAstNode* root = nullptr;
		std::string source;
		std::string filePath;
	};

	// Function signature - describes stack effect of a function
	struct FunctionSignature {
		std::vector<StackValueType> consumes; // Types popped from stack (bottom to top)
		std::vector<StackValueType> produces; // Types pushed to stack (bottom to top)
		// For each PTR parameter: map of parameter name -> map of (field name -> expected field type)
		std::unordered_map<std::string, std::unordered_map<std::string, StackValueType>> parameterFieldAccess;
		// For each PTR parameter index, expected struct type name (if determinable)
		// Key: parameter index (0-based), Value: struct type name (e.g., "Point", "WithStr")
		std::unordered_map<size_t, std::string> parameterStructTypes;
		// For each PTR return value index, the struct type name (if determinable)
		// Key: produces index (0-based), Value: struct type name
		std::unordered_map<size_t, std::string> producesStructTypes;
		// Generic type parameters declared on the function (`fn f<T, U>`), plus a generic
		// receiver's. Empty for a non-generic function.
		std::vector<std::string> typeParams;
		// A method's names for its receiver's type arguments, in order: `B`, `A` for
		// `fn (p:Pair<B, A>) ...`, whatever the struct calls them. Empty at the position of a
		// concrete type, `Box<i64>`, which names nothing.
		std::vector<std::string> receiverTypeParams;
		// A method's receiver type as declared, type arguments included: `Box<i64>`, `Box<T>`
		std::string receiverTypeName;
		// The declared type of each parameter and result exactly as written -- `T`, `[]T`,
		// `fn(T -- T)`, `Box<T>`, `i64` -- keyed by index. A call site binds the type parameters
		// by unifying these against what is actually on the stack, then substitutes the bindings
		// into the results. The coarse `consumes`/`produces` types cannot do that: `[]T` and
		// `[]i64` are both PTR.
		std::unordered_map<size_t, std::string> parameterTypeNames;
		std::unordered_map<size_t, std::string> producesTypeNames;
		bool throws = false; // Whether the function can throw errors
		// Stack variables (`..a`): those the function declares, and the ones at the bottom of its
		// inputs and its outputs. The part of the caller's stack the function reaches into, which
		// a call fixes from the types of its function-value arguments.
		std::vector<std::string> stackVariables;
		std::string inputStackVariable;
		std::string outputStackVariable;
	};

	// Semantic validator - checks for errors that would slip through to GCC/runtime
	class SemanticValidator {
	public:
		SemanticValidator();

		// Whether a value of type `actual` may initialise a field declared `expected`, in which
		// `typeParams` stand for any type.
		bool fieldTypesCompatible(const std::string& expected, const std::string& actual,
				const std::vector<std::string>& typeParams = {}) const;
		// Whether `actual` is the generic struct `expected` names, built without its type arguments:
		// a `Box` where a `Box<i64>` is wanted, or a `[]Box` where a `[]Box<i64>` is.
		bool lacksTypeArgs(const std::string& expected, const std::string& actual) const;
		bool isKnownNonArray(const std::string& type) const;
		void checkArrayOperand(
				IAstNode* node, const char* op, const char* expected, const std::string& type, bool reportErrors);
		void checkPointerElement(IAstNode* node, const char* op, const std::string& arrayType, StackValueType valType,
				const std::string& valueType, bool reportErrors);
		bool isNullableField(const std::string& structName, const std::string& fieldName) const;
		std::string fieldTypeAsWritten(const std::string& structName, const std::string& fieldName, StackValueType type,
				const std::string& tracked) const;
		bool fieldTakesAddress(const std::string& structType, const std::string& declared) const;

		// Whether a value must be rejected where a field declared `expected` is being written,
		// and if so why. The one rule the four places that write a field share; see the
		// definition.
		bool fieldValueRejected(const std::string& structName, const std::string& fieldName,
				const std::string& expected, const std::string& actual, std::string& why) const;

		// Warns when a `switch` over one enum's variants misses some and has no `_` arm.
		void checkEnumSwitchExhaustive(IAstNode* switchNode, const std::vector<class AstNodeCase*>& cases);

		// The canonical spelling of a struct type name: an unqualified name that is not local but
		// is exported by an imported module becomes `module::Name`, so the two spellings of the
		// same struct compare equal.
		std::string canonicalStructName(const std::string& name) const;

		// The signature a `fn(...)` type string describes -- the inverse of buildFnTypeString.
		// Returns nothing if the string is not a function type. This is what lets `call` know the
		// effect of a function pointer that arrived as a typed parameter or a struct field, rather
		// than only one bound straight from `&f` or a lambda.
		std::optional<FunctionSignature> parseFnTypeString(const std::string& typeStr) const;
		bool hasFnType(const FunctionSignature& sig, const FunctionSignature& declared) const;

		// The type of `fieldName` on a value of struct type `structType` (possibly an instantiated
		// generic such as `Box<i64>`). A field declared with one of the struct's type parameters
		// takes the corresponding argument's type; `fieldStructType` receives the field's own
		// struct/array/fn type name when it has one, and `unboundTypeParam` is set when the field
		// is a type parameter the instantiation does not fix.
		StackValueType resolveFieldType(const std::string& structType, const std::string& fieldName,
				std::string& fieldStructType, bool* unboundTypeParam = nullptr) const;
		// The signature of the bare fallible call immediately before node->child(i), or nullptr.
		void checkStatusTestedDirectly(IAstNode* call, const std::string& name, const IAstNode* next);
		void checkStatusTestedByCombinator(const std::string& combinator, IAstNode* block, size_t index,
				const std::unordered_map<std::string, StackValueType>& localVariables);
		bool onlyPushesOneValue(
				const IAstNode* node, const std::unordered_map<std::string, StackValueType>& localVariables) const;
		void checkStackVariableDeclarations(class AstNodeFunctionDeclaration* func);
		// Reports a program's entry point that takes or returns values.
		void checkEntrySignature(class AstNodeFunctionDeclaration* func);
		bool applyStackReach(IAstNode* site, IAstNode* block, const std::string& name, const FunctionSignature& sig,
				const std::map<std::string, std::string>& bindings, std::vector<StackValueType>& typeStack,
				std::vector<std::string>& structTypeStack, bool& reachesBelow, size_t& belowCount,
				std::vector<std::string>& belowOutputs);
		bool applyFloorCall(IAstNode* site, const std::string& name, const std::string& in, const std::string& out,
				size_t fixedInputs, const std::vector<StackValueType>& typeStack);

		// Checks the argument types of a call against `sig` (struct, array and fn-pointer parameter
		// types, and generic type parameters), binding the type parameters as it goes. Reports
		// mismatches at `site`, naming the callee `displayName`. Returns false if anything failed.
		bool bindCallTypeParams(const FunctionSignature& sig, const std::vector<StackValueType>& typeStack,
				const std::vector<std::string>& structTypeStack, const std::vector<CastDirection>& casts,
				IAstNode* site, const std::string& displayName, std::map<std::string, std::string>& bindings);
		bool checkNaturalOrder(
				const IAstNode* site, const std::string& name, const std::map<std::string, std::string>& bindings);
		const class AstNodeStructDeclaration* findStructDeclaration(const std::string& base) const;
		// Pushes a call's results with the type parameters substituted from `bindings`, and with
		// the struct types of pointer results resolved (declared, substituted, or passed through
		// from a pointer argument of the same position).
		std::map<std::string, std::string> receiverTypeBindings(const std::string& receiverStructType) const;
		std::map<std::string, std::string> methodTypeBindings(
				const FunctionSignature& sig, const std::string& receiverStructType) const;
		std::vector<std::string> receiverTypeParamNames(const class AstNodeFunctionDeclaration* func) const;
		void checkReceiverTypeArgs(const IAstNode* site, const std::string& name, const FunctionSignature& sig,
				const std::string& receiverStructType);
		void pushCallResults(const FunctionSignature& sig, const std::map<std::string, std::string>& bindings,
				const std::vector<std::string>& consumedStructTypes, std::vector<StackValueType>& typeStack,
				std::vector<std::string>& structTypeStack);
		// What a call does to its argument for parameter `paramNumber`, which has type `actual`
		// where parameter `index` of `sig` takes another: an i64 widened to f64 or d128, an f64 narrowed
		// to i64 (with a warning), or an `any` checked when the call runs. A type that cannot
		// reach the parameter is reported at `site`. `actual` becomes what the parameter receives.
		CastDirection argumentCast(const IAstNode* site, const char* callKind, const std::string& callee,
				size_t paramNumber, const FunctionSignature& sig, size_t index, StackValueType& actual);
		// The run-time check that an `any` is an `expected`: `type` is the type as declared, for a pointer
		CastDirection anyCheck(StackValueType expected, const std::string& type) const;
		CastDirection fieldCast(StackValueType actual, StackValueType expected, const std::string& type) const;

		// Validate an AST and return error count
		// Returns 0 if valid, > 0 if errors were found
		// If isModuleFile is true, missing module imports will not be reported as errors
		// If werror is true, warnings are treated as errors
		size_t validate(
				IAstNode* program, const char* filename = nullptr, bool isModuleFile = false, bool werror = false);

		// Get error count
		size_t errorCount() const {
			return mErrorCount;
		}

		// Get warning count
		size_t warningCount() const {
			return mWarningCount;
		}

		// Get the set of imported modules
		const std::unordered_set<std::string>& importedModules() const {
			return mImportedModules;
		}

		// Get the source directory (extracted from validated filename)
		const std::string& sourceDirectory() const {
			return mSourceDirectory;
		}

		// Get the module constants map (maps module name -> (constant name -> isPublic))
		const std::unordered_map<std::string, std::unordered_map<std::string, bool>>& moduleConstants() const {
			return mModuleConstants;
		}

		// Get the imported FFI libraries map (namespace -> library path)
		const std::unordered_map<std::string, std::string>& importedLibraries() const {
			return mImportedLibraries;
		}

		// Enable error storage for LSP (instead of printing to stderr)
		void setStoreErrors(bool store) {
			mStoreErrors = store;
		}

		// Get stored errors (only available when setStoreErrors(true) was called). They include those
		// in sibling files and modules: `file` tells them from the validated file's own.
		const std::vector<ErrorInfo>& getErrors() const {
			return mStoredErrors;
		}

		// Only warn about lines `first` to `last` of the validated file, and about no other file.
		// This is useful for REPL-style incremental compilation where the rest of the code
		// has already been validated and we don't want to re-show warnings for it
		void setWarningLines(size_t first, size_t last = SIZE_MAX) {
			mWarningFirstLine = first;
			mWarningLastLine = last;
		}

		// Warnings already reported, shared by the validators of one program: a file checked by
		// more than one of them has its warnings reported once. The set must outlive the validator.
		void setReportedWarnings(std::unordered_set<std::string>* reported) {
			mSharedWarnings = reported;
		}

		// Set additional module search paths (from -I flags)
		// `-l name@version`: which installed version of a package a `use` resolves to
		void setModuleVersionPins(const std::unordered_map<std::string, std::string>& pins) {
			mModuleVersionPins = pins;
		}

		void setIncludePaths(const std::vector<std::string>& paths) {
			mIncludePaths = paths;
		}

		// The main file's directory, where every `use name` of the program is looked for, one in
		// a module's file too. Unset, it is the validated file's own directory.
		void setProgramDirectory(const std::string& directory) {
			mProgramDirectory = directory;
		}

		// Freestanding mode: reject `use` of stdlib modules that allocate or
		// call libc, and reject builtins (`print`, `nl`, `read`, `panic`,
		// etc.) that aren't usable without a hosted runtime. Only `bits`
		// and `limits` from the stdlib are allowed; everything else either
		// allocates, calls libc, or both.
		void setFreestandingMode(bool enabled) {
			mFreestandingMode = enabled;
		}

		// Ast::setAllowUnsetEnv() for the sibling files and modules the validator parses itself.
		void setAllowUnsetEnv(bool on) {
			mAllowUnsetEnv = on;
		}

		// Set source text for error context printing
		void setSource(const char* source) {
			mSource = source;
		}

		// Set sibling files for directory-based namespace system
		// These files are in the same directory as the main file and will be
		// automatically merged into the main namespace without explicit imports
		void setSiblingFiles(const std::vector<std::string>& files) {
			mSiblingFiles = files;
		}

		// The other files of the validated file's namespace, already parsed: the program and all it
		// merges, or a module's files, those a `use "file.qd"` brings in included. The file sees
		// their definitions as it does a sibling's, but they are not checked here, and a `use` of
		// one loads nothing. Their roots must outlive the validator. `isModule` says the namespace is
		// a module's: in the program's, the main file may shadow a constant of another.
		void setNamespaceFiles(std::vector<ParsedModuleAst> files, bool isModule) {
			mNamespaceFiles = std::move(files);
			mNamespaceIsModule = isModule;
		}

		void setDisplayFilename(const std::string& name) {
			mDisplayFilename = name;
		}

		const std::string& finalStackFunction() const {
			return mFinalStackFunction;
		}

		const std::vector<StackValueType>& finalStackTypes() const {
			return mFinalStackTypes;
		}

		const std::vector<std::string>& finalStackStructTypes() const {
			return mFinalStackStructTypes;
		}

		// Get cached parsed module ASTs (populated during validation)
		// Key: file path, Value: ParsedModuleAst with AST ownership
		std::unordered_map<std::string, ParsedModuleAst>& getParsedModuleAsts() {
			return mParsedModuleAsts;
		}

	private:
		// Print source context with line number and caret pointer
		void printSourceContext(size_t line, size_t column);

		// The steps of validate(), in the order it runs them.
		// Clears what an earlier run left and derives the source directory and package from `filename`.
		void resetState(const char* filename, bool isModuleFile, bool werror);
		// Collects the main file's structs and constants so sibling files can refer to them.
		// Without files beside it, only its type aliases, which a file it uses may name.
		void preCollectMainDefinitions(IAstNode* program);
		// Parses the sibling files and collects their definitions. Each one's namespace and AST, for
		// its signatures to be analyzed once all is collected.
		std::vector<std::pair<std::string, const ParsedModuleAst*>> loadSiblingFiles();
		// Registers the definitions of the namespace's other files.
		void loadNamespaceFiles();
		// Pass 3a: Repeats analyzeFunctionSignatures until the signatures stop changing.
		void inferSignatures(IAstNode* program);
		// Pass 3c: Validates references in, and type checks, the modules merged into the main namespace.
		void typeCheckMergedModules();
		// Reference and type checks of one merged file, with its own `use` and `import` in scope
		void checkMergedFile(IAstNode* root);
		// Warns about the locals of a file's functions and tests that nothing reads
		void warnUnusedLocals(const IAstNode* root);
		// Reports a declaration named by a reserved word or `_`, and a function, constant, struct or var whose bare
		// name would run a builtin instead
		bool checkUsableName(const IAstNode* node);
		// `usedAs` is as for checkDeclName
		bool checkNotPlaceholderName(const IAstNode* node, const std::string& name, const std::string& usedAs);
		void checkParameterNames(const AstNodeFunctionDeclaration* func);
		bool checkMethodNotBuiltinName(const AstNodeFunctionDeclaration* func);

		// Pass 1: Collect all function definitions
		void collectDefinitions(IAstNode* node);
		// One per declaration kind collectDefinitions registers. Each returns false when the
		// declaration was rejected and its children are not to be walked.
		bool collectFunctionDefinition(class AstNodeFunctionDeclaration* func);
		bool collectConstantDefinition(class AstNodeConstant* constant);
		bool collectGlobalVarDefinition(class AstNodeGlobalVar* varNode);
		bool noteGlobalVar(const class AstNodeGlobalVar* varNode);
		// Records what a file merged into the program declares, and reports what another merged file,
		// or the same one, has declared already
		void noteMergedDeclarations(const IAstNode* root);
		// Whether a merged file other than the current one declares the struct
		bool isMergedStruct(const std::string& name) const;
		static std::string canonicalFile(const char* file);
		bool conflictsWithGlobalVar(const IAstNode* node, const std::string& name, const char* kind);
		bool collectEnumDefinition(class AstNodeEnumDeclaration* enumDecl);
		bool collectStructDefinition(class AstNodeStructDeclaration* structDecl);
		bool collectTestDefinition(class AstNodeTest* test);
		void collectUseStatement(class AstNodeUse* use);
		void collectImportStatement(class AstNodeImport* import);
		// Reports `name` if it is a reserved keyword; `usedAs` completes "cannot be used as ...",
		// e.g. "a function name". Returns true when the name may be declared.
		bool checkDeclName(const IAstNode* node, const std::string& name, const std::string& usedAs);

		// importerDirectory is the directory of the file containing the `use`, so a relative
		// path resolves against its own file rather than against the main source file.
		void loadModuleDefinitions(const std::string& moduleName, const std::string& currentPackage,
				bool reportErrors = true, const std::string& importerDirectory = "");

		// Helper: Try to load a module from a directory (module.qd or glob *.qd)
		void loadModuleDirectory(const std::string& moduleDir, const std::string& moduleName);

		// Records the type aliases one file of a module declares. They have to be known before any
		// file of the module is registered: a field may name an alias of a file loaded after it.
		void collectModuleTypeAliases(
				const IAstNode* root, const std::string& moduleName, bool mergeIntoMain, const std::string& filePath);

		// Another module's aliases, `m::Num`, are replaced in the AST by the types they name, and so
		// is any alias where a struct's name is needed: a construction, a receiver, `[n]T`. Both
		// this validator and code generation then find the type itself there. An alias of the
		// program's own keeps its name elsewhere, for the messages, and is looked up.
		struct AliasExpansion {
			const std::unordered_set<std::string>& imports; // the modules the file may name
			std::string ownModule;							// a module whose file it is, or ""
			// Function bodies too, and `1 Q`: once what else the name could be is known
			bool bodies;
			std::vector<std::string> typeParams{};
			std::unordered_set<std::string> locals{};
		};

		void expandAliases(IAstNode* node, AliasExpansion& in);
		// The namespaces a file's own `use` lines bring into scope
		static std::unordered_set<std::string> fileImports(const IAstNode* root);
		void expandAliasTargets(
				IAstNode* root, const std::string& moduleName, bool mergeIntoMain, const std::string& ownModule);
		std::string expandModuleAliases(const IAstNode* site, const std::string& type,
				const std::unordered_set<std::string>& imports, const std::string& ownModule);
		std::string moduleAliasTarget(
				const std::string& moduleName, const std::string& name, std::vector<std::string>& visited) const;
		// The struct `name` stands for with `typeArgs`, when an alias names one
		bool expandStructName(
				const IAstNode* site, const AliasExpansion& in, std::string& name, std::vector<std::string>& typeArgs);
		// Loads the modules a file uses if one of its aliases names a type of another module: the
		// other files of its namespace need to know what that is
		void loadAliasedModules(
				const IAstNode* root, const std::string& package, bool reportErrors, const std::string& directory = "");
		void breakAliasCycles(std::unordered_map<std::string, std::string>& aliases, bool report);
		// Reports a file's aliases of unknown types, circular ones, and ones whose name is taken
		void checkTypeAliases(IAstNode* root);
		// Reports each generic type a file writes with more or fewer arguments than its struct takes.
		// `ownModule` is the module whose file it is, or "" for one of the program's
		void checkTypeArgumentCounts(const IAstNode* node, const std::string& ownModule);
		void checkTypeArgumentCount(const IAstNode* site, const std::string& type, const std::string& ownModule);
		// Reports a name used as a struct's that is an alias of something else; false if it is none
		bool reportNonStructAlias(const IAstNode* site, const std::string& name);
		void reportPrivateStruct(const IAstNode* site, const std::string& moduleName, const std::string& name);

		void parseModuleAndCollectFunctions(const std::string& moduleName, const std::string& source,
				const std::string& filePath, bool mergeIntoMain = false);
		// Reports the file's parse errors. Its root is then what could be read of the file.
		ParsedModuleAst parseModuleFile(const std::string& source, const std::string& filePath);

		// Whether to check no further: a file did not parse, and what is missing from it would only
		// be reported again where it is used. An editor still wants the errors of the file it shows.
		bool stopsAtParseErrors() const {
			return mModuleParseFailed && !mStoreErrors;
		}

		// A file of a module whose definitions are registered and whose signatures are not analyzed
		struct RegisteredModuleFile {
			std::string moduleName;
			const ParsedModuleAst* parsed; // in mParsedModuleAsts
			bool mergeIntoMain;
		};

		// Takes in parsed files of a module: registers what each defines, then analyzes their
		// signatures, which may name a struct of any of them, or of a file one of them uses.
		void collectParsedModules(
				const std::string& moduleName, std::vector<ParsedModuleAst>&& files, bool mergeIntoMain);
		// Loads what one file uses, then registers what it defines
		void registerParsedModule(const std::string& moduleName, ParsedModuleAst&& parsed, bool mergeIntoMain);
		// Checks the file's calls of its imported functions and analyzes its signatures
		void analyzeRegisteredModule(const RegisteredModuleFile& file);

		// Registers everything one file of a module defines: functions, constants, structs, enums,
		// globals and methods. With mergeIntoMain (a `use "file.qd"` or a directory sibling) the
		// names are also in scope unqualified.
		void registerModuleDefinitions(const std::string& moduleName, IAstNode* root, bool mergeIntoMain);
		void collectModuleFunctions(IAstNode* node, const std::unordered_set<std::string>& ownFunctions,
				std::unordered_map<std::string, bool>& functions);
		void collectModuleConstants(IAstNode* node, std::unordered_map<std::string, bool>& constants);
		void collectModuleConstantValues(IAstNode* node, const std::string& moduleName, bool mergeIntoMain = false);
		void collectModuleStructs(IAstNode* node, std::unordered_map<std::string, bool>& structs);
		void collectModuleStructFieldTypes(IAstNode* node, const std::string& moduleName, bool mergeIntoMain = false);
		// Records a struct's fields under each of `keys`, for a struct in the program or in a module.
		// `qualifyIn` is the module an unqualified struct-typed field belongs to, or empty to leave
		// the name as written. Returns false after reporting a reserved or duplicate field name.
		bool collectStructFields(class AstNodeStructDeclaration* structDecl, const std::vector<std::string>& keys,
				const std::string& qualifyIn);
		void collectModuleMethods(IAstNode* node, const std::string& moduleName, bool mergeIntoMain);

		// Helper: Look up struct field types, handling both qualified and unqualified names
		const std::unordered_map<std::string, StackValueType>* lookupStructFieldTypes(
				const std::string& typeName) const;
		// Checks the element type of a `[n]T` literal: it has to be a type whose zero exists.
		void validateSizedArrayLiteral(IAstNode* literal);
		// Checks that the size expression of a `[size]T` literal leaves one i64.
		void typeCheckArraySize(
				class AstNodeArrayLiteral* lit, const std::unordered_map<std::string, StackValueType>& localVariables);
		// Checks that each element of a `[a b c]` literal leaves one value by itself, and returns
		// the literal's type: "[]i64", or "[]any" when the elements do not agree on one,
		// or "[]_" when no element's type is known.
		std::string typeCheckArrayElements(class AstNodeArrayLiteral* literal,
				const std::unordered_map<std::string, StackValueType>& localVariables);
		// Reports a bare reference to an imported function; false when `name` is not one.
		bool reportUnqualifiedImport(IAstNode* node, const std::string& name);
		void checkModuleUnqualifiedImportCalls(IAstNode* node, const std::string& moduleName,
				const std::unordered_map<std::string, ImportedFunctionInfo>& imports);
		void collectModuleImportedFunctions(IAstNode* node, const std::string& moduleName,
				std::unordered_map<std::string, ImportedFunctionInfo>& imports);

		void analyzeModuleFunctionSignatures(IAstNode* node, const std::string& moduleName, bool mergeIntoMain = false);

		// Pass 2: Validate all function calls and references
		void validateReferences(IAstNode* node);
		// Records the function or test enclosing 'node' as having referenced a
		// removed builtin, so type checking can skip its stack simulation.
		void markBodyWithRemovedBuiltin(const IAstNode* node);

		void validateReferencesInternal(IAstNode* node, std::unordered_set<std::string>& localVariables,
				std::unordered_set<std::string>& iteratorNames);
		// The per-kind checks validateReferencesInternal makes. Those returning bool return true
		// when the node is fully handled and its children are not to be walked.
		void checkLoopControlRef(IAstNode* node, const std::unordered_set<std::string>& iteratorNames);
		void checkStructFieldTypes(class AstNodeStructDeclaration* structDecl);
		void checkSwitchCases(class AstNodeSwitchStatement* switchStmt);
		void checkEnum(const class AstNodeEnumDeclaration* enumDecl);
		void checkDistinctInputs(const std::vector<std::unique_ptr<IAstNode>>& inputs, const std::string& receiver,
				const std::string& declaration);
		const std::string* findLabelConstant(const IAstNode* label) const;
		const std::string* findScopedConstant(const std::string& scope, const std::string& name) const;
		bool checkIdentifierRef(class AstNodeIdentifier* ident, const std::unordered_set<std::string>& localVariables,
				const std::unordered_set<std::string>& iteratorNames);
		void checkFunctionPointerRef(class AstNodeFunctionPointerReference* funcPtr);
		bool checkStructConstructionRef(class AstNodeStructConstruction* construct,
				std::unordered_set<std::string>& localVariables, std::unordered_set<std::string>& iteratorNames);
		void checkScopedRef(class AstNodeScopedIdentifier* scoped);
		void validateFunctionRefs(
				class AstNodeFunctionDeclaration* func, const std::unordered_set<std::string>& localVariables);
		void validateAnonymousFunctionRefs(class AstNodeAnonymousFunction* anonFunc,
				const std::unordered_set<std::string>& localVariables,
				const std::unordered_set<std::string>& iteratorNames);

		// Helper: Collect captured variables for closures (anonymous functions accessing outer scope)
		void collectCapturedVariables(IAstNode* node, std::unordered_set<std::string>& localVariables,
				std::unordered_set<std::string>& iteratorNames,
				const std::unordered_set<std::string>& outerScopeVariables, class AstNodeAnonymousFunction* anonFunc);

		// Pass 3a: Analyze function signatures (what each function consumes/produces)
		void analyzeFunctionSignatures(IAstNode* node);

		// Helper: Collect field accesses on parameters within a function body
		void collectParameterFieldAccesses(IAstNode* node, const std::vector<std::string>& paramNames,
				std::unordered_map<std::string, std::unordered_map<std::string, StackValueType>>& fieldAccesses);

		// Pass 3b: Type check the AST
		void typeCheckFunction(IAstNode* node);
		void checkGlobalInitializers(IAstNode* program);
		void checkGlobalValue(class AstNodeGlobalVar* var);
		// Reports a field whose default constructs, directly or through other defaults, a struct
		// that takes that same default again: it has no finite value.
		void checkStructDefaultCycle(const class AstNodeStructField* start);
		// Checks a loop's stack effect and applies it to typeStack/structTypeStack. The body must
		// be neutral; `exitsByFallthrough` says whether running off the end of the range is also
		// an exit (true for `for`, false for `loop`).
		void checkLoopStackEffect(IAstNode* body, const char* loopKeyword, bool exitsByFallthrough,
				std::vector<StackValueType>& typeStack, std::vector<std::string>& structTypeStack,
				const std::vector<StackValueType>& bodyEndStack, const std::vector<std::string>& bodyEndStructStack);

		// Two known pointer types, structs, arrays or function types, that do not fit each other
		bool pointeesDisagree(const std::string& a, const std::string& b) const;
		// Whether a `b` passes as an `a` but not the other way round: a `Box` and a `Box<i64>`
		bool pointeeWider(const std::string& a, const std::string& b) const;

		// A value two paths to the same point leave with different types
		struct TypeDisagreement {
			std::string mine;
			std::string theirs;
			std::string where; // "on top of the stack", "2 below the top of the stack"
		};

		// Merges into a stack the one another path leaves at the same depth: what is known of a
		// value afterwards holds on both paths. Returns the topmost value whose known types disagree;
		// with `mustKeep`, one the other path leaves a wider type for (pointeeWider) is such a value.
		std::optional<TypeDisagreement> mergeStacks(std::vector<StackValueType>& typeStack,
				std::vector<std::string>& structTypeStack, const std::vector<StackValueType>& otherStack,
				const std::vector<std::string>& otherStructStack, bool mustKeep = false) const;
		// The condition of an `if`, `while` or `until`, taken off the stack: an i64 where its type is known
		void popCondition(const IAstNode* node, const std::string& word, std::vector<StackValueType>& typeStack,
				std::vector<std::string>& structTypeStack);

		// True when the current loop body's stack model is already known to be broken, so its
		// depth-derived errors are not evidence of anything.
		bool suppressingLoopBodyErrors() const;

		void typeCheckBlock(IAstNode* node, std::vector<StackValueType>& typeStack,
				std::unordered_map<std::string, StackValueType>& localVariables,
				std::vector<std::string>& structTypeStack);
		// typeCheckBlock, one node kind each: `child` is the node, the i-th of the block `node`
		// A call that names a method of a struct on the stack, by identifier or (for a method named
		// like a builtin) by instruction. False, with nothing done, when it names none.
		template <typename Call>
		bool typeCheckMethodCall(Call* call, IAstNode* node, size_t i, std::vector<StackValueType>& typeStack,
				std::vector<std::string>& structTypeStack);
		void typeCheckInstructionNode(IAstNode* child, IAstNode* node, size_t i, std::vector<StackValueType>& typeStack,
				std::unordered_map<std::string, StackValueType>& localVariables,
				std::vector<std::string>& structTypeStack);
		void typeCheckIf(IAstNode* child, std::vector<StackValueType>& typeStack,
				std::unordered_map<std::string, StackValueType>& localVariables,
				std::vector<std::string>& structTypeStack);
		void typeCheckDefer(IAstNode* child, std::vector<StackValueType>& typeStack,
				std::unordered_map<std::string, StackValueType>& localVariables,
				std::vector<std::string>& structTypeStack);
		StackValueType caseLabelType(IAstNode* label) const;
		bool isZeroLabel(const IAstNode* label) const;
		void typeCheckSwitch(IAstNode* child, std::vector<StackValueType>& typeStack,
				std::unordered_map<std::string, StackValueType>& localVariables,
				std::vector<std::string>& structTypeStack);
		void typeCheckFor(IAstNode* child, const IAstNode* previous, std::vector<StackValueType>& typeStack,
				std::unordered_map<std::string, StackValueType>& localVariables,
				std::vector<std::string>& structTypeStack);
		// A block that may not run, or may run again or later: an arm, a loop body, a `defer`. It
		// starts from `entryLocals`; a store that leaves a local's type unknown is noted in
		// `localVariables`. `iterator` is a `for`'s, with its type.
		void typeCheckNestedBlock(IAstNode* body, std::vector<StackValueType>& typeStack,
				const std::unordered_map<std::string, StackValueType>& entryLocals,
				std::vector<std::string>& structTypeStack,
				const std::pair<std::string, StackValueType>* iterator = nullptr);

		// What `->` needs to know about the locals in scope: see mOuterLocals
		struct LocalScope {
			std::unordered_map<std::string, StackValueType> outerLocals;
			std::unordered_map<std::string, StackValueType> sharedLocals;
			std::unordered_set<std::string> iteratorNames;
			bool inDefer;
		};

		// The body of an anonymous function has only what it captures from outside
		LocalScope enterClosure(const AstNodeAnonymousFunction* anonFunc,
				const std::unordered_map<std::string, StackValueType>& enclosingLocals);
		void leaveClosure(LocalScope&& saved);
		// Notes the locals of the closure at `block`'s child `index`, which refers to them from now on
		void shareCapturedLocals(const AstNodeAnonymousFunction* anonFunc, const IAstNode* block, size_t index,
				const std::unordered_map<std::string, StackValueType>& localVariables);
		// Notes a local a `defer` reads, which it does when the scope ends
		void noteDeferredRead(const std::string& name, StackValueType type);
		// Whether `-> name` may store a value of this type, whose struct type is the top of
		// `structTypeStack`; reports it when not. `checkedAs` is set to the type the value must turn
		// out to have when the program runs, if its type is not known here.
		bool storeKeepsLocalType(const AstNodeLocal* local, const std::string& name, StackValueType type,
				const std::vector<std::string>& structTypeStack,
				const std::unordered_map<std::string, StackValueType>& localVariables, StackValueType& checkedAs);
		void typeCheckLocal(IAstNode* child, std::vector<StackValueType>& typeStack,
				std::unordered_map<std::string, StackValueType>& localVariables,
				std::vector<std::string>& structTypeStack);
		void typeCheckStructConstruction(IAstNode* child, std::vector<StackValueType>& typeStack,
				std::unordered_map<std::string, StackValueType>& localVariables,
				std::vector<std::string>& structTypeStack);
		std::string constructedStructKey(const std::string& name) const;
		std::string qualifiedModuleStructName(const std::string& name) const;
		void typeCheckFieldInit(class AstNodeStructConstruction* construct, const std::string& lookupKey, size_t index,
				const std::unordered_map<std::string, StackValueType>& localVariables);
		bool fieldTypeOrReport(const class AstNodeStructConstruction* construct, const std::string& structKey,
				const std::string& fieldName, StackValueType& fieldType);
		bool typeCheckExpression(IAstNode* owner, const std::vector<std::unique_ptr<IAstNode>>& nodes,
				const std::unordered_map<std::string, StackValueType>& localVariables,
				std::vector<StackValueType>& valueTypes, std::vector<std::string>& valueStructTypes);
		std::string fieldStructType(const std::string& structKey, const std::string& fieldName) const;
		void typeCheckFieldDefaults(class AstNodeStructDeclaration* structDecl);
		CastDirection checkFieldValue(const IAstNode* site, const std::string& where, const std::string& structType,
				const std::string& fieldName, StackValueType expectedType, StackValueType actualType,
				const std::string& actualStructType);
		std::vector<std::string> missingFields(
				const std::string& lookupKey, const std::unordered_set<std::string>& providedFields) const;
		// `typeArgs` is the written list, `<i64>`. Returns what each default needs to fit its field.
		std::unordered_map<std::string, CastDirection> checkGenericDefaults(const IAstNode* site,
				const std::string& writtenName, const std::string& lookupKey, const std::string& typeArgs,
				const std::unordered_set<std::string>& providedFields);
		StackValueType fieldDefaultType(
				const class AstNodeStructField* field, const std::string& module, std::string& structType);
		// `x y Point`: one value per field in `fieldOrder` consumed and checked against the field
		// tables under `structKey`, then the struct pushed as `pushedType`. Without a field order
		// only the struct is pushed. Messages name it `writtenName`, as the source does. Returns
		// the cast each field's value needs, bottom to top.
		std::vector<CastDirection> typeCheckPositionalConstruction(const IAstNode* site, const std::string& writtenName,
				const std::string& structKey, const std::vector<std::string>* fieldOrder, const std::string& pushedType,
				std::vector<StackValueType>& typeStack, std::vector<std::string>& structTypeStack);
		std::string positionalStructKey(const std::string& name) const;
		std::optional<std::vector<std::string>> declaredFieldOrder(const std::string& structKey) const;
		void pushLocalVariable(const std::string& name, StackValueType type, std::vector<StackValueType>& typeStack,
				std::vector<std::string>& structTypeStack);
		static std::vector<std::string> fieldNames(const class AstNodeStructDeclaration* structDecl);
		void typeCheckIdentifier(IAstNode* child, IAstNode* node, size_t i, std::vector<StackValueType>& typeStack,
				std::unordered_map<std::string, StackValueType>& localVariables,
				std::vector<std::string>& structTypeStack);
		void typeCheckFieldAccess(
				IAstNode* child, std::vector<StackValueType>& typeStack, std::vector<std::string>& structTypeStack);
		void typeCheckFieldSet(
				IAstNode* child, std::vector<StackValueType>& typeStack, std::vector<std::string>& structTypeStack);
		void typeCheckScopedIdentifier(IAstNode* child, IAstNode* node, size_t i,
				std::vector<StackValueType>& typeStack, std::vector<std::string>& structTypeStack);
		std::string moduleMethodOwner(const std::string& module, const std::string& name) const;
		void reportPrivateFunction(const IAstNode* node, const std::string& module, const std::string& name);
		void checkMethodVisible(const IAstNode* call, const std::string& structType, const std::string& method);
		std::optional<StackValueType> scopedConstantType(const std::string& scope, const std::string& name) const;
		bool typeCheckScopedConstant(const std::string& scope, const std::string& name,
				std::vector<StackValueType>& typeStack, std::vector<std::string>& structTypeStack);
		bool typeCheckExplicitMethodCall(AstNodeScopedIdentifier* scoped, IAstNode* node, size_t i,
				std::vector<StackValueType>& typeStack, std::vector<std::string>& structTypeStack);
		bool typeCheckModuleMethodCall(AstNodeScopedIdentifier* scoped, IAstNode* node, size_t i,
				std::vector<StackValueType>& typeStack, std::vector<std::string>& structTypeStack);
		// The parts of a call that every kind of call shares
		template <typename Call>
		void typeCheckFunctionCall(Call* call, const FunctionSignature& sig, const std::string& name, IAstNode* node,
				size_t i, std::vector<StackValueType>& typeStack, std::vector<std::string>& structTypeStack);
		template <typename Call>
		void checkFallibleCall(Call* call, const FunctionSignature& sig, bool isMethod, const std::string& name,
				IAstNode* node, size_t i);
		template <typename Call>
		void applyCallEffect(Call* call, const FunctionSignature& sig,
				const std::map<std::string, std::string>& typeBindings,
				const std::vector<std::string>& consumedStructTypes, std::vector<StackValueType>& typeStack,
				std::vector<std::string>& structTypeStack);
		using RequiredFieldsByStruct =
				std::unordered_map<std::string, const std::unordered_map<std::string, StackValueType>*>;
		RequiredFieldsByStruct requiredFieldsByStruct(const FunctionSignature& sig) const;
		bool structArgumentMatches(
				const FunctionSignature& sig, const std::string& expected, const std::string& actual) const;
		void checkRequiredFields(const IAstNode* site, const std::string& name, const std::string& structType,
				const std::unordered_map<std::string, StackValueType>& requiredFields);
		void checkParameterFields(const IAstNode* site, const FunctionSignature& sig, const std::string& name,
				const std::vector<StackValueType>& typeStack, const std::vector<std::string>& structTypeStack);
		// Checks an anonymous function's body the way a named function's body is checked: on its
		// own empty stack, with its named parameters bound and its captures typed from the scope
		// it was written in.
		void typeCheckAnonymousFunction(class AstNodeAnonymousFunction* anonFunc,
				const std::unordered_map<std::string, StackValueType>& enclosingLocals);
		// What a named and an anonymous function's body share, so that a check added to one
		// applies to both. bindSignatureInputs starts the body on its inputs: a `def`'s named
		// inputs (bindParams) become locals, the rest stay on the stack.
		void bindSignatureInputs(const std::vector<std::unique_ptr<IAstNode>>& params, bool bindParams,
				std::unordered_map<std::string, StackValueType>& localVariables, std::vector<StackValueType>& typeStack,
				std::vector<std::string>& structTypeStack);
		// Checks what the end of the body being checked (mBody) leaves against its declared outputs
		void checkBodyEnd(IAstNode* node, IAstNode* body, const std::vector<StackValueType>& typeStack,
				const std::vector<std::string>& structTypeStack);
		// The same for what one `return` leaves
		void checkReturn(IAstNode* node, const std::vector<StackValueType>& typeStack,
				const std::vector<std::string>& structTypeStack);
		// The checks the two share: the stack variable the stack stands on, and the types
		void checkOutputFloor(const IAstNode* node);
		void checkOutputTypes(IAstNode* node, const std::vector<StackValueType>& typeStack,
				const std::vector<std::string>& structTypeStack);
		// The effect of a `fn { }` is what its body leaves, so every way out has to leave the same.
		// typeStack, what the end leaves, becomes what holds on all of them; an end that cannot be
		// reached is not one.
		void settleInferredReturns(
				IAstNode* body, std::vector<StackValueType>& typeStack, std::vector<std::string>& structTypeStack);
		// Warns about each named input of a `def` that its body never refers to
		void warnUnusedParams(const std::vector<std::unique_ptr<IAstNode>>& params, const IAstNode* body);
		// Checks every anonymous function inside a value that the block walk does not descend
		// into -- an array literal's elements, a struct literal's field initializers.
		void checkAnonymousFunctionsWithin(
				IAstNode* node, const std::unordered_map<std::string, StackValueType>& enclosingLocals);
		void typeCheckInstruction(IAstNode* node, const char* name, std::vector<StackValueType>& typeStack,
				std::vector<std::string>& structTypeStack);

		// Helper: Type check an instruction (with optional error suppression for signature analysis)
		// typeCheckInstructionInternal, a builtin or a family of them each
		void checkBuiltinArithmetic(IAstNode* node, const char* name, std::vector<StackValueType>& typeStack,
				std::vector<std::string>& structTypeStack, bool reportErrors);
		void checkBuiltinComparison(IAstNode* node, const char* name, std::vector<StackValueType>& typeStack,
				std::vector<std::string>& structTypeStack, bool reportErrors);
		void checkBuiltinCast(IAstNode* node, std::vector<StackValueType>& typeStack,
				std::vector<std::string>& structTypeStack, bool reportErrors);
		// `name` is what a diagnostic calls the call: `call`, or the combinator running the value
		void checkBuiltinCall(IAstNode* node, std::vector<StackValueType>& typeStack,
				std::vector<std::string>& structTypeStack, bool reportErrors, const char* name = "call");
		// Reports a `!` or `?` on a name that is not a call which can fail
		template <typename Node>
		void rejectErrorSuffix(Node* node, const std::string& name);
		void typeCheckCombinator(class AstNodeInstruction* instr, IAstNode* block, size_t index,
				std::vector<StackValueType>& typeStack, std::unordered_map<std::string, StackValueType>& localVariables,
				std::vector<std::string>& structTypeStack);
		void checkBuiltinNth(IAstNode* node, std::vector<StackValueType>& typeStack,
				std::vector<std::string>& structTypeStack, bool reportErrors);
		void checkBuiltinSet(IAstNode* node, std::vector<StackValueType>& typeStack,
				std::vector<std::string>& structTypeStack, bool reportErrors);
		void checkBuiltinAppend(IAstNode* node, std::vector<StackValueType>& typeStack,
				std::vector<std::string>& structTypeStack, bool reportErrors);
		void checkBuiltinClone(IAstNode* node, std::vector<StackValueType>& typeStack,
				std::vector<std::string>& structTypeStack, bool reportErrors);
		bool checkBuiltinMachine(IAstNode* node, const char* name, std::vector<StackValueType>& typeStack,
				std::vector<std::string>& structTypeStack, bool reportErrors);
		bool checkBuiltinShuffle(IAstNode* node, const char* name, std::vector<StackValueType>& typeStack,
				std::vector<std::string>& structTypeStack, bool reportErrors);
		void typeCheckInstructionInternal(IAstNode* node, const char* name, std::vector<StackValueType>& typeStack,
				std::vector<std::string>& structTypeStack, bool reportErrors);

		bool isNumericType(StackValueType type) const;

		StackValueType getConstantType(const std::string& value) const;

		std::string findStructTypeByFields(const std::unordered_map<std::string, StackValueType>& accessedFields) const;

		StackValueType stringToStackValueType(const std::string& typeStr) const;

		// Follow a chain of `type` aliases to the name it finally stands for, so a check on
		// what a type *is* sees through the alias. `type Byte = u8` used to hide `u8` from the
		// sized-type rejection (specification 3.1.1) at every position that rejects it.
		// A circular alias stands for `any`: see breakAliasCycles.
		std::string resolveTypeAliasChain(const std::string& typeStr) const;

		// What a declared parameter or result type puts in a signature
		struct SignatureType {
			StackValueType stack;
			std::string name;	 // The type with its aliases resolved
			std::string tracked; // A struct, array or fn type, kept beside a PTR; empty otherwise
		};

		// `type` with each of the module's own structs in it qualified, wherever it stands:
		// `fn(Box<Point> -- i64)` is `fn(m::Box<m::Point> -- i64)`. Outside the module the bare name
		// may be another struct. Every file of the module must have been registered.
		std::string qualifyOwnStructs(const std::string& type, const std::string& moduleName,
				const std::vector<std::string>& typeParams) const;

		// The same for the recorded field types of the structs a module's file declares
		void qualifyStructFieldTypes(const IAstNode* root, const std::string& moduleName);

		// The one mapping every signature builder uses. `qualifyIn` is the module an unqualified
		// struct name belongs to, or empty to leave the name as written.
		SignatureType signatureType(const std::string& written, const std::string& qualifyIn) const;
		void addSignatureInput(FunctionSignature& sig, const std::string& written, const std::string& qualifyIn) const;
		void addSignatureOutput(FunctionSignature& sig, const std::string& written, const std::string& qualifyIn) const;

		// The sized integer type `typeStr` finally names, directly or through aliases, or ""
		// when it names something else.
		std::string sizedIntTypeThroughAliases(const std::string& typeStr) const;

		bool isValidTypeName(const std::string& typeStr) const;
		std::string invalidTypeMessage(const std::string& typeStr, const std::string& where) const;

		bool isStructTypeName(const std::string& typeStr) const;

		bool isCurrentTypeParam(const std::string& typeStr) const;

		// Helper: Find the registered struct type for method lookup (handles generic types)
		// Given a concrete type like Box<i64>, returns the registered type like Box<T> if method exists
		std::string findMethodStructType(const std::string& concreteType, const std::string& methodName) const;
		// Reports a call of a method that no struct on the stack has, where every type on it is known
		void reportNoSuchMethod(const IAstNode* call, const std::string& name,
				const std::vector<StackValueType>& typeStack, const std::vector<std::string>& structTypeStack);

		// Warn when `free` is given a struct whose `release` method it leaves out
		void warnFreeSkipsRelease(const IAstNode* node, const std::string& type);

		// The `release` method of a struct type, or null when it has none
		const AstNodeFunctionDeclaration* findReleaseMethod(const std::string& type) const;

		// Whether everything a struct holds goes with its last reference, as a `ct::Vec`'s does
		bool ownsOnlyCountedStorage(const std::string& type) const;

		// Report an error (gcc/clang style)
		void reportError(const char* message);
		void reportError(const IAstNode* node, const char* message);
		void reportErrorWithHint(const IAstNode* node, const char* message, const char* hint);
		// A value of type `actual` where `expected` is wanted, with a hint where only the type
		// arguments are missing
		void reportTypeMismatch(const IAstNode* node, const std::string& message, const std::string& expected,
				const std::string& actual);

		// Report an error conditionally (for signature analysis)
		void reportErrorConditional(const char* message, bool shouldReport);
		void reportErrorConditional(const IAstNode* node, const char* message, bool shouldReport);
		void reportErrorConditionalWithHint(
				const IAstNode* node, const char* message, const char* hint, bool shouldReport);
		// Counts an error and prints or stores it, once. Line 0 is no position.
		void reportErrorAt(size_t line, size_t column, const char* message, const char* hint);

		// Report a warning (gcc/clang style)
		void reportWarning(const IAstNode* node, const char* message);

		// Current filename being validated
		const char* mFilename;

		// Source file directory (extracted from mFilename)
		std::string mSourceDirectory;

		// Where a `use name` is looked for first; empty for mSourceDirectory
		std::string mProgramDirectory;

		// Current package name (extracted from mFilename)
		std::string mCurrentPackage;

		// Symbol table: all defined functions
		std::unordered_set<std::string> mDefinedFunctions;

		// Symbol table: all defined constants
		std::unordered_set<std::string> mDefinedConstants;

		// Symbol table: module-level `var` (mutable) — read like a constant,
		// writable via `-> name`. Tracked separately from constants so the
		// codegen can emit a load/store pair rather than a baked-in value.
		std::unordered_set<std::string> mDefinedGlobalVars;
		// Where each is declared: the file, and the program node of the parse it came from
		std::unordered_map<std::string, std::pair<std::string, const IAstNode*>> mGlobalVarDeclarations;

		// The first declaration of each name in a file merged into the program. A method goes by
		// `Struct::name`, an enum by `enum Name`.
		struct MergedDeclaration {
			IAstNode::Type kind;
			std::string label;
			std::string file;
			const IAstNode* root;
		};

		std::unordered_map<std::string, MergedDeclaration> mMergedDeclarations;
		// Parallel map from global var name to declared type string ("i64",
		// "f64", "ptr", "str", or a sized-int like "i32"). Used by the
		// type-check pass to push the correct StackValueType when a global
		// is referenced.
		std::unordered_map<std::string, std::string> mGlobalVarTypes;

		// Symbol table: all defined structs
		std::unordered_set<std::string> mDefinedStructs;

		// Symbol table: all defined enums
		std::unordered_set<std::string> mDefinedEnums;
		// Variant names of each enum, in declaration order, keyed by the name a `switch` case label
		// spells before the `::` -- so both `Status` and `mymod::Status` for a module's enum. Needed to
		// tell which variants a switch does not handle; mConstantValues holds the values but cannot
		// answer "which variants does this enum have".
		std::unordered_map<std::string, std::vector<std::string>> mEnumVariants;

		// Symbol table: type aliases (name → target type string)
		std::unordered_map<std::string, std::string> mTypeAliases;
		// The aliases of each imported module, which mean something only in that module
		std::unordered_map<std::string, std::unordered_map<std::string, std::string>> mModuleTypeAliases;

		// The same aliases by module, for `m::Num`, whichever scope is current
		struct ModuleAlias {
			std::string target;
			bool isPublic;
		};

		std::unordered_map<std::string, std::unordered_map<std::string, ModuleAlias>> mModuleAliases;

		// Where the program and the files merged into it first declare each alias
		struct AliasDeclaration {
			const IAstNode* node;
			const IAstNode* root;
			std::string file;
		};

		std::unordered_map<std::string, AliasDeclaration> mAliasDeclarations;
		// The aliases defined by way of themselves, and the chain each is part of
		std::unordered_map<std::string, std::vector<std::string>> mAliasCycles;

		// Track $"..." interpolation nodes already resolved (avoid double-resolution in merged modules)
		std::unordered_set<IAstNode*> mResolvedInterpolations;

		// Pre-collected structs and constants from main file (for sibling namespace support)
		// These are collected before sibling files are processed and should not trigger
		// duplicate errors when collectDefinitions runs on the main file
		std::unordered_set<std::string> mPreCollectedStructs;
		std::unordered_set<std::string> mPreCollectedConstants;

		// Constants brought into scope unqualified by a merged file import. A file may declare
		// a constant that one of its imports also declares - r_plane.qd and r_draw.qd in the
		// doom port both define SBARHEIGHT - and that is a shadow, not a redefinition. A second
		// declaration in the same file is one, and so are two merged files' (noteMergedDeclarations).
		std::unordered_set<std::string> mMergedImportedConstants;

		// Symbol table: all defined tests
		std::unordered_set<std::string> mDefinedTests;

		// Struct declarations: maps struct name -> AST node (for local structs)
		std::unordered_map<std::string, class AstNodeStructDeclaration*> mStructDeclarations;

		// Module struct declarations: maps struct name -> AST node (for module structs)
		std::unordered_map<std::string, class AstNodeStructDeclaration*> mModuleStructDeclarations;

		// Struct field types: maps struct name -> (field name -> type)
		std::unordered_map<std::string, std::unordered_map<std::string, StackValueType>> mStructFieldTypes;

		// Struct field struct types: maps struct name -> (field name -> struct type name)
		// Only populated for fields that are struct-typed (i.e., where the type is another struct)
		std::unordered_map<std::string, std::unordered_map<std::string, std::string>> mStructFieldStructTypes;

		// Fields declared `?T` rather than `T`: maps struct name -> set of field names. Both
		// name a struct and both are pointers on the stack, so they share
		// mStructFieldStructTypes; the difference is that a nullable field may be null, which
		// is how every linked structure starts out.
		std::unordered_map<std::string, std::unordered_set<std::string>> mStructNullableFields;

		// Struct field order: maps struct name -> vector of field names (in declaration order)
		std::unordered_map<std::string, std::vector<std::string>> mStructFieldOrder;

		// Struct fields with defaults: maps struct name -> set of field names that have default values
		std::unordered_map<std::string, std::unordered_set<std::string>> mStructFieldsWithDefaults;

		// Track which struct type each local variable holds (for PTR types)
		// Maps variable name -> struct type name (empty string if not a struct pointer)
		std::unordered_map<std::string, std::string> mLocalVariableStructTypes;

		// The locals from outside the block being checked, with their types there. Code outside
		// the block goes by those, so a store in it has to keep them.
		std::unordered_map<std::string, StackValueType> mOuterLocals;

		// The locals a closure or a `defer` written so far refers to, with the types it was checked with
		std::unordered_map<std::string, StackValueType> mSharedLocals;

		// Names that stand for a `for` iterator here. `->` to one makes a new local.
		std::unordered_set<std::string> mIteratorNames;

		// Whether the code being checked is in a `defer`
		bool mInDefer = false;

		std::string mFinalStackFunction;
		std::vector<StackValueType> mFinalStackTypes;
		std::vector<std::string> mFinalStackStructTypes;

		// Track function pointer signatures for local variables
		// Maps variable name -> function signature (for variables that hold function pointers)
		std::unordered_map<std::string, FunctionSignature> mLocalVariableFnSignatures;

		// Constant values: maps constant name -> value string
		std::unordered_map<std::string, std::string> mConstantValues;

		// Imported modules: tracks which modules have been imported via 'use' statements
		std::unordered_set<std::string> mImportedModules;

		// Imported libraries: maps namespace -> library name (e.g., "std" -> "libstdqd.so")
		std::unordered_map<std::string, std::string> mImportedLibraries;

		// Imported library functions: maps namespace::function -> true (e.g., "std::printf" -> true)
		std::unordered_set<std::string> mImportedLibraryFunctions;

		// Every function an `import` block of the program or of a merged file declares: its bare name
		// -> the namespace::name it has to be called by. Only for telling the two apart; a bare name
		// here resolves to nothing.
		std::unordered_map<std::string, std::string> mImportedFunctionNames;

		// Loaded module files: tracks which specific files have been loaded (to prevent duplicate loads)
		std::unordered_set<std::string> mLoadedModuleFiles;

		// Module dependency chain: tracks the current chain of module imports being processed
		// Used to detect circular dependencies (e.g., A -> B -> C -> A)
		std::vector<std::string> mModuleDependencyChain;

		// Module functions: maps module name -> set of function names in that module
		// Maps module name -> (function name -> isPublic flag)
		std::unordered_map<std::string, std::unordered_map<std::string, bool>> mModuleFunctions;

		// Module name -> names of its structs' methods, callable as `module::method`, and whether any
		// method of the name is public. Apart from mModuleFunctions: a function may share the name.
		std::unordered_map<std::string, std::unordered_map<std::string, bool>> mModuleMethods;

		// The functions each module declares itself. One of these takes module::name before a
		// function of the same name from the module's `import` blocks.
		std::unordered_map<std::string, std::unordered_set<std::string>> mModuleOwnFunctions;

		// Module constants: maps module name -> (constant name -> isPublic flag)
		std::unordered_map<std::string, std::unordered_map<std::string, bool>> mModuleConstants;

		// Module constant values: maps "module::name" -> value string
		std::unordered_map<std::string, std::string> mModuleConstantValues;

		// Module structs: maps module name -> (struct name -> isPublic flag)
		std::unordered_map<std::string, std::unordered_map<std::string, bool>> mModuleStructs;

		// Module imported functions: maps module name -> (function name -> ImportedFunctionInfo)
		// Only contains public imported functions that are exported by the module
		std::unordered_map<std::string, std::unordered_map<std::string, ImportedFunctionInfo>> mModuleImportedFunctions;

		// The libraries each module imports from, whether or not it exports what it imports
		std::unordered_map<std::string, std::unordered_set<std::string>> mModuleLibraries;

		// Module directories: maps module name -> directory path where module was found
		std::unordered_map<std::string, std::string> mModuleDirectories;

		// Modules merged into main namespace (local file imports)
		// For these modules, "Module::Struct" and "Struct" are equivalent types
		std::unordered_set<std::string> mMergedModules;

		// Function signatures: stack effect of each function
		std::unordered_map<std::string, FunctionSignature> mFunctionSignatures;

		// Struct methods: maps structType -> (methodName -> isPublic)
		std::unordered_map<std::string, std::unordered_map<std::string, bool>> mStructMethods;

		// Struct method declarations: maps structType -> (methodName -> AstNodeFunctionDeclaration*)
		std::unordered_map<std::string, std::unordered_map<std::string, AstNodeFunctionDeclaration*>>
				mStructMethodDecls;

		// Error count
		size_t mErrorCount;

		// Whether a sibling or a module had parse errors
		bool mModuleParseFailed = false;

		// Warning count
		size_t mWarningCount;

		// Track reported errors to avoid duplicates (key: file:line:column:message)
		std::unordered_set<std::string> mReportedErrors;

		// Whether warnings should be treated as errors
		bool mWerror;

		// Whether this is validating a module file (vs main entry point)
		bool mIsModuleFile;

		// Error storage for LSP
		bool mStoreErrors;
		std::vector<ErrorInfo> mStoredErrors;

		// The lines of the validated file to warn about; a first line of 0 is no restriction
		size_t mWarningFirstLine = 0;
		size_t mWarningLastLine = SIZE_MAX;

		// Whether the file being checked is one the program only uses, not the validated one
		bool mCheckingMergedFile = false;

		std::unordered_set<std::string>* mSharedWarnings = nullptr;

		// Current function's type parameters (for generic functions)
		// Set when entering a generic function, cleared when leaving
		std::vector<std::string> mCurrentTypeParams;
		// The stack variables of the function being checked, and the one its modelled stack
		// currently stands on: the values below everything in typeStack. Calling a function value
		// whose type reaches into it replaces it with the value's output variable.
		std::vector<std::string> mCurrentStackVariables;
		std::string mFloorStackVariable;
		const IAstNode* mCurrentFunctionBody = nullptr;

		// Whether the current function being validated is fallible (can throw)
		// Used to restrict 'panic' to only be called in fallible functions
		bool mCurrentFunctionFallible;

		// A stack as some statement leaves it
		struct StackAt {
			IAstNode* node;
			std::vector<StackValueType> typeStack;
			std::vector<std::string> structTypeStack;
		};

		// What a `return` in the body being checked has to leave. A body inside another, a lambda
		// or a `defer`, has its own; the enclosing one is put back after it.
		struct BodyContext {
			enum class Kind {
				Unchecked, // code outside any body
				Declared,  // a signature's outputs
				Test,	   // nothing
				Inferred,  // a `fn { }`: what its other ways out leave
				Defer	   // the stack as the `defer` found it
			};
			Kind kind = Kind::Unchecked;
			// Declared and Test: `label` opens each message ("Function 'f'").
			// Declared: nameOutputs refers to an output by its name rather than its position
			std::string label;
			bool nameOutputs = false;
			const std::vector<std::unique_ptr<IAstNode>>* outputs = nullptr;
			std::string outputStackVariable;
			// Defer: the depth at its start
			size_t depth = 0;
			// Inferred: what each `return` leaves
			std::vector<StackAt> returns;
			// The code being checked follows a statement that diverges, so it never runs
			bool unreachable = false;
		};

		BodyContext mBody;

		// Functions and tests whose body referenced a removed builtin. Their stack
		// simulation is meaningless from that point on - the removed name pushes
		// nothing - so type checking skips them rather than emitting a cascade of
		// underflow/arity errors on lines the user must not change.
		std::unordered_set<const IAstNode*> mBodiesWithRemovedBuiltins;
		// The resolved signature of each fallible `call` site, keyed by the instruction node. A
		// `call` has no name to look up, so this is where the `if`/`switch` after a bare one
		// finds what the callee produces.
		std::unordered_map<const IAstNode*, FunctionSignature> mCallSiteSignatures;

		// The bare fallible calls seen so far and the name each is reported under: what a `when`
		// or `unless` looks up to see whether its condition is such a call's status
		std::unordered_map<const IAstNode*, std::string> mBareFallibleCalls;

		// Anonymous functions whose body has been checked. The same one can be reached twice --
		// a module's AST is validated once per importer -- and it is only worth one diagnostic.
		std::unordered_set<const IAstNode*> mCheckedAnonFunctions;

		// Inferring a `fn { }`'s effect walks its body on more and more inputs until it stops
		// underflowing. While a trial walk runs, diagnostics are held back, and an underflow is
		// only noted.
		int mInferringEffect = 0;
		// The named inputs of the function being checked when it leaves them on the stack, with
		// how it is spelled, so naming one in the body is reported as needing `def` rather than
		// as an undefined identifier
		std::unordered_map<std::string, std::string> mUnboundParameters;
		// How to make the function being checked fallible, for a diagnostic: a `fn { }` has no
		// signature to add the `!` to.
		std::string fallibleRemedy() const;
		bool mInferenceUnderflow = false;
		std::string inferAnonymousFunctionType(class AstNodeAnonymousFunction* anonFunc,
				const std::unordered_map<std::string, StackValueType>& locals);
		std::unordered_set<const IAstNode*> mUndefinedNodes;

		// Pending function signature - set when an anonymous function or function pointer
		// with known signature is pushed onto the stack, used by 'call' instruction
		std::optional<FunctionSignature> mPendingFnSignature;

		// Additional module search paths from -I flags
		std::vector<std::string> mIncludePaths;
		std::unordered_map<std::string, std::string> mModuleVersionPins;

		// Freestanding mode: see setFreestandingMode().
		bool mFreestandingMode = false;

		// See setAllowUnsetEnv().
		bool mAllowUnsetEnv = false;

		// Whether we're currently type checking inside a loop body
		// When true, type errors are suppressed (but method calls are still marked)
		bool mInLoopBody;

		// Whether the current function has unpredictable stack effects
		// When true, output validation is skipped (e.g., 'read' has dynamic stack effect,
		// or unhandled instructions whose stack effects are unknown)
		bool mHasUnpredictableStack;

		// Where each `break`/`continue`/`while`/`until` in the loop body being checked leaves the stack. A
		// `loop` has no fall-through exit, so its breaks are what define the depth after it.
		// Saved and restored around every loop, so an inner loop's jumps are not attributed to
		// the outer one.
		struct LoopJump {
			IAstNode* node;
			bool isBreak;
			std::vector<StackValueType> typeStack;
			std::vector<std::string> structTypeStack;
			bool unreachable; // written after a statement that diverges
		};

		std::vector<LoopJump> mLoopJumps;

		// Source text for error context printing (optional, may be null)
		const char* mSource;

		// Cached parsed module ASTs - populated during validation for reuse by callers
		// Key: file path, Value: ParsedModuleAst with AST ownership
		std::unordered_map<std::string, ParsedModuleAst> mParsedModuleAsts;
		// Order in which modules were parsed (for dependency-aware processing)
		std::vector<std::string> mParsedModuleOrder;
		// Where the load in progress keeps the files it has yet to analyze; null when there is none
		std::vector<RegisteredModuleFile>* mRegisteredModuleFiles = nullptr;

		// Sibling files for directory-based namespace system
		// These are automatically merged into the main namespace
		std::vector<std::string> mSiblingFiles;

		// The parsed files of setNamespaceFiles(), and their canonical paths with the validated
		// file's own, which no `use` loads
		std::vector<ParsedModuleAst> mNamespaceFiles;
		bool mNamespaceIsModule = false;
		std::unordered_set<std::string> mNamespacePaths;
		std::string mDisplayFilename;

		// While it lives, errors are reported in another file: the one whose AST is being walked.
		// Both strings must outlive it.
		class FileScope {
		public:
			FileScope(SemanticValidator& validator, const std::string& filename, const std::string& source)
				: mValidator(validator), mSavedFilename(validator.mFilename), mSavedSource(validator.mSource) {
				validator.mFilename = filename.c_str();
				validator.mSource = source.c_str();
			}

			~FileScope() {
				mValidator.mFilename = mSavedFilename;
				mValidator.mSource = mSavedSource;
			}

			FileScope(const FileScope&) = delete;
			FileScope& operator=(const FileScope&) = delete;

		private:
			SemanticValidator& mValidator;
			const char* mSavedFilename;
			const char* mSavedSource;
		};

		// While it lives, type names mean what they do in `moduleName`: its aliases replace the
		// program's. A merged file shares the program's names, so nothing changes for one.
		class ModuleAliasScope {
		public:
			ModuleAliasScope(SemanticValidator& validator, const std::string& moduleName, bool merged)
				: mValidator(validator), mModuleAliases(merged ? nullptr : &validator.mModuleTypeAliases[moduleName]) {
				if (mModuleAliases) {
					std::swap(mValidator.mTypeAliases, *mModuleAliases);
				}
			}

			~ModuleAliasScope() {
				if (mModuleAliases) {
					std::swap(mValidator.mTypeAliases, *mModuleAliases);
				}
			}

			ModuleAliasScope(const ModuleAliasScope&) = delete;
			ModuleAliasScope& operator=(const ModuleAliasScope&) = delete;

		private:
			SemanticValidator& mValidator;
			std::unordered_map<std::string, std::string>* mModuleAliases;
		};

		const char* displayFilename() const {
			return mDisplayFilename.empty() ? mFilename : mDisplayFilename.c_str();
		}
	};

} // namespace Qd

#endif // QD_QC_SEMANTIC_VALIDATOR_H
