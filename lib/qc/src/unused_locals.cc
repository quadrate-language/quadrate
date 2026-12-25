// Finds the locals nothing reads. See unused_locals.h.

#include "ast_walk.h"

#include <algorithm>
#include <memory>
#include <quadrate/qc/ast_node_anonymous_function.h>
#include <quadrate/qc/ast_node_function.h>
#include <quadrate/qc/ast_node_identifier.h>
#include <quadrate/qc/ast_node_instruction.h>
#include <quadrate/qc/ast_node_local.h>
#include <quadrate/qc/ast_node_parameter.h>
#include <quadrate/qc/ast_node_string_interpolation.h>
#include <quadrate/qc/unused_locals.h>
#include <unordered_set>

namespace Qd {

	namespace {
		// The variables of one function body
		struct Scope {
			Scope* enclosing = nullptr; // Of the function an anonymous one is written in
			std::unordered_set<std::string> bound;
			std::unordered_set<std::string> read;
			std::vector<UnusedBinding> bindings; // The first of each name
		};

		class Finder {
		public:
			explicit Finder(const std::function<bool(const std::string&)>& isGlobal) : mIsGlobal(isGlobal) {
			}

			void walk(const IAstNode* node, Scope* scope) {
				if (!node) {
					return;
				}
				switch (node->type()) {
				case IAstNode::Type::FUNCTION_DECLARATION: {
					const auto* function = static_cast<const AstNodeFunctionDeclaration*>(node);
					Scope own;
					if (function->hasReceiver()) {
						own.bound.insert(function->receiverName());
					}
					walkFunction(function->inputParameters(), !function->isStack(), function->body(), own);
					return;
				}
				case IAstNode::Type::ANONYMOUS_FUNCTION: {
					const auto* function = static_cast<const AstNodeAnonymousFunction*>(node);
					Scope own;
					own.enclosing = scope;
					walkFunction(function->inputParameters(), !function->isStack(), function->body(), own);
					return;
				}
				case IAstNode::Type::TEST_DECLARATION: {
					Scope own;
					walkChildren(node, &own);
					finish(own);
					return;
				}
				case IAstNode::Type::LOCAL:
					bindLocal(static_cast<const AstNodeLocal*>(node), scope);
					return;
				case IAstNode::Type::IDENTIFIER:
					read(static_cast<const AstNodeIdentifier*>(node)->name(), scope);
					return;
				case IAstNode::Type::INSTRUCTION:
					// The parser makes an instruction of a builtin's name, also where a local has it
					read(static_cast<const AstNodeInstruction*>(node)->name(), scope);
					return;
				case IAstNode::Type::STRING_INTERPOLATION:
					// Expanded into identifiers in a block; anywhere else it is still the template
					readTemplate(static_cast<const AstNodeStringInterpolation*>(node)->templateString(), scope);
					return;
				default:
					walkChildren(node, scope);
				}
			}

			std::vector<UnusedBinding> takeUnused() {
				std::stable_sort(mUnused.begin(), mUnused.end(), [](const UnusedBinding& a, const UnusedBinding& b) {
					return a.node->line() != b.node->line() ? a.node->line() < b.node->line()
															: a.node->column() < b.node->column();
				});
				return std::move(mUnused);
			}

		private:
			void walkChildren(const IAstNode* node, Scope* scope) {
				for (size_t i = 0; i < node->childCount(); i++) {
					walk(node->child(i), scope);
				}
			}

			void walkFunction(const std::vector<std::unique_ptr<IAstNode>>& inputs, bool bindsInputs,
					const IAstNode* body, Scope& scope) {
				for (const auto& input : inputs) {
					const auto* parameter = static_cast<const AstNodeParameter*>(input.get());
					if (bindsInputs && parameter->hasName() && scope.bound.insert(parameter->name()).second) {
						scope.bindings.push_back({parameter, parameter->name(), true});
					}
				}
				walk(body, &scope);
				finish(scope);
			}

			void bindLocal(const AstNodeLocal* local, Scope* scope) {
				if (!scope || local->isWordEnd()) {
					return;
				}
				for (const std::string& name : local->names()) {
					// A qualified name is a store to a module's global
					if (mIsGlobal(name) || name.find("::") != std::string::npos) {
						continue;
					}
					if (scope->bound.insert(name).second) {
						scope->bindings.push_back({local, name, false});
					}
				}
			}

			// Marks the name in each function out to the one that has bound it. An anonymous
			// function that binds the name only further on captures it here, yet in a loop the
			// same read may find its own: both count as read.
			static void read(const std::string& name, Scope* scope) {
				for (; scope; scope = scope->enclosing) {
					scope->read.insert(name);
					if (scope->bound.count(name)) {
						return;
					}
				}
			}

			static void readTemplate(const std::string& text, Scope* scope) {
				for (size_t open = text.find('{'); open != std::string::npos; open = text.find('{', open + 1)) {
					const size_t close = text.find('}', open);
					if (close == std::string::npos) {
						return;
					}
					read(text.substr(open + 1, close - open - 1), scope);
				}
			}

			void finish(const Scope& scope) {
				for (const UnusedBinding& binding : scope.bindings) {
					const bool deliberate = binding.name[0] == '_' || isHiddenName(binding.name);
					if (!deliberate && !scope.read.count(binding.name)) {
						mUnused.push_back(binding);
					}
				}
			}

			const std::function<bool(const std::string&)>& mIsGlobal;
			std::vector<UnusedBinding> mUnused;
		};
	}

	std::vector<UnusedBinding> findUnusedBindings(
			const IAstNode* root, const std::function<bool(const std::string&)>& isGlobal) {
		Finder finder(isGlobal);
		finder.walk(root, nullptr);
		return finder.takeUnused();
	}

}
