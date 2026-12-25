// Splicing of `inline fn` bodies at their call sites. See inline_words.h.

#include <algorithm>
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <quadrate/qc/ast_node.h>
#include <quadrate/qc/ast_node_break.h>
#include <quadrate/qc/ast_node_case.h>
#include <quadrate/qc/ast_node_conditional_break.h>
#include <quadrate/qc/ast_node_continue.h>
#include <quadrate/qc/ast_node_field_access.h>
#include <quadrate/qc/ast_node_field_set.h>
#include <quadrate/qc/ast_node_for.h>
#include <quadrate/qc/ast_node_function.h>
#include <quadrate/qc/ast_node_function_pointer.h>
#include <quadrate/qc/ast_node_global_var.h>
#include <quadrate/qc/ast_node_identifier.h>
#include <quadrate/qc/ast_node_if.h>
#include <quadrate/qc/ast_node_instruction.h>
#include <quadrate/qc/ast_node_literal.h>
#include <quadrate/qc/ast_node_local.h>
#include <quadrate/qc/ast_node_loop.h>
#include <quadrate/qc/ast_node_parameter.h>
#include <quadrate/qc/ast_node_scoped.h>
#include <quadrate/qc/ast_node_switch.h>
#include <quadrate/qc/ast_node_test.h>
#include <quadrate/qc/inline_words.h>

#include "ast_node_block.h"
#include "ast_walk.h"

namespace Qd {

	namespace {
		using Names = std::unordered_set<std::string>;

		// Whether a body can be copied into a caller and mean the same there: built only of the
		// nodes Copier knows, with nothing in it about the function it is in
		bool splicable(const IAstNode* node, int loopDepth) {
			if (!node) {
				return true;
			}
			auto children = [&](int depth) {
				for (size_t i = 0; i < node->childCount(); i++) {
					if (!splicable(node->child(i), depth)) {
						return false;
					}
				}
				return true;
			};
			switch (node->type()) {
			case IAstNode::Type::BLOCK:
			case IAstNode::Type::IF_STATEMENT:
			case IAstNode::Type::SWITCH_STATEMENT:
			case IAstNode::Type::CASE_STATEMENT:
				return children(loopDepth);
			case IAstNode::Type::LOOP_STATEMENT:
			case IAstNode::Type::FOR_STATEMENT:
				return children(loopDepth + 1);
			case IAstNode::Type::BREAK_STATEMENT:
			case IAstNode::Type::CONTINUE_STATEMENT:
			case IAstNode::Type::CONDITIONAL_BREAK:
				return loopDepth > 0;
			case IAstNode::Type::LOCAL:
			case IAstNode::Type::LITERAL:
			case IAstNode::Type::IDENTIFIER:
			case IAstNode::Type::INSTRUCTION:
			case IAstNode::Type::SCOPED_IDENTIFIER:
			case IAstNode::Type::FIELD_ACCESS:
			case IAstNode::Type::FIELD_SET:
			case IAstNode::Type::FUNCTION_POINTER_REFERENCE:
				return true;
			default:
				return false;
			}
		}

		// The most nodes a copy of a word that is not declared `inline` may have, the words spliced
		// into it included. A comparison and an `if` over locals is about ten.
		constexpr size_t MAX_TRIAL_SIZE = 40;

		size_t countNodes(const IAstNode* node) {
			size_t count = node->type() == IAstNode::Type::BLOCK ? 0 : 1;
			for (size_t i = 0; i < node->childCount(); i++) {
				count += countNodes(node->child(i));
			}
			return count;
		}

		// Which `-> name` stores to a global, and so declares no local
		using IsGlobal = std::function<bool(const std::string&)>;

		// What the names in a body are, other than the hidden ones
		struct BodyNames {
			Names locals;		// the body's own locals and iterators
			Names uses;			// what it names around it: in the caller these must mean the same
			Names instructions; // the builtins it uses, which Copier marks never a local
		};

