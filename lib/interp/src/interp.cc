// interp - Interpreted execution of Quadrate source.
//
// Dispatch table from instruction name to runtime function, plus an AST walk.
// Interpreted and compiled code share the same runtime.

#include <quadrate/interp/interp.h>

#include <quadrate/qc/ast.h>
#include <quadrate/qc/ast_node_array_literal.h>
#include <quadrate/qc/ast_node_case.h>
#include <quadrate/qc/ast_node_conditional_break.h>
#include <quadrate/qc/ast_node_constant.h>
#include <quadrate/qc/ast_node_enum.h>
#include <quadrate/qc/ast_node_for.h>
#include <quadrate/qc/ast_node_function.h>
#include <quadrate/qc/ast_node_identifier.h>
#include <quadrate/qc/ast_node_if.h>
#include <quadrate/qc/ast_node_instruction.h>
#include <quadrate/qc/ast_node_literal.h>
#include <quadrate/qc/ast_node_local.h>
#include <quadrate/qc/ast_node_loop.h>
#include <quadrate/qc/ast_node_parameter.h>
#include <quadrate/qc/ast_node_scoped.h>
#include <quadrate/qc/ast_node_switch.h>
#include <quadrate/qc/instructions.h>
#include <quadrate/qc/lower_combinators.h>
#include <quadrate/qc/numeric_literal.h>
#include <quadrate/qc/string_literal.h>
#include <quadrate/qc/type_names.h>
#include <quadrate/rt/array.h>
#include <quadrate/rt/qd_string.h>
#include <quadrate/rt/stack.h>

#include <cctype>
#include <cinttypes>
#include <csetjmp>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {

	using OpFn = int (*)(qd_context*);

	// Runtime function plus the depth it needs: the runtime exits on underflow.
	struct BuiltinOp {
		OpFn fn;
		size_t arity;
	};

	const std::unordered_map<std::string, BuiltinOp>& opTable() {
		static const std::unordered_map<std::string, BuiltinOp> table = {
				// Arithmetic
				{"+", {qd_add, 2}},
				{"-", {qd_sub, 2}},
				{"*", {qd_mul, 2}},
				{"/", {qd_div, 2}},
				{"%", {qd_mod, 2}},
				{"neg", {qd_neg, 1}},
				{"++", {qd_inc, 1}},
				{"--", {qd_dec, 1}},

				// Comparison
				{"==", {qd_eq, 2}},
				{"!=", {qd_neq, 2}},
				{"<", {qd_lt, 2}},
				{">", {qd_gt, 2}},
				{"<=", {qd_lte, 2}},
				{">=", {qd_gte, 2}},
				{"within", {qd_within, 3}},

				// Logical
				{"and", {qd_land, 2}},
				{"or", {qd_lor, 2}},
				{"not", {qd_lnot, 1}},
				{"ok", {qd_status_ok, 1}},
				{"fail", {qd_status_fail, 1}},

				// Bitwise. This tier has no module system, so the qualified spellings are
				// registered as plain names: bits::and is how the rest of the language
				// reaches these, and a device with no package resolution still needs them.
				{"bits::and", {qd_and, 2}},
				{"bits::or", {qd_or, 2}},
				{"bits::xor", {qd_xor, 2}},
				{"bits::not", {qd_not, 1}},
				{"__and", {qd_and, 2}},
				{"__or", {qd_or, 2}},
				{"__xor", {qd_xor, 2}},
				{"__not", {qd_not, 1}},
				{"bits::shl", {qd_shl, 2}},
				{"bits::shr", {qd_shr, 2}},
				{"__shl", {qd_shl, 2}},
				{"__shr", {qd_shr, 2}},

				// Stack
				{"dup", {qd_dup, 1}},
				{"dup2", {qd_dup2, 2}},
				{"drop", {qd_drop, 1}},
				{"swap", {qd_swap, 2}},
				{"over", {qd_over, 2}},
				{"nip", {qd_nip, 2}},
				{"rot", {qd_rot, 3}},
				{"pick", {qd_pick, 3}},
				{"free", {qd_free, 1}},

				// Arrays
				{"len", {qd_len, 1}},
				{"nth", {qd_nth, 2}},
				{"clone", {qd_clone_array, 1}},
				{"append", {qd_append, 2}},
				{"set", {qd_set, 3}},

				// I/O
				{"print", {qd_print, 1}},
				{"dump", {qd_dump, 1}},
				{"nl", {qd_nl, 0}},

				// Errors
				{"err", {qd_err, 0}},
				{"panic", {qd_panic, 2}},
		};
		return table;
	}

} // namespace

enum class Flow {
	Normal,
	Break,
	Continue,
	Return,
	Fail ///< `panic`, or `?` on a call that failed: leaves the function as a failure
};

// What a call says about its failure: nothing, which leaves a status, `!` or `?`
enum class OnError {
	Status,
	Abort,
	Propagate
};

// A value bound to a name by '-> x', by a named parameter, or by a 'for'
// iterator.
//
// Strings are copied rather than reference-counted. A frame has to survive the
// longjmp a fatal runtime error performs, and a copy needs nothing released on
// that path; the stack's own reference is dropped when the value is popped.
struct Local {
	qd_stack_type type = QD_STACK_TYPE_INT;
	int64_t i = 0;
	double f = 0.0;
	void* p = nullptr;
	uint8_t kind = 0; // the pointer's kind, as its stack slot carried it
	qd_d128_t d{};
	std::string s;
};

// Names visible to one function body. Locals are function-scoped, as they are
// in the compiled tier -- a block does not open a scope of its own.
using Frame = std::unordered_map<std::string, Local>;

// Nodes one eval may walk. Nothing can interrupt a running evaluation, so an
// unbounded loop would otherwise need a power cycle. About a second on an A53.
#define QD_INTERP_DEFAULT_STEP_LIMIT 2000000u

// Each level costs a C stack frame in the walk, about 1.5 KB of it, so an
// embedder with a small stack lowers this.
#ifndef QD_INTERP_MAX_CALL_DEPTH
#define QD_INTERP_MAX_CALL_DEPTH 256
#endif

// Holding the Ast here releases it when the declaration is replaced or removed.
struct Declared {
	const Qd::IAstNode* node;
	std::shared_ptr<Qd::Ast> ast;
};

struct qd_interp {
	qd_context* ctx = nullptr; ///< Execution context holding the stack
	bool owns_ctx = false;	   ///< Whether destroy() should free the context
	std::string error;		   ///< Message from the most recent failure
	Flow flow = Flow::Normal;  ///< Set by break/continue/return, cleared by what encloses it
	uint64_t steps = 0;		   ///< Nodes walked in this call
	uint64_t step_limit = QD_INTERP_DEFAULT_STEP_LIMIT;
	bool floats_are_d128 = false; ///< qd_interp_set_default_float()

	std::unordered_map<std::string, Declared> functions;			 ///< `fn` declarations
	std::unordered_map<std::string, std::string> constants;			 ///< `const` values and enum variants, as written
	std::unordered_map<std::string, std::vector<std::string>> enums; ///< enum name -> its keys in `constants`

	/// One frame per active call. frames.front() belongs to the top level and
	/// persists across evaluations, as the stack does.
	std::vector<Frame> frames;

	size_t call_depth = 0;
	bool in_fallible = false;  ///< Whether the function being run is marked `!`
	size_t eval_depth = 0;	   ///< qd_interp_eval() calls in progress; more than one when a native evaluates
	std::string last_declared; ///< Name the most recent eval declared, if any
};

namespace {

	bool evalNode(qd_interp* interp, const Qd::IAstNode* node);
	bool evalNative(qd_interp* interp, const std::string& name, OnError onError);

	template <typename Call>
	OnError onErrorOf(const Call* call) {
		if (call->abortOnError()) {
			return OnError::Abort;
		}
		return call->propagateOnError() ? OnError::Propagate : OnError::Status;
	}

	// `!` and `?` say what to do about a failure, so on anything that cannot fail they are a mistake
	bool refuseOnError(qd_interp* interp, const std::string& name, OnError onError) {
		if (onError == OnError::Status) {
			return false;
		}
		interp->error = std::string("cannot use '") + (onError == OnError::Abort ? "!" : "?") + "' on '" + name +
						"', which is not a fallible function";
		return true;
	}

	// The function a bare fallible call names, or null. Its status is 0 on success, so an `if`
	// straight after it would take its first arm when the call failed, and a `while` go on for as
	// long as it does; the compiler refuses that.
	const std::string* bareFallibleCall(const qd_interp* interp, const Qd::IAstNode* node) {
		if (node->type() != Qd::IAstNode::Type::IDENTIFIER) {
			return nullptr;
		}
		const auto* call = static_cast<const Qd::AstNodeIdentifier*>(node);
		const std::string& name = call->name();
		if (onErrorOf(call) != OnError::Status || interp->frames.back().count(name) != 0 ||
				interp->constants.count(name) != 0) {
			return nullptr;
		}
		const auto declared = interp->functions.find(name);
		if (declared == interp->functions.end() ||
				!static_cast<const Qd::AstNodeFunctionDeclaration*>(declared->second.node)->throws()) {
			return nullptr;
		}
		return &name;
	}

