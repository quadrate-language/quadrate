// Internal implementation header for LlvmGenerator
// Not part of public API - only for use by generator_*.cc files

#ifndef QD_LLVMGEN_GENERATOR_IMPL_H
#define QD_LLVMGEN_GENERATOR_IMPL_H

#include <quadrate/llvmgen/generator.h>
#include <quadrate/rt/d128.h>

// Suppress all warnings from LLVM headers (third-party code)
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wpedantic"
#endif

#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/DIBuilder.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/LegacyPassManager.h>
#include <llvm/IR/MDBuilder.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Verifier.h>
#include <llvm/MC/TargetRegistry.h>
#include <llvm/Passes/PassBuilder.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/TargetSelect.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Target/TargetMachine.h>
#include <llvm/Target/TargetOptions.h>
#include <llvm/TargetParser/Host.h>
#include <llvm/TargetParser/Triple.h>
#include <llvm/Transforms/IPO.h>
#include <llvm/Transforms/IPO/AlwaysInliner.h>
#include <llvm/Transforms/IPO/GlobalDCE.h>
#include <llvm/Transforms/InstCombine/InstCombine.h>
#include <llvm/Transforms/Scalar.h>
#include <llvm/Transforms/Scalar/GVN.h>
#include <llvm/Transforms/Utils.h>

// OrcJIT headers for JIT execution
#include <llvm/ExecutionEngine/Orc/JITTargetMachineBuilder.h>
#include <llvm/ExecutionEngine/Orc/LLJIT.h>
#include <llvm/ExecutionEngine/Orc/ThreadSafeModule.h>