		// Reads a body as the validator does: a name bound in a block, or a `for` iterator, means
		// the local to the end of that block and no further. `scope` is what is bound here.
		void collectNames(const IAstNode* node, const IsGlobal& isGlobal, Names& scope, BodyNames& out) {
			if (!node) {
				return;
			}
			switch (node->type()) {
			case IAstNode::Type::LOCAL:
				// A splice on trial may become its call again
				collectNames(static_cast<const AstNodeLocal*>(node)->replacedCall(), isGlobal, scope, out);
				for (const std::string& name : static_cast<const AstNodeLocal*>(node)->names()) {
					if (isHiddenName(name) || name == "_") {
						continue;
					}
					if (isGlobal(name)) {
						out.uses.insert(name);
					} else {
						scope.insert(name);
						out.locals.insert(name);
					}
				}
				return;
			case IAstNode::Type::IDENTIFIER: {
				const auto* ident = static_cast<const AstNodeIdentifier*>(node);
				if (!isHiddenName(ident->name()) && (ident->isMethodCall() || !scope.count(ident->name()))) {
					out.uses.insert(ident->name());
				}
				return;
			}
			case IAstNode::Type::INSTRUCTION: {
				const auto* inst = static_cast<const AstNodeInstruction*>(node);
				if (!inst->neverLocal() && (inst->isMethodCall() || !scope.count(inst->name()))) {
					out.instructions.insert(inst->name());
				}
				return;
			}
			default:
				break;
			}
			Names inner = scope;
			if (node->type() == IAstNode::Type::FOR_STATEMENT) {
				const std::string& iterator = static_cast<const AstNodeForStatement*>(node)->iteratorName();
				if (!isHiddenName(iterator) && iterator != "_") {
					inner.insert(iterator);
					out.locals.insert(iterator);
				}
			}
			for (size_t i = 0; i < node->childCount(); i++) {
				collectNames(node->child(i), isGlobal, inner, out);
			}
		}

		// The hidden locals a copy binds and no word spliced into it has ended
		void collectOpenLocals(const IAstNode* node, std::vector<std::string>& bound, Names& ended) {
			if (node->type() == IAstNode::Type::LOCAL) {
				const auto* local = static_cast<const AstNodeLocal*>(node);
				for (const std::string& name : local->names()) {
					if (local->isWordEnd()) {
						ended.insert(name);
					} else if (isHiddenName(name) && std::find(bound.begin(), bound.end(), name) == bound.end()) {
						bound.push_back(name);
					}
				}
			}
			for (size_t i = 0; i < node->childCount(); i++) {
				collectOpenLocals(node->child(i), bound, ended);
			}
		}

		// Native code gives each local, and each place where branches meet, one machine type. On
		// the stack a value carries its own, and the validator lets a value of an open type (a
		// type parameter's, an `any`) meet one of another there: `0 -> r  x -> r` is fine for an
		// `x:T`. So this follows the open types through the copy of a word that has some, and lets
		// the caller have a native version only when none meets another. It knows what a word over
		// numbers is made of -- shuffles, locals, arithmetic, comparisons, `if` -- and says None to
		// the rest, which costs only the caller's native version: on the stack a copy does what
		// the call did.
		class OpenTypes {
		public:
			using NativeCaller = AstNodeLocal::NativeCaller;

			static bool any(const AstNodeFunctionDeclaration* word) {
				for (const auto* params : {&word->inputParameters(), &word->outputParameters()}) {
					for (const auto& param : *params) {
						if (static_cast<const AstNodeParameter*>(param.get())->typeString() == "any") {
							return true;
						}
					}
				}
				return false;
			}

			static NativeCaller check(const AstNodeFunctionDeclaration* word, const IAstNode* copy) {
				if (!word->stackVariables().empty()) {
					return NativeCaller::None;
				}
				OpenTypes types;
				Stack stack;
				for (const auto& param : word->inputParameters()) {
					std::string type = static_cast<const AstNodeParameter*>(param.get())->typeString();
					const auto& open = word->typeParams();
					if (type == "any") {
						type += std::to_string(stack.size()); // two `any`s need not be the same type
					} else if (type != "i64" && type != "f64" &&
							   std::find(open.begin(), open.end(), type) == open.end()) {
						return NativeCaller::None;
					}
					stack.push_back(type);
				}
				if (!types.run(copy, stack)) {
					return NativeCaller::None;
				}
				return types.mCompares ? NativeCaller::Numbers : NativeCaller::Any;
			}