	bool evalChildren(qd_interp* interp, const Qd::IAstNode* node) {
		const size_t count = node->childCount();
		for (size_t i = 0; i < count; i++) {
			const Qd::IAstNode::Type type = node->child(i)->type();
			const bool isIf = type == Qd::IAstNode::Type::IF_STATEMENT;
			if (i > 0 && (isIf || type == Qd::IAstNode::Type::CONDITIONAL_BREAK)) {
				if (const std::string* name = bareFallibleCall(interp, node->child(i - 1))) {
					interp->error =
							"'" + *name + "' leaves a status that is 0 on success; test it with 'ok' or 'fail' " +
							"before '" +
							(isIf ? "if" : static_cast<const Qd::AstNodeConditionalBreak*>(node->child(i))->keyword()) +
							"'";
					return false;
				}
			}
			if (!evalNode(interp, node->child(i))) {
				return false;
			}
			// A break or continue abandons the rest of the block
			if (interp->flow != Flow::Normal) {
				break;
			}
		}
		return true;
	}

	// `1 if { ... }` takes its condition from the stack. Zero is false.
	bool evalIf(qd_interp* interp, const Qd::IAstNode* node) {
		int64_t condition = 0;
		if (qd_stack_size(interp->ctx->st) == 0) {
			interp->error = "'if' needs a condition on the stack";
			return false;
		}
		if (qd_pop_i(interp->ctx, &condition) != 0) {
			interp->error = "'if' condition must be an integer";
			return false;
		}

		if (condition != 0) {
			return evalNode(interp, node->child(0));
		}
		if (node->childCount() > 1) {
			return evalNode(interp, node->child(1));
		}
		return true;
	}

	// `while` / `until` take a flag and leave the innermost loop on it, as `break` would:
	// `while` when the flag is zero, `until` when it is not.
	bool evalConditionalBreak(qd_interp* interp, const Qd::AstNodeConditionalBreak* node) {
		int64_t flag = 0;
		if (qd_stack_size(interp->ctx->st) == 0) {
			interp->error = std::string("'") + node->keyword() + "' needs a flag on the stack";
			return false;
		}
		if (qd_pop_i(interp->ctx, &flag) != 0) {
			interp->error = std::string("'") + node->keyword() + "' flag must be an integer";
			return false;
		}
		if ((flag != 0) == node->breakWhen()) {
			interp->flow = Flow::Break;
		}
		return true;
	}

	// One iteration of a loop body. Returns false to stop the walk entirely;
	// sets `stop` when the loop itself is over but the walk continues.
	bool runLoopBody(qd_interp* interp, const Qd::IAstNode* body, bool& stop) {
		stop = false;
		if (!evalNode(interp, body)) {
			return false;
		}

		if (interp->flow == Flow::Break) {
			interp->flow = Flow::Normal;
			stop = true;
			return true;
		}
		if (interp->flow == Flow::Continue) {
			interp->flow = Flow::Normal;
			return true;
		}
		// A return or a failure leaves the loop and the function with it, so the flow stands
		stop = (interp->flow != Flow::Normal);
		return true;
	}

	bool evalLoop(qd_interp* interp, const Qd::IAstNode* node) {
		const Qd::IAstNode* body = node->child(0);

		for (;;) {
			bool stop = false;
			if (!runLoopBody(interp, body, stop)) {
				return false;
			}
			if (stop) {
				break;
			}

			// An empty body walks no node, so the step budget alone would never stop it.
			if (++interp->steps > interp->step_limit) {
				interp->error = "execution limit reached; is this loop missing a break?";
				return false;
			}
		}
		return true;
	}

	// This tier does not run the validator, so a literal that will not read is refused here
	bool readInteger(qd_interp* interp, const std::string& text, int64_t& out) {
		if (Qd::parseIntegerLiteral(text, out)) {
			return true;
		}
		interp->error = "integer literal '" + text + "' is out of range for i64";
		return false;
	}

	// A d128 literal or constant, `d` and all. The runtime does the reading, as it does for
	// compiled code, so both tiers round the same digits the same way.
	bool pushD128Text(qd_interp* interp, const std::string& text) {
		qd_d128_t value;
		if (!qd_d128_parse(Qd::d128LiteralDigits(text).c_str(), &value)) {
			interp->error = "cannot read the d128 literal '" + text + "'";
			return false;
		}
		return qd_push_d(interp->ctx, value) == 0;
	}

	bool pushLiteral(qd_interp* interp, const Qd::AstNodeLiteral* literal) {
		const std::string& text = literal->value();

		switch (literal->literalType()) {
		case Qd::AstNodeLiteral::LiteralType::INTEGER: {
			int64_t value = 0;
			return readInteger(interp, text, value) && qd_push_i(interp->ctx, value) == 0;
		}
		case Qd::AstNodeLiteral::LiteralType::FLOAT:
			return qd_push_f(interp->ctx, std::strtod(text.c_str(), nullptr)) == 0;
		case Qd::AstNodeLiteral::LiteralType::D128:
			return pushD128Text(interp, text);
		case Qd::AstNodeLiteral::LiteralType::STRING:
			return qd_push_s(interp->ctx, Qd::decodeStringLiteral(text).c_str()) == 0;
		case Qd::AstNodeLiteral::LiteralType::BOOL:
			// 'true' and 'Ok' are 1, 'false' and 'Err' are 0
			return qd_push_i(interp->ctx, Qd::predefinedConstantValue(text)) == 0;
		case Qd::AstNodeLiteral::LiteralType::NULL_PTR:
			return qd_push_p(interp->ctx, nullptr) == 0;
		}

		interp->error = "unknown literal kind";
		return false;
	}

	void recordConstant(qd_interp* interp, const Qd::AstNodeConstant* constant) {
		interp->constants[constant->name()] = constant->value();
		if (interp->last_declared.empty()) {
			interp->last_declared = constant->name();
		}
	}

	// Variants are reachable as 'Enum::Variant', the spelling the compiled tier
	// resolves through the same constant table.
	void recordEnum(qd_interp* interp, const Qd::AstNodeEnumDeclaration* declaration) {
		std::vector<std::string>& keys = interp->enums[declaration->name()];
		for (const std::string& key : keys) {
			interp->constants.erase(key);
		}
		keys.clear();

		for (const auto& variant : declaration->variants()) {
			const std::string key = declaration->name() + "::" + variant.name;
			interp->constants[key] = std::to_string(variant.value);
			keys.push_back(key);
		}
		if (interp->last_declared.empty()) {
			interp->last_declared = declaration->name();
		}
	}

	// A const is stored as written, so its spelling decides its type -- the same
	// rule the compiled tier applies in generateIdentifier.
	bool pushConstantValue(qd_interp* interp, const std::string& text) {
		if (text.size() >= 2 && text.front() == '"') {
			return qd_push_s(interp->ctx, Qd::decodeStringLiteral(text).c_str()) == 0;
		}
		if (Qd::isD128LiteralText(text)) {
			return pushD128Text(interp, text);
		}
		if (Qd::isFloatLiteralText(text)) {
			return qd_push_f(interp->ctx, Qd::floatLiteralOr(text, 0.0)) == 0;
		}
		return qd_push_i(interp->ctx, Qd::integerLiteralOr(text, 0)) == 0;
	}

	// A pointer binding as the stack slot it came from, kind and all
	qd_stack_element_t pointerSlot(const Local& value) {
		qd_stack_element_t slot{};
		slot.value.p = value.p;
		slot.type = QD_STACK_TYPE_PTR;
		slot.ptr_kind = value.kind;
		return slot;
	}

	// Every binding a frame holds owns a reference, so dropping one gives it up, as the kind
	// of pointer it is says
	void releaseLocal(Local& value) {
		if (value.type == QD_STACK_TYPE_PTR && value.p != nullptr) {
			const qd_stack_element_t slot = pointerSlot(value);
			qd_release_slot(&slot);
			value.p = nullptr;
		}
	}

	void dropFrame(qd_interp* interp) {
		for (auto& entry : interp->frames.back()) {
			releaseLocal(entry.second);
		}
		interp->frames.pop_back();
	}

