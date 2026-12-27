#ifndef QD_QC_AST_NODE_ANONYMOUS_FUNCTION_H
#define QD_QC_AST_NODE_ANONYMOUS_FUNCTION_H

#include "ast_node.h"
#include "ast_types.h"
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace Qd {
	/**
	 * AST node for anonymous functions (quotations/lambdas) with optional closures.
	 *
	 * Arguments on the stack:  fn (i64 i64 -- r:i64) { body }
	 * Arguments bound:         def (x:i64 y:i64 -- r:i64) { body }
	 * Fallible:                fn (i64 -- r:i64)! { body }
	 * Effect inferred:         fn { body }
	 *
	 * This node represents an inline function definition that produces
	 * a function pointer (or closure) when evaluated. Unlike regular function
	 * declarations, anonymous functions appear as expressions within other code.
	 *
	 * When captures are specified, the function becomes a closure that can
	 * access variables from the enclosing scope. Captured variables are
	 * copied by value at the point of closure creation.
	 *
	 * Code generation will:
	 * 1. Generate a unique name (e.g., __anon_001)
	 * 2. Emit the function definition
	 * 3. If captures: allocate closure struct, copy captures, push closure ptr
	 * 4. If no captures: push a plain function pointer onto the stack
	 */
	class AstNodeAnonymousFunction : public IAstNode, public ReturnSite {
	public:
		AstNodeAnonymousFunction() : mParent(nullptr), mLine(0), mColumn(0) {
		}

		~AstNodeAnonymousFunction() = default;

		IAstNode::Type type() const override {
			return Type::ANONYMOUS_FUNCTION;
		}

		size_t childCount() const override {
			size_t count = 0;
			count += mInputParameters.size();
			count += mOutputParameters.size();
			if (mBody) {
				count++;
			}
			return count;
		}

		IAstNode* child(size_t index) const override {
			size_t currentIndex = 0;
			for (const auto& param : mInputParameters) {
				if (index == currentIndex++) {
					return param.get();
				}
			}
			for (const auto& param : mOutputParameters) {
				if (index == currentIndex++) {
					return param.get();
				}
			}
			if (mBody && index == currentIndex++) {
				return mBody.get();
			}
			return nullptr;
		}

		IAstNode* parent() const override {
			return mParent;
		}

		void setParent(IAstNode* parent) override {
			mParent = parent;
		}

		size_t line() const override {
			return mLine;
		}

		size_t column() const override {
			return mColumn;
		}

		void setPosition(size_t line, size_t column) override {
			mLine = line;
			mColumn = column;
		}

		void setBody(IAstNode* body) {
			mBody.reset(body);
		}

		IAstNode* body() const {
			return mBody.get();
		}

		void addInputParameter(IAstNode* param) {
			mInputParameters.emplace_back(param);
		}

		void addOutputParameter(IAstNode* param) {
			mOutputParameters.emplace_back(param);
		}

		const std::vector<std::unique_ptr<IAstNode>>& inputParameters() const {
			return mInputParameters;
		}

		const std::vector<std::unique_ptr<IAstNode>>& outputParameters() const {
			return mOutputParameters;
		}

		void addCapturedVariable(const std::string& name) {
			mCapturedVariables.push_back(name);
		}

		const std::vector<std::string>& capturedVariables() const {
			return mCapturedVariables;
		}

		// True unless the lambda is `def (...) { }`: the inputs stay on the stack for the body
		// to work on, and any names they carry are documentation. In a `def` every input must be
		// named and is bound as a local -- the same rule, and the same spelling, as a named
		// function.
		void setStack(bool isStack) {
			mIsStack = isStack;
		}

		bool isStack() const {
			return mIsStack;
		}

		// `fn (...)! { }`: the body may panic, and a call site must handle or propagate it.
		void setThrows(bool throws) {
			mThrows = throws;
		}

		bool throws() const {
			return mThrows;
		}

		// `fn { }`: no signature. The body works on the stack, as under `stack`, and its effect
		// is inferred from the body by the validator.
		void setHasSignature(bool hasSignature) {
			mHasSignature = hasSignature;
		}

		bool hasSignature() const {
			return mHasSignature;
		}

		// The `fn(...)` type the validator inferred for a `fn { }`, for the tools to show. Empty
		// before validation, and when the effect could not be inferred.
		void setInferredType(const std::string& type) {
			mInferredType = type;
		}

		const std::string& inferredType() const {
			return mInferredType;
		}

		// For a `fn { }` written right before `both`, which runs it on two values: the copy that
		// runs on the second, made by the validator. What the validator leaves on a node depends on
		// the types the node runs on, and the two values may differ in type. Not a child: the
		// walks before lowering see the body once.
		void setSecondRun(std::unique_ptr<AstNodeAnonymousFunction> copy) {
			mSecondRun = std::move(copy);
		}

		AstNodeAnonymousFunction* secondRun() const {
			return mSecondRun.get();
		}

		std::unique_ptr<AstNodeAnonymousFunction> releaseSecondRun() {
			return std::move(mSecondRun);
		}

	private:
		IAstNode* mParent;
		std::unique_ptr<IAstNode> mBody;
		std::vector<std::unique_ptr<IAstNode>> mInputParameters;
		std::vector<std::unique_ptr<IAstNode>> mOutputParameters;
		std::vector<std::string> mCapturedVariables; // Variables captured from enclosing scope
		bool mIsStack = false;
		bool mThrows = false;
		bool mHasSignature = true;
		std::string mInferredType;
		std::unique_ptr<AstNodeAnonymousFunction> mSecondRun;
		size_t mLine;
		size_t mColumn;
	};
}

#endif
