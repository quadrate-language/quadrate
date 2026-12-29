/**
 * @file generator.h
 * @brief LLVM code generation for Quadrate
 *
 * Provides code generation from Quadrate AST to LLVM IR, object files, and executables.
 */

#ifndef QD_LLVMGEN_GENERATOR_H
#define QD_LLVMGEN_GENERATOR_H

#include <memory>
#include <string>

// Forward declarations for LLVM types
namespace llvm {
	class LLVMContext;
	class Module;
	template <typename T, typename Inserter>
	class IRBuilder;
	class Function;
	class Value;
	class Type;
} // namespace llvm

namespace Qd {

	class IAstNode;

	/**
	 * @brief LLVM code generator for Quadrate
	 *
	 * The LlvmGenerator class translates Quadrate Abstract Syntax Trees (AST)
	 * into LLVM Intermediate Representation (IR), and subsequently into object
	 * files or executables.
	 *
	 * @par Compilation Pipeline:
	 * 1. Parse Quadrate source to AST (using Qd::Ast)
	 * 2. Generate LLVM IR from AST (using generate())
	 * 3. Optionally add additional modules (using addModuleAST())
	 * 4. Output IR, object file, or executable
	 *
	 * @par Example Usage:
	 * @code
	 * Qd::Ast ast;
	 * Qd::IAstNode* root = ast.generate(source, false, "main.qd");
	 *
	 * Qd::LlvmGenerator gen;
	 * if (gen.generate(root, "main")) {
	 *     gen.writeExecutable("program");
	 * }
	 * @endcode
	 *
	 * @note Uses the Pimpl idiom to hide LLVM implementation details
	 */
	class LlvmGenerator {
	public:
		/**
		 * @brief Construct a new LLVM generator
		 *
		 * Initializes LLVM context and prepares for code generation.
		 */
		LlvmGenerator();

		/**
		 * @brief Destructor - cleans up LLVM resources
		 */
		~LlvmGenerator();

		/**
		 * @brief Generate LLVM IR from a Quadrate AST
		 *
		 * Translates the provided AST into LLVM Intermediate Representation.
		 * This is the main compilation step that converts Quadrate code into
		 * LLVM IR.
		 *
		 * @param root Root node of the Quadrate AST (must not be NULL)
		 * @param moduleName Name for the generated LLVM module
		 * @return true if generation succeeded, false on error
		 *
		 * @note This must be called before any write operations
		 * @note Errors are reported to stderr
		 */
		bool generate(IAstNode* root, const std::string& moduleName);

		/**
		 * @brief Add an additional module to be compiled
		 *
		 * Adds another Quadrate module's AST to be included in the compilation.
		 * This allows linking multiple Quadrate modules into a single program.
		 *
		 * @param moduleName Name of the module
		 * @param moduleRoot Root node of the module's AST
		 * @param sourceFileName Source file path for debug info (optional)
		 * @param mergeIntoMain If true, functions from this module are also registered
		 *                      with their unqualified names, making them accessible without
		 *                      the module prefix. Used for local file imports (use "file.qd").
		 *
		 * @note Must be called after generate() but before write operations
		 */
		void addModuleAST(const std::string& moduleName, IAstNode* moduleRoot, const std::string& sourceFileName = "",
				bool mergeIntoMain = false);

		/**
		 * @brief Write LLVM IR to a text file
		 *
		 * Outputs the generated LLVM IR in human-readable text format (.ll file).
		 * Useful for debugging and inspection.
		 *
		 * @param filename Output filename (typically with .ll extension)
		 * @return true if write succeeded, false on error
		 *
		 * @note Must call generate() first
		 */
		bool writeIR(const std::string& filename);

		/**
		 * @brief Write object file
		 *
		 * Compiles the LLVM IR to a native object file (.o) for the target
		 * platform. The object file can be linked with other object files.
		 *
		 * @param filename Output filename (typically with .o extension)
		 * @return true if write succeeded, false on error
		 *
		 * @note Must call generate() first
		 */
		bool writeObject(const std::string& filename);

		/**
		 * @brief Write executable file
		 *
		 * Compiles and links the LLVM IR into a standalone executable.
		 * Automatically links with the Quadrate runtime library.
		 *
		 * @param filename Output filename (executable name)
		 * @return true if write succeeded, false on error
		 *
		 * @note Must call generate() first
		 * @note Requires libqdrt to be available for linking
		 */
		bool writeExecutable(const std::string& filename);

		/**
		 * @brief Get generated IR as a string
		 *
		 * Returns the LLVM IR as a string for debugging or inspection purposes.
		 *
		 * @return String containing the LLVM IR in text format
		 *
		 * @note Must call generate() first, otherwise returns empty string
		 */
		std::string getIRString() const;

		/**
		 * @brief Enable debug information generation
		 *
		 * Enables DWARF debug info generation for source-level debugging.
		 * When enabled, the generated executable will contain debug metadata
		 * allowing debuggers (GDB, LLDB) to map machine code back to Quadrate
		 * source files.
		 *
		 * @param enabled True to enable debug info, false to disable
		 *
		 * @note Must be called before generate()
		 * @note Increases binary size but enables breakpoints, stepping, etc.
		 */
		void setDebugInfo(bool enabled);