	// Bind a popped value to a name, consuming the element. Storing does not
	// retain -- the reference the stack held moves into the binding, as it does
	// in generateLocalOne.
	void bindLocal(qd_interp* interp, const std::string& name, qd_stack_element_t& element) {
		Local& slot = interp->frames.back()[name];
		releaseLocal(slot); // whatever the name held before
		slot.type = element.type;
		slot.i = 0;
		slot.f = 0.0;
		slot.p = nullptr;
		slot.kind = 0;
		slot.s.clear();

		switch (element.type) {
		case QD_STACK_TYPE_INT:
			slot.i = element.value.i;
			break;
		case QD_STACK_TYPE_FLOAT:
			slot.f = element.value.f;
			break;
		case QD_STACK_TYPE_PTR:
			slot.p = element.value.p;
			slot.kind = element.ptr_kind;
			break;
		case QD_STACK_TYPE_D128:
			slot.d = element.value.d;
			break;
		case QD_STACK_TYPE_STR: {
			const char* data = (element.value.s != nullptr) ? qd_string_data(element.value.s) : nullptr;
			if (data != nullptr) {
				slot.s = data;
			}
			break;
		}
		}
		// The binding keeps a copy of a string's text, so the slot's reference goes; a struct or
		// an array moved its reference into the binding and keeps it
		if (element.type == QD_STACK_TYPE_STR) {
			qd_release_slot(&element);
		}
	}

	// Reading a name pushes a copy, leaving the binding in place. A pointer is
	// retained first: 'len' and 'nth' consume the reference the stack carries,
	// so without this an array read twice would be freed under the second read.
	bool pushLocal(qd_interp* interp, const Local& value) {
		switch (value.type) {
		case QD_STACK_TYPE_INT:
			return qd_push_i(interp->ctx, value.i) == 0;
		case QD_STACK_TYPE_FLOAT:
			return qd_push_f(interp->ctx, value.f) == 0;
		case QD_STACK_TYPE_PTR: {
			const qd_stack_element_t slot = pointerSlot(value);
			return qd_push_slot(interp->ctx, &slot) == 0; // takes a reference of its own
		}
		case QD_STACK_TYPE_STR:
			return qd_push_s(interp->ctx, value.s.c_str()) == 0;
		case QD_STACK_TYPE_D128:
			return qd_push_d(interp->ctx, value.d) == 0;
		}
		return false;
	}

	// '-> a b c' pops three values, the top into a. '_' names nothing and drops.
	bool evalLocalBinding(qd_interp* interp, const Qd::AstNodeLocal* local) {
		const std::vector<std::string>& names = local->names();
		const size_t depth = static_cast<size_t>(qd_stack_size(interp->ctx->st));
		if (depth < names.size()) {
			interp->error = "'->' needs " + std::to_string(names.size()) +
							(names.size() == 1 ? " value, " : " values, ") + std::to_string(depth) + " on the stack";
			return false;
		}

		for (const std::string& name : names) {
			qd_stack_element_t element;
			if (qd_stack_pop(interp->ctx->st, &element) != QD_STACK_OK) {
				interp->error = "'-> " + name + "' could not take its value";
				return false;
			}
			if (name == "_") {
				qd_release_slot(&element);
				continue;
			}
			bindLocal(interp, name, element);
		}
		return true;
	}

	// 'start end step for i { ... }'. The bounds come off the stack, step last,
	// and the end is exclusive -- the rule generateFor applies.
	bool evalFor(qd_interp* interp, const Qd::AstNodeForStatement* statement) {
		if (static_cast<size_t>(qd_stack_size(interp->ctx->st)) < 3) {
			interp->error = "'for' needs a start, an end and a step on the stack";
			return false;
		}

		qd_stack_element_t bounds[3]; // step, end, start
		for (qd_stack_element_t& element : bounds) {
			if (qd_stack_pop(interp->ctx->st, &element) != QD_STACK_OK) {
				interp->error = "'for' could not take its bounds";
				return false;
			}
		}

		for (const qd_stack_element_t& element : bounds) {
			if (element.type != QD_STACK_TYPE_INT && element.type != QD_STACK_TYPE_FLOAT) {
				qd_release_slot(&bounds[0]);
				qd_release_slot(&bounds[1]);
				qd_release_slot(&bounds[2]);
				interp->error = "'for' bounds must be numbers";
				return false;
			}
		}

		// One float makes the loop a float one, as it does in the compiled tier
		bool isFloat = false;
		for (const qd_stack_element_t& element : bounds) {
			isFloat = isFloat || element.type == QD_STACK_TYPE_FLOAT;
		}
		auto asFloat = [](const qd_stack_element_t& element) {
			return element.type == QD_STACK_TYPE_FLOAT ? element.value.f : static_cast<double>(element.value.i);
		};
		const double stepFloat = asFloat(bounds[0]);
		const double endFloat = asFloat(bounds[1]);
		double iteratorFloat = asFloat(bounds[2]);
		// Counted as integers, not as doubles, which cannot tell the large ones apart
		const int64_t step = isFloat ? 0 : bounds[0].value.i;
		const int64_t end = isFloat ? 0 : bounds[1].value.i;
		int64_t iterator = isFloat ? 0 : bounds[2].value.i;

		if (isFloat ? stepFloat == 0.0 : step == 0) {
			interp->error = "the step of 'for' is 0, so the loop would never end";
			return false;
		}

		auto inRange = [&]() {
			if (isFloat) {
				return stepFloat < 0.0 ? iteratorFloat > endFloat : iteratorFloat < endFloat;
			}
			return step < 0 ? iterator > end : iterator < end;
		};
		// False when the next value is past what an i64 holds, and so past the end
		auto advance = [&]() {
			if (isFloat) {
				iteratorFloat += stepFloat;
				return true;
			}
			return !__builtin_add_overflow(iterator, step, &iterator);
		};

		const std::string& name = statement->iteratorName();
		const Qd::IAstNode* body = statement->body();

		// An outer binding of the same name is set aside and restored afterwards.
		// Moved rather than copied: whatever reference it owns has to be held in
		// one place only, or restoring it would release what it still points at.
		bool hadShadowed = false;
		Local previous;
		{
			Frame& frame = interp->frames.back();
			const auto shadowed = frame.find(name);
			hadShadowed = shadowed != frame.end();
			if (hadShadowed) {
				previous = std::move(shadowed->second);
				shadowed->second = Local();
			}
		}

		bool ok = true;
		for (bool more = inRange(); more; more = advance() && inRange()) {
			Local& slot = interp->frames.back()[name];
			releaseLocal(slot); // in case the body rebound the name
			slot.type = isFloat ? QD_STACK_TYPE_FLOAT : QD_STACK_TYPE_INT;
			slot.i = iterator;
			slot.f = iteratorFloat;
			slot.s.clear();

			bool stop = false;
			if (body != nullptr) {
				if (!runLoopBody(interp, body, stop)) {
					ok = false;
					break;
				}
			}
			if (stop) {
				break;
			}

			// A body that walks nothing would otherwise never meet the budget
			if (++interp->steps > interp->step_limit) {
				interp->error = "execution limit reached; is this loop missing a break?";
				ok = false;
				break;
			}
		}

		Local& restored = interp->frames.back()[name];
		releaseLocal(restored);
		if (hadShadowed) {
			restored = std::move(previous);
		} else {
			interp->frames.back().erase(name);
		}
		return ok;
	}