		private:
			using Stack = std::vector<std::string>;

			std::map<std::string, std::string> mLocals;
			bool mCompares = false; // values of an open type

			static bool isNumber(const std::string& type) {
				return type == "i64" || type == "f64";
			}

			bool run(const IAstNode* block, Stack& stack) {
				for (size_t i = 0; i < block->childCount(); i++) {
					if (!step(block->child(i), stack)) {
						return false;
					}
				}
				return true;
			}

			bool step(const IAstNode* node, Stack& stack) {
				switch (node->type()) {
				case IAstNode::Type::BLOCK:
					return run(node, stack);
				case IAstNode::Type::LITERAL: {
					const auto type = static_cast<const AstNodeLiteral*>(node)->literalType();
					if (type != AstNodeLiteral::LiteralType::INTEGER && type != AstNodeLiteral::LiteralType::FLOAT) {
						return false;
					}
					stack.push_back(type == AstNodeLiteral::LiteralType::INTEGER ? "i64" : "f64");
					return true;
				}
				case IAstNode::Type::IDENTIFIER: {
					auto it = mLocals.find(static_cast<const AstNodeIdentifier*>(node)->name());
					if (it == mLocals.end()) {
						return false;
					}
					stack.push_back(it->second);
					return true;
				}
				case IAstNode::Type::LOCAL: {
					const auto* local = static_cast<const AstNodeLocal*>(node);
					if (local->isWordEnd()) {
						mCompares = mCompares || local->nativeCaller() == NativeCaller::Numbers;
						return local->nativeCaller() != NativeCaller::None;
					}
					for (const std::string& name : local->names()) {
						if (stack.empty() || (!isHiddenName(name) && name != "_")) {
							return false;
						}
						if (name != "_" && mLocals.emplace(name, stack.back()).first->second != stack.back()) {
							return false;
						}
						stack.pop_back();
					}
					return true;
				}
				case IAstNode::Type::IF_STATEMENT: {
					const auto* branch = static_cast<const AstNodeIfStatement*>(node);
					if (stack.empty() || stack.back() != "i64") {
						return false;
					}
					stack.pop_back();
					Stack otherwise = stack;
					return (!branch->thenBody() || run(branch->thenBody(), stack)) &&
						   (!branch->elseBody() || run(branch->elseBody(), otherwise)) && stack == otherwise;
				}
				case IAstNode::Type::INSTRUCTION:
					return instruction(static_cast<const AstNodeInstruction*>(node), stack);
				default:
					return false;
				}
			}

			bool instruction(const AstNodeInstruction* inst, Stack& stack) {
				const std::string& name = inst->name();
				const size_t size = stack.size();
				if (inst->isMethodCall()) {
					return false;
				}

				// A shuffle, as the depths from the top of what it leaves in place of what it takes
				struct Shuffle {
					size_t takes;
					std::vector<size_t> leaves;
				};

				static const std::map<std::string, Shuffle> SHUFFLES = {{"drop", {1, {}}}, {"dup", {1, {0, 0}}},
						{"swap", {2, {0, 1}}}, {"over", {2, {1, 0, 1}}}, {"nip", {2, {0}}}, {"dup2", {2, {1, 0, 1, 0}}},
						{"rot", {3, {1, 0, 2}}}, {"pick", {3, {2, 1, 0, 2}}}};
				if (auto it = SHUFFLES.find(name); it != SHUFFLES.end()) {
					if (size < it->second.takes) {
						return false;
					}
					Stack left;
					for (size_t depth : it->second.leaves) {
						left.push_back(stack[size - 1 - depth]);
					}
					stack.resize(size - it->second.takes);
					stack.insert(stack.end(), left.begin(), left.end());
					return true;
				}
				if (size < 2 || stack[size - 1] != stack[size - 2]) {
					return false;
				}
				const std::string type = stack.back();
				static const Names COMPARISONS = {"<", "<=", "==", "!=", ">", ">="};
				if (COMPARISONS.count(name)) {
					mCompares = mCompares || !isNumber(type);
					stack.resize(size - 2);
					stack.push_back("i64");
					return true;
				}
				const bool takesAny = name == "+" || name == "-" || name == "*";
				const bool takesFlags = name == "and" || name == "or";
				if ((takesAny && isNumber(type)) || (takesFlags && type == "i64")) {
					stack.pop_back();
					return true;
				}
				return false;
			}
		};

