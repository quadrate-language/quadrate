// Qualifying a module's own names. See resolve_names.h.

#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <quadrate/qc/ast_node.h>
#include <quadrate/qc/ast_node_array_literal.h>
#include <quadrate/qc/ast_node_constant.h>
#include <quadrate/qc/ast_node_enum.h>
#include <quadrate/qc/ast_node_field_access.h>
#include <quadrate/qc/ast_node_field_set.h>
#include <quadrate/qc/ast_node_for.h>
#include <quadrate/qc/ast_node_function.h>
#include <quadrate/qc/ast_node_function_pointer.h>
#include <quadrate/qc/ast_node_global_var.h>
#include <quadrate/qc/ast_node_identifier.h>
#include <quadrate/qc/ast_node_import.h>
#include <quadrate/qc/ast_node_instruction.h>
#include <quadrate/qc/ast_node_local.h>
#include <quadrate/qc/ast_node_parameter.h>
#include <quadrate/qc/ast_node_scoped.h>
#include <quadrate/qc/ast_node_struct_construction.h>
#include <quadrate/qc/ast_node_struct_declaration.h>
#include <quadrate/qc/ast_node_struct_field.h>
#include <quadrate/qc/ast_node_type_alias.h>
#include <quadrate/qc/resolve_names.h>
#include <quadrate/qc/type_names.h>

#include "ast_walk.h"

namespace Qd {

	namespace {
		using Names = std::unordered_set<std::string>;

		class Resolver {
		public:
			explicit Resolver(const std::string& module) : mModule(module) {
			}

			// A module may be several files, each its own tree; the names of all of them are the
			// module's
			void collect(IAstNode* root) {
				for (size_t i = 0; i < root->childCount(); i++) {
					IAstNode* child = root->child(i);
					if (!child) {
						continue;
					}
					switch (child->type()) {
					case IAstNode::Type::FUNCTION_DECLARATION: {
						auto* fn = static_cast<AstNodeFunctionDeclaration*>(child);
						if (!fn->hasReceiver()) {
							mFunctions.insert(fn->name());
						}
						break;
					}
					case IAstNode::Type::CONSTANT_DECLARATION:
						mValues.insert(static_cast<AstNodeConstant*>(child)->name());
						break;
					case IAstNode::Type::GLOBAL_VAR_DECLARATION:
						mValues.insert(static_cast<AstNodeGlobalVar*>(child)->name());
						mGlobals.insert(static_cast<AstNodeGlobalVar*>(child)->name());
						break;
					case IAstNode::Type::STRUCT_DECLARATION:
						mStructs.insert(static_cast<AstNodeStructDeclaration*>(child)->name());
						break;
					case IAstNode::Type::ENUM_DECLARATION:
						mEnums.insert(static_cast<AstNodeEnumDeclaration*>(child)->name());
						break;
					default:
						break;
					}
				}
				collectAliases(root);
			}

			// The type aliases alone: with nothing else collected, run() leaves every other name bare
			void collectAliases(IAstNode* root) {
				for (size_t i = 0; i < root->childCount(); i++) {
					IAstNode* child = root->child(i);
					if (child && child->type() == IAstNode::Type::TYPE_ALIAS_DECLARATION) {
						auto* alias = static_cast<AstNodeTypeAlias*>(child);
						mAliases[alias->name()] = alias->targetType();
					}
				}
			}

			void run(IAstNode* root) {
				for (size_t i = 0; i < root->childCount(); i++) {
					IAstNode* child = root->child(i);
					if (!child) {
						continue;
					}
					mTypeParams.clear();
					if (child->type() == IAstNode::Type::FUNCTION_DECLARATION) {
						auto* fn = static_cast<AstNodeFunctionDeclaration*>(child);
						mTypeParams = fn->typeParams();
						mTypeParams.insert(
								mTypeParams.end(), fn->receiverTypeParams().begin(), fn->receiverTypeParams().end());
					} else if (child->type() == IAstNode::Type::STRUCT_DECLARATION) {
						mTypeParams = static_cast<AstNodeStructDeclaration*>(child)->typeParams();
					}
					Names locals;
					if (child->type() == IAstNode::Type::FUNCTION_DECLARATION ||
							child->type() == IAstNode::Type::TEST_DECLARATION) {
						collectLocals(child, locals);
					}
					resolve(child, locals);
				}
			}

