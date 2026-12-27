// Internal helpers for semantic_validator implementation files
// Not part of public API

#ifndef QD_QC_SEMANTIC_VALIDATOR_INTERNAL_H
#define QD_QC_SEMANTIC_VALIDATOR_INTERNAL_H

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <quadrate/qc/ast_node_literal.h>
#include <quadrate/qc/instructions.h>
#include <quadrate/qc/semantic_validator.h>
#include <string>
#include <unordered_set>
#include <vector>

// NOTE: This header is intended to be included inside namespace Qd {}
// in semantic_validator implementation files. Nothing it includes may open a
// namespace of its own -- <quadrate/qc/numeric_literal.h> and
// <quadrate/qc/string_literal.h>, whose readers the literal checks below use, are included
// by each of those files at the top.

inline std::string integerLiteralProblem(const std::string& text) {
	int64_t value = 0;
	const std::errc ec = readIntegerLiteral(text, value);
	if (ec == std::errc()) {
		return "";
	}
	if (ec == std::errc::result_out_of_range) {
		return "Integer literal '" + text + "' is out of range for i64";
	}
	return "Invalid integer literal '" + text + "'";
}

// u8t hands back a float for every literal carrying a point or an exponent, so both
// spellings land here: `1.5`, `1e3` and `2.5e-3` are the same kind of literal and all
// three are f64. The grammar check lives here rather than in the scanner because this
// is where a message can name the fix -- the scanner only has a token type to report.
inline std::string floatLiteralProblem(const std::string& text) {
	double value = 0.0;
	const std::errc ec = readFloatLiteral(text, value);
	if (ec == std::errc()) {
		return "";
	}
	if (ec == std::errc::result_out_of_range) {
		return "Float literal '" + text + "' is out of range for f64";
	}
	// The only spelling the scanner produces that the reader rejects: it takes a
	// trailing point, section 2.3.4's grammar does not, and `5.` is one keystroke from
	// the float that was meant. (A leading point never reaches here -- `.5` is not a
	// number to the scanner at all, and parseSimpleToken reports it.)
	if (!text.empty() && text.back() == '.') {
		return "Invalid float literal '" + text + "': a float needs a digit on each side of the point, so write '" +
			   text + "0'";
	}
	return "Invalid float literal '" + text + "'";
}

inline std::string d128LiteralProblem(const std::string& text) {
	std::string digits;
	const std::errc ec = readD128Literal(text, digits);
	if (ec == std::errc()) {
		return "";
	}
	if (ec == std::errc::result_out_of_range) {
		return "d128 literal '" + text + "' is out of range for d128 (the largest is 9.999...e6144d)";
	}
	return "Invalid d128 literal '" + text + "'";
}

// The spelling of a constant's stored value decides how it reads, so a const is where a
// numeric literal can go wrong in the same ways a literal in a body can. Anything that is
// not a number at all -- a string, a reference to another const -- is not this check's
// business and reads as no problem.
inline std::string numericLiteralProblem(const std::string& text) {
	const size_t digitAt = (!text.empty() && text.front() == '-') ? 1 : 0;
	if (text.size() <= digitAt || text[digitAt] < '0' || text[digitAt] > '9') {
		return "";
	}
	if (isD128LiteralText(text)) {
		return d128LiteralProblem(text);
	}
	return isFloatLiteralText(text) ? floatLiteralProblem(text) : integerLiteralProblem(text);
}

// Check if a type name looks like a struct type
// Supports both unqualified (Point) and qualified (math::Vec3) names
inline bool looksLikeStructType(const std::string& typeName) {
	if (typeName.empty()) {
		return false;
	}
	// Check for qualified name (module::StructName)
	size_t colonPos = typeName.find("::");
	if (colonPos != std::string::npos) {
		// Check the character after ::
		if (colonPos + 2 < typeName.size()) {
			return std::isupper(typeName[colonPos + 2]);
		}
		return false;
	}
	// Unqualified name - check first character
	return std::isupper(typeName[0]);
}

// " in parameter 'x'" when the parameter is named, nothing when it is not:
// a `fn f(i64 -- )` parameter has a type to complain about and no name,
// and "in parameter ''" reads as though the name were the problem.
// Templated on the parameter node so this header needs no AST include: it is
// pulled in from inside `namespace Qd {}`, where an include would nest.
template <typename Param>
inline std::string parameterSuffix(const Param* param) {
	return param->hasName() ? " in parameter '" + param->name() + "'" : "";
}

