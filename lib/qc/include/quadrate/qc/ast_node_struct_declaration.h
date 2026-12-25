#ifndef QD_QC_AST_NODE_STRUCT_DECLARATION_H
#define QD_QC_AST_NODE_STRUCT_DECLARATION_H

#include "ast_node_base.h"
#include "ast_node_struct_field.h"
#include <memory>
#include <string>
#include <vector>

namespace Qd {
	/**
	 * @brief AST node representing a struct declaration
	 *
	 * Example: pub struct Vec2 { x:f64 y:f64 }
	 * Generic: struct Pair<T, U> { first:T second:U }
	 */
	class AstNodeStructDeclaration : public IAstNode, public CommentedDeclaration {
	public:
		AstNodeStructDeclaration(const std::string& name, bool isPublic = false)
			: mName(name), mIsPublic(isPublic), mParent(nullptr), mLine(0), mColumn(0) {
		}

		AstNodeStructDeclaration(
				const std::string& name, const std::vector<std::string>& typeParams, bool isPublic = false)
			: mName(name), mTypeParams(typeParams), mIsPublic(isPublic), mParent(nullptr), mLine(0), mColumn(0) {
		}

		~AstNodeStructDeclaration() = default;

		IAstNode::Type type() const override {
			return Type::STRUCT_DECLARATION;
		}

		size_t childCount() const override {
			return mFields.size();
		}

		IAstNode* child(size_t index) const override {
			if (index < mFields.size()) {
				return mFields[index].get();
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

		/**
		 * @brief A comment written inside the struct body.
		 *
		 * Kept separate from mFields, and deliberately not exposed through child()/childCount(),
		 * so that consumers walking the declaration still see only fields. Only the formatter
		 * reads these; without them a `// note` on a field line was parsed and dropped, and
		 * `quadfmt -w` silently deleted it.
		 */
		struct BodyComment {
			std::string text;	  ///< comment body, without the // or /* */ delimiters
			bool isBlock;		  ///< true for a block comment
			size_t afterFieldIdx; ///< number of fields parsed before this comment
			bool trailing;		  ///< true if it sits on the same line as field afterFieldIdx-1
		};

		void addBodyComment(const std::string& text, bool isBlock, size_t afterFieldIdx, bool trailing) {
			mBodyComments.push_back(BodyComment{text, isBlock, afterFieldIdx, trailing});
		}

		const std::vector<BodyComment>& bodyComments() const {
			return mBodyComments;
		}

		const std::string& name() const {
			return mName;
		}

		bool isPublic() const {
			return mIsPublic;
		}

		bool isPacked() const {
			return mIsPacked;
		}

		void setPacked(bool packed) {
			mIsPacked = packed;
		}

		void addField(AstNodeStructField* field) {
			mFields.emplace_back(field);
		}

		const std::vector<std::unique_ptr<AstNodeStructField>>& fields() const {
			return mFields;
		}

		const std::vector<std::string>& typeParams() const {
			return mTypeParams;
		}

		bool isGeneric() const {
			return !mTypeParams.empty();
		}

		void addTypeParam(const std::string& typeParam) {
			mTypeParams.push_back(typeParam);
		}

	private:
		std::string mName;
		std::vector<std::string> mTypeParams;
		bool mIsPublic;
		bool mIsPacked = false;
		std::vector<std::unique_ptr<AstNodeStructField>> mFields;
		std::vector<BodyComment> mBodyComments;
		IAstNode* mParent;
		size_t mLine;
		size_t mColumn;
	};
}

#endif
