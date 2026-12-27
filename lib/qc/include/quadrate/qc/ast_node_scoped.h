#ifndef QD_QC_AST_NODE_SCOPED_H
#define QD_QC_AST_NODE_SCOPED_H

#include "ast_node.h"
#include "ast_types.h"
#include <string>
#include <vector>

namespace Qd {
	// Forward declaration for friend access
	class SemanticValidator;

	class AstNodeScopedIdentifier : public IAstNode {
		friend class SemanticValidator;

	public:
		AstNodeScopedIdentifier(const std::string& scope, const std::string& name)
			: mScope(scope), mName(name), mParent(nullptr), mAbortOnError(false), mPropagateOnError(false), mLine(0),
			  mColumn(0) {
		}

		IAstNode::Type type() const override {
			return Type::SCOPED_IDENTIFIER;
		}

		// Name resolution qualifies a module's own enum: `Mode::Fast` in module `m` is `m::Mode::Fast`
		void setScope(const std::string& scope) {
			mScope = scope;
		}

		const std::string& scope() const {
			return mScope;
		}

		const std::string& name() const {
			return mName;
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

		// `1 m::I` for an alias `I` of module `m`: the struct it constructs and the type arguments the
		// alias gives it, as for AstNodeIdentifier. The struct's module need not be imported here.
		void setConstructed(const std::string& scope, const std::string& structName, const std::string& typeArgs) {
			mScope = scope;
			mName = structName;
			mConstructedTypeArgs = typeArgs;
			mFromAlias = true;
		}

		const std::string& constructedTypeArgs() const {
			return mConstructedTypeArgs;
		}

		bool fromAlias() const {
			return mFromAlias;
		}

		const std::vector<CastDirection>& parameterCasts() const {
			return mParameterCasts;
		}

		// For resolveNames(): the receiver's struct by its module's name
		void setQualifiedReceiverType(const std::string& type) {
			mReceiverType = type;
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
		void setName(const std::string& name) {
			mName = name;
		}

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

		std::string mScope;
		std::string mName;
		std::string mConstructedTypeArgs;
		bool mFromAlias = false;
		IAstNode* mParent;
		bool mAbortOnError;
		bool mPropagateOnError;
		size_t mLine;
		size_t mColumn;
		std::vector<CastDirection> mParameterCasts; // Which parameters need casts (indexed from bottom of stack)
		bool mIsMethodCall = false;					// True if this is a struct method call
		std::string mReceiverType;					// Receiver struct type for method calls
		size_t mMethodInputParamCount = 0;			// Number of input params excluding receiver
		size_t mMethodReceiverPositionFromTop = 0;	// Receiver position from top of stack (0 = on top)
	};
}

#endif