		/**
		 * @brief Set optimization level
		 *
		 * Sets the LLVM optimization level for code generation.
		 * Higher levels produce faster code but increase compilation time.
		 *
		 * @param level Optimization level (0-3):
		 *              0 = No optimization (-O0, fastest compile, slowest execution)
		 *              1 = Basic optimization (-O1, balanced)
		 *              2 = Moderate optimization (-O2, recommended for release)
		 *              3 = Aggressive optimization (-O3, slowest compile, fastest execution)
		 *
		 * @note Must be called before writeObject() or writeExecutable()
		 * @note Default is 0 (no optimization)
		 * @note Can be combined with debug info (-g -O2)
		 */
		void setOptimizationLevel(int level);

		/**
		 * @brief Enable export mode for shared library compilation
		 *
		 * When export mode is enabled, all user functions use external linkage
		 * so they can be called via dlsym from embedding applications.
		 * GlobalDCE optimization is disabled in export mode.
		 *
		 * @param enabled True to enable export mode (default: false)
		 *
		 * @note Must be called before generate()
		 * @note Use this when compiling modules for the qd embedding API
		 */
		void setExportMode(bool enabled);

		/**
		 * @brief Add a library search path for linking
		 *
		 * Adds a directory to be searched for libraries during linking.
		 * This is used for third-party package libraries.
		 *
		 * @param path Directory path to add (e.g., "/path/to/package/lib")
		 *
		 * @note Must be called before writeExecutable()
		 * @note Multiple paths can be added
		 */
		void addLibrarySearchPath(const std::string& path);

		/**
		 * @brief Set the stack size
		 *
		 * Sets the capacity of the runtime stack.
		 *
		 * @param size Stack capacity (default: 1024)
		 *
		 * @note Must be called before generate()
		 */
		void setStackSize(size_t size);

		/**
		 * @brief Enable test mode
		 *
		 * When enabled, compiles test blocks and generates a test runner main
		 * instead of the normal main function. Tests are run sequentially
		 * and results are reported.
		 *
		 * @param enabled True to enable test mode, false for normal compilation
		 *
		 * @note Must be called before generate()
		 */
		void setTestMode(bool enabled);

		/**
		 * @brief Enable function-entry coverage instrumentation.
		 *
		 * When enabled (along with test mode), the generated test runner
		 * registers each user-defined function with the runtime coverage
		 * tracker, every user function entry calls qd_coverage_mark(idx),
		 * and after all tests finish qd_coverage_report() is invoked.
		 *
		 * @param enabled True to instrument, false to skip (default).
		 *
		 * @note Must be called before generate()
		 */
		void setCoverageMode(bool enabled);

		/**
		 * @brief Enable freestanding (no-libc, no-OS) mode.
		 *
		 * In freestanding mode the generator:
		 *   - does NOT emit a C `int main(int, char**)` wrapper,
		 *   - exports a `_start` function (extern void _start(void)) that
		 *     references a freestanding-runtime-provided static qd_context
		 *     and calls the user's `pub fn _start( -- )`,
		 *   - skips coverage and call-stack instrumentation (which depend
		 *     on libc-backed runtime calls).
		 *
		 * Intended for kernels, bootloaders, microcontrollers, and any
		 * target where the standard library may not exist. The user is
		 * expected to provide their own boot code (typically a `boot.S`
		 * that sets up the stack and jumps to `_start`) and to link
		 * against `libqdrt-freestanding.a` instead of `libqdrt.a`.
		 *
		 * @param enabled True to enable freestanding mode.
		 *
		 * @note Must be called before generate(). Incompatible with --test.
		 */
		void setFreestandingMode(bool enabled);

		/**
		 * @brief Set target triple for cross-compilation
		 *
		 * Sets the LLVM target triple for cross-compilation. When not set,
		 * the compiler uses the host system's default target.
		 *
		 * @param triple Target triple (e.g., "aarch64-linux-gnu", "x86_64-apple-darwin")
		 *
		 * @note Must be called before writeObject() or writeExecutable()
		 * @note Common triples:
		 *       - aarch64-linux-gnu (ARM64 Linux)
		 *       - x86_64-linux-gnu (x86-64 Linux)
		 *       - aarch64-apple-darwin (ARM64 macOS)
		 *       - x86_64-apple-darwin (x86-64 macOS)
		 */
		void setTargetTriple(const std::string& triple);

		/**
		 * @brief Execute the program using JIT compilation
		 *
		 * Compiles and executes the program directly in memory using LLVM's
		 * OrcJIT. This is faster than writeExecutable() for run-once scenarios
		 * as it avoids writing to disk and invoking the external linker.
		 *
		 * @return Exit code from the program's main function
		 *
		 * @note Must call generate() first
		 * @note Requires libqdrt.so to be available at runtime
		 * @note Not available when cross-compiling
		 */
		int runJIT();

	private:
		/**
		 * @brief Private implementation (Pimpl idiom)
		 *
		 * Hides LLVM implementation details from the public interface.
		 */
		class Impl;

		/**
		 * @brief Return the implementation, creating it on first use
		 *
		 * The same object is kept from then on, so options set before generate() apply to it.
		 *
		 * @param moduleName LLVM module name, used only if the implementation is created by this call
		 */
		Impl& ensureImpl(const std::string& moduleName = "temp");

		std::unique_ptr<Impl> mImpl; ///< Pointer to implementation
	};

} // namespace Qd

#endif // LLVMGEN_GENERATOR_H