		// A copy of a splicable body. The leaves are copied whole, with what the validator left
		// on them. The word's own locals become hidden names, which no source can spell, so none is
		// the caller's; and hidden names, those lowering made among them, get a suffix of the copy's
		// own, so two copies in one function do not share a local.
		class Copier {
		public:
			Copier(size_t id, const Names& locals) : mSuffix("_inl" + std::to_string(id)), mLocals(locals) {
			}

			IAstNode* copy(const IAstNode* node) {
				IAstNode* out = make(node);
				out->setPosition(node->line(), node->column());
				return out;
			}

		private:
			std::string mSuffix;
			const Names& mLocals;

			bool isLocal(const std::string& name) const {
				return isHiddenName(name) || mLocals.count(name) > 0;
			}

			// `$.` starts no name lowering makes
			std::string rename(const std::string& name) const {
				if (isHiddenName(name)) {
					return name + mSuffix;
				}
				return mLocals.count(name) ? "$." + name + mSuffix : name;
			}

			IAstNode* owned(IAstNode* child, IAstNode* parent) {
				if (child) {
					child->setParent(parent);
				}
				return child;
			}

			IAstNode* make(const IAstNode* node) {
				switch (node->type()) {
				case IAstNode::Type::BLOCK: {
					auto* out = new AstNodeBlock();
					for (size_t i = 0; i < node->childCount(); i++) {
						out->addChild(owned(copy(node->child(i)), out));
					}
					return out;
				}
				case IAstNode::Type::IF_STATEMENT: {
					const auto* src = static_cast<const AstNodeIfStatement*>(node);
					auto* out = new AstNodeIfStatement();
					if (src->thenBody()) {
						out->setThenBody(owned(copy(src->thenBody()), out));
					}
					if (src->elseBody()) {
						out->setElseBody(owned(copy(src->elseBody()), out));
					}
					return out;
				}
				case IAstNode::Type::LOOP_STATEMENT: {
					const auto* src = static_cast<const AstNodeLoopStatement*>(node);
					auto* out = new AstNodeLoopStatement();
					if (src->body()) {
						out->setBody(owned(copy(src->body()), out));
					}
					return out;
				}
				case IAstNode::Type::FOR_STATEMENT: {
					const auto* src = static_cast<const AstNodeForStatement*>(node);
					auto* out = new AstNodeForStatement();
					out->setIteratorName(rename(src->iteratorName()));
					if (src->body()) {
						out->setBody(owned(copy(src->body()), out));
					}
					return out;
				}
				case IAstNode::Type::SWITCH_STATEMENT: {
					const auto* src = static_cast<const AstNodeSwitchStatement*>(node);
					auto* out = new AstNodeSwitchStatement();
					for (const AstNodeCase* c : src->cases()) {
						out->addCase(static_cast<AstNodeCase*>(owned(copy(c), out)));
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
						out->setBody(owned(copy(src->body()), out));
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
					return new AstNodeLocal(names);
				}
				case IAstNode::Type::IDENTIFIER: {
					const auto* src = static_cast<const AstNodeIdentifier*>(node);
					// A local carries nothing from the validator
					if (isLocal(src->name())) {
						return new AstNodeIdentifier(rename(src->name()));
					}
					return new AstNodeIdentifier(*src);
				}
				case IAstNode::Type::LITERAL:
					return new AstNodeLiteral(*static_cast<const AstNodeLiteral*>(node));
				case IAstNode::Type::INSTRUCTION: {
					// A local that shares a builtin's name is read by what the parser takes for the
					// builtin. Any other is the builtin, whatever the caller declares.
					const auto* src = static_cast<const AstNodeInstruction*>(node);
					if (!src->neverLocal() && isLocal(src->name())) {
						return new AstNodeIdentifier(rename(src->name()));
					}
					auto* out = new AstNodeInstruction(*src);
					out->setNeverLocal(true);
					return out;
				}
				case IAstNode::Type::SCOPED_IDENTIFIER:
					return new AstNodeScopedIdentifier(*static_cast<const AstNodeScopedIdentifier*>(node));
				case IAstNode::Type::FIELD_ACCESS:
					return new AstNodeFieldAccess(*static_cast<const AstNodeFieldAccess*>(node));
				case IAstNode::Type::FIELD_SET:
					return new AstNodeFieldSet(*static_cast<const AstNodeFieldSet*>(node));
				case IAstNode::Type::FUNCTION_POINTER_REFERENCE:
					return new AstNodeFunctionPointerReference(
							*static_cast<const AstNodeFunctionPointerReference*>(node));
				case IAstNode::Type::CONDITIONAL_BREAK:
					return new AstNodeConditionalBreak(*static_cast<const AstNodeConditionalBreak*>(node));
				case IAstNode::Type::BREAK_STATEMENT:
					return new AstNodeBreak();
				case IAstNode::Type::CONTINUE_STATEMENT:
					return new AstNodeContinue();
				default:
					// splicable() let nothing else through
					return new AstNodeBlock();
				}
			}
		};

