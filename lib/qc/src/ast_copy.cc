// Copies of the nodes a function body is made of. See ast_copy.h.

#include <memory>
#include <string>
#include <vector>

#include <quadrate/qc/ast_node.h>
#include <quadrate/qc/ast_node_anonymous_function.h>
#include <quadrate/qc/ast_node_array_literal.h>
#include <quadrate/qc/ast_node_break.h>
#include <quadrate/qc/ast_node_case.h>
#include <quadrate/qc/ast_node_conditional_break.h>
#include <quadrate/qc/ast_node_continue.h>
#include <quadrate/qc/ast_node_defer.h>
#include <quadrate/qc/ast_node_field_access.h>
#include <quadrate/qc/ast_node_field_set.h>
#include <quadrate/qc/ast_node_for.h>
#include <quadrate/qc/ast_node_function_pointer.h>
#include <quadrate/qc/ast_node_identifier.h>
#include <quadrate/qc/ast_node_if.h>
#include <quadrate/qc/ast_node_instruction.h>
#include <quadrate/qc/ast_node_literal.h>
#include <quadrate/qc/ast_node_local.h>
#include <quadrate/qc/ast_node_loop.h>
#include <quadrate/qc/ast_node_parameter.h>
#include <quadrate/qc/ast_node_return.h>
#include <quadrate/qc/ast_node_scoped.h>
#include <quadrate/qc/ast_node_string_interpolation.h>
#include <quadrate/qc/ast_node_struct_construction.h>
#include <quadrate/qc/ast_node_switch.h>

#include "ast_copy.h"
#include "ast_node_block.h"
#include "ast_node_comment.h"

namespace Qd {

	namespace {
		template <typename Node>
		IAstNode* copyLeaf(const IAstNode* node) {
			return new Node(*static_cast<const Node*>(node));
		}
	}

	IAstNode* AstCopier::copy(const IAstNode* node) {
		IAstNode* out = make(node);
		out->setParent(nullptr);
		out->setPosition(node->line(), node->column());
		return out;
	}

	AstNodeAnonymousFunction* AstCopier::copyFunction(const AstNodeAnonymousFunction* function) {
		return static_cast<AstNodeAnonymousFunction*>(copy(function));
	}

	std::string AstCopier::rename(const std::string& name) const {
		return name;
	}

	IAstNode* AstCopier::makeIdentifier(const AstNodeIdentifier* node) {
		return new AstNodeIdentifier(*node);
	}

	IAstNode* AstCopier::makeInstruction(const AstNodeInstruction* node) {
		return new AstNodeInstruction(*node);
	}

	IAstNode* AstCopier::copyInto(IAstNode* parent, const IAstNode* node) {
		IAstNode* out = copy(node);
		out->setParent(parent);
		return out;
	}

