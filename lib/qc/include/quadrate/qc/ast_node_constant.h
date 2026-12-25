#ifndef QD_QC_AST_NODE_CONSTANT_H
#define QD_QC_AST_NODE_CONSTANT_H

#include "ast_node_base.h"
#include <string>

namespace Qd {
	class AstNodeConstant : public AstNodeBase<IAstNode::Type::CONSTANT_DECLARATION>, public CommentedDeclaration {
	public:
		AstNodeConstant(const std::string& name, const char* value, bool isPublic = false)
			: mName(name), mValue(value), mIsPublic(isPublic) {
		}

		size_t childCount() const override {
			return 0;
		}

		IAstNode* child(size_t) const override {
			return nullptr;
		}

		const std::string& name() const {
			return mName;
		}

		const char* value() const {
			return mValue.c_str();
		}

		// The initializer as written: `env("X", "d")` where value() is what it resolved to.
		// Anything that writes source must use this one.
		const std::string& sourceExpr() const {
			return mSourceExpr;
		}

		void setSourceExpr(const std::string& expr) {
			mSourceExpr = expr;
		}

		bool isPublic() const {
			return mIsPublic;
		}

		// Where the name is, counted as line() and column() are. The node itself is recorded
		// at the end of its value.
		size_t nameLine() const {
			return mNameLine;
		}

		size_t nameColumn() const {
			return mNameColumn;
		}

		void setNamePosition(size_t line, size_t column) {
			mNameLine = line;
			mNameColumn = column;
		}

	private:
		std::string mName;
		std::string mValue;
		std::string mSourceExpr;
		bool mIsPublic;
		size_t mNameLine = 0;
		size_t mNameColumn = 0;
	};
}

#endif