		// Whether a call converts any of its arguments: the validator lists every parameter,
		// most with nothing to do
		bool castsArguments(const std::vector<CastDirection>& casts) {
			for (CastDirection cast : casts) {
				if (cast != CastDirection::NONE) {
					return true;
				}
			}
			return false;
		}

		class Inliner {
		public:
			// The words of every file: by bare name the program's and its merged files', which
			// share its names; by `module::name` a module's, whose bodies name their module's
			// declarations qualified by now (resolveNames) and so mean the same anywhere
			Inliner(IAstNode* root, const std::vector<InlineModule>& modules) {
				addGlobals(root);
				for (const InlineModule& m : modules) {
					if (m.root && m.merged) {
						addGlobals(m.root);
					}
				}
				addWords(root, "");
				for (const InlineModule& m : modules) {
					if (m.root) {
						addWords(m.root, prefixOf(m));
					}
				}
			}

			static std::string prefixOf(const InlineModule& m) {
				return m.merged ? "" : m.name + "::";
			}

			void run(IAstNode* root, const std::string& prefix) {
				for (size_t i = 0; i < root->childCount(); i++) {
					IAstNode* child = root->child(i);
					if (!child || (child->type() != IAstNode::Type::FUNCTION_DECLARATION &&
										  child->type() != IAstNode::Type::TEST_DECLARATION)) {
						continue;
					}
					Names declared;
					collectDeclaredNames(
							child, declared, [&](const std::string& name) { return !isGlobal(name, prefix); });
					std::vector<std::string> active;
					if (child->type() == IAstNode::Type::FUNCTION_DECLARATION) {
						active.push_back(prefix + static_cast<AstNodeFunctionDeclaration*>(child)->name());
					}
					walk(child, declared, active);
					// What was spliced into a word is part of it for the callers still to come, and
					// what that names must mean the same in them too
					if (child->type() == IAstNode::Type::FUNCTION_DECLARATION) {
						auto it = mWords.find(active.front());
						if (it != mWords.end() && it->second.decl == child) {
							it->second.names = namesIn(it->second.decl, prefix);
						}
					}
				}
			}

		private:
			struct Word {
				AstNodeFunctionDeclaration* decl;
				BodyNames names;

				bool onTrial() const {
					return !decl->isInline();
				}
			};

			static std::atomic<size_t> sNextCopy;
			std::unordered_map<std::string, Word> mWords;
			Names mGlobals; // the program's and its merged files'

