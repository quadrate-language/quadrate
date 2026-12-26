#ifndef QD_QC_AST_NODE_STRUCT_CONSTRUCTION_H
#define QD_QC_AST_NODE_STRUCT_CONSTRUCTION_H

#include "ast_node.h"
#include "ast_types.h"
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace Qd {
	/**
	 * @brief Represents a field initializer in struct construction
	 *
	 * Example: x: 1.0 2.0 +
	 * The field name and an expression (block of AST nodes) that produces the value
	 */
	struct StructFieldInit {
		std::string fieldName;
		std::vector<std::unique_ptr<IAstNode>> valueNodes; // Expression nodes that produce the field value
		CastDirection cast = CastDirection::NONE; // What the value needs to fit the field, set by the validator
	};

	/**
	 * @brief AST node representing struct construction
	 *
	 * Example: Point { x: 1.0 y: 2.0 }
	 * Named field construction with explicit field initializers
	 */
	class AstNodeStructConstruction : public IAstNode {
	public:
		AstNodeStructConstruction(const std::string& structName)
			: mStructName(structName), mTypeArgs(), mParent(nullptr), mLine(0), mColumn(0) {
		}

		AstNodeStructConstruction(const std::string& structName, const std::vector<std::string>& typeArgs)
			: mStructName(structName), mTypeArgs(typeArgs), mParent(nullptr), mLine(0), mColumn(0) {
		}

		~AstNodeStructConstruction() = default;

		IAstNode::Type type() const override {
			return Type::STRUCT_CONSTRUCTION;
		}

		size_t childCount() const override {
			size_t count = 0;
			for (const auto& init : mFieldInits) {
				count += init.valueNodes.size();
			}
			return count;
		}

		IAstNode* child(size_t index) const override {
			size_t current = 0;
			for (const auto& init : mFieldInits) {
				if (index < current + init.valueNodes.size()) {
					return init.valueNodes[index - current].get();
				}
				current += init.valueNodes.size();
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

		void setStructName(const std::string& name) {
			mStructName = name;
		}

		const std::string& structName() const {
			return mStructName;
		}

		void addFieldInit(const std::string& fieldName, std::vector<IAstNode*> valueNodes) {
			StructFieldInit init;
			init.fieldName = fieldName;
			for (auto* node : valueNodes) {
				node->setParent(this);
				init.valueNodes.emplace_back(node);
			}
			mFieldInits.push_back(std::move(init));
		}

		const std::vector<StructFieldInit>& fieldInits() const {
			return mFieldInits;
		}

		// For a pass that rewrites a field's expression in place
		std::vector<std::unique_ptr<IAstNode>>& fieldValueNodes(size_t index) {
			return mFieldInits[index].valueNodes;
		}

		void setFieldCast(size_t index, CastDirection cast) {
			mFieldInits[index].cast = cast;
		}

		// What a default needs to fit a field whose type the type arguments give, set by the
		// validator: `v:T = 9` is an f64 in a `Box<f64> {}`
		CastDirection defaultCast(const std::string& fieldName) const {
			auto it = mDefaultCasts.find(fieldName);
			return it != mDefaultCasts.end() ? it->second : CastDirection::NONE;
		}

		const std::unordered_map<std::string, CastDirection>& defaultCasts() const {
			return mDefaultCasts;
		}

		void setDefaultCasts(std::unordered_map<std::string, CastDirection> casts) {
			mDefaultCasts = std::move(casts);
		}

		const std::vector<std::string>& typeArgs() const {
			return mTypeArgs;
		}

		void setTypeArgs(std::vector<std::string> typeArgs) {
			mTypeArgs = std::move(typeArgs);
		}

	private:
		std::string mStructName;
		std::vector<std::string> mTypeArgs;
		std::vector<StructFieldInit> mFieldInits;
		std::unordered_map<std::string, CastDirection> mDefaultCasts;
		IAstNode* mParent;
		size_t mLine;
		size_t mColumn;
	};
}

#endif
