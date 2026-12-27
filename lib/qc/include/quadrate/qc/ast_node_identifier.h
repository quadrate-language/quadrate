#ifndef QD_QC_AST_NODE_IDENTIFIER_H
#define QD_QC_AST_NODE_IDENTIFIER_H

#include "ast_node.h"
#include "ast_types.h"
#include <string>
#include <vector>

namespace Qd {
	// Forward declaration for friend access
	class SemanticValidator;

	class AstNodeIdentifier : public IAstNode {
		friend class SemanticValidator;

	public:
		AstNodeIdentifier(const std::string& name)
			: mName(name), mParent(nullptr), mAbortOnError(false), mPropagateOnError(false), mLine(0), mColumn(0) {
		}

		IAstNode::Type type() const override {
			return Type::IDENTIFIER;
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

		// Name resolution qualifies a module's own names: `bump` in module `m` becomes `m::bump`
		void setName(const std::string& name) {
			mName = name;
		}

		void setQualifiedReceiverType(const std::string& type) {
			mReceiverType = type;
		}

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

		// `1 I` for a `type I = Box<i64>` constructs a `Box`, with the type arguments the alias gives
		// it. The validator replaces the name and keeps those here, as `<i64>`.
		void setConstructed(const std::string& structName, const std::string& typeArgs) {
			mName = structName;
			mConstructedTypeArgs = typeArgs;
		}

		const std::string& constructedTypeArgs() const {
			return mConstructedTypeArgs;
		}

		const std::vector<CastDirection>& parameterCasts() const {
			return mParameterCasts;
		}

		void setParameterCasts(const std::vector<CastDirection>& casts) {
			mParameterCasts = casts;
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

		std::string mName;
		std::string mConstructedTypeArgs;
		IAstNode* mParent;
		bool mAbortOnError;
		bool mPropagateOnError;
		size_t mLine;
		size_t mColumn;
		std::vector<CastDirection> mParameterCasts; // Which parameters need casts (indexed from bottom of stack)
		bool mIsMethodCall = false;					// True if this is a struct method call
		std::string mReceiverType;					// Struct type of receiver for method calls
		size_t mMethodInputParamCount = 0;			// Number of explicit input params (excluding receiver)
		size_t mMethodReceiverPositionFromTop = 0;	// Receiver position from top of stack (0 = on top)
	};
}

#endif