	// '[1, 2, 3]' builds a Quadrate array, whose element type the first element
	// decides -- what generateArrayLiteral does. The caller frees it.
	// `[size]T` -- the nodes are the size expression, and the array comes back zero-filled.
	// This is the form `make<T>` used to cover, which the interpreter never had: its builtin
	// table carried makei/makef/makes/makep and no generic `make` at all.
	bool evalSizedArrayLiteral(qd_interp* interp, const Qd::AstNodeArrayLiteral* literal) {
		const std::string& elemName = literal->elementType();
		qd_array_type elementType = QD_ARRAY_TYPE_INT;
		if (elemName == "f64") {
			elementType = QD_ARRAY_TYPE_FLOAT;
		} else if (elemName == "str") {
			elementType = QD_ARRAY_TYPE_STR;
		} else if (elemName == "ptr") {
			elementType = QD_ARRAY_TYPE_PTR;
		} else if (elemName == "d128") {
			elementType = QD_ARRAY_TYPE_D128;
		} else if (elemName != "i64" && !Qd::isSizedIntTypeName(elemName) &&
				   Qd::builtinTypeAliasTarget(elemName) != "i64") {
			// Structs are not a thing in this tier, so `[n]Point` has nothing to build.
			interp->error = "this tier has no structs, so an array of them cannot be built";
			return false;
		}

		int64_t size = 0;
		if (!literal->elements().empty()) {
			for (const auto& node : literal->elements()) {
				if (!evalNode(interp, node.get())) {
					return false;
				}
				if (interp->flow != Flow::Normal) {
					return true; // the size's own call failed, and `?` leaves the function
				}
			}
			qd_stack_element_t element;
			if (qd_stack_pop(interp->ctx->st, &element) != QD_STACK_OK) {
				interp->error = "the size of an array literal left nothing on the stack";
				return false;
			}
			if (element.type != QD_STACK_TYPE_INT) {
				interp->error = "the size of an array literal has to be an integer";
				return false;
			}
			size = element.value.i;
		}
		if (size < 0) {
			interp->error = "an array literal cannot have a negative size";
			return false;
		}

		qd_array_t* array = qd_array_create(static_cast<size_t>(size), elementType);
		if (array == nullptr) {
			interp->error = "could not allocate the array";
			return false;
		}
		for (int64_t i = 0; i < size; i++) {
			int pushed = 0;
			switch (elementType) {
			case QD_ARRAY_TYPE_FLOAT:
				pushed = qd_array_push_float(array, 0.0);
				break;
			case QD_ARRAY_TYPE_STR:
				pushed = qd_array_push_ptr(array, qd_string_create(""));
				break;
			case QD_ARRAY_TYPE_PTR:
				pushed = qd_array_push_ptr(array, nullptr);
				break;
			case QD_ARRAY_TYPE_D128:
				pushed = qd_array_push_d128(array, qd_d128_from_i64(0));
				break;
			default:
				pushed = qd_array_push_int(array, 0);
				break;
			}
			if (pushed != 0) {
				qd_array_release(array);
				interp->error = "could not grow the array";
				return false;
			}
		}

		qd_push_array(interp->ctx, array);
		return true;
	}

	bool evalArrayLiteral(qd_interp* interp, const Qd::AstNodeArrayLiteral* literal) {
		if (literal->hasElementType()) {
			return evalSizedArrayLiteral(interp, literal);
		}
		const auto& elements = literal->elements();

		qd_array_type elementType = QD_ARRAY_TYPE_INT;
		if (!elements.empty() && elements[0]->type() == Qd::IAstNode::Type::LITERAL) {
			switch (static_cast<const Qd::AstNodeLiteral*>(elements[0].get())->literalType()) {
			case Qd::AstNodeLiteral::LiteralType::FLOAT:
				elementType = QD_ARRAY_TYPE_FLOAT;
				break;
			case Qd::AstNodeLiteral::LiteralType::STRING:
				elementType = QD_ARRAY_TYPE_STR;
				break;
			case Qd::AstNodeLiteral::LiteralType::D128:
				elementType = QD_ARRAY_TYPE_D128;
				break;
			default:
				break;
			}
		}

		qd_array_t* array = qd_array_create(elements.empty() ? 8 : elements.size(), elementType);
		if (array == nullptr) {
			interp->error = "could not allocate the array";
			return false;
		}

		for (const auto& element : elements) {
			if (element->type() != Qd::IAstNode::Type::LITERAL) {
				qd_array_release(array);
				interp->error = "an array literal takes literal elements only";
				return false;
			}

			const auto* value = static_cast<const Qd::AstNodeLiteral*>(element.get());
			const std::string& text = value->value();

			double number = 0.0;
			switch (value->literalType()) {
			case Qd::AstNodeLiteral::LiteralType::INTEGER: {
				int64_t whole = 0;
				if (!readInteger(interp, text, whole)) {
					qd_array_release(array);
					return false;
				}
				number = static_cast<double>(whole);
				break;
			}
			case Qd::AstNodeLiteral::LiteralType::BOOL:
				number = static_cast<double>(Qd::predefinedConstantValue(text));
				break;
			case Qd::AstNodeLiteral::LiteralType::FLOAT:
				number = std::strtod(text.c_str(), nullptr);
				break;
			case Qd::AstNodeLiteral::LiteralType::STRING: {
				if (elementType != QD_ARRAY_TYPE_STR) {
					qd_array_release(array);
					interp->error = "an array literal holds one type; this element is a string";
					return false;
				}
				qd_string_t* held = qd_string_create(Qd::decodeStringLiteral(text).c_str());
				if (held == nullptr) {
					qd_array_release(array);
					interp->error = "could not allocate the array element";
					return false;
				}
				const int pushed = qd_array_push_ptr(array, held);
				qd_string_release(held); // the array retained its own
				if (pushed != 0) {
					qd_array_release(array);
					interp->error = "could not grow the array";
					return false;
				}
				continue;
			}
			case Qd::AstNodeLiteral::LiteralType::D128: {
				if (elementType != QD_ARRAY_TYPE_D128) {
					qd_array_release(array);
					interp->error = "an array literal holds one type; this element is a d128";
					return false;
				}
				qd_d128_t held;
				const int pushed = qd_d128_parse(Qd::d128LiteralDigits(text).c_str(), &held)
										   ? qd_array_push_d128(array, held)
										   : -1;
				if (pushed != 0) {
					qd_array_release(array);
					interp->error = "could not build the array element";
					return false;
				}
				continue;
			}
			default:
				qd_array_release(array);
				interp->error = "this array element cannot be interpreted";
				return false;
			}

			if (elementType == QD_ARRAY_TYPE_STR || elementType == QD_ARRAY_TYPE_D128) {
				qd_array_release(array);
				interp->error = "an array literal holds one type; this element is a number";
				return false;
			}

			const int pushed = (elementType == QD_ARRAY_TYPE_FLOAT)
									   ? qd_array_push_float(array, number)
									   : qd_array_push_int(array, static_cast<int64_t>(number));
			if (pushed != 0) {
				qd_array_release(array);
				interp->error = "could not grow the array";
				return false;
			}
		}

		qd_push_array(interp->ctx, array);
		return true;
	}

	// 'cast<T>' is one instruction name covering five runtime ops, picked by its type
	// parameter, which the validator keeps to these five -- the mapping
	// generator_nodes_instructions.cc uses.
	OpFn castOp(const std::string& typeParam) {
		if (typeParam == "i64") {
			return qd_casti;
		}
		if (typeParam == "f64") {
			return qd_castf;
		}
		if (typeParam == "d128") {
			return qd_castd;
		}
		if (typeParam == "str") {
			return qd_casts;
		}
		if (typeParam == "ptr") {
			return qd_castp;
		}
		return nullptr;
	}

	bool runBuiltin(qd_interp* interp, const std::string& name, const BuiltinOp& op) {
		// Refuse rather than let the runtime end the process
		const size_t depth = static_cast<size_t>(qd_stack_size(interp->ctx->st));
		if (depth < op.arity) {
			interp->error = "'" + name + "' needs " + std::to_string(op.arity) +
							(op.arity == 1 ? " value, " : " values, ") + std::to_string(depth) + " on the stack";
			return false;
		}

		// A failed call's error stays for `err` to read, so its message is not this op's
		const bool pending = interp->ctx->has_error != 0;
		if (!pending) {
			qd_clear_error(interp->ctx);
		}
		if (op.fn(interp->ctx) != 0) {
			const char* message = pending ? nullptr : qd_error_message(interp->ctx);
			interp->error = (message != nullptr) ? message : ("'" + name + "' failed");
			return false;
		}
		return true;
	}

	bool evalInstruction(qd_interp* interp, const Qd::AstNodeInstruction* instruction) {
		// A local that shares a builtin's name is the local, as it is in the compiled tier, unless
		// lowering found no such local in scope
		if (!instruction->neverLocal()) {
			const Frame& frame = interp->frames.back();
			const auto local = frame.find(instruction->name());
			if (local != frame.end()) {
				if (refuseOnError(interp, instruction->name(), onErrorOf(instruction))) {
					return false;
				}
				if (!pushLocal(interp, local->second)) {
					interp->error = "stack overflow";
					return false;
				}
				return true;
			}
		}

		// 'cast' carries its type parameter rather than spelling it in the name,
		// so it resolves before the table lookup.
		BuiltinOp cast{nullptr, 1};
		if (instruction->name() == "cast") {
			if (!instruction->hasTypeParam()) {
				interp->error = "'cast' needs a type, as in 'cast<i64>'";
				return false;
			}
			cast.fn = castOp(instruction->typeParam());
			if (cast.fn == nullptr) {
				interp->error = "'cast<" + instruction->typeParam() + ">' is not a conversion this tier knows";
				return false;
			}
			// 'cast' is total, so a string operand is refused for the numeric targets the
			// same way the compiler refuses it: parsing can fail and there is nowhere to say
			// so, and the old answer for a failure was the value 0. This tier can be exact
			// about it -- the operand's type is right there on the stack.
			if (cast.fn == qd_casti || cast.fn == qd_castf || cast.fn == qd_castd) {
				qd_stack_element_t top;
				if (qd_stack_size(interp->ctx->st) > 0 && qd_stack_peek(interp->ctx->st, &top) == QD_STACK_OK &&
						top.type == QD_STACK_TYPE_STR) {
					interp->error = std::string("a string cannot be cast to ") +
									((cast.fn == qd_casti)			? "an integer"
											: (cast.fn == qd_castf) ? "a float"
																	: "a d128") +
									"; use strconv (atoi, parse_int, parse_float, parse_d128), which can report a "
									"parse failure";
					return false;
				}
			}
		}

		const std::unordered_map<std::string, BuiltinOp>& table = opTable();
		const auto found = table.find(instruction->name());
		if (cast.fn == nullptr && found == table.end()) {
			interp->error = "'" + instruction->name() + "' cannot be interpreted";
			return false;
		}

		if (refuseOnError(interp, instruction->name(), onErrorOf(instruction))) {
			return false;
		}

		const bool panics = instruction->name() == "panic";
		if (panics && !interp->in_fallible) {
			interp->error = "'panic' can only be used inside a fallible function, one marked '!' after its signature";
			return false;
		}
		if (!runBuiltin(interp, instruction->name(), (cast.fn != nullptr) ? cast : found->second)) {
			return false;
		}
		if (panics) {
			interp->flow = Flow::Fail;
		}
		return true;
	}