// Check if a name is a reserved keyword
// The sized integer types. Specification 3.1.1: they describe a width **in memory**, and are
// valid on a struct field and as the width selector on a `mem` accessor. Everywhere else --
// a parameter, a return, a module global, a `cast` target -- the value lives in a 64-bit
// stack slot and the annotation has nothing to act on. They used to be accepted there and
// silently do nothing, which is the divergence the specification called out.
inline bool isSizedIntType(const std::string& name) {
	return isSizedIntTypeName(name);
}

// `where` names the position: "a parameter", "a return value", "a module global", "a cast target".
// `written` is the name in the source and `sized` the sized type it finally names: a `type`
// alias does not launder the rejection, and naming both is what makes the message readable
// when the two differ.
inline std::string sizedTypeMisuseMessage(
		const std::string& written, const std::string& sized, const std::string& where) {
	std::string subject = "'" + written + "' is a memory-layout type";
	if (written != sized) {
		subject = "'" + written + "' is an alias for '" + sized + "', a memory-layout type,";
	}
	return subject + " and means nothing on " + where +
		   ": a stack value is always 64 bits. Sized types belong on a struct field or a mem accessor "
		   "(mem::get_" +
		   sized + "); use 'i64' here";
}

inline std::string sizedTypeMisuseMessage(const std::string& name, const std::string& where) {
	return sizedTypeMisuseMessage(name, name, where);
}

inline bool isReservedKeyword(const std::string& name) {
	// Narrower than Qd::KEYWORDS: a modifier such as `inline` or `packed` is a keyword only
	// where it modifies, and stays usable as a name
	static const std::unordered_set<std::string> RESERVED = {"if", "else", "for", "loop", "while", "until", "switch",
			"case", "break", "continue", "return", "fn", "def", "struct", "enum", "type", "const", "pub", "test", "use",
			"import", "defer", "as", "true", "false", "Ok", "Err", "null", "i64", "f64", "d128", "str", "ptr", "void"};
	return RESERVED.find(name) != RESERVED.end();
}

// A number's or string's text as a key equal for equal values: `0x10` and `16` are one case
// label. An int and a float never share one, since a switch does not match one with the other.
// A d128 is compared as written, so `1.5d` and `1.50d` are not seen to be equal.
inline std::string caseValueKey(const std::string& text) {
	if (!text.empty() && text.front() == '"') {
		return "string:" + decodeStringLiteral(text);
	}
	if (isD128LiteralText(text)) {
		return "d128:" + text;
	}
	if (isFloatLiteralText(text)) {
		double value = 0.0;
		if (readFloatLiteral(text, value) != std::errc()) {
			return "float:" + text;
		}
		// Adding zero turns -0.0 into the 0.0 it equals; %a is exact
		char exact[64];
		std::snprintf(exact, sizeof(exact), "%a", value + 0.0);
		return std::string("float:") + exact;
	}
	int64_t value = 0;
	return "int:" + (parseIntegerLiteral(text, value) ? std::to_string(value) : text);
}

// A literal case label as a message shows it
inline std::string literalCaseLabel(const AstNodeLiteral* lit) {
	switch (lit->literalType()) {
	case AstNodeLiteral::LiteralType::INTEGER:
		return "int:" + lit->value();
	case AstNodeLiteral::LiteralType::FLOAT:
		return "float:" + lit->value();
	case AstNodeLiteral::LiteralType::D128:
		return "d128:" + lit->value();
	case AstNodeLiteral::LiteralType::STRING:
		return "string:" + lit->value();
	case AstNodeLiteral::LiteralType::NULL_PTR:
		return "null:0";
	case AstNodeLiteral::LiteralType::BOOL:
		return "bool:" + lit->value();
	}
	return lit->value();
}

// A stack value type's display name, for messages about the coarse stack types
// (`int`, `float`, ...). See `qdTypeName` for the type as a program spells it.
inline const char* stackValueTypeToString(StackValueType type) {
	switch (type) {
	case StackValueType::INT:
		return "int";
	case StackValueType::FLOAT:
		return "float";
	case StackValueType::D128:
		return "d128";
	case StackValueType::STRING:
		return "string";
	case StackValueType::PTR:
		return "ptr";
	case StackValueType::ANY:
		return "any";
	case StackValueType::UNKNOWN:
		return "unknown";
	case StackValueType::TYPEVAR:
		return "typevar";
	}
	return "unknown";
}