			void addGlobals(IAstNode* root) {
				for (size_t i = 0; i < root->childCount(); i++) {
					IAstNode* child = root->child(i);
					if (child && child->type() == IAstNode::Type::GLOBAL_VAR_DECLARATION) {
						mGlobals.insert(static_cast<AstNodeGlobalVar*>(child)->name());
					}
				}
			}

			// Whether `-> name` in the file whose words start with `prefix` stores to a global: a
			// module's own is named qualified by now, so a bare name there is a local
			bool isGlobal(const std::string& name, const std::string& prefix) const {
				return name.find("::") != std::string::npos || (prefix.empty() && mGlobals.count(name) > 0);
			}

			BodyNames namesIn(const AstNodeFunctionDeclaration* decl, const std::string& prefix) const {
				BodyNames names;
				Names scope;
				collectNames(
						decl->body(), [&](const std::string& name) { return isGlobal(name, prefix); }, scope, names);
				return names;
			}

			void addWords(IAstNode* root, const std::string& prefix) {
				for (size_t i = 0; i < root->childCount(); i++) {
					IAstNode* child = root->child(i);
					if (!child || child->type() != IAstNode::Type::FUNCTION_DECLARATION) {
						continue;
					}
					auto* word = static_cast<AstNodeFunctionDeclaration*>(child);
					if ((!word->isInline() && word->typeParams().empty()) || !word->isStack() || word->throws() ||
							word->hasReceiver() || !word->body() || !splicable(word->body(), 0)) {
						continue;
					}
					// A name that is the word's local in one place and something else in another,
					// as `len -> len`, is left to the call
					BodyNames names = namesIn(word, prefix);
					const bool twoMeanings =
							std::any_of(names.locals.begin(), names.locals.end(), [&](const std::string& name) {
								return names.uses.count(name) || names.instructions.count(name);
							});
					if (!twoMeanings) {
						mWords[prefix + word->name()] = {word, std::move(names)};
					}
				}
			}

			// Closes a copy of a word, everything in it spliced: its locals end here, and what its
			// open types allow the caller is recorded. False when a word on trial is not worth a
			// copy: it is too large, or would cost the caller its native version all the same.
			bool endCopy(const Word& word, AstNodeBlock* copy) {
				std::vector<std::string> bound;
				Names ended;
				collectOpenLocals(copy, bound, ended);
				bound.erase(std::remove_if(bound.begin(), bound.end(),
									[&](const std::string& name) { return ended.count(name) > 0; }),
						bound.end());
				auto nativeCaller = AstNodeLocal::NativeCaller::Any;
				const AstNodeFunctionDeclaration* decl = word.decl;
				if (!decl->typeParams().empty() || !decl->stackVariables().empty() ||
						(!word.names.locals.empty() && OpenTypes::any(decl))) {
					nativeCaller = OpenTypes::check(decl, copy);
				}
				if (word.onTrial()) {
					if (nativeCaller == AstNodeLocal::NativeCaller::None || countNodes(copy) > MAX_TRIAL_SIZE) {
						return false;
					}
				} else if (bound.empty() && nativeCaller == AstNodeLocal::NativeCaller::Any) {
					return true;
				}
				AstNodeLocal* end = AstNodeLocal::wordEnd(bound, nativeCaller);
				end->setPosition(decl->line(), decl->column());
				copy->addChild(end);
				return true;
			}

			// The word a node calls, when it is one to splice here, and the name it is called by
			const Word* spliceable(const IAstNode* node, const Names& declared, const std::vector<std::string>& active,
					std::string& key) {
				if (node->type() == IAstNode::Type::IDENTIFIER) {
					const auto* ident = static_cast<const AstNodeIdentifier*>(node);
					// A local of the name is what the name means here; a call that needs its
					// arguments cast is left as a call, which casts them
					if (declared.count(ident->name()) || ident->isMethodCall() ||
							castsArguments(ident->parameterCasts())) {
						return nullptr;
					}
					key = ident->name();
				} else if (node->type() == IAstNode::Type::SCOPED_IDENTIFIER) {
					const auto* scoped = static_cast<const AstNodeScopedIdentifier*>(node);
					if (scoped->isMethodCall() || castsArguments(scoped->parameterCasts())) {
						return nullptr;
					}
					key = scoped->scope() + "::" + scoped->name();
				} else {
					return nullptr;
				}
				auto it = mWords.find(key);
				if (it == mWords.end()) {
					return nullptr;
				}
				for (const std::string& name : active) {
					if (name == key) {
						return nullptr;
					}
				}
				for (const std::string& name : it->second.names.uses) {
					if (declared.count(name)) {
						return nullptr;
					}
				}
				return &it->second;
			}