	IAstNode* AstCopier::make(const IAstNode* node) {
		switch (node->type()) {
		case IAstNode::Type::BLOCK: {
			auto* out = new AstNodeBlock();
			for (const IAstNode* child : node->children()) {
				out->addChild(copyInto(out, child));
			}
			return out;
		}
		case IAstNode::Type::IF_STATEMENT: {
			const auto* src = static_cast<const AstNodeIfStatement*>(node);
			auto* out = new AstNodeIfStatement();
			if (src->thenBody()) {
				out->setThenBody(copyInto(out, src->thenBody()));
			}
			if (src->elseBody()) {
				out->setElseBody(copyInto(out, src->elseBody()));
			}
			return out;
		}
		case IAstNode::Type::LOOP_STATEMENT: {
			const auto* src = static_cast<const AstNodeLoopStatement*>(node);
			auto* out = new AstNodeLoopStatement();
			if (src->body()) {
				out->setBody(copyInto(out, src->body()));
			}
			return out;
		}
		case IAstNode::Type::FOR_STATEMENT: {
			const auto* src = static_cast<const AstNodeForStatement*>(node);
			auto* out = new AstNodeForStatement();
			out->setIteratorName(rename(src->iteratorName()));
			out->setIteratorPosition(src->iteratorLine(), src->iteratorColumn());
			if (src->body()) {
				out->setBody(copyInto(out, src->body()));
			}
			return out;
		}
		case IAstNode::Type::SWITCH_STATEMENT: {
			const auto* src = static_cast<const AstNodeSwitchStatement*>(node);
			auto* out = new AstNodeSwitchStatement();
			for (const AstNodeCase* c : src->cases()) {
				out->addCase(static_cast<AstNodeCase*>(copyInto(out, c)));
			}
			return out;
		}
		case IAstNode::Type::CASE_STATEMENT: {
			const auto* src = static_cast<const AstNodeCase*>(node);
			auto* out = new AstNodeCase(src->value() ? copy(src->value()) : nullptr, src->isDefault());
			if (out->value()) {
				out->value()->setParent(out);
			}
			if (src->body()) {
				out->setBody(copyInto(out, src->body()));
			}
			return out;
		}
		case IAstNode::Type::DEFER_STATEMENT: {
			auto* out = new AstNodeDefer();
			for (const IAstNode* child : node->children()) {
				out->addChild(copyInto(out, child));
			}
			return out;
		}
		case IAstNode::Type::LOCAL: {
			const auto* src = static_cast<const AstNodeLocal*>(node);
			std::vector<std::string> names;
			for (const std::string& name : src->names()) {
				names.push_back(rename(name));
			}
			if (src->isWordEnd()) {
				AstNodeLocal* end = AstNodeLocal::wordEnd(names, src->nativeCaller());
				if (src->replacedCall()) {
					end->setReplacedCall(std::unique_ptr<IAstNode>(copy(src->replacedCall())), src->copySize());
				}
				return end;
			}
			auto* out = new AstNodeLocal(names);
			out->setStoreChecks(src->storeChecks());
			return out;
		}
		case IAstNode::Type::ANONYMOUS_FUNCTION: {
			const auto* src = static_cast<const AstNodeAnonymousFunction*>(node);
			auto* out = new AstNodeAnonymousFunction();
			for (const auto& param : src->inputParameters()) {
				out->addInputParameter(copyInto(out, param.get()));
			}
			for (const auto& param : src->outputParameters()) {
				out->addOutputParameter(copyInto(out, param.get()));
			}
			for (const std::string& name : src->capturedVariables()) {
				out->addCapturedVariable(name);
			}
			out->setStack(src->isStack());
			out->setThrows(src->throws());
			out->setHasSignature(src->hasSignature());
			out->setInferredType(src->inferredType());
			out->setResultCasts(src->resultCasts());
			if (src->body()) {
				out->setBody(copyInto(out, src->body()));
			}
			return out;
		}
		case IAstNode::Type::ARRAY_LITERAL: {
			const auto* src = static_cast<const AstNodeArrayLiteral*>(node);
			auto* out = new AstNodeArrayLiteral();
			for (const auto& element : src->elements()) {
				out->addElement(copy(element.get()));
			}
			if (src->hasElementType()) {
				out->setElementType(src->elementType());
			}
			out->setElementTypePosition(src->elementTypeLine(), src->elementTypeColumn());
			out->setDefaultCasts(src->defaultCasts());
			return out;
		}
		case IAstNode::Type::STRUCT_CONSTRUCTION: {
			const auto* src = static_cast<const AstNodeStructConstruction*>(node);
			auto* out = new AstNodeStructConstruction(src->structName(), src->typeArgs());
			for (const StructFieldInit& init : src->fieldInits()) {
				std::vector<IAstNode*> values;
				for (const auto& value : init.valueNodes) {
					values.push_back(copy(value.get()));
				}
				out->addFieldInit(init.fieldName, values);
				out->setFieldCast(out->fieldInits().size() - 1, init.cast);
			}
			out->setDefaultCasts(src->defaultCasts());
			return out;
		}
		case IAstNode::Type::IDENTIFIER:
			return makeIdentifier(static_cast<const AstNodeIdentifier*>(node));
		case IAstNode::Type::INSTRUCTION:
			return makeInstruction(static_cast<const AstNodeInstruction*>(node));
		case IAstNode::Type::LITERAL:
			return copyLeaf<AstNodeLiteral>(node);
		case IAstNode::Type::SCOPED_IDENTIFIER:
			return copyLeaf<AstNodeScopedIdentifier>(node);
		case IAstNode::Type::FIELD_ACCESS:
			return copyLeaf<AstNodeFieldAccess>(node);
		case IAstNode::Type::FIELD_SET:
			return copyLeaf<AstNodeFieldSet>(node);
		case IAstNode::Type::FUNCTION_POINTER_REFERENCE:
			return copyLeaf<AstNodeFunctionPointerReference>(node);
		case IAstNode::Type::CONDITIONAL_BREAK:
			return copyLeaf<AstNodeConditionalBreak>(node);
		case IAstNode::Type::BREAK_STATEMENT:
			return copyLeaf<AstNodeBreak>(node);
		case IAstNode::Type::CONTINUE_STATEMENT:
			return copyLeaf<AstNodeContinue>(node);
		case IAstNode::Type::RETURN_STATEMENT:
			return copyLeaf<AstNodeReturn>(node);
		case IAstNode::Type::VARIABLE_DECLARATION:
			return copyLeaf<AstNodeParameter>(node);
		case IAstNode::Type::COMMENT:
			return copyLeaf<AstNodeComment>(node);
		case IAstNode::Type::STRING_INTERPOLATION:
			return copyLeaf<AstNodeStringInterpolation>(node);
		default:
			// A declaration, which no body holds
			return new AstNodeBlock();
		}
	}

} // namespace Qd
