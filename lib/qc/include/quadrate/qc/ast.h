/**
 * @file ast.h
 * @brief Abstract Syntax Tree (AST) generation for Quadrate
 *
 * Provides AST parsing and construction for Quadrate source code.
 */

#ifndef QD_QC_AST_H
#define QD_QC_AST_H

#include "ast_node.h"
#include "error_reporter.h"
#include <memory>
#include <vector>

namespace Qd {

	/**
	 * @brief Abstract Syntax Tree parser for Quadrate source code
	 *
	 * The Ast class provides parsing functionality to convert Quadrate source code
	 * into an abstract syntax tree representation. It uses a recursive descent
	 * parser and provides comprehensive error reporting.
	 *
	 * @par Usage:
	 * @code
	 * Qd::Ast ast;
	 * Qd::IAstNode* root = ast.generate(source, false, "myfile.qd");
	 * if (ast.hasErrors()) {
	 *     for (const auto& error : ast.getErrors()) {
	 *         // Handle error
	 *     }
	 * }
	 * @endcode
	 */
	class Ast {
	public:
		/**
		 * @brief Destructor - cleans up allocated AST nodes
		 */
		~Ast();

		/**
		 * @brief Parse source code and generate AST
		 *
		 * Parses the provided source code string and constructs an abstract
		 * syntax tree. The AST is owned by this Ast instance and will be
		 * freed when the Ast object is destroyed.
		 *
		 * @param src Null-terminated source code string
		 * @param dumpTokens If true, prints token stream to stdout (for debugging)
		 * @param filename Filename for error reporting (can be nullptr)
		 * @return Root node of the generated AST, or nullptr if parsing failed
		 *
		 * @note The returned pointer is owned by this Ast object
		 * @note Call hasErrors() to check if parsing succeeded
		 *
		 * @see hasErrors()
		 * @see getErrors()
		 */
		IAstNode* generate(const char* src, bool dumpTokens, const char* filename);

		/**
		 * @brief Get the number of parse errors encountered
		 *
		 * @return Number of errors that occurred during parsing
		 */
		size_t errorCount() const {
			return mErrorCount;
		}

		/**
		 * @brief Check if there were any parse errors
		 *
		 * @return true if one or more errors occurred, false otherwise
		 */
		bool hasErrors() const {
			return mErrorCount > 0;
		}

		/**
		 * @brief Get detailed error information
		 *
		 * Returns a vector of all errors encountered during parsing,
		 * including location, message, and severity information.
		 *
		 * @return Vector of error details
		 *
		 * @see ErrorInfo
		 */
		const std::vector<ErrorInfo>& getErrors() const {
			return mErrors;
		}

		/**
		 * @brief Read a decimal float written without a `d` as a d128 literal
		 *
		 * For a calculator, where every number someone types should be decimal: `1.5`
		 * then means `1.5d`. Integers stay i64, which widens to d128 exactly where the two
		 * meet. Applies to the parses this Ast does after it is set.
		 */
		void setDefaultFloatD128(bool on) {
			mDefaultFloatD128 = on;
		}

		/**
		 * @brief Accept `const A = env("X")` when X is not set, with an empty string as its value
		 *
		 * For a tool that works on the source and does not run it, such as a formatter: whether
		 * the file is valid must not depend on the environment. Off by default, so that compiling
		 * reports the missing variable. Applies to the parses this Ast does after it is set.
		 */
		void setAllowUnsetEnv(bool on) {
			mAllowUnsetEnv = on;
		}

	private:
		std::unique_ptr<IAstNode> mRoot; ///< Root node of the AST
		bool mDefaultFloatD128 = false;	 ///< See setDefaultFloatD128()
		bool mAllowUnsetEnv = false;	 ///< See setAllowUnsetEnv()
		size_t mErrorCount = 0;			 ///< Number of errors encountered
		std::vector<ErrorInfo> mErrors;	 ///< Detailed error information
	};

	/**
	 * @brief Whether a source text declares a function named `main`, which makes it a program
	 *
	 * Reads the tokens without parsing them, so it is cheap and works on source that does not
	 * parse. A method named `main`, or an imported C function, is not one.
	 */
	bool declaresMain(const char* src);

} // namespace Qd

#endif // QD_QC_AST_H