// Check if actual type can be implicitly cast to expected type
inline bool isImplicitCastAllowed(StackValueType actual, StackValueType expected) {
	if ((actual == StackValueType::INT && expected == StackValueType::FLOAT) ||
			(actual == StackValueType::FLOAT && expected == StackValueType::INT)) {
		return true;
	}
	if (actual == StackValueType::INT && expected == StackValueType::PTR) {
		return true;
	}
	return false;
}

// Check if implicit cast should generate a warning
inline bool shouldWarnImplicitCast(StackValueType actual, StackValueType expected) {
	if (actual == StackValueType::INT && expected == StackValueType::PTR) {
		return false;
	}
	return true;
}

// Calculate Levenshtein distance between two strings
inline size_t levenshteinDistance(const std::string& s1, const std::string& s2) {
	size_t m = s1.size();
	size_t n = s2.size();

	if (m == 0) {
		return n;
	}
	if (n == 0) {
		return m;
	}

	std::vector<std::vector<size_t>> dp(m + 1, std::vector<size_t>(n + 1));

	for (size_t i = 0; i <= m; i++) {
		dp[i][0] = i;
	}
	for (size_t j = 0; j <= n; j++) {
		dp[0][j] = j;
	}

	for (size_t i = 1; i <= m; i++) {
		for (size_t j = 1; j <= n; j++) {
			size_t cost = (s1[i - 1] == s2[j - 1]) ? 0 : 1;
			dp[i][j] = std::min({
					dp[i - 1][j] + 1,		// deletion
					dp[i][j - 1] + 1,		// insertion
					dp[i - 1][j - 1] + cost // substitution
			});
		}
	}

	return dp[m][n];
}

// Find similar names from a set of candidates (returns empty string if no good match).
// Equally distant candidates are broken alphabetically.
inline std::string findSimilarName(const std::string& name, const std::unordered_set<std::string>& candidates) {
	std::string bestMatch;
	size_t bestDistance = SIZE_MAX;

	// Maximum distance threshold - larger names allow more errors
	const bool largeSet = candidates.size() > 8;
	size_t maxDistance = std::max(size_t(2), name.size() / 3);
	if (largeSet && name.size() <= 2) {
		maxDistance = 0;
	} else if (largeSet && name.size() <= 3) {
		maxDistance = 1;
	}
	auto lowered = [](std::string v) {
		for (char& ch : v) {
			ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
		}
		return v;
	};
	const std::string nameLower = lowered(name);

	auto isIdentifierLike = [](const std::string& s) {
		for (char ch : s) {
			const unsigned char c = static_cast<unsigned char>(ch);
			if (!std::isalnum(c) && c != '_') {
				return false;
			}
		}
		return true;
	};
	const bool nameIsIdentifier = isIdentifierLike(name);

	for (const auto& candidate : candidates) {
		// Skip if lengths are too different
		if (candidate.size() > name.size() * 2 || name.size() > candidate.size() * 2) {
			continue;
		}
		if (isIdentifierLike(candidate) != nameIsIdentifier) {
			continue;
		}

		size_t distance = levenshteinDistance(
				maxDistance == 0 ? nameLower : name, maxDistance == 0 ? lowered(candidate) : candidate);
		// Ties go to the alphabetically first candidate, so the suggestion does not depend on
		// the (unordered) container's iteration order
		const bool better = distance < bestDistance || (distance == bestDistance && candidate < bestMatch);
		if (better && distance <= maxDistance) {
			bestDistance = distance;
			bestMatch = candidate;
		}
	}

	return bestMatch;
}

// Find similar names from a map of candidates
template <typename T>
inline std::string findSimilarNameInMap(const std::string& name, const std::unordered_map<std::string, T>& candidates) {
	std::unordered_set<std::string> keys;
	for (const auto& pair : candidates) {
		keys.insert(pair.first);
	}
	return findSimilarName(name, keys);
}

// Find similar names from a C-style array of strings
inline std::string findSimilarNameInArray(const std::string& name, const char* const* arr, size_t count) {
	std::unordered_set<std::string> candidates;
	for (size_t i = 0; i < count; i++) {
		candidates.insert(arr[i]);
	}
	return findSimilarName(name, candidates);
}