	// Whitespace and comments; a stored program usually opens with one
	const char* skipTrivia(const char* p) {
		for (;;) {
			while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') {
				p++;
			}
			if (p[0] == '/' && p[1] == '/') {
				while (*p != '\0' && *p != '\n') {
					p++;
				}
				continue;
			}
			if (p[0] == '/' && p[1] == '*') {
				p += 2;
				while (*p != '\0' && !(p[0] == '*' && p[1] == '/')) {
					p++;
				}
				if (*p != '\0') {
					p += 2;
				}
				continue;
			}
			return p;
		}
	}

	bool isWordChar(char c) {
		return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
	}

	// `fn (` opens a method when a name follows the receiver and an anonymous function when
	// the body does: `def (v:Vec) push(x:i64 -- )` against `def (x:i64 -- r:i64) { x 1 + }`.
	// Only the first declares. Reading the second as one is what made it report a method's
	// parse error -- `Expected ')' after receiver type` -- instead of a refusal of what was
	// actually written. `p` is at the '('.
	bool anonymousFunctionFollows(const char* p) {
		size_t depth = 0;
		for (; *p != '\0'; p++) {
			if (*p == '(') {
				depth++;
			} else if (*p == ')' && --depth == 0) {
				return *skipTrivia(p + 1) == '{';
			}
		}
		return false; // unbalanced; let the declaration parser say so
	}

	// Whether the source declares rather than evaluates; a leading keyword decides.
	bool startsWithDeclaration(const char* source) {
		const char* p = skipTrivia(source);

		// The modifiers that may precede `fn` or `def` start a declaration just as they do;
		// without them `pub fn twice(i64 -- r:i64) { 2 * }` was wrapped in a main and parsed
		// as an expression.
		static const char* const MODIFIERS[] = {"pub", "inline"};
		bool modified = false;
		for (bool matched = true; matched;) {
			matched = false;
			for (const char* modifier : MODIFIERS) {
				const size_t length = std::strlen(modifier);
				if (std::strncmp(p, modifier, length) == 0 && !isWordChar(p[length])) {
					p = skipTrivia(p + length);
					matched = true;
					modified = true;
					break;
				}
			}
		}

		for (const char* keyword : {"fn", "def"}) {
			const size_t length = std::strlen(keyword);
			if (std::strncmp(p, keyword, length) == 0 && !isWordChar(p[length])) {
				const char* signature = skipTrivia(p + length);
				return *signature != '(' || !anonymousFunctionFollows(signature);
			}
		}

		static const char* const KEYWORDS[] = {"const ", "struct ", "enum ", "use ", "type ", "test "};
		for (const char* keyword : KEYWORDS) {
			if (std::strncmp(p, keyword, std::strlen(keyword)) == 0) {
				return true;
			}
		}
		// A modifier with nothing it can modify after it is still a declaration gone wrong,
		// and saying so beats reporting it as an unknown word.
		return modified;
	}

	// The constructs this tier deliberately does not interpret, named so a refusal says
	// which one was written rather than only that something was.
	const char* unsupportedName(const Qd::IAstNode* node) {
		using Type = Qd::IAstNode::Type;

		switch (node->type()) {
		case Type::FUNCTION_DECLARATION:
			// A method, recorded under its bare name, used to answer to that name with its
			// receiver silently dropped.
			return static_cast<const Qd::AstNodeFunctionDeclaration*>(node)->hasReceiver() ? "a method" : nullptr;
		case Type::ANONYMOUS_FUNCTION:
			return "an anonymous function";
		case Type::DEFER_STATEMENT:
			return "'defer'";
		case Type::STRUCT_DECLARATION:
			return "a struct declaration";
		case Type::STRUCT_CONSTRUCTION:
			return "a struct literal";
		case Type::FIELD_ACCESS:
		case Type::FIELD_SET:
			return "a struct field";
		case Type::USE_STATEMENT:
		case Type::IMPORT_STATEMENT:
			return "a module import";
		case Type::TEST_DECLARATION:
			return "a test declaration";
		case Type::TYPE_ALIAS_DECLARATION:
			return "a type alias";
		default:
			return nullptr;
		}
	}

	bool haveArguments(qd_interp* interp, const std::string& name, size_t count) {
		const size_t depth = static_cast<size_t>(qd_stack_size(interp->ctx->st));
		if (depth < count) {
			interp->error = "'" + name + "' needs " + std::to_string(count) + (count == 1 ? " value, " : " values, ") +
							std::to_string(depth) + " on the stack";
			return false;
		}
		return true;
	}

	// Arguments arrive on the stack, and stay there for the body to read positionally --
	// the rule the type checker states in semantic_validator_typecheck.cc -- unless the
	// function is `def`, which binds them into the frame and takes them off the stack.
	bool bindParameters(qd_interp* interp, const std::string& name, const Qd::AstNodeFunctionDeclaration* function) {
		const auto& inputs = function->inputParameters();
		if (inputs.empty() || function->hasReceiver() || function->isStack()) {
			return true;
		}

		if (!haveArguments(interp, name, inputs.size())) {
			return false;
		}

		// The last parameter is on top, so binding runs backwards
		for (size_t i = inputs.size(); i > 0; i--) {
			const auto* parameter = static_cast<const Qd::AstNodeParameter*>(inputs[i - 1].get());
			qd_stack_element_t element;
			if (qd_stack_pop(interp->ctx->st, &element) != QD_STACK_OK) {
				interp->error = "'" + name + "' could not take its arguments";
				return false;
			}
			bindLocal(interp, parameter->name(), element);
		}
		return true;
	}

	// The zero value of a declared result, as the compiled tier's failure exit pushes it. An enum's
	// is the integer 0, and so is that of a type this tier cannot know.
	bool pushZeroValue(qd_interp* interp, const std::string& type) {
		if (type == "f64") {
			return qd_push_f(interp->ctx, 0.0) == 0;
		}
		if (type == "d128") {
			return qd_push_d(interp->ctx, qd_d128_from_i64(0)) == 0;
		}
		if (type == "str") {
			return qd_push_s(interp->ctx, "") == 0;
		}
		if (type == "ptr" || type.compare(0, 1, "[") == 0 || Qd::isNullableTypeName(type) ||
				type.compare(0, 3, "fn(") == 0) {
			return qd_push_p(interp->ctx, nullptr) == 0;
		}
		return qd_push_i(interp->ctx, 0) == 0;
	}

	// What a fallible call leaves (specification §10.3). `target` is the depth its caller expects
	// below the results.
	bool finishFallibleCall(qd_interp* interp, const std::string& name, const Qd::AstNodeFunctionDeclaration* function,
			OnError onError, bool failed, size_t target) {
		if (!failed) {
			qd_clear_error(interp->ctx); // a failure the body dealt with is not this call's
			return onError != OnError::Status || qd_push_i(interp->ctx, 0) == 0;
		}

		if (onError == OnError::Abort) {
			const char* message = qd_error_message(interp->ctx);
			interp->error = name + ": " + ((message != nullptr) ? message : "failed");
			return false;
		}
		if (onError == OnError::Propagate) {
			interp->flow = Flow::Fail; // the enclosing function's own exit settles the stack
			return true;
		}

		qd_stack_truncate(interp->ctx, static_cast<int64_t>(target));
		for (const auto& output : function->outputParameters()) {
			if (!pushZeroValue(interp, static_cast<const Qd::AstNodeParameter*>(output.get())->typeString())) {
				interp->error = "stack overflow";
				return false;
			}
		}
		return qd_push_i(interp->ctx, qd_error_code(interp->ctx)) == 0;
	}

	bool callFunction(qd_interp* interp, const std::string& name, const Qd::IAstNode* decl, OnError onError) {
		const auto* function = static_cast<const Qd::AstNodeFunctionDeclaration*>(decl);
		const bool fallible = function->throws();
		if (!fallible && refuseOnError(interp, name, onError)) {
			return false;
		}
		if (onError == OnError::Propagate && !interp->in_fallible) {
			interp->error = "cannot use '?' on '" + name + "' here: the enclosing function must be fallible";
			return false;
		}
		if (interp->call_depth >= QD_INTERP_MAX_CALL_DEPTH) {
			interp->error = "'" + name + "' recursed too deeply";
			return false;
		}

		const Qd::IAstNode* body = function->body();
		if (body == nullptr) {
			interp->error = "'" + name + "' has no body";
			return false;
		}

		size_t target = 0;
		if (fallible) {
			const size_t depth = static_cast<size_t>(qd_stack_size(interp->ctx->st));
			const size_t inputs = function->inputParameters().size();
			if (!haveArguments(interp, name, inputs)) {
				return false;
			}
			target = depth - inputs;
			qd_clear_error(interp->ctx);
		}

		const bool outer = interp->in_fallible;
		interp->in_fallible = fallible;
		interp->frames.emplace_back();
		interp->call_depth++;
		bool ok = bindParameters(interp, name, function);
		if (ok) {
			ok = evalNode(interp, body);
		}
		interp->call_depth--;
		dropFrame(interp);
		interp->in_fallible = outer;

		// A break, a return or a failure inside a function does not escape it
		const bool failed = interp->flow == Flow::Fail;
		interp->flow = Flow::Normal;
		if (!ok || !fallible) {
			return ok;
		}
		return finishFallibleCall(interp, name, function, onError, failed, target);
	}

	// Resolve a name written in source: a local, then a constant, then a
	// declared function, then a builtin with a scoped spelling, then a registered native.
	bool evalName(qd_interp* interp, const std::string& name, OnError onError) {
		// Scoped: a call below pushes a frame, which may move this one
		{
			const Frame& frame = interp->frames.back();
			const auto local = frame.find(name);
			if (local != frame.end()) {
				if (refuseOnError(interp, name, onError)) {
					return false;
				}
				if (!pushLocal(interp, local->second)) {
					interp->error = "stack overflow";
					return false;
				}
				return true;
			}
		}

		const auto constant = interp->constants.find(name);
		if (constant != interp->constants.end()) {
			if (refuseOnError(interp, name, onError)) {
				return false;
			}
			if (!pushConstantValue(interp, constant->second)) {
				interp->error = "stack overflow";
				return false;
			}
			return true;
		}

		// A declared word shadows a registered native.
		const auto declared = interp->functions.find(name);
		if (declared != interp->functions.end()) {
			return callFunction(interp, name, declared->second.node, onError);
		}

		// `bits::and` parses as a scoped name, not as an instruction
		const auto builtin = opTable().find(name);
		if (builtin != opTable().end()) {
			return !refuseOnError(interp, name, onError) && runBuiltin(interp, builtin->first, builtin->second);
		}
		return evalNative(interp, name, onError);
	}

	bool evalNative(qd_interp* interp, const std::string& name, OnError onError) {
		qd_native_callback fn = nullptr;
		void* userdata = nullptr;
		size_t arity = 0;
		if (!qd_native_lookup(interp->ctx, name.c_str(), &fn, &userdata, &arity)) {
			interp->error = "'" + name + "' is not defined";
			return false;
		}

		// A native's failure ends the evaluation, which is what `!` asks for and `?` does not
		if (onError == OnError::Propagate) {
			interp->error = "cannot use '?' on '" + name + "': a native function's failure ends the evaluation";
			return false;
		}

		// Same guard the builtins get
		const size_t depth = static_cast<size_t>(qd_stack_size(interp->ctx->st));
		if (depth < arity) {
			interp->error = "'" + name + "' needs " + std::to_string(arity) + (arity == 1 ? " value, " : " values, ") +
							std::to_string(depth) + " on the stack";
			return false;
		}

		qd_clear_error(interp->ctx);
		if (fn(interp->ctx, userdata) != 0) {
			const char* message = qd_error_message(interp->ctx);
			interp->error = (message != nullptr) ? message : ("'" + name + "' failed");
			return false;
		}
		return true;
	}

	// A case label naming a constant or an enum variant compares by the value's
	// written form, which is all a constant is -- the rule pushConstantValue
	// applies when the same name is read as a value.
	bool d128Matches(const std::string& text, const qd_stack_element_t& subject) {
		if (subject.type != QD_STACK_TYPE_D128) {
			return false;
		}
		qd_d128_t label;
		const bool equal = qd_d128_parse(Qd::d128LiteralDigits(text).c_str(), &label) &&
						   qd_d128_compare(label, subject.value.d) == 0;
		return equal;
	}

	// A 0 label matches `null` too, which is a pointer
	bool integerMatches(int64_t label, const qd_stack_element_t& subject) {
		if (subject.type == QD_STACK_TYPE_PTR) {
			return label == 0 && subject.value.p == nullptr;
		}
		return subject.type == QD_STACK_TYPE_INT && subject.value.i == label;
	}

	bool constantMatches(const std::string& text, const qd_stack_element_t& subject) {
		if (text.size() >= 2 && text.front() == '"') {
			if (subject.type != QD_STACK_TYPE_STR || subject.value.s == nullptr) {
				return false;
			}
			// The whole string, so one holding a NUL is not equal to its part before the NUL
			const std::string label = Qd::decodeStringLiteral(text);
			const std::string_view held(qd_string_data(subject.value.s), qd_string_length(subject.value.s));
			return held == std::string_view(label.c_str());
		}
		if (Qd::isD128LiteralText(text)) {
			return d128Matches(text, subject);
		}
		if (Qd::isFloatLiteralText(text)) {
			return subject.type == QD_STACK_TYPE_FLOAT && subject.value.f == Qd::floatLiteralOr(text, 0.0);
		}
		int64_t value = 0;
		return Qd::parseIntegerLiteral(text, value) && integerMatches(value, subject);
	}

	// One case value against what switch took off the stack. `resolved` reports
	// whether the label meant anything at all: a name that resolves to nothing
	// is a mistake, not a case that failed to match, and the compiled tier
	// rejects it rather than silently never matching.
	bool caseMatches(qd_interp* interp, const Qd::IAstNode* value, const qd_stack_element_t& subject, bool& resolved) {
		resolved = true;

		if (value != nullptr && value->type() == Qd::IAstNode::Type::IDENTIFIER) {
			const auto* named = static_cast<const Qd::AstNodeIdentifier*>(value);
			const auto constant = interp->constants.find(named->name());
			resolved = constant != interp->constants.end();
			return resolved && constantMatches(constant->second, subject);
		}

		if (value != nullptr && value->type() == Qd::IAstNode::Type::SCOPED_IDENTIFIER) {
			const auto* scoped = static_cast<const Qd::AstNodeScopedIdentifier*>(value);
			const auto constant = interp->constants.find(scoped->scope() + "::" + scoped->name());
			resolved = constant != interp->constants.end();
			return resolved && constantMatches(constant->second, subject);
		}

		if (value == nullptr || value->type() != Qd::IAstNode::Type::LITERAL) {
			resolved = false;
			return false;
		}

		const auto* literal = static_cast<const Qd::AstNodeLiteral*>(value);
		const std::string& text = literal->value();

		switch (literal->literalType()) {
		case Qd::AstNodeLiteral::LiteralType::INTEGER:
			return integerMatches(Qd::integerLiteralOr(text, 0), subject);

		case Qd::AstNodeLiteral::LiteralType::BOOL:
			return integerMatches(Qd::predefinedConstantValue(text), subject);

		case Qd::AstNodeLiteral::LiteralType::FLOAT:
			return subject.type == QD_STACK_TYPE_FLOAT && subject.value.f == std::strtod(text.c_str(), nullptr);

		case Qd::AstNodeLiteral::LiteralType::D128:
			return d128Matches(text, subject);

		case Qd::AstNodeLiteral::LiteralType::STRING: {
			if (subject.type != QD_STACK_TYPE_STR || subject.value.s == nullptr) {
				return false;
			}
			const char* held = qd_string_data(subject.value.s);
			return held != nullptr && Qd::decodeStringLiteral(text) == held;
		}

		case Qd::AstNodeLiteral::LiteralType::NULL_PTR:
			return subject.type == QD_STACK_TYPE_PTR && subject.value.p == nullptr;

		default:
			resolved = false;
			return false;
		}
	}

	// switch takes its value off the stack, the way if takes its condition.
	bool evalSwitch(qd_interp* interp, const Qd::IAstNode* node) {
		if (qd_stack_size(interp->ctx->st) == 0) {
			interp->error = "'switch' needs a value on the stack";
			return false;
		}

		qd_stack_element_t subject;
		if (qd_stack_pop(interp->ctx->st, &subject) != QD_STACK_OK) {
			interp->error = "'switch' could not take its value";
			return false;
		}

		const auto* statement = static_cast<const Qd::AstNodeSwitchStatement*>(node);
		const Qd::AstNodeCase* fallback = nullptr;

		for (const Qd::AstNodeCase* branch : statement->cases()) {
			if (branch->isDefault()) {
				fallback = branch;
				continue;
			}
			bool resolved = false;
			const bool matched = caseMatches(interp, branch->value(), subject, resolved);
			if (!resolved) {
				qd_release_slot(&subject);
				interp->error = "a case label must be a literal, a constant or an enum variant";
				return false;
			}
			if (matched) {
				qd_release_slot(&subject);
				return branch->body() == nullptr || evalNode(interp, branch->body());
			}
		}

		// Nothing matched and no '_': the value is spent and nothing runs
		qd_release_slot(&subject);
		if (fallback != nullptr && fallback->body() != nullptr) {
			return evalNode(interp, fallback->body());
		}
		return true;
	}

	bool evalNode(qd_interp* interp, const Qd::IAstNode* node) {
		using Type = Qd::IAstNode::Type;

		if (++interp->steps > interp->step_limit) {
			interp->error = "execution limit reached; is this loop missing a break?";
			return false;
		}

		switch (node->type()) {
		// Wrappers the parser needs; transparent to execution.
		case Type::PROGRAM:
		case Type::BLOCK:
		case Type::FUNCTION_DECLARATION:
			return evalChildren(interp, node);

		case Type::COMMENT:
		case Type::VARIABLE_DECLARATION: // a parameter, recorded by the declaration
			return true;

		case Type::LITERAL:
			if (!pushLiteral(interp, static_cast<const Qd::AstNodeLiteral*>(node))) {
				if (interp->error.empty()) {
					interp->error = "stack overflow";
				}
				return false;
			}
			return true;

		case Type::INSTRUCTION:
			return evalInstruction(interp, static_cast<const Qd::AstNodeInstruction*>(node));

		case Type::IF_STATEMENT:
			return evalIf(interp, node);

		case Type::SWITCH_STATEMENT:
			return evalSwitch(interp, node);

		case Type::LOOP_STATEMENT:
			return evalLoop(interp, node);

		case Type::FOR_STATEMENT:
			return evalFor(interp, static_cast<const Qd::AstNodeForStatement*>(node));

		case Type::BREAK_STATEMENT:
			interp->flow = Flow::Break;
			return true;

		case Type::CONDITIONAL_BREAK:
			return evalConditionalBreak(interp, static_cast<const Qd::AstNodeConditionalBreak*>(node));

		case Type::CONTINUE_STATEMENT:
			interp->flow = Flow::Continue;
			return true;

		case Type::RETURN_STATEMENT:
			interp->flow = Flow::Return;
			return true;

		case Type::LOCAL:
			return evalLocalBinding(interp, static_cast<const Qd::AstNodeLocal*>(node));

		case Type::ARRAY_LITERAL:
			return evalArrayLiteral(interp, static_cast<const Qd::AstNodeArrayLiteral*>(node));

		// A declaration inside an evaluated body records itself and runs nothing
		case Type::CONSTANT_DECLARATION:
			recordConstant(interp, static_cast<const Qd::AstNodeConstant*>(node));
			return true;

		case Type::ENUM_DECLARATION:
			recordEnum(interp, static_cast<const Qd::AstNodeEnumDeclaration*>(node));
			return true;

		case Type::IDENTIFIER: {
			const auto* identifier = static_cast<const Qd::AstNodeIdentifier*>(node);
			return evalName(interp, identifier->name(), onErrorOf(identifier));
		}

		case Type::SCOPED_IDENTIFIER: {
			const auto* scoped = static_cast<const Qd::AstNodeScopedIdentifier*>(node);
			return evalName(interp, scoped->scope() + "::" + scoped->name(), onErrorOf(scoped));
		}

		default: {
			const char* unsupported = unsupportedName(node);
			interp->error = (unsupported != nullptr) ? (std::string(unsupported) + " cannot be interpreted yet")
													 : "this construct cannot be interpreted yet";
			return false;
		}
		}
	}

	// Walk with recovery armed: type mismatch, division by zero and out-of-range
	// pick unwind here.
	//
	// longjmp skips destructors, so nothing between this frame and a runtime call
	// may hold an object needing one. Keep it that way.
	//
	// Whoever armed recovery before this -- the host, or an evaluation this one
	// is nested in -- gets its jump buffer back afterwards, still armed.
	bool runGuarded(qd_interp* interp, const Qd::IAstNode* root) {
		jmp_buf* buf = qd_recovery_buf(interp->ctx);
		const bool outer_armed = qd_recovery_armed(interp->ctx);
		jmp_buf outer;
		if (outer_armed) {
			std::memcpy(&outer, buf, sizeof(jmp_buf));
		}
		const size_t outer_depth = interp->ctx->recovery_call_depth;
		const size_t frames = interp->frames.size();
		const size_t evals = interp->eval_depth;
		const size_t calls = interp->call_depth;

		bool ok = false;
		if (setjmp(*buf) == 0) {
			qd_recovery_arm(interp->ctx);
			ok = evalNode(interp, root);
			qd_recovery_disarm(interp->ctx);
		} else {
			// Unwound from a fatal runtime error; recovery disarmed itself. The
			// frames a call in progress pushed are still there, since longjmp
			// ran no destructor -- they live in the interpreter, so dropping
			// them here is all the cleanup needed. Those below this evaluation
			// belong to whatever it is nested in.
			while (interp->frames.size() > frames) {
				dropFrame(interp);
			}
			interp->eval_depth = evals;
			interp->call_depth = calls;

			const char* message = qd_error_message(interp->ctx);
			interp->error = (message != nullptr) ? message : "runtime error";
		}

		if (outer_armed) {
			std::memcpy(buf, &outer, sizeof(jmp_buf));
			qd_recovery_arm(interp->ctx);
			// Arming took the depth here, which may be deeper than where the outer one armed
			interp->ctx->recovery_call_depth = outer_depth;
		}
		return ok;
	}

	qd_interp* makeInterp(qd_context* ctx, bool owns) {
		qd_interp* interp = new (std::nothrow) qd_interp();
		if (interp == nullptr) {
			if (owns) {
				qd_free_context(ctx);
			}
			return nullptr;
		}
		interp->ctx = ctx;
		interp->owns_ctx = owns;
		interp->frames.resize(1); // the top-level frame
		return interp;
	}

	// Parse and run one evaluation's source; qd_interp_eval() has set up the
	// frame it runs in.
	bool evalSource(qd_interp* interp, const char* source) {
		interp->error.clear();
		interp->last_declared.clear();
		interp->flow = Flow::Normal;
		interp->in_fallible = false;

		// A declaration parses as a program; anything else as a function body.
		const bool declares = startsWithDeclaration(source);
		const std::string text = declares ? std::string(source) : ("fn main() {\n" + std::string(source) + "\n}");

		auto ast = std::make_shared<Qd::Ast>();
		ast->setDefaultFloatD128(interp->floats_are_d128);
		Qd::IAstNode* root = ast->generate(text.c_str(), false, "<interp>");
		if (root == nullptr || ast->hasErrors()) {
			const std::vector<Qd::ErrorInfo>& errors = ast->getErrors();
			interp->error = errors.empty() ? "syntax error" : errors.front().message;
			return false;
		}
		// A line sees the locals the lines before it bound; a declaration's body does not
		std::unordered_set<std::string> bound;
		if (!declares) {
			for (const auto& entry : interp->frames.back()) {
				bound.insert(entry.first);
			}
		}
		Qd::lowerCombinators(root, bound);

		if (declares) {
			// Refuse before recording anything, so a program that mixes a method in with
			// functions does not leave half of itself declared.
			for (size_t i = 0; i < root->childCount(); i++) {
				const char* unsupported = unsupportedName(root->child(i));
				if (unsupported != nullptr) {
					interp->error = std::string(unsupported) + " cannot be interpreted yet";
					return false;
				}
				// As the compiler refuses them: a builtin's name runs the builtin
				if (root->child(i)->type() == Qd::IAstNode::Type::FUNCTION_DECLARATION) {
					const auto* fn = static_cast<const Qd::AstNodeFunctionDeclaration*>(root->child(i));
					if (Qd::isBuiltInInstruction(fn->name().c_str())) {
						interp->error = "'" + fn->name() + "' is a builtin, and a function cannot take its name";
						return false;
					}
				} else if (root->child(i)->type() == Qd::IAstNode::Type::CONSTANT_DECLARATION) {
					const auto* constant = static_cast<const Qd::AstNodeConstant*>(root->child(i));
					if (Qd::isBuiltInInstruction(constant->name().c_str())) {
						interp->error = "'" + constant->name() + "' is a builtin, and a constant cannot take its name";
						return false;
					}
				}
			}

			// The nodes belong to this Ast, so the declaration keeps it alive.
			bool recorded = false;
			for (size_t i = 0; i < root->childCount(); i++) {
				const Qd::IAstNode* child = root->child(i);
				switch (child->type()) {
				case Qd::IAstNode::Type::FUNCTION_DECLARATION: {
					const auto* fn = static_cast<const Qd::AstNodeFunctionDeclaration*>(child);
					interp->functions[fn->name()] = Declared{child, ast};
					if (interp->last_declared.empty()) {
						interp->last_declared = fn->name();
					}
					recorded = true;
					break;
				}

				// A constant's value is copied out, so these keep no reference to
				// the parse they came from.
				case Qd::IAstNode::Type::CONSTANT_DECLARATION:
					recordConstant(interp, static_cast<const Qd::AstNodeConstant*>(child));
					recorded = true;
					break;

				case Qd::IAstNode::Type::ENUM_DECLARATION:
					recordEnum(interp, static_cast<const Qd::AstNodeEnumDeclaration*>(child));
					recorded = true;
					break;

				default:
					break;
				}
			}
			if (!recorded) {
				interp->error = "nothing declared here can be interpreted yet";
				return false;
			}
			return true;
		}

		return runGuarded(interp, root);
	}

} // namespace