		private:
			std::string mModule;
			Names mFunctions;
			Names mValues; // constants and globals
			Names mGlobals;
			Names mStructs;
			Names mEnums;
			std::unordered_map<std::string, std::string> mAliases;
			std::vector<std::string> mTypeParams; // of the declaration being resolved

			std::string qualified(const std::string& name) const {
				return mModule + "::" + name;
			}

			// The module's struct a type names, qualified; anything else as it is
			std::string structType(const std::string& type) const {
				const std::string named = expanded(type);
				return mStructs.count(named) ? qualified(named) : named;
			}

			// The type a run-time check names, meaning the same in whatever module it ends up
			CastDirection cast(CastDirection direction) const {
				direction.pointee = structType(direction.pointee);
				return direction;
			}

			std::vector<CastDirection> casts(std::vector<CastDirection> directions) const {
				for (CastDirection& direction : directions) {
					direction = cast(direction);
				}
				return directions;
			}

			std::unordered_map<std::string, CastDirection> casts(
					std::unordered_map<std::string, CastDirection> directions) const {
				for (auto& [field, direction] : directions) {
					direction = cast(direction);
				}
				return directions;
			}

			std::string expanded(const std::string& type) const {
				return expandTypeAliases(type, mAliases, mTypeParams);
			}

			// Every name a function declares: its locals, iterators, a `def`'s parameters. `-> name`
			// with a global's name stores to the global -- a local never shadows one -- and is no
			// declaration.
			void collectLocals(const IAstNode* node, Names& names) const {
				collectDeclaredNames(node, names, [this](const std::string& name) { return !mGlobals.count(name); });
			}