// Find similar function name from user functions OR builtins
inline std::string findSimilarFunctionName(
		const std::string& name, const std::unordered_set<std::string>& userFunctions) {
	// First check user-defined functions
	std::string suggestion = findSimilarName(name, userFunctions);
	if (!suggestion.empty()) {
		return suggestion;
	}
	// Then check builtins
	return findSimilarNameInArray(name, BUILTIN_INSTRUCTIONS, BUILTIN_INSTRUCTION_COUNT);
}

// Check if two struct types are equivalent, considering merged modules
// For merged modules, "module::Struct" and "Struct" are equivalent
inline bool structTypesMatch(
		const std::string& actual, const std::string& expected, const std::unordered_set<std::string>& mergedModules) {
	// Direct match
	if (actual == expected) {
		return true;
	}

	// Check if expected is "module::Struct" and actual is "Struct" (or vice versa)
	size_t colonPos = expected.find("::");
	if (colonPos != std::string::npos) {
		std::string moduleName = expected.substr(0, colonPos);
		std::string structName = expected.substr(colonPos + 2);
		// If the module is merged and actual matches the unqualified struct name
		if (mergedModules.count(moduleName) > 0 && actual == structName) {
			return true;
		}
	}

	// Check the reverse: actual is "module::Struct", expected is "Struct"
	colonPos = actual.find("::");
	if (colonPos != std::string::npos) {
		std::string moduleName = actual.substr(0, colonPos);
		std::string structName = actual.substr(colonPos + 2);
		if (mergedModules.count(moduleName) > 0 && expected == structName) {
			return true;
		}
	}

	return false;
}

// ---- Generic type parameters at call sites ----------------------------------------------
//
// Type names are kept as the strings the programmer wrote (`[]T`, `fn(T -- T)`, `Box<T>`), so
// unification is structural recursion over those strings. A binding maps a type parameter to
// the concrete type name it was first unified with.

inline std::string typeBaseName(const std::string& t) {
	size_t p = t.find('<');
	return p == std::string::npos ? t : t.substr(0, p);
}

// Whether a type name denotes a `[]T`.
inline bool isArrayTypeName(const std::string& t) {
	return t.size() > 2 && t[0] == '[' && t[1] == ']';
}

// Whether `partial` is an array whose innermost element type is not known, `[]_` or `[][]_`,
// and `type` is an array it could turn out to be.
inline bool isPartialArrayOf(const std::string& partial, const std::string& type) {
	return isArrayTypeName(partial) && partial.ends_with("[]_") &&
		   type.starts_with(partial.substr(0, partial.size() - 1));
}

// A `[]T` handed to something that declared a raw `ptr`. The reason is the same wherever it is
// caught -- a call argument, a function output, a struct field -- so the wording is too.
inline std::string rawPtrArrayWhy(const std::string& actual) {
	return "expects a raw 'ptr' buffer but got '" + actual + "': an array points at its header, not at its elements";
}

// Why a value of a known type is not a `ptr`, which is raw memory only
inline std::string rawPtrWhy(const std::string& actual) {
	if (isArrayTypeName(actual)) {
		return rawPtrArrayWhy(actual);
	}
	if (actual.compare(0, 3, "fn(") == 0) {
		return "expects a raw 'ptr' but got the function value '" + actual + "': declare it as '" + actual + "'";
	}
	return "expects a raw 'ptr' but got '" + actual + "': a 'ptr' is raw memory; declare the type it holds";
}

// "Box<A, []B>" -> ["A", "[]B"]; top-level split on ',' respecting nested <> and ().
inline std::vector<std::string> typeArgsOf(const std::string& t) {
	std::vector<std::string> args;
	size_t open = t.find('<');
	if (open == std::string::npos || t.back() != '>') {
		return args;
	}
	std::string inner = t.substr(open + 1, t.size() - open - 2);
	int depth = 0;
	std::string cur;
	for (char c : inner) {
		if (c == '<' || c == '(') {
			depth++;
		} else if (c == '>' || c == ')') {
			depth--;
		}
		if (c == ',' && depth == 0) {
			args.push_back(cur);
			cur.clear();
		} else {
			cur += c;
		}
	}
	if (!cur.empty()) {
		args.push_back(cur);
	}
	for (auto& a : args) {
		size_t b = a.find_first_not_of(' ');
		size_t e = a.find_last_not_of(' ');
		a = b == std::string::npos ? "" : a.substr(b, e - b + 1);
	}
	return args;
}

