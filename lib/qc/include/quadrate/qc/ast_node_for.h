#ifndef QD_QC_AST_NODE_FOR_H
#define QD_QC_AST_NODE_FOR_H

#include "ast_node_base.h"
#include <memory>
#include <string>

namespace Qd {
	class AstNodeForStatement : public AstNodeBase<IAstNode::Type::FOR_STATEMENT> {
	public:
		AstNodeForStatement() : mIteratorName("it") {
		}

		~AstNodeForStatement() = default;

		size_t childCount() const override {
			return mBody ? 1 : 0;
		}

		IAstNode* child(size_t index) const override {
			if (index == 0 && mBody) {
				return mBody.get();
			}
			return nullptr;
		}

		void setBody(IAstNode* body) {
			mBody.reset(body);
		}

		IAstNode* body() const {
			return mBody.get();
		}

		void setIteratorName(const std::string& name) {
			mIteratorName = name;
		}

		const std::string& iteratorName() const {
			return mIteratorName;
		}

		// Where the iterator's name is, counted as line() and column() are. The node itself is recorded
		// at the `{` of its body.
		size_t iteratorLine() const {
			return mIteratorLine;
		}

		size_t iteratorColumn() const {
			return mIteratorColumn;
		}

		void setIteratorPosition(size_t line, size_t column) {
			mIteratorLine = line;
			mIteratorColumn = column;
		}

	private:
		std::unique_ptr<IAstNode> mBody;
		std::string mIteratorName;
		size_t mIteratorLine = 0;
		size_t mIteratorColumn = 0;
	};
}

#endif
