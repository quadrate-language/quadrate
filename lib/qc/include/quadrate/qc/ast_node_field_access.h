#ifndef QD_QC_AST_NODE_FIELD_ACCESS_H
#define QD_QC_AST_NODE_FIELD_ACCESS_H

#include "ast_node.h"
#include <string>

namespace Qd {
	/**
	 * @brief AST node representing field access
	 *
	 * Example: v <<x
	 * Reads field 'x' of the struct on top of the stack -- here the local 'v', which the
	 * preceding identifier node pushed. The node carries only the field name.
	 */
	class AstNodeFieldAccess : public IAstNode {
	public:
		AstNodeFieldAccess(const std::string& fieldName)
			: mFieldName(fieldName), mParent(nullptr), mLine(0), mColumn(0) {
		}

		IAstNode::Type type() const override {
			return Type::FIELD_ACCESS;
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

		const std::string& fieldName() const {
			return mFieldName;
		}

		// The struct it reads, as the validator knew it; empty when it did not
		const std::string& structType() const {
			return mStructType;
		}

		void setStructType(const std::string& structType) {
			mStructType = structType;
		}

		// Whether the running program has to check that the operand is a struct, since the
		// validator did not know. Once set it stays: a body can be checked for several types.
		bool checksOperand() const {
			return mChecksOperand;
		}

		void setChecksOperand() {
			mChecksOperand = true;
		}

	private:
		std::string mFieldName;
		std::string mStructType;
		bool mChecksOperand = false;
		IAstNode* mParent;
		size_t mLine;
		size_t mColumn;
	};
}

#endif