			void walk(IAstNode* node, const Names& declared, std::vector<std::string>& active) {
				if (!node || node->type() == IAstNode::Type::ANONYMOUS_FUNCTION) {
					return; // a function value is a function of its own
				}
				if (node->type() == IAstNode::Type::BLOCK) {
					expand(static_cast<AstNodeBlock*>(node), declared, active);
					return;
				}
				for (size_t i = 0; i < node->childCount(); i++) {
					walk(node->child(i), declared, active);
				}
			}

			void expand(AstNodeBlock* block, const Names& declared, std::vector<std::string>& active) {
				for (size_t i = 0; i < block->childCount(); i++) {
					IAstNode* site = block->child(i);
					std::string key;
					const Word* word = spliceable(site, declared, active, key);
					if (!word) {
						walk(site, declared, active);
						continue;
					}
					// The copy is expanded with the word active, so a word that calls itself
					// keeps the call
					Copier copier(sNextCopy++, word->names.locals);
					auto* copy = static_cast<AstNodeBlock*>(copier.copy(word->decl->body()));
					active.push_back(key);
					expand(copy, declared, active);
					active.pop_back();
					if (!endCopy(*word, copy)) {
						// Nor will it be anywhere else. Forgetting it also keeps words that call
						// each other twice from being expanded over and over.
						delete copy;
						mWords.erase(key);
						continue;
					}
					std::vector<IAstNode*> nodes = copy->releaseChildren();
					delete copy;
					if (word->onTrial()) {
						// The copier takes the call with what the validator left on it
						static_cast<AstNodeLocal*>(nodes.back())
								->setReplacedCall(
										std::unique_ptr<IAstNode>(Copier(0, {}).copy(site)), nodes.size() - 1);
					}
					for (IAstNode* n : nodes) {
						n->setParent(block);
					}
					block->replaceChildWithMany(i, nodes);
					if (nodes.empty()) {
						i--;
					} else {
						i += nodes.size() - 1;
					}
				}
			}
		};

		std::atomic<size_t> Inliner::sNextCopy{0};
	}

	void inlineWords(IAstNode* root, const std::vector<InlineModule>& modules) {
		if (!root) {
			return;
		}
		Inliner inliner(root, modules);
		inliner.run(root, "");
		for (const InlineModule& m : modules) {
			if (m.root) {
				inliner.run(m.root, Inliner::prefixOf(m));
			}
		}
	}

	void restoreCalls(IAstNode* body) {
		if (!body) {
			return;
		}
		if (body->type() == IAstNode::Type::BLOCK) {
			// From the last, so a splice inside another goes with the one around it
			auto* block = static_cast<AstNodeBlock*>(body);
			for (size_t i = block->childCount(); i-- > 0;) {
				IAstNode* child = block->child(i);
				if (!child || child->type() != IAstNode::Type::LOCAL ||
						!static_cast<AstNodeLocal*>(child)->replacedCall()) {
					continue;
				}
				auto* end = static_cast<AstNodeLocal*>(child);
				const size_t copySize = end->copySize();
				std::unique_ptr<IAstNode> call = end->releaseReplacedCall();
				call->setParent(block);
				for (size_t n = 0; n < copySize; n++) {
					delete block->releaseChild(--i);
				}
				std::vector<IAstNode*> nodes = {call.release()};
				block->replaceChildWithMany(i, nodes);
			}
		}
		for (size_t i = 0; i < body->childCount(); i++) {
			restoreCalls(body->child(i));
		}
	}
}
