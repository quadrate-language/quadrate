#ifndef QD_QC_AST_NODE_INSTRUCTION_H
#define QD_QC_AST_NODE_INSTRUCTION_H

#include "ast_node.h"
#include "ast_types.h"
#include <string>
#include <vector>

namespace Qd {
	// Forward declaration for friend access
	class SemanticValidator;

	/**
	 * Represents a built-in instruction (print, sq, div, dup, rot, etc.)
	 * These are distinguished from user-defined identifiers to allow proper code generation.
	 */
	class AstNodeInstruction : public IAstNode {
		friend class SemanticValidator;

	public:
		AstNodeInstruction(const std::string& name)
			: mName(name), mTypeParam(), mParent(nullptr), mLine(0), mColumn(0) {
		}

		AstNodeInstruction(const std::string& name, const std::string& typeParam)
			: mName(name), mTypeParam(typeParam), mParent(nullptr), mLine(0), mColumn(0) {
		}

		IAstNode::Type type() const override {
			return Type::INSTRUCTION;
		}

		size_t childCount() const override {
			return 0;
		}

		IAstNode* child(size_t) const override {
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

		const std::string& name() const {
			return mName;
		}

		const std::string& typeParam() const {
			return mTypeParam;
		}

		void setTypeParam(const std::string& type) {
			mTypeParam = type;
		}

		bool hasTypeParam() const {
			return !mTypeParam.empty();
		}

		// Which arguments need casts or checks (indexed from bottom of stack), for a method call and
		// for `call`, whose last entry is the function value itself
		const std::vector<CastDirection>& parameterCasts() const {
			return mParameterCasts;
		}

		void setParameterCasts(const std::vector<CastDirection>& casts) {
			mParameterCasts = casts;
		}

		// For a combinator: the parameterCasts of each `call` it is lowered to, by function value,
		// bottom first, and by run, as `both` runs its one twice
		void setFunctionValueCasts(const std::vector<std::vector<std::vector<CastDirection>>>& casts) {
			mFunctionValueCasts = casts;
		}

		const std::vector<std::vector<std::vector<CastDirection>>>& functionValueCasts() const {
			return mFunctionValueCasts;
		}

		bool isMethodCall() const {
			return mIsMethodCall;
		}

		const std::string& receiverType() const {
			return mReceiverType;
		}

		size_t methodInputParamCount() const {
			return mMethodInputParamCount;
		}

		size_t methodReceiverPositionFromTop() const {
			return mMethodReceiverPositionFromTop;
		}

		// Fallible call support - marks this instruction as a fallible function call (!)
		void setAbortOnError(bool abort) {
			mAbortOnError = abort;
		}

		bool abortOnError() const {
			return mAbortOnError;
		}

		void setPropagateOnError(bool propagate) {
			mPropagateOnError = propagate;
		}

		bool propagateOnError() const {
			return mPropagateOnError;
		}

		// Whether what this calls can fail, for `call` and for a method named like a builtin. The
		// call site cannot see that for itself -- `call`'s callee is a value, a method's depends
		// on the receiver's type -- so the validator, which resolves it, records it here for code
		// generation.
		void setCalleeFallible(bool fallible) {
			mCalleeFallible = fallible;
		}

		bool calleeFallible() const {
			return mCalleeFallible;
		}

		// A type the validator worked out for this instruction and the backend has no way to
		// reach, empty when the validator could not work it out either. Recorded the same way
		// `call` carries its callee's fallibility. Two instructions use it:
		//   `nth`   -- the type of the element it leaves on the stack. By the time it runs the
		//              array is two pushes back and which name put it there is not recoverable,
		//              so a following `<<field` or `-> name` reads the element type from here.
		//   `clone` -- the struct type being cloned, which decides the size to allocate and the
		//              fields to retain. The value is a bare pointer by the time it is popped.
		const std::string& resolvedType() const {
			return mResolvedType;
		}

		// Name resolution replaces a module's own type aliases in it
		void setExpandedResolvedType(const std::string& type) {
			mResolvedType = type;
		}

		// Name resolution qualifies the receiver of a method named like a builtin
		void setQualifiedReceiverType(const std::string& type) {
			mReceiverType = type;
		}

		// Whether the validator saw a string among what this instruction takes. None only when
		// it checked the instruction and every time found none; a node it never checked, as
		// one made after validation, is Unchecked. Native code holds a string as an address, and
		// may only hand one to an instruction that is None.
		enum class StringOperands {
			Unchecked,
			None,
			Some
		};

		StringOperands stringOperands() const {
			return mStringOperands;
		}

		// Whether the name is never a local's. A local that shares a builtin's name is what the name
		// means where the local is in scope, but not before it is bound or after its block, nor in a
		// node lowering made or one copied in from an `inline fn`. lowerCombinators marks these.
		void setNeverLocal(bool neverLocal) {
			mNeverLocal = neverLocal;
		}

		bool neverLocal() const {
			return mNeverLocal;
		}

	private:
		// Semantic validation setters (only accessible by SemanticValidator)
		void setIsMethodCall(bool isMethod) {
			mIsMethodCall = isMethod;
		}

		void setReceiverType(const std::string& type) {
			mReceiverType = type;
		}

		void setMethodInputParamCount(size_t count) {
			mMethodInputParamCount = count;
		}

		void setMethodReceiverPositionFromTop(size_t pos) {
			mMethodReceiverPositionFromTop = pos;
		}

		void setResolvedType(const std::string& type) {
			mResolvedType = type;
		}

		void noteOperands(bool anyString) {
			if (anyString) {
				mStringOperands = StringOperands::Some;
			} else if (mStringOperands == StringOperands::Unchecked) {
				mStringOperands = StringOperands::None;
			}
		}

		std::string mName;
		std::string mTypeParam;
		IAstNode* mParent;
		size_t mLine;
		size_t mColumn;
		bool mIsMethodCall = false;
		std::string mReceiverType;
		size_t mMethodInputParamCount = 0;
		size_t mMethodReceiverPositionFromTop = 0;
		bool mAbortOnError = false;
		bool mPropagateOnError = false;
		bool mCalleeFallible = false;
		bool mNeverLocal = false;
		std::string mResolvedType;
		StringOperands mStringOperands = StringOperands::Unchecked;
		std::vector<CastDirection> mParameterCasts;
		std::vector<std::vector<std::vector<CastDirection>>> mFunctionValueCasts;
	};
}

#endif