// ["A", "[]B"] -> "<A,[]B>", "" for none: the spelling the parser gives a declared type
// (parseTypeArgumentList), since type names are compared as strings.
inline std::string typeArgListOf(const std::vector<std::string>& args) {
	if (args.empty()) {
		return "";
	}
	std::string list = "<";
	for (size_t i = 0; i < args.size(); i++) {
		list += (i > 0 ? "," : "") + args[i];
	}
	return list + ">";
}

// "fn(A B -- C D)" -> ins ["A","B"], outs ["C","D"]. Space-separated at top level.
inline bool splitFnType(const std::string& t, std::vector<std::string>& ins, std::vector<std::string>& outs) {
	if (t.size() < 5 || t.compare(0, 3, "fn(") != 0 || t.back() != ')') {
		return false;
	}
	std::string inner = t.substr(3, t.size() - 4);
	// The type's own `--`, not one inside a function type among its inputs
	size_t sep = std::string::npos;
	int parens = 0;
	for (size_t i = 0; i + 1 < inner.size() && sep == std::string::npos; i++) {
		if (inner[i] == '(') {
			parens++;
		} else if (inner[i] == ')') {
			parens--;
		} else if (parens == 0 && inner[i] == '-' && inner[i + 1] == '-') {
			sep = i;
		}
	}
	std::string left = sep == std::string::npos ? inner : inner.substr(0, sep);
	std::string right = sep == std::string::npos ? "" : inner.substr(sep + 2);
	auto split = [](const std::string& part, std::vector<std::string>& out) {
		int depth = 0;
		std::string cur;
		for (char c : part) {
			if (c == '<' || c == '(') {
				depth++;
			} else if (c == '>' || c == ')') {
				depth--;
			}
			if (c == ' ' && depth == 0) {
				if (!cur.empty()) {
					out.push_back(cur);
					cur.clear();
				}
			} else {
				cur += c;
			}
		}
		if (!cur.empty()) {
			out.push_back(cur);
		}
		// A parameter's name, `x:T`, documents it and is not part of its type
		for (auto& item : out) {
			// A ':' further in, `fn(x:T -- U)` or `Box<mod::T>`, belongs to what it is inside of
			size_t colon = item.find_first_of(":(<");
			if (colon != std::string::npos && colon > 0 && item[colon] == ':' && item.compare(colon, 2, "::") != 0 &&
					(std::isalpha(static_cast<unsigned char>(item[0])) || item[0] == '_')) {
				item = item.substr(colon + 1);
			}
		}
	};
	split(left, ins);
	split(right, outs);
	return true;
}

inline bool isTypeParamName(const std::string& t, const std::vector<std::string>& typeParams) {
	return std::find(typeParams.begin(), typeParams.end(), t) != typeParams.end();
}

// A stack type spelled as a Quadrate type (`i64`, `str`, ...). A type with no spelling gives
// `fallback`. A `ptr` could be an array, a struct or a string-like; callers that need the
// precise type pass `ptrName = fallback` so it counts as unknown rather than as `ptr`.
inline const char* qdTypeName(StackValueType t, const char* fallback, const char* ptrName = "ptr") {
	switch (t) {
	case StackValueType::INT:
		return "i64";
	case StackValueType::FLOAT:
		return "f64";
	case StackValueType::D128:
		return "d128";
	case StackValueType::STRING:
		return "str";
	case StackValueType::PTR:
		return ptrName;
	default:
		return fallback;
	}
}

// A function type's input or output list: some types, with an optional stack variable at the
// bottom -- `..a i64 str` -- that stands for however many values the caller has there.
struct StackList {
	std::string variable; // "..a", or "" when the list is exactly its types
	std::vector<std::string> types;
};

inline bool isStackVariableName(const std::string& t) {
	return t.size() > 2 && t[0] == '.' && t[1] == '.';
}

inline StackList stackListOf(std::vector<std::string> items) {
	StackList list;
	if (!items.empty() && isStackVariableName(items.front())) {
		list.variable = items.front();
		items.erase(items.begin());
	}
	list.types = std::move(items);
	return list;
}