extern "C" {

qd_interp* qd_interp_create(size_t stack_size) {
	qd_context* ctx = qd_create_context(stack_size);
	if (ctx == nullptr) {
		return nullptr;
	}
	return makeInterp(ctx, true);
}

qd_interp* qd_interp_attach(qd_context* ctx) {
	if (ctx == nullptr) {
		return nullptr;
	}
	return makeInterp(ctx, false);
}

void qd_interp_destroy(qd_interp* interp) {
	if (interp == nullptr) {
		return;
	}
	// Give up what the bindings own; the top-level frame lives as long as this
	while (!interp->frames.empty()) {
		dropFrame(interp);
	}
	if (interp->owns_ctx) {
		qd_free_context(interp->ctx);
	}
	delete interp;
}

bool qd_interp_register(
		qd_interp* interp, const char* name, const char* signature, qd_interp_native_fn fn, void* userdata) {
	if (interp == nullptr) {
		return false;
	}
	return qd_native_register(interp->ctx, name, signature, fn, userdata);
}

size_t qd_interp_registered_count(const qd_interp* interp) {
	return (interp != nullptr) ? qd_native_count(interp->ctx) : 0;
}

void qd_interp_set_step_limit(qd_interp* interp, uint64_t limit) {
	if (interp != nullptr) {
		interp->step_limit = (limit == 0) ? UINT64_MAX : limit;
	}
}

void qd_interp_set_default_float(qd_interp* interp, qd_interp_float type) {
	if (interp != nullptr) {
		interp->floats_are_d128 = type == QD_INTERP_FLOAT_D128;
	}
}

uint64_t qd_interp_step_limit(const qd_interp* interp) {
	return (interp != nullptr) ? interp->step_limit : 0;
}

const char* qd_interp_last_declared(const qd_interp* interp) {
	if (interp == nullptr || interp->last_declared.empty()) {
		return nullptr;
	}
	return interp->last_declared.c_str();
}

bool qd_interp_undeclare(qd_interp* interp, const char* name) {
	if (interp == nullptr || name == nullptr) {
		return false;
	}

	// Removing an enum removes the variants it put in the constant table
	const auto declared = interp->enums.find(name);
	if (declared != interp->enums.end()) {
		for (const std::string& key : declared->second) {
			interp->constants.erase(key);
		}
		interp->enums.erase(declared);
		return true;
	}

	return interp->functions.erase(name) > 0 || interp->constants.erase(name) > 0;
}

void qd_interp_visit_words(const qd_interp* interp, qd_interp_word_visitor visit, void* userdata) {
	if (interp == nullptr || visit == nullptr) {
		return;
	}

	for (const auto& entry : opTable()) {
		if (!visit(entry.first.c_str(), userdata)) {
			return;
		}
	}

	if (!qd_native_visit(interp->ctx, visit, userdata)) {
		return;
	}

	for (const auto& entry : interp->functions) {
		if (!visit(entry.first.c_str(), userdata)) {
			return;
		}
	}

	for (const auto& entry : interp->constants) {
		if (!visit(entry.first.c_str(), userdata)) {
			return;
		}
	}
}

size_t qd_interp_declared_count(const qd_interp* interp) {
	if (interp == nullptr) {
		return 0;
	}
	// An enum counts once, not once per variant, so its variants are discounted
	// from the constant table they share
	size_t variants = 0;
	for (const auto& entry : interp->enums) {
		variants += entry.second.size();
	}
	return interp->functions.size() + interp->constants.size() - variants + interp->enums.size();
}

// A native may evaluate on the interpreter that is running it -- a solver
// calling the word it was given, say. That evaluation is nested: it gets a frame
// of its own, and hands back the calls, locals and flow of the one it is inside.
bool qd_interp_eval(qd_interp* interp, const char* source) {
	if (interp == nullptr || source == nullptr) {
		return false;
	}

	if (interp->eval_depth == 0) {
		interp->steps = 0;
		interp->call_depth = 0;
		while (interp->frames.size() > 1) {
			dropFrame(interp);
		}
		interp->eval_depth++;
		const bool ok = evalSource(interp, source);
		interp->eval_depth--;
		return ok;
	}

	const Flow flow = interp->flow;
	const bool fallible = interp->in_fallible;
	const size_t calls = interp->call_depth;
	const size_t frames = interp->frames.size();
	interp->frames.emplace_back();
	interp->eval_depth++;
	const bool ok = evalSource(interp, source);
	interp->eval_depth--;
	while (interp->frames.size() > frames) {
		dropFrame(interp);
	}
	interp->flow = flow;
	interp->in_fallible = fallible;
	interp->call_depth = calls;
	return ok;
}

const char* qd_interp_error(const qd_interp* interp) {
	if (interp == nullptr) {
		return "no interpreter";
	}
	return interp->error.c_str();
}

size_t qd_interp_depth(const qd_interp* interp) {
	if (interp == nullptr || interp->ctx == nullptr || interp->ctx->st == nullptr) {
		return 0;
	}
	return static_cast<size_t>(qd_stack_size(interp->ctx->st));
}

bool qd_interp_peek(const qd_interp* interp, size_t index, qd_interp_value* out) {
	if (interp == nullptr || out == nullptr || interp->ctx == nullptr || interp->ctx->st == nullptr) {
		return false;
	}

	const qd_stack* stack = interp->ctx->st;
	const size_t depth = static_cast<size_t>(qd_stack_size(stack));
	if (index >= depth) {
		return false;
	}

	const qd_stack_element_t& element = stack->data[depth - 1 - index];
	std::memset(out, 0, sizeof(*out));

	switch (element.type) {
	case QD_STACK_TYPE_INT:
		out->type = QD_INTERP_VALUE_INT;
		out->i = element.value.i;
		std::snprintf(out->text, sizeof(out->text), "%" PRId64, element.value.i);
		break;

	case QD_STACK_TYPE_FLOAT:
		out->type = QD_INTERP_VALUE_FLOAT;
		out->f = element.value.f;
		// %.15g keeps an integral result integral without losing precision.
		std::snprintf(out->text, sizeof(out->text), "%.15g", element.value.f);
		break;

	case QD_STACK_TYPE_STR: {
		out->type = QD_INTERP_VALUE_STR;
		const char* data = (element.value.s != nullptr) ? qd_string_data(element.value.s) : nullptr;
		std::snprintf(out->text, sizeof(out->text), "\"%s\"", (data != nullptr) ? data : "");
		break;
	}

	case QD_STACK_TYPE_PTR:
		out->type = QD_INTERP_VALUE_PTR;
		std::snprintf(out->text, sizeof(out->text), "<ptr %p>", element.value.p);
		break;

	case QD_STACK_TYPE_D128:
		out->type = QD_INTERP_VALUE_D128;
		qd_d128_format(element.value.d, out->text, sizeof(out->text));
		break;
	}
	return true;
}

qd_context* qd_interp_context(const qd_interp* interp) {
	return (interp != nullptr) ? interp->ctx : nullptr;
}

} // extern "C"
