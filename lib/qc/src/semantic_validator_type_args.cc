// The number of type arguments in each type a file writes, wherever it stands.

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <functional>
#include <quadrate/qc/ast_node.h>
#include <quadrate/qc/ast_node_array_literal.h>
#include <quadrate/qc/ast_node_function.h>
#include <quadrate/qc/ast_node_global_var.h>
#include <quadrate/qc/ast_node_identifier.h>
#include <quadrate/qc/ast_node_import.h>
#include <quadrate/qc/ast_node_instruction.h>
#include <quadrate/qc/ast_node_literal.h>
#include <quadrate/qc/ast_node_parameter.h>
#include <quadrate/qc/ast_node_struct_construction.h>
#include <quadrate/qc/ast_node_struct_declaration.h>
#include <quadrate/qc/ast_node_struct_field.h>
#include <quadrate/qc/ast_node_type_alias.h>
#include <quadrate/qc/instructions.h>
#include <quadrate/qc/module_resolver.h>
#include <quadrate/qc/numeric_literal.h>
#include <quadrate/qc/semantic_validator.h>
#include <quadrate/qc/string_literal.h>
#include <quadrate/qc/type_names.h>
#include <unordered_set>

namespace Qd {

#include "semantic_validator_internal.h"

	void SemanticValidator::checkTypeArgumentCount(
			const IAstNode* site, const std::string& type, const std::string& ownModule) {
		// Every `Name<...>` in the type, nested ones and those within a `fn(...)` included
		for (size_t open = type.find('<'); open != std::string::npos; open = type.find('<', open + 1)) {
			size_t start = open;
			while (start > 0 && (std::isalnum(static_cast<unsigned char>(type[start - 1])) || type[start - 1] == '_' ||
										(type[start - 1] == ':' && start > 1 && type[start - 2] == ':') ||
										(type[start - 1] == ':' && type[start] == ':'))) {
				start--;
			}
			size_t end = open;
			int depth = 0;
			do {
				depth += type[end] == '<' ? 1 : type[end] == '>' ? -1 : 0;
				end++;
			} while (end < type.size() && depth > 0);
			const std::string name = type.substr(start, open - start);
			const size_t given = typeArgsOf(type.substr(start, end - start)).size();

			// A name the file's own namespace does not declare may be a struct of any module: with
			// several of that name, one that takes as many arguments will do
			std::vector<const AstNodeStructDeclaration*> candidates;
			const auto& own = ownModule.empty() ? mStructDeclarations : mModuleStructDeclarations;
			if (const auto it = own.find(ownModule.empty() ? name : ownModule + "::" + name); it != own.end()) {
				candidates.push_back(it->second);
			} else if (name.find("::") != std::string::npos) {
				if (const auto* decl = findStructDeclaration(name)) {
					candidates.push_back(decl);
				}
			} else {
				if (const auto program = mStructDeclarations.find(name); program != mStructDeclarations.end()) {
					candidates.push_back(program->second);
				}
				for (const auto& [qualified, decl] : mModuleStructDeclarations) {
					if (qualified.ends_with("::" + name)) {
						candidates.push_back(decl);
					}
				}
			}
			if (candidates.empty() || std::any_of(candidates.begin(), candidates.end(),
											  [&](const auto* decl) { return decl->typeParams().size() == given; })) {
				continue; // an unknown name is reported where the type is validated
			}
			const size_t takes = candidates.front()->typeParams().size();
			reportError(site, ("Struct '" + name + "' takes " + std::to_string(takes) + " type argument" +
									  (takes == 1 ? "" : "s") + ", but " + std::to_string(given) +
									  (given == 1 ? " is" : " are") + " given")
									  .c_str());
		}
	}

	void SemanticValidator::checkTypeArgumentCounts(const IAstNode* node, const std::string& ownModule) {
		if (!node) {
			return;
		}
		const auto check = [&](const IAstNode* site, const std::string& type) {
			checkTypeArgumentCount(site, type, ownModule);
		};
		switch (node->type()) {
		case IAstNode::Type::FUNCTION_DECLARATION: {
			const auto* func = static_cast<const AstNodeFunctionDeclaration*>(node);
			if (func->hasReceiver()) {
				AstNodeIdentifier position(func->receiverType());
				position.setPosition(func->receiverTypeLine(), func->receiverTypeColumn());
				check(&position, func->receiverType() + typeArgListOf(func->receiverTypeParams()));
			}
			break;
		}
		case IAstNode::Type::STRUCT_FIELD:
			check(node, static_cast<const AstNodeStructField*>(node)->typeName());
			break;
		case IAstNode::Type::VARIABLE_DECLARATION:
			check(node, static_cast<const AstNodeParameter*>(node)->typeString());
			break;
		case IAstNode::Type::GLOBAL_VAR_DECLARATION:
			check(node, static_cast<const AstNodeGlobalVar*>(node)->typeName());
			break;
		case IAstNode::Type::TYPE_ALIAS_DECLARATION: {
			const auto* alias = static_cast<const AstNodeTypeAlias*>(node);
			AstNodeIdentifier position(alias->name());
			position.setPosition(alias->nameLine(), alias->nameColumn());
			check(&position, alias->targetType());
			break;
		}
		case IAstNode::Type::IMPORT_STATEMENT:
			for (const auto& func : static_cast<const AstNodeImport*>(node)->functions()) {
				for (const auto* params : {&func->inputParameters, &func->outputParameters}) {
					for (const auto& param : *params) {
						check(param.get(), param->typeString());
					}
				}
			}
			break;
		case IAstNode::Type::INSTRUCTION:
			check(node, static_cast<const AstNodeInstruction*>(node)->typeParam());
			break;
		case IAstNode::Type::ARRAY_LITERAL:
			check(node, static_cast<const AstNodeArrayLiteral*>(node)->elementType());
			break;
		case IAstNode::Type::STRUCT_CONSTRUCTION: {
			const auto* construct = static_cast<const AstNodeStructConstruction*>(node);
			check(node, construct->structName() + typeArgListOf(construct->typeArgs()));
			break;
		}
		default:
			break;
		}
		for (size_t i = 0; i < node->childCount(); i++) {
			checkTypeArgumentCounts(node->child(i), ownModule);
		}
	}

} // namespace Qd