inline std::string stackListText(const StackList& list) {
	std::string out = list.variable;
	for (const auto& t : list.types) {
		if (!out.empty()) {
			out += " ";
		}
		out += t;
	}
	return out;
}

inline StackList parseStackListText(const std::string& text) {
	std::vector<std::string> items;
	std::string current;
	for (char c : text) {
		if (c == ' ') {
			if (!current.empty()) {
				items.push_back(current);
				current.clear();
			}
		} else {
			current += c;
		}
	}
	if (!current.empty()) {
		items.push_back(current);
	}
	return stackListOf(std::move(items));
}

// A stack variable the unifier may bind: the one every plain function type has implicitly
// (`..~n`), or one of the callee's own, renamed at the call (`..^a`). Any other is the caller's
// own, which stands for values it does not know, and matches only itself.
inline bool isBindableStackVariable(const std::string& v) {
	return v.size() > 2 && v[0] == '.' && v[1] == '.' && (v[2] == '~' || v[2] == '^');
}

// A fresh implicit stack variable, for a function type that does not write one
inline std::string freshStackVariable() {
	static unsigned counter = 0;
	return "..~" + std::to_string(++counter);
}

// A list with each bound stack variable at its bottom replaced by what it is bound to
inline StackList resolveStackList(StackList list, const std::map<std::string, std::string>& bindings) {
	for (int guard = 0; guard < 64 && !list.variable.empty(); guard++) {
		auto it = bindings.find(list.variable);
		if (it == bindings.end()) {
			break;
		}
		StackList bound = parseStackListText(it->second);
		bound.types.insert(bound.types.end(), list.types.begin(), list.types.end());
		list = std::move(bound);
	}
	return list;
}

// Renames the callee's own stack variables, `..a` to `..^a`, so they cannot be confused with
// the caller's, which may be spelled the same
inline std::string renameCalleeStackVariables(const std::string& t, const std::vector<std::string>& variables) {
	if (variables.empty() || t.find("..") == std::string::npos) {
		return t;
	}
	std::string out;
	size_t i = 0;
	while (i < t.size()) {
		if (t.compare(i, 2, "..") == 0) {
			size_t j = i + 2;
			while (j < t.size() && (std::isalnum(static_cast<unsigned char>(t[j])) || t[j] == '_')) {
				j++;
			}
			const std::string name = t.substr(i, j - i);
			if (std::find(variables.begin(), variables.end(), name) != variables.end()) {
				out += "..^" + name.substr(2);
			} else {
				out += name;
			}
			i = j;
		} else {
			out += t[i++];
		}
	}
	return out;
}

inline bool unifyTypeName(const std::string& expected, const std::string& actual,
		const std::vector<std::string>& typeParams, std::map<std::string, std::string>& bindings,
		const std::unordered_set<std::string>& mergedModules,
		const std::function<std::string(const std::string&)>& canon, std::string& why, bool strict = false);

// Unify two lists of a function type, binding stack variables and type parameters. The tops are
// matched type by type; whatever is left on one side is bound to the other side's stack
// variable, which therefore has to be one the unifier may bind.
inline bool unifyStackLists(StackList a, StackList b, const std::vector<std::string>& typeParams,
		std::map<std::string, std::string>& bindings, const std::unordered_set<std::string>& mergedModules,
		const std::function<std::string(const std::string&)>& canon, std::string& why) {
	a = resolveStackList(std::move(a), bindings);
	b = resolveStackList(std::move(b), bindings);
	while (!a.types.empty() && !b.types.empty()) {
		if (!unifyTypeName(a.types.back(), b.types.back(), typeParams, bindings, mergedModules, canon, why, true)) {
			return false;
		}
		a.types.pop_back();
		b.types.pop_back();
	}
	if (a.types.empty() && b.types.empty() && a.variable == b.variable) {
		return true;
	}
	auto bind = [&](const StackList& to, const StackList& from) {
		if (!isBindableStackVariable(to.variable) || !to.types.empty()) {
			return false;
		}
		if (from.variable == to.variable && from.types.empty()) {
			return true;
		}
		bindings[to.variable] = stackListText(from);
		return true;
	};
	if (bind(a, b) || bind(b, a)) {
		return true;
	}
	why = "the stack '" + stackListText(a) + "' does not match '" + stackListText(b) + "'";
	return false;
}