			void resolve(IAstNode* node, const Names& locals) {
				if (!node) {
					return;
				}
				if (auto* site = dynamic_cast<ReturnSite*>(node)) {
					site->setResultCasts(casts(site->resultCasts()));
				}
				switch (node->type()) {
				case IAstNode::Type::IDENTIFIER: {
					auto* ident = static_cast<AstNodeIdentifier*>(node);
					ident->setParameterCasts(casts(ident->parameterCasts()));
					if (ident->isMethodCall()) {
						ident->setQualifiedReceiverType(structType(ident->receiverType()));
					} else if (!locals.count(ident->name()) &&
							   (mFunctions.count(ident->name()) || mValues.count(ident->name()) ||
									   mStructs.count(ident->name()))) {
						ident->setName(qualified(ident->name()));
					}
					break;
				}
				case IAstNode::Type::INSTRUCTION: {
					// A method named like a builtin, `p len`, is an instruction with a receiver
					auto* inst = static_cast<AstNodeInstruction*>(node);
					inst->setParameterCasts(casts(inst->parameterCasts()));
					if (!inst->receiverType().empty()) {
						inst->setQualifiedReceiverType(structType(inst->receiverType()));
					}
					inst->setTypeParam(expanded(inst->typeParam()));
					inst->setExpandedResolvedType(expanded(inst->resolvedType()));
					break;
				}
				case IAstNode::Type::SCOPED_IDENTIFIER: {
					auto* scoped = static_cast<AstNodeScopedIdentifier*>(node);
					scoped->setParameterCasts(casts(scoped->parameterCasts()));
					if (mEnums.count(scoped->scope())) {
						scoped->setScope(qualified(scoped->scope()));
					} else if (scoped->isMethodCall()) {
						// `Struct::method`, or `module::method`, which has a receiver type
						if (scoped->receiverType().empty()) {
							scoped->setScope(structType(scoped->scope()));
						} else {
							scoped->setQualifiedReceiverType(structType(scoped->receiverType()));
						}
					}
					break;
				}
				case IAstNode::Type::LOCAL: {
					// `-> name` into one of the module's globals is a store to it
					auto* local = static_cast<AstNodeLocal*>(node);
					for (size_t i = 0; i < local->names().size(); i++) {
						const std::string& name = local->names()[i];
						if (!locals.count(name) && mValues.count(name)) {
							local->rename(i, qualified(name));
						}
					}
					break;
				}
				case IAstNode::Type::FUNCTION_POINTER_REFERENCE: {
					auto* ref = static_cast<AstNodeFunctionPointerReference*>(node);
					if (mFunctions.count(ref->functionName())) {
						ref->setFunctionName(qualified(ref->functionName()));
					}
					break;
				}
				case IAstNode::Type::STRUCT_CONSTRUCTION: {
					auto* construction = static_cast<AstNodeStructConstruction*>(node);
					construction->setStructName(structType(construction->structName()));
					std::vector<std::string> typeArgs = construction->typeArgs();
					for (std::string& arg : typeArgs) {
						arg = expanded(arg);
					}
					construction->setTypeArgs(std::move(typeArgs));
					for (size_t i = 0; i < construction->fieldInits().size(); i++) {
						construction->setFieldCast(i, cast(construction->fieldInits()[i].cast));
					}
					construction->setDefaultCasts(casts(construction->defaultCasts()));
					break;
				}
				case IAstNode::Type::FIELD_ACCESS: {
					auto* access = static_cast<AstNodeFieldAccess*>(node);
					access->setStructType(structType(access->structType()));
					break;
				}
				case IAstNode::Type::FIELD_SET: {
					auto* set = static_cast<AstNodeFieldSet*>(node);
					set->setStructType(structType(set->structType()));
					set->setCast(cast(set->cast()));
					break;
				}
				case IAstNode::Type::ARRAY_LITERAL: {
					auto* array = static_cast<AstNodeArrayLiteral*>(node);
					if (!array->elementType().empty()) {
						array->setElementType(structType(array->elementType()));
					}
					array->setDefaultCasts(casts(array->defaultCasts()));
					break;
				}
				case IAstNode::Type::VARIABLE_DECLARATION: {
					auto* param = static_cast<AstNodeParameter*>(node);
					param->setTypeString(expanded(param->typeString()));
					break;
				}
				case IAstNode::Type::STRUCT_FIELD: {
					auto* field = static_cast<AstNodeStructField*>(node);
					field->setTypeName(expanded(field->typeName()));
					field->setDefaultCast(cast(field->defaultCast()));
					break;
				}
				case IAstNode::Type::GLOBAL_VAR_DECLARATION: {
					auto* var = static_cast<AstNodeGlobalVar*>(node);
					var->setTypeName(expanded(var->typeName()));
					break;
				}
				case IAstNode::Type::IMPORT_STATEMENT:
					for (const auto& func : static_cast<AstNodeImport*>(node)->functions()) {
						for (const auto* params : {&func->inputParameters, &func->outputParameters}) {
							for (const auto& param : *params) {
								param->setTypeString(expanded(param->typeString()));
							}
						}
					}
					break;
				default:
					break;
				}
				for (size_t i = 0; i < node->childCount(); i++) {
					resolve(node->child(i), locals);
				}
			}
		};
	}

	void resolveNames(const std::vector<std::pair<std::string, IAstNode*>>& files) {
		std::unordered_map<std::string, Resolver> modules;
		for (const auto& [module, root] : files) {
			if (root) {
				modules.try_emplace(module, module).first->second.collect(root);
			}
		}
		for (const auto& [module, root] : files) {
			if (root) {
				modules.at(module).run(root);
			}
		}
	}

	void resolveProgramAliases(const std::vector<IAstNode*>& files) {
		Resolver program("");
		for (IAstNode* root : files) {
			if (root) {
				program.collectAliases(root);
			}
		}
		for (IAstNode* root : files) {
			if (root) {
				program.run(root);
			}
		}
	}
}