#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include <quadrate/qc/ast_node.h>
#include <quadrate/qc/ast_node_anonymous_function.h>
#include <quadrate/qc/ast_node_array_literal.h>
#include <quadrate/qc/ast_node_break.h>
#include <quadrate/qc/ast_node_conditional_break.h>
#include <quadrate/qc/ast_node_constant.h>
#include <quadrate/qc/ast_node_continue.h>
#include <quadrate/qc/ast_node_defer.h>
#include <quadrate/qc/ast_node_enum.h>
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
#include <quadrate/qc/ast_node_return.h>
#include <quadrate/qc/ast_node_scoped.h>
#include <quadrate/qc/ast_node_struct.h>
#include <quadrate/qc/ast_node_switch.h>
#include <quadrate/qc/ast_node_test.h>
#include <quadrate/qc/ast_node_use.h>
#include <quadrate/qc/numeric_literal.h>
#include <quadrate/qc/string_literal.h>
#include <quadrate/qc/type_names.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Qd {

	// Default stack size for runtime context creation
	static const size_t DEFAULT_STACK_SIZE = 1024;

	// Forward declarations for helper functions
	bool looksLikeStructType(const std::string& typeStr);
	bool isArrayType(const std::string& typeStr);
	bool isFnType(const std::string& typeStr);

	/**
	 * @brief True when `bb` ends in a terminator instruction.
	 *
	 * Deliberately not `bb->getTerminator() != nullptr`. LLVM 23 redefined
	 * getTerminator() from "returns null if the block is not well formed" to
	 * asserting hasTerminator(), so the old spelling aborts an assertions build
	 * the moment it is asked about a block still under construction -- which is
	 * the only reason anything here asks. The replacements LLVM added in that
	 * same change (hasTerminator, getTerminatorOrNull) do not exist in 22 and
	 * earlier, so neither is usable while both are supported. empty() and
	 * back().isTerminator() mean the same thing in every version.
	 */
	inline bool isTerminated(const llvm::BasicBlock* bb) {
		return bb != nullptr && !bb->empty() && bb->back().isTerminator();
	}

	class LlvmGenerator::Impl {
	public:
		std::unique_ptr<llvm::LLVMContext> context;
		std::unique_ptr<llvm::Module> module;
		std::unique_ptr<llvm::IRBuilder<>> builder;

		// Debug info generation
		std::unique_ptr<llvm::DIBuilder> debugBuilder;
		llvm::DICompileUnit* compileUnit = nullptr;
		llvm::DIFile* debugFile = nullptr;
		std::vector<llvm::DIScope*> debugScopeStack;
		bool debugInfoEnabled = false;
		std::string sourceFileName;
		llvm::DIType* contextDebugType = nullptr;
		llvm::DIType* stackElementDebugType = nullptr;
		llvm::DIType* int64DebugType = nullptr;
		llvm::DIType* floatDebugType = nullptr;
		llvm::DIType* stringDebugType = nullptr;

		// Map of local variable names to their declared types (from function parameters)
		std::unordered_map<std::string, std::string> localVariableTypeHints;

		// Track the last type pushed to the stack for debug info inference
		// This helps show proper types for untyped locals like "42 -> x"
		enum class LastPushedType {
			UNKNOWN,
			INTEGER,
			FLOAT,
			STRING,
			POINTER
		};
		LastPushedType lastPushedType = LastPushedType::UNKNOWN;

		// Optimization level (0-3)
		int optimizationLevel = 0;

		// Export mode - use external linkage for shared library compilation
		bool exportMode = false;

		// Stack size
		size_t stackSize = DEFAULT_STACK_SIZE;

		// Target triple for cross-compilation (empty = use host default)
		std::string targetTriple;

		// Runtime types
		llvm::Type* contextPtrTy = nullptr;
		llvm::Type* execResultTy = nullptr;
		llvm::Type* stackElementTy = nullptr;
		llvm::Type* slotValueTy = nullptr;			 ///< A slot's value: two words, the second used by d128 alone
		llvm::StructType* contextStructTy = nullptr; // Cached context struct layout:
													 // {st, error_code, error_msg, argc, argv, program_name, has_error}

		// Field indices into contextStructTy. Must match qd_context in
		// lib/rt/include/quadrate/rt/context.h.
		static constexpr unsigned CTX_FIELD_ERROR_CODE = 1;
		static constexpr unsigned CTX_FIELD_HAS_ERROR = 6;

		llvm::StructType* stackStructTy = nullptr; // Cached stack struct layout: {data, capacity, size}
		llvm::PointerType* ptrTy = nullptr;		   // Cached pointer type (replaces PointerType::getUnqual(*context))
		llvm::Type* int64Ty = nullptr;			   // Cached i64 type
		llvm::Type* int32Ty = nullptr;			   // Cached i32 type

		// Runtime functions
		llvm::Function* createContextFn = nullptr;
		llvm::Function* freeContextFn = nullptr;
		llvm::Function* pushIntFn = nullptr;
		llvm::Function* pushFloatFn = nullptr;
		llvm::Function* pushStrFn = nullptr;
		llvm::Function* pushStrRefFn = nullptr;
		// Pointers whose kind is known (qd_ptr_kind), and slots copied and released by theirs
		llvm::Function* pushStructFn = nullptr;
		llvm::Function* pushRawFn = nullptr;
		llvm::Function* pushArrayFn = nullptr;
		llvm::Function* pushPtrKindFn = nullptr;
		llvm::Function* pushSlotFn = nullptr;
		llvm::Function* releaseSlotFn = nullptr;
		llvm::Function* retainSlotFn = nullptr;
		llvm::Function* retainStructFn = nullptr;
		llvm::Function* releaseStructFn = nullptr;
		llvm::Function* retainArrayFn = nullptr;
		llvm::Function* releaseArrayFn = nullptr;
		llvm::Function* nlFn = nullptr;
		llvm::Function* stackPopFn = nullptr;
		llvm::Function* stackSizeFn = nullptr;
		llvm::Function* stackTruncateFn = nullptr;
		llvm::Function* pushCallFn = nullptr;
		llvm::Function* popCallFn = nullptr;
		llvm::Function* assertionResetFn = nullptr;
		llvm::Function* assertionFailuresFn = nullptr;
		llvm::Function* checkStackFn = nullptr;
		llvm::Function* mallocFn = nullptr;
		llvm::Function* freeFn = nullptr;
		llvm::Function* qdStringReleaseFn = nullptr;
		llvm::Function* qdStringRetainFn = nullptr;
		llvm::Function* pushD128BitsFn = nullptr;
		llvm::Function* qdStringDataFn = nullptr;
		llvm::Function* qdStructAllocFn = nullptr;
		llvm::Function* addFn = nullptr;
		llvm::Function* subFn = nullptr;
		llvm::Function* mulFn = nullptr;
		llvm::Function* exitFn = nullptr;
		llvm::Function* fatalRecoverFn = nullptr;
		llvm::Function* printStackTraceFn = nullptr;
		llvm::Function* installCrashHandlerFn = nullptr;
		llvm::Function* printErrorMsgFn = nullptr;
		llvm::Function* copyErrorMsgFn = nullptr;
		llvm::Function* restoreErrorMsgFn = nullptr;

		// A block that jumps to a merge point, and the compile-time stack it leaves
		using ArmExit = std::pair<llvm::BasicBlock*, std::vector<llvm::Value*>>;

		// Loop context for break/continue
		struct LoopContext {
			llvm::BasicBlock* breakTarget;
			llvm::BasicBlock* continueTarget;

			// Where each `break` and `continue` leaves from, on the compile-time-stack path
			std::vector<ArmExit> breaks;
			std::vector<ArmExit> continues;
		};

		std::vector<LoopContext> loopStack;

		// User-defined functions
		std::map<std::string, llvm::Function*> userFunctions;
		std::map<std::string, bool> fallibleFunctions;
		std::set<std::string> importedCFunctions;
		// The declared result types of each imported C function, which a failed native call
		// does not push: the caller pushes their zero values in its place
		std::map<std::string, std::vector<std::string>> importedOutputTypes;
		std::map<std::string, std::string> functionReturnStructType;
		// For methods: maps register name to receiver position from top of stack
		// (i.e., number of non-receiver args). Used for fallback method resolution
		// when the semantic validator didn't mark the call as a method call.
		std::map<std::string, size_t> methodReceiverPosition;

		// Native calling convention for optimized functions
		// Maps register name (e.g. "fib") to the native LLVM function
		std::map<std::string, llvm::Function*> nativeFunctions;

		// PTR is a `ptr` input, an i64 in native code: compared and stored as one, and turned
		// back into an address only by the memory words. A native version takes one and never
		// returns one, so it holds no reference of its own: its caller's lasts the call.
		// STR is a `str` input, held as PTR is: read by `len` and `nth`, released by the caller
		enum class NativeParamType {
			I64,
			F64,
			PTR,
			STR
		};

		// A native version returns nothing, its one result, or its results as a struct of them
		// in order, the first deepest on the stack
		struct NativeFuncInfo {
			size_t inputCount;
			size_t outputCount;
			std::vector<NativeParamType> inputTypes;
			std::vector<NativeParamType> outputTypes; // outputCount of them
		};

		std::map<std::string, NativeFuncInfo> nativeFuncInfo;

		// Compile-time value stack (active when useCompileTimeStack=true)
		std::vector<llvm::Value*> compileTimeStack;
		bool useCompileTimeStack = false;

		// Return value alloca for native functions (used by return statement)
		llvm::AllocaInst* nativeReturnAlloca = nullptr;
		// The native version being generated, for a `return` to store its results by
		const NativeFuncInfo* currentNativeInfo = nullptr;

		// Set when the native body being generated puts an i64 where it has an f64, or the reverse:
		// in a local, or where branches or loop edges meet. A machine slot has one type, so the
		// body is dropped and generateNativeForwarder writes another.
		bool nativeTypeClash = false;

		// Native local variables: name → alloca (i64 or f64) for compile-time stack mode
		std::map<std::string, llvm::AllocaInst*> nativeLocalVariables;

		// Module constants
		std::map<std::string, std::string> moduleConstants;

		// Module-level mutable variables declared with `var`: the LLVM global that holds the
		// value, and its type. Reads of the identifier lower to a load from the global;
		// `-> name` writes lower to a store. Keyed as moduleConstants is, and read through
		// findGlobalVar.
		struct GlobalVar {
			llvm::GlobalVariable* gv;
			std::string type;
		};

		std::map<std::string, GlobalVar> moduleGlobalVars;

		// Whether what is being declared or generated belongs to a module that is not merged into
		// the program. Its own globals are named qualified there (resolveNames), so a bare name is
		// never a global: the program's may have the same one.
		bool inSeparateModule = false;

		// Module-level vars whose initializer allocates -- a struct construction or a
		// string literal. Both need a runtime init sequence in `main`: a struct calls
		// qd_struct_alloc and writes fields at runtime, and a refcounted string needs a
		// heap header no LLVM static initializer can express. The IAstNode* is the
		// initializer node held by the var node.
		struct PendingGlobalInit {
			llvm::GlobalVariable* gv;
			IAstNode* init;		 ///< Null for the string literal of an `any` global
			std::string literal; ///< That literal, as written
		};

		std::vector<PendingGlobalInit> pendingHeapGlobalInits;

		// Module ASTs
		std::vector<std::pair<std::string, IAstNode*>> moduleASTs;

		// Modules that should be merged into main namespace
		// Functions from these modules are also registered with unqualified names
		std::set<std::string> mergedModules;

		// Module source files for debug info
		std::map<std::string, std::string> moduleSourceFiles;

		// Per-module debug files
		std::map<std::string, llvm::DIFile*> moduleDebugFiles;

		// Imported libraries for linking
		std::set<std::string> importedLibraries;

		// Global string cache to avoid creating duplicate constants
		std::map<std::string, llvm::Value*> globalStringCache;

		// Additional library search paths
		std::vector<std::string> librarySearchPaths;

		// Function context
		// Where a `return`, `?` or `panic` goes: in a loop on the runtime stack, that loop's defers first
		llvm::BasicBlock* currentFunctionReturnBlock = nullptr;
		bool currentFunctionIsFallible = false;
		std::string currentFunctionLabel; // as the message of a failed result check names it
		// i64: the code a fallible function itself failed with, 0 while it has not. The error
		// state on the context cannot say: it also holds the failures the body handled. Null in a
		// function that is not fallible.
		llvm::AllocaInst* currentFunctionFailure = nullptr;
		// ptr: a copy of that failure's message, owned by the function until its failure exit hands
		// it to the context. Set only when currentFunctionFailure is non-zero.
		llvm::AllocaInst* currentFunctionFailureMsg = nullptr;
		bool currentFunctionIsIntegerOnly = false;
		bool currentFunctionIsMain = false;

		// Current module prefix
		std::string currentModulePrefix = "main";

		// The main module name
		std::string mainModuleName = "main";

		// Defer statements.
		//
		// A `defer` is collected here when codegen walks past it, and its body is emitted at
		// scope exit. Collection is lexical, but *execution* must not be: a defer written inside
		// an `if`/`switch` arm that was not taken, or after a `?` that propagated out early, was
		// never reached and must not run. Each entry therefore carries an i1 flag alloca, stored
		// `true` where the defer statement sits and tested at scope exit.
		struct DeferEntry {
			AstNodeDefer* node;
			llvm::Value* reached; ///< i1 alloca: did control actually reach the defer statement?
		};

		std::vector<std::vector<DeferEntry>> deferScopeStack;

		// Compilation status
		bool compilationFailed = false;

		// Local variables
		std::map<std::string, llvm::AllocaInst*> localVariables;
		std::map<std::string, std::string> localVariableStructTypes;

		// Captured variables
		std::map<std::string, llvm::AllocaInst*> capturedVariableRefs;
		std::set<std::string> heapAllocatedCaptures;
		std::set<std::string> indirectLocalVariables;
		std::set<std::string> closureVariables;

		// Tracking for smart operations
		std::string lastStructConstructed;
		std::string lastFieldAccessResultType;

		// Anonymous function tracking
		size_t anonymousFunctionCounter = 0;
		std::string lastGeneratedAnonFuncName;
		bool lastGeneratedWasClosure = false;

		// The enclosing function's variable of a `for` iterator's name, set aside for the loop's
		// body: there the name is the iterator, or what the body itself assigns to it.
		struct HiddenLocal {
			std::map<std::string, llvm::AllocaInst*>::node_type local;
			std::map<std::string, llvm::AllocaInst*>::node_type nativeLocal;
			std::map<std::string, llvm::AllocaInst*>::node_type capturedRef;
			std::map<std::string, std::string>::node_type structType;
			std::set<std::string>::node_type indirect;
			std::set<std::string>::node_type closure;
		};

		// Numbers the locals a loop body declared under its iterator's name, or a field default
		// declared
		size_t loopShadowCounter = 0;

		// Function pointer aliases
		std::map<std::string, llvm::Function*> functionPointerAliases;

		// Struct definitions
		struct FieldInfo {
			std::string name;
			std::string typeName;
			size_t offset;
			size_t size;
			bool isTypeParam = false;
			std::vector<IAstNode*> defaultValue;			 // Default value expression nodes (not owned)
			CastDirection defaultCast = CastDirection::NONE; // What the default needs to fit the field
		};

		struct StructLayout {
			std::string name;
			std::vector<FieldInfo> fields;
			size_t totalSize;
			bool isPacked = false;
		};

		std::map<std::string, StructLayout> structDefinitions;
		std::map<std::string, llvm::Function*> structDestructors;
		// `__qd_clone_<S>`: the shallow copy `clone` calls, one per struct that can be cloned.
		std::map<std::string, llvm::Function*> structCloners;
		std::string currentModuleName;

		// Test mode
		bool testMode = false;
		std::vector<std::pair<llvm::Function*, std::string>> collectedTests;
		llvm::Value* testErrorAlloca = nullptr;

		// Coverage mode (only meaningful when testMode is also true).
		bool coverageMode = false;
		// Names of user functions whose bodies were instrumented for coverage,
		// in the order they were registered. Index in this vector is the
		// runtime coverage idx passed to qd_coverage_mark.
		std::vector<std::string> coverageFunctionNames;

		// Freestanding mode: no libc, no auto-main, exports _start instead.
		bool freestandingMode = false;

		// Iterator variables
		std::unordered_map<std::string, llvm::Value*> iteratorVars;

		// The float half of a `for` iterator on the runtime-stack path, where the
		// bounds carry their type at run time rather than in the IR. The loop
		// advances both an integer and a float iterator and reads whichever the
		// bounds' types select; `iteratorVars` holds the integer half.
		// Absent for a loop whose bounds are known to be integers.
		struct FloatIterator {
			llvm::Value* value;	  ///< the double iterator
			llvm::Value* isFloat; ///< i1: which half the body should read
		};

		std::unordered_map<std::string, FloatIterator> iteratorFloatVars;

		// Constructor
		Impl(const std::string& moduleName) {
			context = std::make_unique<llvm::LLVMContext>();
			module = std::make_unique<llvm::Module>(moduleName, *context);
			builder = std::make_unique<llvm::IRBuilder<>>(*context);
		}

		// Core generation methods
		void setupRuntimeDeclarations();
		llvm::Value* getOrCreateGlobalString(const std::string& str);
		void createForwardingWrapperBody(llvm::Function* wrapperFn, llvm::Function* targetFn);
		// Clear all per-function codegen state (locals, captures, type hints, ...)
		void resetFunctionState();
		// Emit qd_push_call for a function/test frame; returns the display-name string value
		llvm::Value* emitPushCallFrame(
				llvm::Value* ctx, const std::string& displayName, const std::string& namePrefix, size_t line);
		bool generateProgram(IAstNode* root);
		bool generateFunction(
				AstNodeFunctionDeclaration* funcNode, bool isMain, const std::string& namePrefix = "main");
		// The LLVM function usr_<prefix>_[<ReceiverType>_]<name>, created with `linkage` if not declared yet
		llvm::Function* getOrCreateUserFunction(AstNodeFunctionDeclaration* funcNode, const std::string& prefix,
				llvm::GlobalValue::LinkageTypes linkage);
		// Register `fn` under every name calls reach it by; returns the qualified one
		std::string registerUserFunction(
				AstNodeFunctionDeclaration* funcNode, const std::string& prefix, llvm::Function* fn);
		// Declare a function (create LLVM function and register in userFunctions, but don't generate body)
		bool declareFunction(AstNodeFunctionDeclaration* funcNode, const std::string& namePrefix);
		std::string returnStructType(AstNodeFunctionDeclaration* funcNode);
		bool generateMainEntry(
				AstNodeFunctionDeclaration* funcNode, const std::string& namePrefix, llvm::DIFile* funcDebugFile);
		/// Creates the function's subprogram and enters its debug scope; does nothing without debug info
		void beginFunctionDebugScope(llvm::Function* fn, AstNodeFunctionDeclaration* funcNode,
				const std::string& linkageName, llvm::DIFile* file);
		/// Makes `ctx` visible to the debugger through its alloca; does nothing without debug info
		void declareContextDebugVariable(
				llvm::AllocaInst* ctxAlloca, AstNodeFunctionDeclaration* funcNode, llvm::DIFile* file);
		bool isIntegerOnlyFunction(AstNodeFunctionDeclaration* funcNode);
		llvm::Function* settledNativeVersion(AstNodeFunctionDeclaration* funcNode, const std::string& registerName);
		/// False when the body cannot be native after all: the native version then forwards to
		/// `stackFn`, whose body is still to be generated
		bool generateNativeBody(AstNodeFunctionDeclaration* funcNode, llvm::Function* nativeFn, llvm::Function* stackFn,
				const std::string& registerName, llvm::Value* ctx, llvm::BasicBlock* entryBB,
				llvm::BasicBlock* returnBB);
		void generateNativeForwarder(llvm::Function* nativeFn, llvm::Function* stackFn, const NativeFuncInfo& info);
		bool generateStackBody(AstNodeFunctionDeclaration* funcNode, const std::string& namePrefix, llvm::Value* ctx,
				llvm::BasicBlock* returnBB);
		llvm::Function* declareNativeVersion(AstNodeFunctionDeclaration* funcNode, const std::string& fnName,
				llvm::GlobalValue::LinkageTypes linkage, NativeFuncInfo& info);
		void declareImport(AstNodeImport* importNode, const std::string& moduleName);
		bool moduleDeclaresFunction(const std::string& moduleName, const std::string& name) const;

		// generateProgram's phases, in the order it runs them
		void applyTargetLayout();
		void declareImports(IAstNode* root);
		void collectConstants(IAstNode* root);
		void collectGlobalVars(IAstNode* root);
		void processStructs(IAstNode* root);
		bool generatesCMain(IAstNode* root);
		void declareProgramFunctions(IAstNode* root, bool generateCMain);
		bool declareModuleFunctions(IAstNode* root);
		bool generateFunctionBodies(IAstNode* root, bool generateCMain);
		bool generateTests(IAstNode* root);
		bool generateEntryPoints(IAstNode* root, bool generateCMain);
		bool isReachable(AstNodeFunctionDeclaration* funcNode, const std::string& moduleName,
				const std::string& qualifiedName) const;
		llvm::Function* generateTest(AstNodeTest* testNode, const std::string& namePrefix = "main");
		bool generateTestRunner(const std::vector<std::pair<llvm::Function*, std::string>>& tests);

		// Node generation
		void generateNode(IAstNode* node, llvm::Value* ctx);
		void generateInstruction(AstNodeInstruction* inst, llvm::Value* ctx);
		bool generateCompileTimeInstruction(AstNodeInstruction* inst, llvm::Value* ctx);
		bool shuffleCompileTimeStack(const std::string& name);
		void generateCompileTimeStringRead(const std::string& name, llvm::Value* ctx);
		bool generateInstructionMethodCall(AstNodeInstruction* inst, llvm::Value* ctx);
		void generateCast(AstNodeInstruction* inst, llvm::Value* ctx);
		void generateClone(AstNodeInstruction* inst, llvm::Value* ctx);
		void generateRuntimeInstruction(AstNodeInstruction* inst, llvm::Value* ctx);
		bool generateMachineInstruction(const std::string& name, const std::function<llvm::Value*()>& pop,
				const std::function<void(llvm::Value*)>& push);
		llvm::Function* declareRuntimeFunction(const llvm::Twine& name, llvm::FunctionType* type = nullptr);
		std::pair<llvm::Value*, llvm::Value*> popPromotedOperands();
		bool generateLocalPush(const std::string& name, llvm::Value* ctx);
		void generateD128Literal(const std::string& text, llvm::Value* ctx);

		// A d128 is sixteen bytes held in the slot itself (QD_STACK_TYPE_D128): a slot's value
		// is two words, of which every other type uses the first. Moving a value whose type is
		// not known here therefore moves both, and a d128 crosses into the runtime as its two
		// words, qd_push_d_bits, since a sixteen-byte struct argument is lowered differently on
		// every target.
		static constexpr uint32_t kStackTypeD128 = 4;
		static constexpr uint64_t kSlotSize = 24; // sizeof(qd_stack_element_t)
		// A generic struct field: the value, two words as in a slot, then the tag
		static constexpr size_t kTypeParamFieldSize = 24;
		llvm::Value* loadSlotValue(llvm::Value* valuePtr, const std::string& name);
		void storeSlotValue(llvm::Value* value, llvm::Value* valuePtr);
		void pushD128At(llvm::Value* ctx, llvm::Value* valuePtr, const std::string& name);
		void addD128PushCase(llvm::SwitchInst* sw, llvm::Value* valuePtr, llvm::Value* ctx, llvm::BasicBlock* endBlock,
				const std::string& name);
		// The encoding of a d128 literal, read at compile time by the runtime's own reader
		bool d128LiteralWords(const std::string& text, uint64_t& low, uint64_t& high);
		void generateLiteral(AstNodeLiteral* lit, llvm::Value* ctx);
		void generateIdentifier(AstNodeIdentifier* ident, llvm::Value* ctx);
		// What an identifier can name, tried in this order by generateIdentifier; each returns
		// false when the name is not one of its kind
		void pushStackElement(llvm::Value* elementPtr, llvm::Value* ctx, const std::string& name);
		bool generateCapturedPush(const std::string& name, llvm::Value* ctx);
		bool generateIteratorPush(const std::string& name, llvm::Value* ctx);
		HiddenLocal hideLocal(const std::string& name);
		void restoreLocal(const std::string& name, HiddenLocal&& hidden);
		bool generateGlobalVarPush(const std::string& name, llvm::Value* ctx);
		const std::string* findConstant(const std::string& name) const;
		bool isNativeConstant(const std::string& name, bool allowFloat);
		bool holdsStruct(const std::string& typeName);
		llvm::Value* staticClosure(llvm::Function* fn);
		void releaseOfType(llvm::Value* value, const std::string& typeName);
		void retainAndPushOfType(llvm::Value* ctx, llvm::Value* value, const std::string& typeName);
		std::map<llvm::Function*, llvm::Constant*> staticClosures;
		bool isNativeGlobal(const std::string& name, bool allowFloat);
		const GlobalVar* findGlobalVar(const std::string& name) const;
		bool globalHoldsPointer(const std::string& typeName);
		llvm::Constant* anyGlobalInitializer(const AstNodeGlobalVar* var);
		bool generateConstantPush(const std::string& name, llvm::Value* ctx);
		bool generateFunctionAliasPush(const std::string& name, llvm::Value* ctx);
		// The user function an identifier calls, or "" when it calls none
		std::string resolveCallee(AstNodeIdentifier* ident, bool& resolvedAsMethod);
		void generateUserCall(
				AstNodeIdentifier* ident, const std::string& callee, bool resolvedAsMethod, llvm::Value* ctx);
		bool generateCompileTimeNativeCall(const std::string& callee, llvm::Value* ctx);
		bool generateInlineBitsCall(const std::string& callee, llvm::Value* ctx);
		// mem::get_* and mem::set_* as a load or a store, falling back to the C word itself
		// for anything its fast path does not take
		bool generateInlineMemCall(const std::string& callee, llvm::Function* word, llvm::Value* ctx);
		void generateReceiverRoll(size_t positionFromTop, llvm::Value* ctx);
		llvm::Value* generateDirectCall(const std::string& callee, llvm::Function* wrapper, llvm::Value* ctx);
		void generateFunctionPointer(AstNodeFunctionPointerReference* funcPtr, llvm::Value* ctx);
		void generateAnonymousFunction(AstNodeAnonymousFunction* anonFunc, llvm::Value* ctx);

		// What the code around a lambda was being generated with, set aside for its body
		struct EnclosingScope {
			std::map<std::string, llvm::AllocaInst*> localVariables;
			std::map<std::string, std::string> localVariableStructTypes;
			std::map<std::string, llvm::AllocaInst*> capturedVariableRefs;
			std::unordered_map<std::string, llvm::Value*> iteratorVars;
			std::unordered_map<std::string, FloatIterator> iteratorFloatVars;
			std::set<std::string> heapAllocatedCaptures;
			std::set<std::string> indirectLocalVariables;
			std::set<std::string> closureVariables;
			std::string lastStructConstructed;
			std::string lastFieldAccessResultType;
			std::vector<std::vector<DeferEntry>> deferScopeStack;
			llvm::Value* testErrorAlloca = nullptr;
			llvm::BasicBlock* returnBlock = nullptr;
			bool isFallible = false;
			std::string functionLabel;
			llvm::AllocaInst* failure = nullptr;
			llvm::AllocaInst* failureMsg = nullptr;
			llvm::BasicBlock* insertBlock = nullptr;
			llvm::BasicBlock::iterator insertPoint;
		};

		EnclosingScope enterLambdaScope();
		void leaveLambdaScope(EnclosingScope&& scope);
		llvm::Function* generateLambdaFunction(
				AstNodeAnonymousFunction* anonFunc, const std::string& funcName, const EnclosingScope& enclosing);
		void bindLambdaParameters(AstNodeAnonymousFunction* anonFunc, llvm::Value* anonCtx);
		llvm::Value* generateClosureEnvironment(const std::vector<std::string>& captures);
		llvm::Value* captureReference(const std::string& name);
		void retainCaptureBlock(llvm::Value* slot, const std::string& name);
		void pushClosure(llvm::Function* fn, llvm::Value* env, size_t captureCount, llvm::Value* ctx);
		void generateScopedIdentifier(AstNodeScopedIdentifier* scopedIdent, llvm::Value* ctx);
		bool generateScopedMethodCall(AstNodeScopedIdentifier* scopedIdent, llvm::Value* ctx);
		void generateModuleFunctionCall(
				AstNodeScopedIdentifier* scopedIdent, const std::string& fullName, llvm::Value* ctx);
		void generateLocal(AstNodeLocal* local, llvm::Value* ctx);
		void generateWordEnd(AstNodeLocal* end);
		void generateStoreCheck(const AstNodeLocal::StoreCheck& check, llvm::Value* ctx);
		void generateLocalOne(const std::string& name, size_t lineNum, const std::string& pointee, llvm::Value* ctx);
		void storeToGlobal(
				const GlobalVar& global, const std::string& name, const std::string& pointee, llvm::Value* ctx);
		void storeToNativeLocal(const std::string& name);
		llvm::DIType* localDebugType(const std::string& name);
		void declareLocalDebugVariable(
				const std::string& name, llvm::AllocaInst* slot, size_t lineNum, bool isCaptured);
		void popIntoSlot(llvm::Value* slot, const std::string& name, llvm::Value* ctx);
		void checkGlobalStore(llvm::Value* slot, const std::string& name, const std::string& typeName,
				const std::string& pointee, llvm::Value* ctx);
		llvm::AllocaInst* createCapturedSlot(const std::string& name);
		llvm::AllocaInst* createLocalSlot(const std::string& name);
		void bindParameter(const std::string& name, llvm::Value* ctx);
		void generateLocalCleanup();
		void emitSlotRelease(llvm::Value* slot, const std::string& name);
		void emitCaptureBlockRelease(llvm::Value* elemPtr, const std::string& name);
		void generateCastInstructions(const std::vector<CastDirection>& casts, const std::string& callee,
				bool receiverFirst, llvm::Value* ctx, const char* checkName = "qd_check_param");
		void generateResultChecks(const ReturnSite& site, llvm::Value* ctx);

		// Error state
		/** @brief The error state left by a fallible call that has just returned. */
		struct ErrorState {
			llvm::Value* failed; ///< i1, true if the call failed
			llvm::Value* code;	 ///< i64, the error code the call reported
		};

		/** @brief Clear both error fields before a fallible call, so the post-call test sees
		 *		   only this call's outcome. */
		void generateClearErrorState(llvm::Value* ctx);
		/** @brief Read the error state after a fallible call returns.
		 *
		 * `failed` tests `has_error` -- set unconditionally by `qd_panic`, so a `panic` carrying
		 * code 0 is still a failure -- or a non-zero `error_code`, since imported C functions set
		 * the code but not the flag. */
		ErrorState generateReadErrorState(llvm::Value* ctx, const char* name = "has_error");
		// The abort / propagate / push-status tail shared by fallible call sites. See its
		// definition; `callNode` is the call, which is how the status is shaped for its consumer.
		// : an imported C function, which pushes its own status.
		void generateFallibleCallEpilogue(llvm::Value* ctx, const char* name, bool abortOnError, bool propagateOnError,
				const std::vector<std::string>* nativeOutputs = nullptr);
		void generatePushZeroValues(const std::vector<std::string>& types, llvm::Value* ctx);
		llvm::Value* generateFailTarget(size_t consumed, llvm::Value* ctx);
		void createFailureSlot();
		void generateRecordFailure(llvm::Value* ctx);
		void generateFailureExit(
				llvm::Value* failTarget, const std::vector<std::string>& outputTypes, llvm::Value* ctx);

		// Control flow
		/// Pops the flag `word` (`if`, `while`, `until`) tests off the run-time stack: a fatal error
		/// when there is none or it is not an i64
		llvm::Value* popCondition(const std::string& word, llvm::Value* ctx);
		void generateIf(AstNodeIfStatement* ifStmt, llvm::Value* ctx);
		void generateFor(AstNodeForStatement* forStmt, llvm::Value* ctx);

		// A `for`'s start, end and step. On the runtime stack they carry their type at run time
		// rather than in the IR, so the loop has to be able to count either way: there the float
		// halves are filled in too, and `isFloatLoop` says which half to use. Those are null
		// where the types are already known.
		struct ForBounds {
			llvm::Value* start = nullptr;
			llvm::Value* end = nullptr;
			llvm::Value* step = nullptr;
			llvm::Value* startFloat = nullptr;
			llvm::Value* endFloat = nullptr;
			llvm::Value* stepFloat = nullptr;
			llvm::Value* isFloatLoop = nullptr;
		};

		ForBounds popForBounds(const AstNodeForStatement* forStmt, llvm::Value* ctx);
		void emitStepZeroCheck(const ForBounds& bounds, llvm::Value* ctx);

		// An i64 iterator's next value, and whether it is past what an i64 holds, which ends the
		// loop. `overflows` is null when it cannot be: a step known to be 1 or -1.
		struct ForStep {
			llvm::Value* value;
			llvm::Value* overflows;
		};

		ForStep advanceIterator(llvm::Value* iterator, llvm::Value* step);
		// The loop with the stack held in SSA values (compileTimeStack), and on the runtime stack
		void generateForNative(AstNodeForStatement* forStmt, const ForBounds& bounds, llvm::Value* ctx);
		void generateForOnStack(AstNodeForStatement* forStmt, const ForBounds& bounds, llvm::Value* ctx);
		void generateLoop(AstNodeLoopStatement* loopStmt, llvm::Value* ctx);
		void generateConditionalBreak(AstNodeConditionalBreak* node, llvm::Value* ctx);
		void generateSwitchStatement(AstNodeSwitchStatement* switchStmt, llvm::Value* ctx);

		// What a switch matches on: an SSA value on the native path, otherwise the top stack
		// slot, which stays on the stack until an arm is entered
		struct SwitchScrutinee {
			llvm::Value* native = nullptr;
			llvm::Value* slot = nullptr;
		};

		bool takeSwitchScrutinee(SwitchScrutinee& scrutinee, llvm::Value* ctx);
		llvm::Value* generateCaseMatch(IAstNode* label, const SwitchScrutinee& scrutinee);
		llvm::Value* generateNamedConstantMatch(const std::string& name, const SwitchScrutinee& scrutinee);
		llvm::Value* generateSlotTypeMatch(uint32_t type, const SwitchScrutinee& scrutinee);
		llvm::Value* generateIntCaseMatch(int64_t label, const SwitchScrutinee& scrutinee);
		llvm::Value* generateNullCaseMatch(const SwitchScrutinee& scrutinee);
		llvm::Value* generateFloatCaseMatch(double label, const SwitchScrutinee& scrutinee);
		llvm::Value* generateD128CaseMatch(const std::string& text, const SwitchScrutinee& scrutinee);
		llvm::Value* generateStringCaseMatch(const std::string& literal, const SwitchScrutinee& scrutinee);
		// Reconciles the arms reaching a merge block: values every arm agrees on pass through,
		// the rest become PHI nodes. With no arm reaching it the block is
		// closed with an `unreachable`, so nothing after the construct is generated.
		void mergeArmStacks(const std::vector<ArmExit>& arms, const char* construct, size_t line);
		// The merge itself, for the bottom `depth` slots, each of which some exit must have. PHIs
		// are called `name`. Unlike mergeArmStacks this takes exits of different depths.
		void mergeExitStacks(const std::vector<ArmExit>& exits, size_t depth, const char* name);
		static llvm::Value* zeroOf(llvm::Type* type);
		llvm::Value* slotOrZero(const std::vector<llvm::Value*>& stack, size_t slot, llvm::Type* type);
		// Replaces every compile-time stack value with a PHI at the loop head, entered from
		// `preBB`; addStackBackEdge then adds each edge that jumps back to it.
		std::vector<llvm::PHINode*> beginStackPhis(llvm::BasicBlock* preBB, const char* name);
		void addStackBackEdge(const std::vector<llvm::PHINode*>& phis, const ArmExit& from);

		// Struct handling
		void processStructDeclaration(AstNodeStructDeclaration* structDecl, const std::string& moduleName);
		void generateStructDestructors();
		void generateStructCloners();
		llvm::Function* findStructCloner(const std::string& structName) const;
		void generateStructConstruction(const std::string& structName, llvm::Value* ctx);
		const StructLayout* findStructDefinition(const std::string& typeName) const;
		// A new struct laid out as `layout`, its fields zero: its destructor and its type's name go
		// in the header
		llvm::Value* allocateStruct(const StructLayout& layout, const char* name);
		// The type a run-time check compares a pointer with, as the runtime knows it, or null
		llvm::Value* checkedPointee(const std::string& type);
		// `owner` is set to the name of the struct whose field it is
		const FieldInfo* resolveField(
				const std::string& structTypeName, const std::string& fieldName, const char* op, std::string& owner);
		void generateFieldAccess(AstNodeFieldAccess* fieldAccess, llvm::Value* ctx);
		void checkStructOperand(uint64_t depth, const std::string& structName, const std::string& op, llvm::Value* ctx);
		void generateFieldSet(AstNodeFieldSet* fieldSet, llvm::Value* ctx);
		void storeFieldValue(const FieldInfo& field, llvm::Value* slot, llvm::Value* fieldPtr, bool releaseOld);
		void generateArrayLiteral(AstNodeArrayLiteral* arrayLiteral, llvm::Value* ctx);
		void generateSizedArrayLiteral(AstNodeArrayLiteral* arrayLiteral, llvm::Value* ctx);
		std::string arrayMakeFunction(const std::string& elemType);
		void callArrayMake(const std::string& elemType, llvm::Value* ctx);
		void generateFilledArray(llvm::Value* ctx, const std::function<void()>& emitElement);
		void generateStructFilledArray(const std::string& structName,
				const std::unordered_map<std::string, CastDirection>& defaultCasts, llvm::Value* ctx);
		void generateFieldDefault(const StructLayout& layout, const FieldInfo& field, llvm::Value* ctx);
		void generateArrayFilledArray(const std::string& elemType, llvm::Value* ctx);
		bool isKnownStruct(const std::string& typeName);
		size_t getTypeSize(const std::string& typeName);

		/// What a value of a written type is on the stack
		enum class ValueKind {
			Int,
			Float,
			D128,
			Str,
			Ptr, ///< ptr, an array, a struct or a function
			Any	 ///< any, a type parameter, or no type written
		};
		/// `typeStr` with the program's aliases and the built-in ones (`bool`) resolved
		std::string resolveTypeName(const std::string& typeStr);
		ValueKind valueKind(const std::string& typeStr);
		/// The native calling convention's types for a signature, when every input and output is
		/// i64 or f64 (or untyped); with allowPtrInputs an input may also be `ptr`
		bool nativeSignatureTypes(const std::vector<std::string>& inputs, const std::vector<std::string>& outputs,
				std::vector<NativeParamType>& inputTypes, std::vector<NativeParamType>& outputTypes,
				bool allowPtrInputs = false);
		/// Pops a `ptr` argument for a native call: its address as an i64, and whether the slot was
		/// marked raw, for releasePoppedPtr once the call is done
		llvm::Value* generateInlinePopPtr(llvm::Value* ctx, llvm::Value*& isRaw);
		void releasePoppedPtr(llvm::Value* address, llvm::Value* isRaw);
		/// Whether `name` is a mem:: word generateInlineMemCall compiles in place
		static bool isInlineMemWord(const std::string& name);
		/// Whether an instruction is a read of a local, a parameter or a `for` iterator that shares a
		/// builtin's name, and not the builtin. lowerCombinators has marked those that are the builtin.
		bool readsLocal(const AstNodeInstruction* inst);
		/// Whether a body prints or casts, which a `ptr` held as an i64 would do as an integer
		bool bodyPrintsOrCasts(IAstNode* node);
		/// Whether a body may hold a string as an address: every instruction a shuffle, `len`,
		/// `nth`, or one the validator found takes no string, and no global but a number touched
		bool bodyStringSafe(IAstNode* node);
		/// Whether a body uses the builtin `len` or `nth`
		bool bodyReadsElements(IAstNode* node);
		/// Whether a spliced generic word in a body compares values that must be numbers in native code
		static bool bodyNeedsNumbers(IAstNode* node);
		llvm::Type* nativeValueType(NativeParamType type);
		/// What a native version with these results returns: void, the one, or a struct of them
		llvm::Type* nativeReturnType(const std::vector<NativeParamType>& outputTypes);
		/// A native call's result as the values it stands for, first to last
		std::vector<llvm::Value*> nativeResults(llvm::Value* result, size_t outputCount);
		/// The top outputCount values of the compile-time stack into nativeReturnAlloca
		void storeNativeResults(const NativeFuncInfo& info);
		/// A value on the compile-time stack as the type a native parameter or result has
		llvm::Value* asNativeType(llvm::Value* value, NativeParamType type);

		// Helpers
		void collectAllCapturesFromAST(IAstNode* node, std::set<std::string>& captures);
		std::string findLastStructConstruction(IAstNode* node);
		void collectCalledFunctions(
				IAstNode* node, const std::string& currentModule, std::set<std::string>& calledFunctions);
		void computeReachableFunctions(IAstNode* mainRoot, std::set<std::string>& reachable);

		// Set of functions reachable from main (computed before IR generation)
		std::set<std::string> reachableFunctions;

		// Common stack access helper - extracts the repeated pattern of accessing ctx->st
		struct StackAccess {
			llvm::Value* sizePtr;
			llvm::Value* size;
			llvm::Value* data;
		};

		StackAccess getStackAccess(llvm::Value* ctx);

		// Allocate a stack slot in the current function's entry block rather than
		// at the current insertion point. Entry-block allocas are reclaimed only
		// on function return, so this avoids unbounded native-stack growth when
		// the alloca site sits inside a loop body (at -O0 nothing hoists it).
		llvm::AllocaInst* createEntryAlloca(llvm::Type* ty, const char* name) {
			llvm::Function* fn = builder->GetInsertBlock()->getParent();
			llvm::BasicBlock& entry = fn->getEntryBlock();
			llvm::IRBuilder<> entryBuilder(&entry, entry.getFirstInsertionPt());
			return entryBuilder.CreateAlloca(ty, nullptr, name);
		}

		// Fatal error helper - emits write(2, msg, len), qd_print_stack_trace(ctx), _exit(1), unreachable
		void emitFatalError(llvm::Value* ctx, const char* message);
		// Branches on `holds`: the failure block ends in emitFatalError, and the insert point is left in the ok block
		void emitRequire(llvm::Value* holds, llvm::Value* ctx, const std::string& failedName, const std::string& okName,
				const std::string& message);
		void emitDivisorZeroCheck(llvm::Value* ctx, llvm::Value* divisor, const char* opName);
		llvm::Value* emitWrappingSDiv(llvm::Value* a, llvm::Value* b);
		llvm::Value* emitWrappingSRem(llvm::Value* a, llvm::Value* b);
		llvm::Value* emitCheckedShift(
				llvm::Value* ctx, llvm::Value* value, llvm::Value* count, bool left, const char* opName);

		// Inline stack operation helpers
		struct BinaryOpContext {
			llvm::Value* size;
			llvm::Value* sizePtr;
			llvm::Value* value1;
			llvm::Value* value2;
			llvm::Value* resultPtr; // Where to store result (value1's location)
		};

		BinaryOpContext setupBinaryOp(llvm::Value* ctx);
		void finishBinaryOp(const BinaryOpContext& boc, llvm::Value* result);

		// Inline stack operations
		void generateInlinePushInt(llvm::Value* ctx, int64_t value);
		void generateInlinePushIntValue(llvm::Value* ctx, llvm::Value* value);
		// Push raw bits under a type tag that may itself be a runtime value; the
		// int and float pushes are this with a constant tag.
		void generateInlinePushTaggedValue(
				llvm::Value* ctx, llvm::Value* bits, llvm::Value* typeTag, const char* label);
		void generateInlineIntAdd(llvm::Value* ctx);
		void generateInlineIntSub(llvm::Value* ctx);
		void generateInlineIntMul(llvm::Value* ctx);
		void generateInlineIntMod(llvm::Value* ctx);
		void generateInlineIntCompare(llvm::Value* ctx, llvm::CmpInst::Predicate pred, const char* resultName);
		void generateInlineIntLt(llvm::Value* ctx);
		void generateInlineIntGt(llvm::Value* ctx);
		void generateInlineIntEq(llvm::Value* ctx);
		void generateInlineIntNeq(llvm::Value* ctx);
		void generateInlineIntLte(llvm::Value* ctx);
		void generateInlineIntGte(llvm::Value* ctx);
		void generateInlineBitAnd(llvm::Value* ctx);
		void generateInlineBitOr(llvm::Value* ctx);
		void generateInlineBitXor(llvm::Value* ctx);
		void generateInlineBitNot(llvm::Value* ctx);
		void generateInlineLogicalAnd(llvm::Value* ctx);
		void generateInlineLogicalOr(llvm::Value* ctx);
		void generateInlineLogicalNot(llvm::Value* ctx);
		void generateInlineIsNonZero(llvm::Value* ctx);
		void generateInlineBitLshift(llvm::Value* ctx);
		void generateInlineBitRshift(llvm::Value* ctx);
		void generateInlineDup(llvm::Value* ctx);
		void generateInlineSwap(llvm::Value* ctx);
		void generateInlineDrop(llvm::Value* ctx);
		llvm::Value* generateInlinePopInt(llvm::Value* ctx);					 // Returns popped i64 value
		llvm::Value* generateInlinePopFloat(llvm::Value* ctx);					 // Returns popped f64 value
		void generateInlinePushFloatValue(llvm::Value* ctx, llvm::Value* value); // Pushes f64 value to runtime stack
		void generateInlinePopIntToStorage(llvm::Value* ctx, llvm::Value* dst);	 // Pops i64 and stores to dst alloca

		// Type-aware operation helpers
		struct TypeAwareOpContext {
			llvm::Value* size;
			llvm::Value* sizePtr;
			llvm::Value* elem1Ptr;
			llvm::Value* elem2Ptr;
			llvm::BasicBlock* fastPath;
			llvm::BasicBlock* slowPath;
			llvm::BasicBlock* endBlock;
		};

		TypeAwareOpContext setupTypeAwareOp(llvm::Value* ctx, const char* opName);
		void finishTypeAwareOp(const TypeAwareOpContext& toc, llvm::Value* result, llvm::Value* resultPtr);

		// Type-aware operations
		void generateTypeAwareAdd(llvm::Value* ctx);
		void generateTypeAwareSub(llvm::Value* ctx);
		void generateTypeAwareMul(llvm::Value* ctx);
		// Shared implementation for the type-aware comparison operators: emits
		// an integer fast path using `pred` and falls back to `runtimeFnName`.
		void generateTypeAwareCompare(
				llvm::Value* ctx, const char* opName, llvm::CmpInst::Predicate pred, const char* runtimeFnName);
		void generateTypeAwareLt(llvm::Value* ctx);
		void generateTypeAwareGt(llvm::Value* ctx);
		void generateTypeAwareEq(llvm::Value* ctx);
		void generateTypeAwareNeq(llvm::Value* ctx);
		void generateTypeAwareLte(llvm::Value* ctx);
		void generateTypeAwareGte(llvm::Value* ctx);
		void generateTypeAwareDiv(llvm::Value* ctx);
		void generateTypeAwareMod(llvm::Value* ctx);

		// Defer scope management
		void pushDeferScope();
		void popDeferScope();
		/** @brief Record a defer in the current scope and mark it reached at this point. */
		void registerDefer(AstNodeDefer* deferNode, llvm::Value* ctx);
		/** @brief Emit the current scope's defer bodies (LIFO, each guarded by its reached flag)
		 *		   without popping it. */
		void emitDeferScope(llvm::Value* ctx);
		/** @brief emitDeferScope, then pop the scope. */
		void executeDeferScope(llvm::Value* ctx);
		/** @brief Push the defer scope of a loop body or a defer body and make its own block the
		 *  target of a `return`, `?` or `panic` in it. Returns the target of the code around it. */
		llvm::BasicBlock* enterDeferScope();
		/** @brief Emit that block: the scope's defers, then on to `enclosing`. Pops the scope. */
		void leaveDeferScope(llvm::BasicBlock* enclosing, llvm::Value* ctx);

		// Analysis helpers
		void collectLocalNames(IAstNode* node, std::set<std::string>& names);
		// scopedCallsSettled: a `module::word` call is let through, for demoteNonNativeFunctions to
		// settle once every function is declared; otherwise it needs the word's native version now
		bool analyzeIsBodyNativeEligible(IAstNode* node, const std::set<std::string>& localNames,
				bool allowFloat = true, bool scopedCallsSettled = false);
		// True when generateInstruction lowers 'inst' onto the compile-time stack.
		static bool isCompileTimeStackInstruction(AstNodeInstruction* inst, bool allowFloat);
		bool analyzeCalleesAllNative(IAstNode* node);
		// Runs after all functions are declared and before any body is generated.
		void demoteNonNativeFunctions(IAstNode* root);
		// Fills nonIntegerSignatureFunctions. Runs with demoteNonNativeFunctions.
		void collectNonIntegerSignatureFunctions(IAstNode* root);

		// Functions whose signature mentions anything but i64 -- a receiver, a string, a float,
		// a struct. A body that calls one can put a pointer in a local, so it is not
		// integer-only however plain the rest of it reads.
		std::set<std::string> nonIntegerSignatureFunctions;
	};

} // namespace Qd

#endif // QD_LLVMGEN_GENERATOR_IMPL_H
