#ifndef QD_QC_AST_NODE_TYPE_ALIAS_H
#define QD_QC_AST_NODE_TYPE_ALIAS_H

#include "ast_node_base.h"
#include <string>

namespace Qd {
	class AstNodeTypeAlias : public IAstNode, public CommentedDeclaration {
	public:
		AstNodeTypeAlias(const std::string& name, const std::string& targetType, bool isPublic = false)
			: mName(name), mTargetType(targetType), mIsPublic(isPublic), mParent(nullptr), mLine(0), mColumn(0) {
		}

		IAstNode::Type type() const override {
			return Type::TYPE_ALIAS_DECLARATION;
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

		const std::string& targetType() const {
			return mTargetType;
		}

		// The validator replaces another module's aliases in it by the types they name
		void setTargetType(const std::string& type) {
			mTargetType = type;
		}

		bool isPublic() const {
			return mIsPublic;
		}

		// Where the name is, counted as line() and column() are. The node itself is recorded
		// at the end of its target type.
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
		std::string mTargetType;
		bool mIsPublic;
		IAstNode* mParent;
		size_t mLine;
		size_t mColumn;
		size_t mNameLine = 0;
		size_t mNameColumn = 0;
	};
}

#endif