// Unify a declared type `expected` with an argument's type `actual` ("" when unknown), binding
// type parameters into `bindings`. Returns false on a mismatch; `why` then explains it.
// `canon` maps a struct name to its canonical spelling -- an unqualified name that refers to a
// module's struct becomes `module::Name` -- so `Flag` declared in a caller that did `use flag`
// unifies with the `flag::Flag` a value actually carries.
inline bool unifyTypeName(const std::string& expected, const std::string& actual,
		const std::vector<std::string>& typeParams, std::map<std::string, std::string>& bindings,
		const std::unordered_set<std::string>& mergedModules,
		const std::function<std::string(const std::string&)>& canon, std::string& why, bool strict) {
	if (expected.empty() || expected == "any" || actual.empty() || expected == "_" || actual == "_") {
		// The declaration accepts anything, or nothing is known about the argument. `_` is the
		// type of an inferred `fn { }`'s input or result that its body does not fix. It leaves a
		// type parameter as unknown, until a later argument says what it is.
		if (actual == "_" && isTypeParamName(expected, typeParams)) {
			bindings.emplace(expected, actual);
		}
		return true;
	}
	if (expected == "ptr") {
		// A `ptr` is raw memory: an address the program allocated or was given, with nothing
		// counted behind it. A value of any other known type is refused -- a struct, an array, a
		// string or a function value is a counted object, and once it went through a `ptr` the
		// runtime had to search its registries to find out what it was again. An array was the
		// first to be refused, for pointing at its header rather than its elements.
		if (actual == "ptr") {
			return true;
		}
		why = rawPtrWhy(actual);
		return false;
	}
	if (!strict && actual == "any") {
		// The argument's type is not known well enough to check. This applies only where the check
		// started -- nested, `any` is a real element type, so an empty `[]` literal (`[]any`) does
		// not satisfy a declared `[]i64`. It also does not apply to a field initializer, which is a
		// definite assignment rather than a value of unknown provenance.
		return true;
	}
	if (!strict && actual == "ptr") {
		// Raw memory is no struct, array or function value: nothing says that what is behind it has
		// a count to move. `null` is not tracked as `ptr` but as unknown, and was let through above.
		if (isTypeParamName(expected, typeParams) || canon(expected) == "ptr") {
			return true;
		}
		why = "expects type '" + expected + "' but got a raw 'ptr'";
		return false;
	}
	if (isTypeParamName(expected, typeParams)) {
		auto it = bindings.find(expected);
		if (it == bindings.end()) {
			bindings[expected] = actual;
			return true;
		}
		if (it->second == "_" || isPartialArrayOf(it->second, actual)) {
			it->second = actual;
			return true;
		}
		if (isPartialArrayOf(actual, it->second)) {
			return true;
		}
		if (it->second == actual || canon(it->second) == canon(actual) ||
				structTypesMatch(actual, it->second, mergedModules)) {
			return true;
		}
		why = "type parameter " + expected + " is '" + it->second + "' from an earlier argument, but this one is '" +
			  actual + "'";
		return false;
	}
	// An alias of a type with parts of its own -- `type SBox = Box<str>` -- is compared by them.
	// The array, function and generic cases below read the parts out of the name, so an alias
	// matched none of them.
	auto expandAlias = [&](const std::string& name) {
		if (name.find_first_of("<[(") != std::string::npos) {
			return name;
		}
		std::string target = canon(name);
		return target.find_first_of("<[(") != std::string::npos ? target : name;
	};
	const std::string expandedExpected = expandAlias(expected), expandedActual = expandAlias(actual);
	if (expandedExpected != expected || expandedActual != actual) {
		if (expected == actual) {
			return true;
		}
		if (!unifyTypeName(expandedExpected, expandedActual, typeParams, bindings, mergedModules, canon, why, strict)) {
			if (why.compare(0, 14, "type parameter") != 0) {
				why = "expects type '" + expected + "' but got '" + actual + "'";
			}
			return false;
		}
		return true;
	}
	bool expArr = isArrayTypeName(expected);
	bool actArr = isArrayTypeName(actual);
	if (expArr || actArr) {
		if (!(expArr && actArr)) {
			why = "expects type '" + expected + "' but got '" + actual + "'";
			return false;
		}
		if (!unifyTypeName(
					expected.substr(2), actual.substr(2), typeParams, bindings, mergedModules, canon, why, true)) {
			if (why.compare(0, 14, "type parameter") != 0) {
				why = "expects type '" + expected + "' but got '" + actual + "'";
			}
			return false;
		}
		return true;
	}
	bool expFn = expected.compare(0, 3, "fn(") == 0;
	bool actFn = actual.compare(0, 3, "fn(") == 0;
	if (expFn || actFn) {
		std::vector<std::string> ei, eo, ai, ao;
		if (expFn && actFn && splitFnType(expected, ei, eo) && splitFnType(actual, ai, ao)) {
			StackList expIn = stackListOf(ei), expOut = stackListOf(eo);
			StackList actIn = stackListOf(ai), actOut = stackListOf(ao);
			const bool variables = !expIn.variable.empty() || !expOut.variable.empty() || !actIn.variable.empty() ||
								   !actOut.variable.empty();
			if (variables) {
				// A function type with no stack variable has one implicitly, the same for its
				// inputs and its outputs: `fn(T -- U)` leaves the rest of the stack as it was
				if (expIn.variable.empty() && expOut.variable.empty()) {
					expIn.variable = expOut.variable = freshStackVariable();
				}
				if (actIn.variable.empty() && actOut.variable.empty()) {
					actIn.variable = actOut.variable = freshStackVariable();
				}
				if (!unifyStackLists(expIn, actIn, typeParams, bindings, mergedModules, canon, why) ||
						!unifyStackLists(expOut, actOut, typeParams, bindings, mergedModules, canon, why)) {
					why = "expects type '" + expected + "' but got '" + actual + "': " + why;
					return false;
				}
				return true;
			}
		}
		if (!(expFn && actFn) || !splitFnType(expected, ei, eo) || !splitFnType(actual, ai, ao) ||
				ei.size() != ai.size() || eo.size() != ao.size()) {
			why = "expects type '" + expected + "' but got '" + actual + "'";
			return false;
		}
		for (size_t i = 0; i < ei.size(); i++) {
			if (!unifyTypeName(ei[i], ai[i], typeParams, bindings, mergedModules, canon, why, true)) {
				if (why.compare(0, 14, "type parameter") != 0) {
					why = "expects type '" + expected + "' but got '" + actual + "'";
				}
				return false;
			}
		}
		for (size_t i = 0; i < eo.size(); i++) {
			if (!unifyTypeName(eo[i], ao[i], typeParams, bindings, mergedModules, canon, why, true)) {
				if (why.compare(0, 14, "type parameter") != 0) {
					why = "expects type '" + expected + "' but got '" + actual + "'";
				}
				return false;
			}
		}
		return true;
	}
	std::string expBase = canon(typeBaseName(expected));
	std::string actBase = canon(typeBaseName(actual));
	if (actBase != expBase && !structTypesMatch(actBase, expBase, mergedModules)) {
		why = "expects type '" + expected + "' but got '" + actual + "'";
		return false;
	}
	std::vector<std::string> ea = typeArgsOf(expected), aa = typeArgsOf(actual);
	if (aa.empty() && !ea.empty()) {
		// Built without type arguments, a generic struct's fields take any value, so it is no
		// `Box<i64>` whatever they hold now
		why = "expects type '" + expected + "' but got '" + actual + "'";
		return false;
	}
	for (size_t i = 0; i < ea.size() && i < aa.size(); i++) {
		if (!unifyTypeName(ea[i], aa[i], typeParams, bindings, mergedModules, canon, why, true)) {
			if (why.compare(0, 14, "type parameter") != 0) {
				why = "expects type '" + expected + "' but got '" + actual + "'";
			}
			return false;
		}
	}
	return true;
}

// Replace every whole-identifier occurrence of a bound type parameter in `t`.
inline std::string substituteTypeParams(const std::string& t, const std::map<std::string, std::string>& bindings) {
	if (bindings.empty()) {
		return t;
	}
	std::string out;
	size_t i = 0;
	while (i < t.size()) {
		char c = t[i];
		if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
			size_t j = i;
			while (j < t.size() && (std::isalnum(static_cast<unsigned char>(t[j])) || t[j] == '_')) {
				j++;
			}
			std::string ident = t.substr(i, j - i);
			auto it = bindings.find(ident);
			out += it != bindings.end() ? it->second : ident;
			i = j;
		} else {
			out += c;
			i++;
		}
	}
	return out;
}

#endif // QD_QC_SEMANTIC_VALIDATOR_INTERNAL_H
