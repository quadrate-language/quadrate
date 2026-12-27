// Navigation handlers for QuadrateLSP
// Split from main.cc for maintainability

#include "lsp_impl.h"
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <quadrate/cli/file_utils.h>
#include <quadrate/qc/ast.h>
#include <quadrate/qc/ast_node_anonymous_function.h>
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
#include <quadrate/qc/ast_node_struct.h>
#include <quadrate/qc/ast_node_struct_construction.h>
#include <quadrate/qc/ast_node_struct_declaration.h>
#include <quadrate/qc/ast_node_struct_field.h>
#include <quadrate/qc/ast_node_type_alias.h>
#include <quadrate/qc/ast_node_use.h>
#include <sstream>

static bool isIdentifierChar(char c) {
	return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}

static size_t offsetOfPosition(const std::string& text, size_t line, size_t column) {
	size_t lineStart = 0;
	for (size_t i = 0; i < line; i++) {
		size_t newline = text.find('\n', lineStart);
		if (newline == std::string::npos) {
			return text.size();
		}
		lineStart = newline + 1;
	}
	return std::min(lineStart + column, text.size());
}

static void positionOfOffset(const std::string& text, size_t offset, size_t& line, size_t& column) {
	line = 0;
	size_t lineStart = 0;
	for (size_t i = 0; i < offset && i < text.size(); i++) {
		if (text[i] == '\n') {
			line++;
			lineStart = i + 1;
		}
	}
	column = offset - lineStart;
}

// `text` with its comments blanked out, every other byte where it was. The searches below step from a
// declaration's type back to its name, and a comment may stand anywhere between the two.
static std::string withoutComments(const std::string& text) {
	std::string blanked = text;
	size_t depth = 0; // of nested block comments
	bool inString = false;
	bool inLineComment = false;
	for (size_t i = 0; i < text.size(); i++) {
		if (text[i] == '\n') {
			inLineComment = false;
		} else if (inLineComment) {
			blanked[i] = ' ';
		} else if (inString) {
			if (text[i] == '\\') {
				i++;
			} else if (text[i] == '"') {
				inString = false;
			}
		} else if (text.compare(i, 2, "/*") == 0 || (depth > 0 && text.compare(i, 2, "*/") == 0)) {
			depth = text[i] == '/' ? depth + 1 : depth - 1;
			blanked[i] = blanked[i + 1] = ' ';
			i++;
		} else if (depth > 0) {
			blanked[i] = ' ';
		} else if (text.compare(i, 2, "//") == 0) {
			inLineComment = true;
			blanked[i] = ' ';
		} else if (text[i] == '"') {
			inString = true;
		}
	}
	return blanked;
}

static size_t lineEndOfOffset(const std::string& text, size_t offset) {
	size_t end = text.find('\n', offset);
	return end == std::string::npos ? text.size() : end;
}

bool nameAtOffset(const std::string& text, size_t offset, const std::string& name) {
	if (name.empty() || offset + name.size() > text.size() || text.compare(offset, name.size(), name) != 0) {
		return false;
	}
	bool startOk = offset == 0 || !isIdentifierChar(text[offset - 1]);
	bool endOk = offset + name.size() >= text.size() || !isIdentifierChar(text[offset + name.size()]);
	return startOk && endOk;
}

static size_t findNameForward(const std::string& text, const std::string& name, size_t from, size_t limit) {
	size_t pos = text.find(name, from);
	while (pos != std::string::npos && pos + name.size() <= limit) {
		if (nameAtOffset(text, pos, name)) {
			return pos;
		}
		pos = text.find(name, pos + 1);
	}
	return std::string::npos;
}

// Back from the last token of a type to the nearest `name:`, stepping over the parentheses of a
// function type, whose own parameters may have the same name.
static size_t findNameBeforeColon(const std::string& text, size_t typeOffset, const std::string& name) {
	size_t depth = 0;
	for (size_t pos = std::min(typeOffset + 1, text.size()); pos-- > 0;) {
		if (text[pos] == ')') {
			depth++;
		} else if (text[pos] == '(') {
			if (depth == 0) {
				break;
			}
			depth--;
		} else if (text[pos] == '{' || text[pos] == '}') {
			break;
		} else if (depth == 0 && nameAtOffset(text, pos, name)) {
			size_t colon = text.find_first_not_of(" \t\r\n", pos + name.size());
			if (colon != std::string::npos && text[colon] == ':' && text.compare(colon, 2, "::") != 0) {
				return pos;
			}
		}
	}
	return std::string::npos;
}

bool lspFindDeclaredName(const std::string& source, size_t& line, size_t& column, const std::string& name) {
	constexpr const char* SPACE = " \t\r\n";
	const std::string text = withoutComments(source);
	const size_t start = offsetOfPosition(text, line, column);
	if (start >= text.size()) {
		return false;
	}

	if (text.compare(start, 2, "->") == 0) {
		const size_t pos = text.find_first_not_of(SPACE, start + 2);
		if (pos == std::string::npos || !nameAtOffset(text, pos, name)) {
			return false;
		}
		positionOfOffset(text, pos, line, column);
		return true;
	}

	// Back from the type to the nearest `name:`, stepping over the parentheses of a function type
	size_t depth = 0;
	for (size_t pos = start + 1; pos-- > 0;) {
		if (text[pos] == ')') {
			depth++;
		} else if (text[pos] == '(') {
			if (depth == 0) {
				return false;
			}
			depth--;
		} else if (text[pos] == '{' || text[pos] == '}') {
			return false;
		} else if (depth == 0 && nameAtOffset(text, pos, name)) {
			const size_t colon = text.find_first_not_of(SPACE, pos + name.size());
			if (colon != std::string::npos && text[colon] == ':' && text.compare(colon, 2, "::") != 0) {
				positionOfOffset(text, pos, line, column);
				return true;
			}
		}
	}
	return false;
}

static size_t findNameOnLine(const std::string& text, size_t offset, const std::string& name) {
	if (nameAtOffset(text, offset, name)) {
		return offset;
	}
	size_t lineStart = text.rfind('\n', offset == 0 ? 0 : offset - 1);
	lineStart = (lineStart == std::string::npos || offset == 0) ? 0 : lineStart + 1;
	size_t lineEnd = lineEndOfOffset(text, offset);
	size_t found = findNameForward(text, name, offset, lineEnd);
	if (found == std::string::npos) {
		found = findNameForward(text, name, lineStart, lineEnd);
	}
	return found;
}

// Indexes in `type`, a type as the parser spells it, where `name` is a type: not the name of a function
// type's parameter, a stack variable, a module, or another module's type of that name.
static std::vector<size_t> typeNameIndexes(const std::string& type, const std::string& name) {
	std::vector<size_t> indexes;
	for (size_t pos = findNameForward(type, name, 0, type.size()); pos != std::string::npos;
			pos = findNameForward(type, name, pos + 1, type.size())) {
		const size_t end = pos + name.size();
		const std::string before = type.substr(pos < 2 ? 0 : pos - 2, pos < 2 ? pos : 2);
		if (before != "::" && before != ".." && (end >= type.size() || type[end] != ':')) {
			indexes.push_back(pos);
		}
	}
	return indexes;
}

// Byte offsets of the uses of `name` in the type whose last token is at `lastToken`. The parser's
// spelling `type` differs from the source only in spaces and commas, so the two are walked back together.
static std::vector<size_t> typeNameOffsets(
		const std::string& text, size_t lastToken, const std::string& type, const std::string& name) {
	const std::vector<size_t> indexes = typeNameIndexes(type, name);
	std::vector<size_t> offsets;
	if (indexes.empty() || lastToken >= text.size()) {
		return offsets;
	}
	auto isFiller = [](char c) { return c == ',' || std::isspace(static_cast<unsigned char>(c)); };
	size_t pos = lastToken + 1;
	while (isIdentifierChar(text[lastToken]) && pos < text.size() && isIdentifierChar(text[pos])) {
		pos++;
	}
	for (size_t i = type.size(); i-- > 0;) {
		if (isFiller(type[i])) {
			continue;
		}
		while (pos > 0 && isFiller(text[pos - 1])) {
			pos--;
		}
		if (pos == 0 || text[--pos] != type[i]) {
			break;
		}
		if (std::binary_search(indexes.begin(), indexes.end(), i)) {
			offsets.push_back(pos);
		}
	}
	return offsets;
}

// The `<...>` of a construction, spelled as the parser spells a type's; empty without type arguments
static std::string typeArgumentList(const Qd::AstNodeStructConstruction* construction) {
	std::string list;
	for (const std::string& typeArg : construction->typeArgs()) {
		list += (list.empty() ? "<" : ",") + typeArg;
	}
	return list.empty() ? list : list + ">";
}

// Offset of the '>' that closes the first '<' at or after `from`
static size_t findTypeArgumentsEnd(const std::string& text, size_t from) {
	size_t depth = 0;
	for (size_t pos = text.find('<', from); pos < text.size(); pos++) {
		if (text[pos] == '<') {
			depth++;
		} else if (text[pos] == '>' && --depth == 0) {
			return pos;
		}
	}
	return std::string::npos;
}

// Byte offsets of each `{name}`, or with `scoped` of the `name` in each `{module::name}`, of the interpolated
// string whose opening quote is at `quote`. The parser records all that the string expands to at the quote.
static std::vector<size_t> interpolatedNameOffsets(
		const std::string& text, size_t quote, const std::string& name, bool scoped) {
	const bool afterScope = scoped && name.find("::") == std::string::npos;
	std::vector<size_t> offsets;
	for (size_t pos = quote + 1; pos < text.size() && text[pos] != '"'; pos++) {
		if (text[pos] == '\\') {
			pos++;
		} else if (text[pos] == '{') {
			const size_t end = text.find('}', pos);
			if (end == std::string::npos) {
				break;
			}
			const std::string expression = text.substr(pos + 1, end - pos - 1);
			const size_t separator = expression.find("::");
			const size_t start = afterScope && separator != std::string::npos ? separator + 2 : 0;
			if ((!afterScope || start > 0) && expression.compare(start, std::string::npos, name) == 0) {
				offsets.push_back(pos + 1 + start);
			}
			pos = end;
		}
	}
	return offsets;
}

// Byte offsets of every place `node` spells `name`, from the node's recorded
// position. Declarations of parameters and struct fields are recorded at the
// last token of the type, so their names are searched for backwards from there.
// With `local`, `name` is a local's or parameter's, and a type of that name is something else.
static std::vector<std::pair<size_t, bool>> nodeNameOffsets(
		const std::string& text, Qd::IAstNode* node, const std::string& name, bool local = false) {
	std::vector<std::pair<size_t, bool>> offsets;
	if (!node || node->line() == 0) {
		return offsets;
	}
	size_t base = offsetOfPosition(text, node->line() - 1, node->column() > 0 ? node->column() - 1 : 0);
	auto add = [&](size_t offset, bool declaration) {
		if (offset != std::string::npos) {
			offsets.push_back({offset, declaration});
		}
	};
	auto addAt = [&](size_t line, size_t column, bool declaration) {
		const size_t offset = line > 0 ? offsetOfPosition(text, line - 1, column - 1) : text.size();
		if (nameAtOffset(text, offset, name)) {
			add(offset, declaration);
		}
	};
	auto addTypeUses = [&](size_t lastToken, const std::string& type) {
		for (size_t offset : typeNameOffsets(text, lastToken, type, name)) {
			add(offset, false);
		}
	};

	switch (node->type()) {
	case Qd::IAstNode::Type::FUNCTION_DECLARATION: {
		Qd::AstNodeFunctionDeclaration* func = static_cast<Qd::AstNodeFunctionDeclaration*>(node);
		if (local && func->hasReceiver() && func->receiverName() == name) {
			size_t offset = offsetOfPosition(text, func->receiverLine() - 1, func->receiverColumn() - 1);
			add(findNameOnLine(text, offset, name), true);
			break;
		}
		if (func->name() == name) {
			add(findNameOnLine(text, base, name), true);
		}
		// A module's type is not matched, so the type is the one token at its position
		if (!local && func->receiverTypeLine() > 0) {
			addTypeUses(offsetOfPosition(text, func->receiverTypeLine() - 1, func->receiverTypeColumn() - 1),
					func->receiverType());
		}
		break;
	}
	case Qd::IAstNode::Type::STRUCT_DECLARATION:
	case Qd::IAstNode::Type::ENUM_DECLARATION:
		add(findNameOnLine(text, base, name), true);
		break;
	case Qd::IAstNode::Type::CONSTANT_DECLARATION: {
		Qd::AstNodeConstant* constant = static_cast<Qd::AstNodeConstant*>(node);
		addAt(constant->nameLine(), constant->nameColumn(), true);
		break;
	}
	case Qd::IAstNode::Type::FOR_STATEMENT: {
		Qd::AstNodeForStatement* loop = static_cast<Qd::AstNodeForStatement*>(node);
		addAt(loop->iteratorLine(), loop->iteratorColumn(), true);
		break;
	}
	case Qd::IAstNode::Type::FUNCTION_POINTER_REFERENCE: {
		// Recorded at the `&`
		const size_t offset = text.find_first_not_of(" \t\r\n", base + 1);
		if (offset != std::string::npos && nameAtOffset(text, offset, name)) {
			add(offset, false);
		}
		break;
	}
	case Qd::IAstNode::Type::LOCAL:
		add(findNameForward(text, name, base, lineEndOfOffset(text, base)), true);
		break;
	case Qd::IAstNode::Type::VARIABLE_DECLARATION: {
		Qd::AstNodeParameter* param = static_cast<Qd::AstNodeParameter*>(node);
		if (local) {
			add(findNameBeforeColon(text, base, name), true);
		} else {
			addTypeUses(base, param->typeString());
		}
		break;
	}
	case Qd::IAstNode::Type::STRUCT_FIELD: {
		Qd::AstNodeStructField* field = static_cast<Qd::AstNodeStructField*>(node);
		if (field->name() == name) {
			add(findNameBeforeColon(text, base, name), true);
		}
		addTypeUses(base, field->typeName());
		break;
	}
	case Qd::IAstNode::Type::TYPE_ALIAS_DECLARATION: {
		Qd::AstNodeTypeAlias* alias = static_cast<Qd::AstNodeTypeAlias*>(node);
		addAt(alias->nameLine(), alias->nameColumn(), true);
		addTypeUses(base, alias->targetType());
		break;
	}
	case Qd::IAstNode::Type::GLOBAL_VAR_DECLARATION: {
		Qd::AstNodeGlobalVar* var = static_cast<Qd::AstNodeGlobalVar*>(node);
		addAt(var->nameLine(), var->nameColumn(), true);
		if (var->sourceExpr() == name) { // A constant, which has no node of its own
			addAt(var->line(), var->column(), false);
		}
		if (var->typeLine() > 0) {
			addTypeUses(offsetOfPosition(text, var->typeLine() - 1, var->typeColumn() - 1), var->typeName());
		}
		break;
	}
	case Qd::IAstNode::Type::ARRAY_LITERAL: {
		Qd::AstNodeArrayLiteral* array = static_cast<Qd::AstNodeArrayLiteral*>(node);
		if (array->elementTypeLine() > 0) {
			addTypeUses(offsetOfPosition(text, array->elementTypeLine() - 1, array->elementTypeColumn() - 1),
					array->elementType());
		}
		break;
	}
	case Qd::IAstNode::Type::STRUCT_CONSTRUCTION: {
		Qd::AstNodeStructConstruction* construction = static_cast<Qd::AstNodeStructConstruction*>(node);
		if (construction->structName() == name) {
			add(findNameOnLine(text, base, name), false);
		}
		const std::string typeArgs = typeArgumentList(construction);
		if (!typeNameIndexes(typeArgs, name).empty()) {
			addTypeUses(findTypeArgumentsEnd(text, base), typeArgs);
		}
		size_t searchFrom = base + construction->structName().size();
		for (const auto& fieldInit : construction->fieldInits()) {
			if (fieldInit.fieldName != name) {
				continue;
			}
			size_t pos = findNameForward(text, name, searchFrom, text.size());
			while (pos != std::string::npos) {
				size_t after = pos + name.size();
				while (after < text.size() && (text[after] == ' ' || text[after] == '\t')) {
					after++;
				}
				if (after < text.size() && (text[after] == '=' || text[after] == ':')) {
					break;
				}
				pos = findNameForward(text, name, pos + 1, text.size());
			}
			add(pos, false);
			if (pos != std::string::npos) {
				searchFrom = pos + name.size();
			}
		}
		break;
	}
	case Qd::IAstNode::Type::SCOPED_IDENTIFIER: {
		if (base < text.size() && text[base] == '"') {
			for (size_t offset : interpolatedNameOffsets(text, base, name, true)) {
				add(offset, false);
			}
		} else if (name.find("::") != std::string::npos) {
			add(findNameOnLine(text, base, name), false);
		} else {
			size_t separator = text.find("::", base);
			if (separator != std::string::npos && separator < lineEndOfOffset(text, base) &&
					nameAtOffset(text, separator + 2, name)) {
				add(separator + 2, false);
			}
		}
		break;
	}
	default:
		if (base < text.size() && text[base] == '"') {
			for (size_t offset : interpolatedNameOffsets(text, base, name, false)) {
				add(offset, false);
			}
			break;
		}
		add(findNameOnLine(text, base, name), false);
		break;
	}
	return offsets;
}

std::vector<NameOccurrence> QuadrateLSP::nameOccurrences(
		const std::string& text, const std::vector<Qd::IAstNode*>& nodes, const std::string& name, bool local) {
	std::map<size_t, bool> byOffset;
	const std::string code = withoutComments(text);
	for (Qd::IAstNode* node : nodes) {
		for (const auto& [offset, declaration] : nodeNameOffsets(code, node, name, local)) {
			byOffset[offset] = byOffset[offset] || declaration;
		}
	}
	std::vector<NameOccurrence> occurrences;
	for (const auto& [offset, declaration] : byOffset) {
		NameOccurrence occurrence;
		positionOfOffset(text, offset, occurrence.line, occurrence.column);
		occurrence.length = name.size();
		occurrence.declaration = declaration;
		occurrences.push_back(occurrence);
	}
	return occurrences;
}

static bool occurrenceContains(const NameOccurrence& occurrence, size_t line, size_t character) {
	return occurrence.line == line && occurrence.column <= character &&
		   character <= occurrence.column + occurrence.length;
}

std::vector<NameOccurrence> QuadrateLSP::findNameOccurrences(const std::string& uri, const std::string& text,
		Qd::IAstNode* root, const std::string& word, size_t line, size_t character, bool* isLocal) {
	const std::vector<std::vector<Qd::IAstNode*>> groups =
			nameGroups(root, word, [&] { return isGlobalInOtherFile(uri, word); });
	for (size_t i = 1; i < groups.size(); i++) {
		std::vector<NameOccurrence> occurrences = nameOccurrences(text, groups[i], word, true);
		if (std::any_of(occurrences.begin(), occurrences.end(), [&](const NameOccurrence& occurrence) {
				return occurrenceContains(occurrence, line, character);
			})) {
			if (isLocal) {
				*isLocal = true;
			}
			return occurrences;
		}
	}
	if (isLocal) {
		*isLocal = false;
	}
	return nameOccurrences(text, groups[0], word, false);
}

// Whether `node`, of a local's group, binds the name. The names of outputs, and of a `fn`'s inputs, are
// documentation.
static bool bindsLocal(Qd::IAstNode* node) {
	if (node->type() != Qd::IAstNode::Type::VARIABLE_DECLARATION) {
		return true;
	}
	if (static_cast<Qd::AstNodeParameter*>(node)->isOutput()) {
		return false;
	}
	Qd::IAstNode* func = node->parent();
	if (func && func->type() == Qd::IAstNode::Type::FUNCTION_DECLARATION) {
		return !static_cast<Qd::AstNodeFunctionDeclaration*>(func)->isStack();
	}
	if (func && func->type() == Qd::IAstNode::Type::ANONYMOUS_FUNCTION) {
		return !static_cast<Qd::AstNodeAnonymousFunction*>(func)->isStack();
	}
	return true;
}

static json_t* makeLocationAt(const std::string& uri, size_t line, size_t column, size_t length) {
	json_t* location = json_object();
	json_object_set_new(location, "uri", json_string(uri.c_str()));
	json_object_set_new(location, "range", lspMakeRange(line, column, line, column + length));
	return location;
}

json_t* QuadrateLSP::findLocalDefinition(const std::string& uri, const std::string& text, Qd::IAstNode* root,
		const std::string& word, size_t line, size_t character) {
	const std::vector<std::vector<Qd::IAstNode*>> groups =
			nameGroups(root, word, [&] { return isGlobalInOtherFile(uri, word); });
	for (size_t i = 1; i < groups.size(); i++) {
		const std::vector<NameOccurrence> occurrences = nameOccurrences(text, groups[i], word, true);
		const auto target = std::find_if(occurrences.begin(), occurrences.end(),
				[&](const NameOccurrence& occurrence) { return occurrenceContains(occurrence, line, character); });
		if (target == occurrences.end()) {
			continue;
		}
		if (target->declaration) {
			return makeLocationAt(uri, target->line, target->column, target->length);
		}

		// A `->` may bind the name again, so the nearest declaration before the use is the one
		std::vector<Qd::IAstNode*> bindings;
		std::copy_if(groups[i].begin(), groups[i].end(), std::back_inserter(bindings), bindsLocal);
		json_t* result = json_null();
		for (const NameOccurrence& occurrence : nameOccurrences(text, bindings, word, true)) {
			const bool before = occurrence.line < target->line ||
								(occurrence.line == target->line && occurrence.column < target->column);
			if (occurrence.declaration && before) {
				json_decref(result);
				result = makeLocationAt(uri, occurrence.line, occurrence.column, occurrence.length);
			}
		}
		return result;
	}
	return json_null();
}

json_t* QuadrateLSP::makeNameLocation(
		const std::string& uri, const std::string& text, Qd::IAstNode* node, const std::string& name) {
	size_t line = (node && node->line() > 0) ? node->line() - 1 : 0;
	size_t column = 0;
	const bool local = node && node->type() == Qd::IAstNode::Type::VARIABLE_DECLARATION;
	for (const auto& [offset, declaration] : nodeNameOffsets(withoutComments(text), node, name, local)) {
		if (declaration) {
			positionOfOffset(text, offset, line, column);
			break;
		}
	}
	return makeLocationAt(uri, line, column, name.size());
}

json_t* QuadrateLSP::makeNameLocationAt(
		const std::string& uri, const std::string& text, size_t line, size_t column, const std::string& name) {
	size_t lspLine = line > 0 ? line - 1 : 0;
	size_t lspColumn = 0;
	size_t found = findNameOnLine(text, offsetOfPosition(text, lspLine, column > 0 ? column - 1 : 0), name);
	if (found != std::string::npos) {
		positionOfOffset(text, found, lspLine, lspColumn);
	}
	return makeLocationAt(uri, lspLine, lspColumn, name.size());
}

static Qd::IAstNode* findGlobalVar(Qd::IAstNode* root, const std::string& name) {
	const auto& children = root->children();
	const auto found = std::find_if(children.begin(), children.end(), [&](Qd::IAstNode* child) {
		return child && child->type() == Qd::IAstNode::Type::GLOBAL_VAR_DECLARATION &&
			   static_cast<Qd::AstNodeGlobalVar*>(child)->name() == name;
	});
	return found == children.end() ? nullptr : *found;
}

QuadrateLSP::ProgramFacts QuadrateLSP::extractProgramFacts(const std::string& text) {
	ProgramFacts facts;
	facts.declaresMain = Qd::declaresMain(text.c_str());
	SourceAst ast;
	Qd::IAstNode* root = ast.generate(text.c_str(), false, nullptr);
	if (!root) {
		return facts;
	}
	facts.imports = qdcli::qdFileImports(root);
	for (Qd::IAstNode* child : root->children()) {
		if (child && child->type() == Qd::IAstNode::Type::GLOBAL_VAR_DECLARATION) {
			facts.globals.insert(static_cast<Qd::AstNodeGlobalVar*>(child)->name());
		}
	}
	return facts;
}

const QuadrateLSP::ProgramFacts& QuadrateLSP::programFactsOf(const std::string& uri) {
	const ProgramFacts*& found = lookups_.facts[uri];
	if (found) {
		return *found;
	}
	const auto document = documents_.find(uri);
	if (document != documents_.end()) {
		auto known = documentFacts_.find(uri);
		if (known == documentFacts_.end()) {
			known = documentFacts_.emplace(uri, extractProgramFacts(document->second)).first;
		}
		found = &known->second;
		return *found;
	}

	const std::string path = lspUriToPath(uri);
	try {
		// Read before the text, so a write in between is picked up by the next request
		const auto modified = std::filesystem::last_write_time(path);
		const auto size = std::filesystem::file_size(path);
		auto known = fileFacts_.find(path);
		if (known == fileFacts_.end() || known->second.modified != modified || known->second.size != size) {
			FileFacts file{modified, size, extractProgramFacts(qdcli::readFile(path))};
			known = fileFacts_.insert_or_assign(path, std::move(file)).first;
		}
		found = &known->second.facts;
	} catch (const std::exception&) {
		// Unreadable or not a regular file
		static const ProgramFacts none;
		fileFacts_.erase(path);
		found = &none;
	}
	return *found;
}

const std::vector<std::string>& QuadrateLSP::programFilesOf(const std::string& uri) {
	const auto [entry, added] = lookups_.programFiles.try_emplace(uri);
	const std::string filePath = lspUriToPath(uri);
	if (!added || filePath.empty()) {
		return entry->second;
	}
	const std::string directory = std::filesystem::path(filePath).parent_path().string();
	const auto [listing, unlisted] = lookups_.directories.try_emplace(directory);
	if (unlisted) {
		listing->second = qdcli::listQdFiles(directory);
	}
	// An editor may spell the document's URI in its own way
	auto factsOf = [&](const std::string& path) -> const ProgramFacts& {
		return programFactsOf(path == filePath ? uri : lspPathToUri(path));
	};
	entry->second = qdcli::getProgramQdFiles(
			filePath, listing->second, [&](const std::string& path) { return factsOf(path).declaresMain; },
			[&](const std::string& path) { return factsOf(path).imports; });
	return entry->second;
}

std::string QuadrateLSP::fileDeclaringGlobal(const std::string& uri, const std::string& name) {
	const std::vector<std::string>& paths = programFilesOf(uri);
	const auto found = std::find_if(paths.begin(), paths.end(),
			[&](const std::string& path) { return programFactsOf(lspPathToUri(path)).globals.count(name) > 0; });
	return found == paths.end() ? "" : *found;
}

bool QuadrateLSP::isGlobalInOtherFile(const std::string& uri, const std::string& name) {
	return !fileDeclaringGlobal(uri, name).empty();
}

json_t* QuadrateLSP::findGlobalInOtherFile(const std::string& uri, const std::string& name) {
	const std::string path = fileDeclaringGlobal(uri, name);
	if (path.empty()) {
		return json_null();
	}
	const std::string otherUri = lspPathToUri(path);
	const std::string text = getDocumentText(otherUri);
	SourceAst ast;
	Qd::IAstNode* root = ast.generate(text.c_str(), false, nullptr);
	Qd::IAstNode* var = root ? findGlobalVar(root, name) : nullptr;
	return var ? makeNameLocation(otherUri, text, var, name) : json_null();
}

json_t* QuadrateLSP::findGlobalDefinition(const std::string& uri, const std::string& text, Qd::IAstNode* root,
		const std::string& word, size_t line, size_t character) {
	// A field, type or function of the name is something else
	std::vector<Qd::IAstNode*> nodes = nameGroups(root, word, [&] { return isGlobalInOtherFile(uri, word); })[0];
	std::erase_if(nodes, [](Qd::IAstNode* node) {
		return node->type() != Qd::IAstNode::Type::IDENTIFIER && node->type() != Qd::IAstNode::Type::LOCAL;
	});
	const std::vector<NameOccurrence> occurrences = nameOccurrences(text, nodes, word, false);
	if (std::none_of(occurrences.begin(), occurrences.end(),
				[&](const NameOccurrence& occurrence) { return occurrenceContains(occurrence, line, character); })) {
		return json_null();
	}
	if (Qd::IAstNode* var = findGlobalVar(root, word)) {
		return makeNameLocation(uri, text, var, word);
	}
	return findGlobalInOtherFile(uri, word);
}

namespace {
	// Sorts the nodes that spell a name by what it means there. Follows the validator's scoping: a
	// variable is in scope from its `->` to the end of the block, and an anonymous function captures
	// what it reads before binding it.
	class NameGrouper {
	public:
		NameGrouper(Qd::IAstNode* root, const std::string& name, const std::function<bool()>& isGlobalElsewhere)
			: mName(name), mIsGlobalElsewhere(isGlobalElsewhere) {
			if (findGlobalVar(root, name)) {
				mIsGlobalVar = true;
			}
			size_t binding = GLOBAL;
			walk(root, GLOBAL, binding);
		}

		std::vector<std::vector<Qd::IAstNode*>> take() {
			return std::move(mGroups);
		}

	private:
		static constexpr size_t GLOBAL = 0;

		// `own` is the group of the enclosing function's variable of the name, and `binding` the one the
		// name stands for at this point: that, an outer function's, or GLOBAL
		void walk(Qd::IAstNode* node, size_t own, size_t& binding) {
			if (!node) {
				return;
			}
			switch (node->type()) {
			case Qd::IAstNode::Type::FUNCTION_DECLARATION: {
				auto* func = static_cast<Qd::AstNodeFunctionDeclaration*>(node);
				addIf(func->name() == mName || !typeNameIndexes(func->receiverType(), mName).empty(), node, GLOBAL);
				walkFunction(func, func->hasReceiver() && func->receiverName() == mName, binding);
				return;
			}
			case Qd::IAstNode::Type::ANONYMOUS_FUNCTION:
				walkFunction(static_cast<Qd::AstNodeAnonymousFunction*>(node), false, binding);
				return;
			case Qd::IAstNode::Type::TEST_DECLARATION: {
				size_t inner = binding;
				walkChildren(node, newGroup(), inner);
				return;
			}
			case Qd::IAstNode::Type::FOR_STATEMENT:
				if (static_cast<Qd::AstNodeForStatement*>(node)->iteratorName() == mName) {
					// Hides an outer variable of the name in the body, also from a `->` there
					const size_t iterator = newGroup();
					mGroups[iterator].push_back(node);
					size_t inner = iterator;
					walkChildren(node, iterator, inner);
					return;
				}
				[[fallthrough]];
			case Qd::IAstNode::Type::LOOP_STATEMENT:
			case Qd::IAstNode::Type::SWITCH_STATEMENT:
			case Qd::IAstNode::Type::IF_STATEMENT:
			case Qd::IAstNode::Type::BLOCK: {
				size_t inner = binding;
				walkChildren(node, own, inner);
				return;
			}
			case Qd::IAstNode::Type::LOCAL: {
				const auto& names = static_cast<Qd::AstNodeLocal*>(node)->names();
				if (std::find(names.begin(), names.end(), mName) != names.end()) {
					// A store to a global binds nothing, and reaches it past a variable of the name
					const bool global = isGlobalVar();
					if (!global) {
						binding = own;
					}
					mGroups[global ? GLOBAL : own].push_back(node);
				}
				return;
			}
			case Qd::IAstNode::Type::IDENTIFIER:
				addIf(static_cast<Qd::AstNodeIdentifier*>(node)->name() == mName, node, binding);
				break;
			case Qd::IAstNode::Type::INSTRUCTION:
				// The parser makes an instruction of a builtin's name, also where a variable has it
				addIf(binding != GLOBAL && static_cast<Qd::AstNodeInstruction*>(node)->name() == mName, node, binding);
				break;
			case Qd::IAstNode::Type::SCOPED_IDENTIFIER: {
				auto* scoped = static_cast<Qd::AstNodeScopedIdentifier*>(node);
				addIf(scoped->name() == mName || scoped->scope() + "::" + scoped->name() == mName, node, GLOBAL);
				break;
			}
			case Qd::IAstNode::Type::STRUCT_DECLARATION:
				addIf(static_cast<Qd::AstNodeStructDeclaration*>(node)->name() == mName, node, GLOBAL);
				break;
			case Qd::IAstNode::Type::STRUCT_FIELD: {
				auto* field = static_cast<Qd::AstNodeStructField*>(node);
				addIf(field->name() == mName || !typeNameIndexes(field->typeName(), mName).empty(), node, GLOBAL);
				break;
			}
			case Qd::IAstNode::Type::STRUCT_CONSTRUCTION: {
				auto* construction = static_cast<Qd::AstNodeStructConstruction*>(node);
				const auto& inits = construction->fieldInits();
				addIf(construction->structName() == mName ||
								!typeNameIndexes(typeArgumentList(construction), mName).empty() ||
								std::any_of(inits.begin(), inits.end(),
										[&](const auto& init) { return init.fieldName == mName; }),
						node, GLOBAL);
				break;
			}
			case Qd::IAstNode::Type::TYPE_ALIAS_DECLARATION: {
				auto* alias = static_cast<Qd::AstNodeTypeAlias*>(node);
				addIf(alias->name() == mName || !typeNameIndexes(alias->targetType(), mName).empty(), node, GLOBAL);
				break;
			}
			case Qd::IAstNode::Type::CONSTANT_DECLARATION:
				addIf(static_cast<Qd::AstNodeConstant*>(node)->name() == mName, node, GLOBAL);
				break;
			case Qd::IAstNode::Type::GLOBAL_VAR_DECLARATION: {
				auto* var = static_cast<Qd::AstNodeGlobalVar*>(node);
				addIf(var->name() == mName || var->sourceExpr() == mName ||
								!typeNameIndexes(var->typeName(), mName).empty(),
						node, GLOBAL);
				break;
			}
			case Qd::IAstNode::Type::FUNCTION_POINTER_REFERENCE:
				addIf(static_cast<Qd::AstNodeFunctionPointerReference*>(node)->functionName() == mName, node, GLOBAL);
				break;
			case Qd::IAstNode::Type::ARRAY_LITERAL:
				addIfInType(static_cast<Qd::AstNodeArrayLiteral*>(node)->elementType(), node);
				break;
			case Qd::IAstNode::Type::IMPORT_STATEMENT:
				// The imported functions are not child nodes
				for (const auto& func : static_cast<Qd::AstNodeImport*>(node)->functions()) {
					for (const auto* params : {&func->inputParameters, &func->outputParameters}) {
						for (const auto& param : *params) {
							addIfInType(param->typeString(), param.get());
						}
					}
				}
				break;
			case Qd::IAstNode::Type::FIELD_ACCESS:
				addIf(static_cast<Qd::AstNodeFieldAccess*>(node)->fieldName() == mName, node, GLOBAL);
				break;
			case Qd::IAstNode::Type::FIELD_SET:
				addIf(static_cast<Qd::AstNodeFieldSet*>(node)->fieldName() == mName, node, GLOBAL);
				break;
			default:
				break;
			}
			walkChildren(node, own, binding);
		}

		void walkChildren(Qd::IAstNode* node, size_t own, size_t& binding) {
			for (Qd::IAstNode* child : node->children()) {
				walk(child, own, binding);
			}
		}

		template <typename Function>
		void walkFunction(Function* func, bool isReceiver, size_t outer) {
			const size_t own = newGroup();
			size_t binding = outer;
			if (isReceiver) {
				mGroups[own].push_back(func);
				binding = own;
			}
			for (const auto* params : {&func->inputParameters(), &func->outputParameters()}) {
				for (const auto& node : *params) {
					auto* param = static_cast<Qd::AstNodeParameter*>(node.get());
					addIfInType(param->typeString(), param);
					if (param->name() == mName) {
						mGroups[own].push_back(param);
						// The names of outputs, and of a `fn`'s inputs, are documentation
						if (params == &func->inputParameters() && !func->isStack()) {
							binding = own;
						}
					}
				}
			}

			const size_t outerSize = mGroups[outer].size();
			walk(func->body(), own, binding);
			// A `->` in a function that also captures the name may store to the captured variable,
			// so the two are kept together
			if (outer != GLOBAL && mGroups[outer].size() != outerSize) {
				mGroups[outer].insert(mGroups[outer].end(), mGroups[own].begin(), mGroups[own].end());
				mGroups[own].clear();
			}
		}

		bool isGlobalVar() {
			if (!mIsGlobalVar) {
				mIsGlobalVar = mIsGlobalElsewhere && mIsGlobalElsewhere();
			}
			return *mIsGlobalVar;
		}

		size_t newGroup() {
			mGroups.emplace_back();
			return mGroups.size() - 1;
		}

		void addIf(bool matches, Qd::IAstNode* node, size_t group) {
			if (matches) {
				mGroups[group].push_back(node);
			}
		}

		void addIfInType(const std::string& type, Qd::IAstNode* node) {
			addIf(!typeNameIndexes(type, mName).empty(), node, GLOBAL);
		}

		const std::string& mName;
		const std::function<bool()>& mIsGlobalElsewhere;
		std::optional<bool> mIsGlobalVar; // Empty until asked for, as the other files may have to be read
		std::vector<std::vector<Qd::IAstNode*>> mGroups{1};
	};
}

std::vector<std::vector<Qd::IAstNode*>> QuadrateLSP::nameGroups(
		Qd::IAstNode* root, const std::string& name, const std::function<bool()>& isGlobalElsewhere) {
	return NameGrouper(root, name, isGlobalElsewhere).take();
}

// Find the function declaration that contains the given line/column position
Qd::AstNodeFunctionDeclaration* QuadrateLSP::findContainingFunction(Qd::IAstNode* root, size_t line, size_t column) {
	Qd::AstNodeFunctionDeclaration* best = nullptr;
	std::function<void(Qd::IAstNode*)> search = [&](Qd::IAstNode* node) {
		if (!node) {
			return;
		}
		if (node->type() == Qd::IAstNode::Type::FUNCTION_DECLARATION) {
			Qd::AstNodeFunctionDeclaration* funcDecl = static_cast<Qd::AstNodeFunctionDeclaration*>(node);
			// A method starts at its receiver, which is written before its name
			size_t startLine = funcDecl->hasReceiver() ? funcDecl->receiverLine() : funcDecl->line();
			size_t startColumn = funcDecl->hasReceiver() ? funcDecl->receiverColumn() : funcDecl->column();
			bool startsBefore = startLine < line || (startLine == line && startColumn <= column);
			bool later = !best || funcDecl->line() > best->line() ||
						 (funcDecl->line() == best->line() && funcDecl->column() > best->column());
			if (funcDecl->body() && startsBefore && later) {
				best = funcDecl;
			}
		}
		for (size_t i = 0; i < node->childCount(); i++) {
			search(node->child(i));
		}
	};
	search(root);
	return best;
}

Qd::AstNodeLocal* QuadrateLSP::findLocalDeclaration(
		Qd::IAstNode* startNode, const std::string& varName, size_t requestLine) {
	if (!startNode) {
		return nullptr;
	}

	// Walk up to find the containing function
	Qd::IAstNode* current = startNode;
	Qd::IAstNode* functionNode = nullptr;

	while (current) {
		if (current->type() == Qd::IAstNode::Type::FUNCTION_DECLARATION) {
			functionNode = current;
			break;
		}
		current = current->parent();
	}

	if (!functionNode) {
		return nullptr;
	}

	// Recursively search for local declarations in the function
	// We need to find declarations that appear before the request line
	std::vector<Qd::AstNodeLocal*> candidates;
	std::function<void(Qd::IAstNode*)> searchLocals = [&](Qd::IAstNode* node) {
		if (!node) {
			return;
		}

		if (node->type() == Qd::IAstNode::Type::LOCAL) {
			Qd::AstNodeLocal* localNode = static_cast<Qd::AstNodeLocal*>(node);
			// Check all names (supports multiple assignment: -> a b c)
			const auto& names = localNode->names();
			for (const auto& name : names) {
				if (name == varName) {
					// Only consider declarations that appear before the request line
					size_t declLine = (localNode->line() > 0) ? localNode->line() - 1 : 0;
					if (declLine <= requestLine) {
						candidates.push_back(localNode);
					}
					break; // Found match, no need to check more names
				}
			}
		}

		// Recursively search children
		for (size_t i = 0; i < node->childCount(); i++) {
			searchLocals(node->child(i));
		}
	};

	searchLocals(functionNode);

	// Return the last declaration before the request line (closest scope)
	if (!candidates.empty()) {
		return candidates.back();
	}

	return nullptr;
}

json_t* QuadrateLSP::findDefinitionInModule(
		const std::string& modulePath, const std::string& symbolName, const std::string& symbolType) {
	// Collect all .qd files to search
	std::vector<std::string> filesToSearch;
	filesToSearch.push_back(modulePath);

	// If modulePath is a file, also search sibling files in the same directory
	try {
		std::filesystem::path p(modulePath);
		if (std::filesystem::is_regular_file(p)) {
			std::filesystem::path dir = p.parent_path();
			for (const auto& entry : std::filesystem::directory_iterator(dir)) {
				if (entry.is_regular_file()) {
					std::string filename = entry.path().filename().string();
					if (filename.size() > 3 && filename.substr(filename.size() - 3) == ".qd") {
						if (entry.path().string() != modulePath) {
							// Exclude test files
							if (filename.size() <= 8 || filename.substr(filename.size() - 8) != "_test.qd") {
								filesToSearch.push_back(entry.path().string());
							}
						}
					}
				}
			}
		}
	} catch (...) {
		// Ignore filesystem errors
	}

	// Search all files for the symbol
	for (const auto& searchPath : filesToSearch) {
		std::string moduleText;
		SourceAst ast;
		Qd::IAstNode* root = lspParseModuleFile(searchPath, ast, &moduleText);
		if (!root) {
			continue;
		}

		// Search for the definition in this file
		for (size_t i = 0; i < root->childCount(); i++) {
			Qd::IAstNode* child = root->child(i);

			if (symbolType == "function" && child && child->type() == Qd::IAstNode::Type::FUNCTION_DECLARATION) {
				Qd::AstNodeFunctionDeclaration* funcNode = static_cast<Qd::AstNodeFunctionDeclaration*>(child);
				if (funcNode->name() == symbolName) {
					// Found the function definition
					json_t* location =
							makeNameLocation(lspPathToUri(searchPath), moduleText, funcNode, funcNode->name());
					return location;
				}
			} else if (symbolType == "constant" && child && child->type() == Qd::IAstNode::Type::CONSTANT_DECLARATION) {
				Qd::AstNodeConstant* constNode = static_cast<Qd::AstNodeConstant*>(child);
				if (constNode->name() == symbolName) {
					// Found the constant definition
					json_t* location =
							makeNameLocation(lspPathToUri(searchPath), moduleText, constNode, constNode->name());
					return location;
				}
			} else if (symbolType == "struct" && child && child->type() == Qd::IAstNode::Type::STRUCT_DECLARATION) {
				Qd::AstNodeStructDeclaration* structNode = static_cast<Qd::AstNodeStructDeclaration*>(child);
				if (structNode->name() == symbolName) {
					// Found the struct definition
					json_t* location =
							makeNameLocation(lspPathToUri(searchPath), moduleText, structNode, structNode->name());
					return location;
				}
			} else if (symbolType == "constant" && child && child->type() == Qd::IAstNode::Type::ENUM_DECLARATION) {
				Qd::AstNodeEnumDeclaration* enumNode = static_cast<Qd::AstNodeEnumDeclaration*>(child);
				// Check if symbolName is EnumName::Variant or just EnumName
				std::string enumPrefix = enumNode->name() + "::";
				if (symbolName == enumNode->name() || symbolName.substr(0, enumPrefix.size()) == enumPrefix) {
					json_t* location =
							makeNameLocation(lspPathToUri(searchPath), moduleText, enumNode, enumNode->name());
					return location;
				}
			} else if (symbolType == "function" && child && child->type() == Qd::IAstNode::Type::IMPORT_STATEMENT) {
				// Check for imported functions (like those in stdlib modules)
				Qd::AstNodeImport* importNode = static_cast<Qd::AstNodeImport*>(child);
				const auto& importedFuncs = importNode->functions();
				for (const auto& importedFunc : importedFuncs) {
					if (importedFunc->name == symbolName) {
						// Found the imported function declaration
						json_t* location = makeNameLocationAt(lspPathToUri(searchPath), moduleText, importedFunc->line,
								importedFunc->column, importedFunc->name);
						return location;
					}
				}
			}
		}
	} // End of filesToSearch loop

	return json_null();
}

json_t* QuadrateLSP::findMethodInModule(const std::string& modulePath, const std::string& methodName) {
	std::string moduleText;
	SourceAst ast;
	Qd::IAstNode* root = lspParseModuleFile(modulePath, ast, &moduleText);
	if (!root) {
		return json_null();
	}

	// Search for method definitions (functions with a receiver)
	for (size_t i = 0; i < root->childCount(); i++) {
		Qd::IAstNode* child = root->child(i);

		if (child && child->type() == Qd::IAstNode::Type::FUNCTION_DECLARATION) {
			Qd::AstNodeFunctionDeclaration* funcNode = static_cast<Qd::AstNodeFunctionDeclaration*>(child);

			// Check if this is a method (has a receiver) with the matching name
			if (funcNode->hasReceiver() && funcNode->name() == methodName) {
				// Found the method definition
				json_t* location = makeNameLocation(lspPathToUri(modulePath), moduleText, funcNode, funcNode->name());
				return location;
			}
		}
	}

	return json_null();
}

std::string QuadrateLSP::findStructTypeOfVariable(Qd::IAstNode* root, const std::string& varName, size_t requestLine) {
	// Find the function containing the requested line
	Qd::AstNodeFunctionDeclaration* functionNode = nullptr;
	std::function<void(Qd::IAstNode*)> searchFunction = [&](Qd::IAstNode* node) {
		if (!node) {
			return;
		}

		if (node->type() == Qd::IAstNode::Type::FUNCTION_DECLARATION) {
			Qd::AstNodeFunctionDeclaration* funcNode = static_cast<Qd::AstNodeFunctionDeclaration*>(node);
			// Check if the requested line is within this function
			size_t funcStartLine = (funcNode->line() > 0) ? funcNode->line() - 1 : 0;
			// Simple heuristic: if the function starts before or at the request line, it might contain it
			if (funcStartLine <= requestLine) {
				functionNode = funcNode;
			}
		}

		for (size_t i = 0; i < node->childCount(); i++) {
			searchFunction(node->child(i));
		}
	};

	searchFunction(root);

	if (!functionNode) {
		return "";
	}

	// First, check if the variable is a function parameter
	for (const auto& paramNode : functionNode->inputParameters()) {
		if (paramNode) {
			Qd::AstNodeParameter* param = static_cast<Qd::AstNodeParameter*>(paramNode.get());
			if (param->name() == varName) {
				std::string paramType = param->typeString();
				if (!paramType.empty()) {
					return paramType;
				}
			}
		}
	}

	// Also check method receiver if this is a method
	if (functionNode->hasReceiver() && functionNode->receiverName() == varName) {
		std::string receiverType = functionNode->receiverType();
		if (!receiverType.empty()) {
			return receiverType;
		}
	}

	// Find the local declaration and look for a preceding struct constructor
	// Pattern: ... StructName -> varName  OR  ... module::StructName -> varName
	std::string structType;
	std::function<void(Qd::IAstNode*)> searchConstructor = [&](Qd::IAstNode* node) {
		if (!node || !structType.empty()) {
			return;
		}

		// If this is a block, iterate through children sequentially
		if (node->type() == Qd::IAstNode::Type::BLOCK) {
			for (size_t i = 0; i < node->childCount(); i++) {
				Qd::IAstNode* child = node->child(i);
				if (!child) {
					continue;
				}

				// Look for LOCAL node with matching name
				if (child->type() == Qd::IAstNode::Type::LOCAL) {
					Qd::AstNodeLocal* localNode = static_cast<Qd::AstNodeLocal*>(child);
					// Check all names (supports multiple assignment: -> a b c)
					const auto& localNames = localNode->names();
					bool hasMatch = false;
					for (const auto& name : localNames) {
						if (name == varName) {
							hasMatch = true;
							break;
						}
					}
					if (hasMatch) {
						// Found the declaration - now look backwards for struct constructor
						// Check previous sibling
						if (i > 0) {
							Qd::IAstNode* prevSibling = node->child(i - 1);
							if (prevSibling) {
								// Check if it's a struct construction (e.g., math::Vec3{x: 1.0, y: 2.0})
								if (prevSibling->type() == Qd::IAstNode::Type::STRUCT_CONSTRUCTION) {
									Qd::AstNodeStructConstruction* constNode =
											static_cast<Qd::AstNodeStructConstruction*>(prevSibling);
									structType = constNode->structName();
									return;
								}
								// Check if it's a scoped identifier (module::Struct)
								else if (prevSibling->type() == Qd::IAstNode::Type::SCOPED_IDENTIFIER) {
									Qd::AstNodeScopedIdentifier* scopedNode =
											static_cast<Qd::AstNodeScopedIdentifier*>(prevSibling);
									structType = scopedNode->scope() + "::" + scopedNode->name();
									return;
								}
								// Check if it's a plain identifier (Struct)
								else if (prevSibling->type() == Qd::IAstNode::Type::IDENTIFIER) {
									Qd::AstNodeIdentifier* identNode = static_cast<Qd::AstNodeIdentifier*>(prevSibling);
									structType = identNode->name();
									return;
								}
							}
						}
						// Continue searching other declarations
					}
				}
			}
		}

		// Recursively search children
		for (size_t i = 0; i < node->childCount(); i++) {
			searchConstructor(node->child(i));
		}
	};

	searchConstructor(functionNode);
	return structType;
}

// The variable a `<<field`/`>>field` operates on, when the node just before it in its block
// is an identifier. The field node itself carries only the field name.
static std::string precedingIdentifierName(Qd::IAstNode* node) {
	Qd::IAstNode* parent = node ? node->parent() : nullptr;
	if (!parent) {
		return "";
	}
	for (size_t i = 1; i < parent->childCount(); i++) {
		if (parent->child(i) == node) {
			Qd::IAstNode* prev = parent->child(i - 1);
			if (prev && prev->type() == Qd::IAstNode::Type::IDENTIFIER) {
				return static_cast<Qd::AstNodeIdentifier*>(prev)->name();
			}
			return "";
		}
	}
	return "";
}

json_t* QuadrateLSP::handleFieldAccessDefinition(
		Qd::IAstNode* root, const std::string& uri, size_t line, bool cursorOnVariable) {
	// Find the field access or field set node at the target line
	// Both <<field (FIELD_ACCESS) and >>field (FIELD_SET) should navigate to field definition
	std::string foundVarName;
	std::string foundFieldName;
	Qd::IAstNode* foundNode = nullptr;

	std::function<void(Qd::IAstNode*)> searchFieldNode = [&](Qd::IAstNode* node) {
		if (!node || foundNode) {
			return;
		}

		if (node->type() == Qd::IAstNode::Type::FIELD_ACCESS) {
			Qd::AstNodeFieldAccess* faNode = static_cast<Qd::AstNodeFieldAccess*>(node);
			size_t nodeLine = (faNode->line() > 0) ? faNode->line() - 1 : 0;
			if (nodeLine == line) {
				foundVarName = precedingIdentifierName(node);
				foundFieldName = faNode->fieldName();
				foundNode = node;
				return;
			}
		} else if (node->type() == Qd::IAstNode::Type::FIELD_SET) {
			Qd::AstNodeFieldSet* fsNode = static_cast<Qd::AstNodeFieldSet*>(node);
			size_t nodeLine = (fsNode->line() > 0) ? fsNode->line() - 1 : 0;
			if (nodeLine == line) {
				foundVarName = precedingIdentifierName(node);
				foundFieldName = fsNode->fieldName();
				foundNode = node;
				return;
			}
		}

		// Recursively search children
		for (size_t i = 0; i < node->childCount(); i++) {
			searchFieldNode(node->child(i));
			if (foundNode) {
				return;
			}
		}
	};

	searchFieldNode(root);

	if (!foundNode) {
		return json_null();
	}

	if (cursorOnVariable) {
		// User clicked on the variable name - find the local variable declaration
		Qd::AstNodeLocal* localNode = findLocalDeclaration(foundNode, foundVarName, line);

		if (localNode) {
			// Found the local variable declaration
			json_t* location = makeNameLocation(uri, getDocumentText(uri), localNode, foundVarName);
			return location;
		}
	} else {
		// User clicked on the field name - find the struct field definition
		// Find the struct type of this variable
		std::string structType = findStructTypeOfVariable(root, foundVarName, line);
		if (structType.empty()) {
			return json_null();
		}

		// Now find the struct declaration
		// First check if it's a scoped struct (module::StructName)
		size_t colonPos = structType.find("::");
		if (colonPos != std::string::npos) {
			// This is a module struct
			std::string moduleName = structType.substr(0, colonPos);
			std::string structName = structType.substr(colonPos + 2);

			// Get source directory from the current document URI
			std::string sourceDir;
			std::string filePath = lspUriToPath(uri);
			if (!filePath.empty()) {
				size_t lastSlash = filePath.find_last_of('/');
				if (lastSlash != std::string::npos) {
					sourceDir = filePath.substr(0, lastSlash);
				}
			}

			// Resolve module path
			std::string modulePath = resolveModulePath(moduleName, sourceDir);
			if (!modulePath.empty()) {
				std::string moduleContent;
				SourceAst moduleAst;
				Qd::IAstNode* moduleRoot = lspParseModuleFile(modulePath, moduleAst, &moduleContent);
				if (moduleRoot) {
					// Find the struct in the module
					for (size_t i = 0; i < moduleRoot->childCount(); i++) {
						Qd::IAstNode* child = moduleRoot->child(i);
						if (child && child->type() == Qd::IAstNode::Type::STRUCT_DECLARATION) {
							Qd::AstNodeStructDeclaration* structNode =
									static_cast<Qd::AstNodeStructDeclaration*>(child);
							if (structNode->name() == structName) {
								// Found the struct - now find the field
								const auto& fields = structNode->fields();
								for (const auto& field : fields) {
									if (field->name() == foundFieldName) {
										// Found the field!
										json_t* location = makeNameLocation(
												lspPathToUri(modulePath), moduleContent, field.get(), field->name());
										return location;
									}
								}
							}
						}
					}
				}
			}
		} else {
			// This is a local struct - search in current file first, then same directory
			// (directory-based namespace)

			// Helper lambda to search for struct field in an AST
			auto searchStructField = [&](Qd::IAstNode* searchRoot, const std::string& targetUri) -> json_t* {
				for (size_t i = 0; i < searchRoot->childCount(); i++) {
					Qd::IAstNode* child = searchRoot->child(i);
					if (child && child->type() == Qd::IAstNode::Type::STRUCT_DECLARATION) {
						Qd::AstNodeStructDeclaration* structNode = static_cast<Qd::AstNodeStructDeclaration*>(child);
						if (structNode->name() == structType) {
							// Found the struct - now find the field
							const auto& fields = structNode->fields();
							for (const auto& field : fields) {
								if (field->name() == foundFieldName) {
									// Found the field!
									json_t* location = makeNameLocation(
											targetUri, getDocumentText(targetUri), field.get(), field->name());
									return location;
								}
							}
						}
					}
				}
				return nullptr;
			};

			// First, search in current file
			json_t* result = searchStructField(root, uri);
			if (result) {
				return result;
			}

			// If not found, search other .qd files in the same directory
			// (directory-based namespace)
			std::string sourceDir;
			std::string filePath = lspUriToPath(uri);
			if (!filePath.empty()) {
				size_t lastSlash = filePath.find_last_of('/');
				if (lastSlash != std::string::npos) {
					sourceDir = filePath.substr(0, lastSlash);
				}
			}

			if (!sourceDir.empty()) {
				try {
					for (const auto& entry : std::filesystem::directory_iterator(sourceDir)) {
						if (entry.path().extension() == ".qd" &&
								entry.path().string() != lspUriToPath(uri)) { // Skip current file
							SourceAst fileAst;
							Qd::IAstNode* fileRoot = lspParseModuleFile(entry.path().string(), fileAst);
							if (fileRoot) {
								std::string fileUri = lspPathToUri(entry.path().string());
								result = searchStructField(fileRoot, fileUri);
								if (result) {
									return result;
								}
							}
						}
					}
				} catch (...) {
					// Ignore filesystem errors
				}
			}
		}
	}

	return json_null();
}

void QuadrateLSP::handleDefinition(const std::string& id, const std::string& uri, size_t line, size_t character) {
	// Get document text
	std::string documentText = getDocumentText(uri);

	json_t* result = json_null();

	if (!documentText.empty()) {
		// First check if we're on an import statement line (use <module>)
		// This is done before AST parsing to work even with parse errors
		std::vector<std::string> docLines;
		{
			std::istringstream lineStream(documentText);
			std::string docLine;
			while (std::getline(lineStream, docLine)) {
				docLines.push_back(docLine);
			}
		}
		if (line < docLines.size()) {
			const std::string& targetLine = docLines[line];
			if (auto span = lspFindUseModuleSpan(targetLine)) {
				auto [moduleStart, moduleEnd] = *span;
				// Only navigate if cursor is on the module name, not on "use" keyword
				if (character >= moduleStart && character < moduleEnd) {
					std::string moduleName = targetLine.substr(moduleStart, moduleEnd - moduleStart);
					std::string sourceDir = std::filesystem::path(lspUriToPath(uri)).parent_path().string();
					std::string modulePath = resolveModulePath(moduleName, sourceDir);

					if (!modulePath.empty()) {
						json_t* location = json_object();
						json_object_set_new(location, "uri", json_string(lspPathToUri(modulePath).c_str()));
						json_object_set_new(location, "range", lspMakeRange(0, 0, 0, 0));
						result = location;

						sendResult(id, result);
						return;
					}
				}
			}
		}

		std::string word = getWordAtPosition(documentText, line, character);

		if (!word.empty()) {
			// Parse the document
			SourceAst ast;
			Qd::IAstNode* root = ast.generate(documentText.c_str(), false, nullptr);

			// Note: We proceed even with AST errors for some lookups (like imported module methods)
			// because imports may still be parseable even if other parts have errors
			if (root && root->type() == Qd::IAstNode::Type::PROGRAM) {
				// A local hides a function or struct of its name
				result = findLocalDefinition(uri, documentText, root, word, line, character);
				if (json_is_null(result)) {
					result = findGlobalDefinition(uri, documentText, root, word, line, character);
				}
				if (!json_is_null(result)) {
					sendResult(id, result);
					return;
				}

				// Check if we're in a field access expression (v <<x)
				// Find the character at the cursor position to see if @ is nearby
				std::vector<std::string> lines;
				std::istringstream stream(documentText);
				std::string currentLine;
				while (std::getline(stream, currentLine)) {
					lines.push_back(currentLine);
				}

				if (line < lines.size()) {
					const std::string& targetLine = lines[line];
					// Look for @ or . (field access/set) before or after the cursor
					bool inFieldAccess = false;
					bool cursorOnVariable = false;

					// Search for <<field (read) or >>field (write) near the cursor
					for (size_t i = 0; i + 1 < targetLine.length(); i++) {
						if ((targetLine[i] == '<' && targetLine[i + 1] == '<') ||
								(targetLine[i] == '>' && targetLine[i + 1] == '>')) {
							// Check if followed by an identifier (field name)
							if (i + 2 < targetLine.length() &&
									(std::isalpha(targetLine[i + 2]) || targetLine[i + 2] == '_')) {
								// Check if cursor is near this field operator
								if (i >= character) {
									if (i - character <= word.length()) {
										inFieldAccess = true;
										cursorOnVariable = true;
										break;
									}
								} else {
									if (character - i <= word.length() + 2) {
										inFieldAccess = true;
										cursorOnVariable = false;
										break;
									}
								}
							}
						}
					}

					if (inFieldAccess) {
						// Find the field access node at this location
						result = handleFieldAccessDefinition(root, uri, line, cursorOnVariable);
						if (!json_is_null(result)) {
							sendResult(id, result);
							return;
						}
					}
				}

				// Search for function or struct declaration matching the word
				for (size_t i = 0; i < root->childCount(); i++) {
					Qd::IAstNode* child = root->child(i);

					if (child && child->type() == Qd::IAstNode::Type::FUNCTION_DECLARATION) {
						Qd::AstNodeFunctionDeclaration* funcNode = static_cast<Qd::AstNodeFunctionDeclaration*>(child);

						if (funcNode->name() == word) {
							// Found the definition
							json_t* location = makeNameLocation(uri, documentText, funcNode, funcNode->name());
							result = location;
							break;
						}
					} else if (child && child->type() == Qd::IAstNode::Type::STRUCT_DECLARATION) {
						Qd::AstNodeStructDeclaration* structNode = static_cast<Qd::AstNodeStructDeclaration*>(child);

						if (structNode->name() == word) {
							// Found the struct definition
							json_t* location = makeNameLocation(uri, documentText, structNode, structNode->name());
							result = location;
							break;
						}
					} else if (child && child->type() == Qd::IAstNode::Type::ENUM_DECLARATION) {
						Qd::AstNodeEnumDeclaration* enumNode = static_cast<Qd::AstNodeEnumDeclaration*>(child);
						if (enumNode->name() == word) {
							json_t* location = makeNameLocation(uri, documentText, enumNode, enumNode->name());
							result = location;
							break;
						}
					} else if (child && child->type() == Qd::IAstNode::Type::IMPORT_STATEMENT) {
						// Check imported functions
						Qd::AstNodeImport* importNode = static_cast<Qd::AstNodeImport*>(child);
						std::string namespaceName = importNode->namespaceName();

						const auto& importedFuncs = importNode->functions();
						for (const auto& importedFunc : importedFuncs) {
							std::string fullName = namespaceName + "::" + importedFunc->name;
							if (fullName == word || importedFunc->name == word) {
								// Found the imported function declaration
								json_t* location = makeNameLocationAt(uri, documentText, importedFunc->line,
										importedFunc->column, importedFunc->name);
								result = location;
								break;
							}
						}
						if (!json_is_null(result)) {
							break;
						}
					}
				}

				// If no function or import found, try searching for local variable declarations
				if (json_is_null(result)) {
					// Find the identifier node at the cursor position
					Qd::IAstNode* targetIdentifier = nullptr;
					for (const auto& group : nameGroups(root, word)) {
						for (Qd::IAstNode* node : group) {
							size_t nodeLine = (node->line() > 0) ? node->line() - 1 : 0;
							if (!targetIdentifier && nodeLine == line &&
									node->type() == Qd::IAstNode::Type::IDENTIFIER) {
								targetIdentifier = node;
							}
						}
					}

					if (targetIdentifier) {
						// Search for the local variable declaration
						Qd::AstNodeLocal* localDecl = findLocalDeclaration(targetIdentifier, word, line);

						if (localDecl) {
							// Found the local variable declaration
							json_t* location = makeNameLocation(uri, documentText, localDecl, word);
							result = location;
						} else if (Qd::AstNodeFunctionDeclaration* func =
										   findContainingFunction(root, line + 1, character + 1)) {
							for (const auto* params : {&func->inputParameters(), &func->outputParameters()}) {
								for (const auto& param : *params) {
									if (json_is_null(result) &&
											param->type() == Qd::IAstNode::Type::VARIABLE_DECLARATION &&
											static_cast<Qd::AstNodeParameter*>(param.get())->name() == word) {
										result = makeNameLocation(uri, documentText, param.get(), word);
									}
								}
							}
							if (json_is_null(result) && func->hasReceiver() && func->receiverName() == word) {
								result = makeNameLocationAt(
										uri, documentText, func->receiverLine(), func->receiverColumn(), word);
							}
						}
					}
				}

				// If still not found, search imported modules for methods
				if (json_is_null(result) && word.find("::") == std::string::npos) {
					// Collect imported modules from USE_STATEMENT nodes (use <module>)
					std::vector<std::string> importedModules;
					for (size_t i = 0; i < root->childCount(); i++) {
						Qd::IAstNode* child = root->child(i);
						if (child && child->type() == Qd::IAstNode::Type::USE_STATEMENT) {
							Qd::AstNodeUse* useNode = static_cast<Qd::AstNodeUse*>(child);
							importedModules.push_back(useNode->module());
						}
					}

					// Get source directory from URI
					std::string filePath = lspUriToPath(uri);
					std::string sourceDir = std::filesystem::path(filePath).parent_path().string();

					// Search each imported module for a method with this name
					for (const auto& moduleName : importedModules) {
						std::string modulePath = resolveModulePath(moduleName, sourceDir);
						if (!modulePath.empty()) {
							// Look for method definitions in the module
							result = findMethodInModule(modulePath, word);
							if (!json_is_null(result)) {
								break;
							}
						}
					}

					// If still not found, search for struct definitions in imported modules
					if (json_is_null(result)) {
						for (const auto& moduleName : importedModules) {
							std::string modulePath = resolveModulePath(moduleName, sourceDir);
							if (!modulePath.empty()) {
								result = findDefinitionInModule(modulePath, word, "struct");
								if (!json_is_null(result)) {
									break;
								}
							}
						}
					}

					// If still not found, search sibling files for struct definitions
					if (json_is_null(result)) {
						std::vector<std::string> siblings =
								qdcli::getSiblingQdFiles(filePath, qdcli::SiblingPaths::AS_WRITTEN, documentText);
						for (const auto& siblingPath : siblings) {
							result = findDefinitionInModule(siblingPath, word, "struct");
							if (!json_is_null(result)) {
								break;
							}
							// Also search for functions in siblings
							result = findDefinitionInModule(siblingPath, word, "function");
							if (!json_is_null(result)) {
								break;
							}
						}
					}
				}

				// If still not found, try scoped identifiers (module::symbol)
				if (json_is_null(result) && word.find("::") != std::string::npos) {
					// Extract module name and symbol name
					size_t colonPos = word.find("::");
					std::string moduleName = word.substr(0, colonPos);
					std::string symbolName = word.substr(colonPos + 2);

					// Get source directory from URI
					std::string filePath = lspUriToPath(uri);
					std::string sourceDir = std::filesystem::path(filePath).parent_path().string();

					// Resolve module path
					std::string modulePath = resolveModulePath(moduleName, sourceDir);

					if (!modulePath.empty()) {
						// Try to find the symbol as a function first, then as a constant, then as a struct
						result = findDefinitionInModule(modulePath, symbolName, "function");
						if (json_is_null(result)) {
							result = findDefinitionInModule(modulePath, symbolName, "constant");
						}
						if (json_is_null(result)) {
							result = findDefinitionInModule(modulePath, symbolName, "struct");
						}
					}
				}
			}
		}
	}

	sendResult(id, result);
}

void QuadrateLSP::handleFoldingRange(const std::string& id, const std::string& uri) {
	// Get document text
	std::string documentText = getDocumentText(uri);

	json_t* ranges = json_array();

	if (!documentText.empty()) {
		// Parse the document
		SourceAst ast;
		Qd::IAstNode* root = ast.generate(documentText.c_str(), false, nullptr);

		if (root && !ast.hasErrors() && root->type() == Qd::IAstNode::Type::PROGRAM) {
			// Helper lambda to recursively find folding ranges
			std::function<void(Qd::IAstNode*)> findFoldingRanges = [&](Qd::IAstNode* node) {
				if (!node) {
					return;
				}

				size_t startLine = 0;
				size_t endLine = 0;
				std::string kind;

				// Check for foldable constructs
				if (node->type() == Qd::IAstNode::Type::FUNCTION_DECLARATION) {
					Qd::AstNodeFunctionDeclaration* funcNode = static_cast<Qd::AstNodeFunctionDeclaration*>(node);
					startLine = funcNode->line() > 0 ? funcNode->line() - 1 : 0;

					// Find the end line by looking at the last instruction
					if (funcNode->childCount() > 0) {
						Qd::IAstNode* lastChild = funcNode->child(funcNode->childCount() - 1);
						if (lastChild) {
							endLine = lastChild->line() > 0 ? lastChild->line() - 1 : startLine;
						}
					}
					// If no children, just fold the declaration line
					if (endLine <= startLine) {
						endLine = startLine;
					}
					kind = "region";
				} else if (node->type() == Qd::IAstNode::Type::IF_STATEMENT) {
					startLine = node->line() > 0 ? node->line() - 1 : 0;
					// Find end by traversing children
					std::function<size_t(Qd::IAstNode*)> findMaxLine = [&](Qd::IAstNode* n) -> size_t {
						if (!n) {
							return 0;
						}
						size_t maxLine = n->line() > 0 ? n->line() - 1 : 0;
						for (size_t i = 0; i < n->childCount(); i++) {
							size_t childMax = findMaxLine(n->child(i));
							if (childMax > maxLine) {
								maxLine = childMax;
							}
						}
						return maxLine;
					};
					endLine = findMaxLine(node);
					kind = "region";
				} else if (node->type() == Qd::IAstNode::Type::FOR_STATEMENT ||
						   node->type() == Qd::IAstNode::Type::LOOP_STATEMENT) {
					startLine = node->line() > 0 ? node->line() - 1 : 0;
					std::function<size_t(Qd::IAstNode*)> findMaxLine = [&](Qd::IAstNode* n) -> size_t {
						if (!n) {
							return 0;
						}
						size_t maxLine = n->line() > 0 ? n->line() - 1 : 0;
						for (size_t i = 0; i < n->childCount(); i++) {
							size_t childMax = findMaxLine(n->child(i));
							if (childMax > maxLine) {
								maxLine = childMax;
							}
						}
						return maxLine;
					};
					endLine = findMaxLine(node);
					kind = "region";
				} else if (node->type() == Qd::IAstNode::Type::IMPORT_STATEMENT) {
					// Import blocks can be folded
					startLine = node->line() > 0 ? node->line() - 1 : 0;
					// For imports, we'd need to find the closing brace
					// For now, just don't fold single-line imports
					kind = "imports";
				} else if (node->type() == Qd::IAstNode::Type::STRUCT_DECLARATION) {
					startLine = node->line() > 0 ? node->line() - 1 : 0;
					std::function<size_t(Qd::IAstNode*)> findMaxLine = [&](Qd::IAstNode* n) -> size_t {
						if (!n) {
							return 0;
						}
						size_t maxLine = n->line() > 0 ? n->line() - 1 : 0;
						for (size_t i = 0; i < n->childCount(); i++) {
							size_t childMax = findMaxLine(n->child(i));
							if (childMax > maxLine) {
								maxLine = childMax;
							}
						}
						return maxLine;
					};
					endLine = findMaxLine(node);
					kind = "region";
				}

				// Add folding range if we found a valid one
				if (!kind.empty() && endLine > startLine) {
					json_t* range = json_object();
					json_object_set_new(range, "startLine", json_integer(static_cast<json_int_t>(startLine)));
					json_object_set_new(range, "endLine", json_integer(static_cast<json_int_t>(endLine)));
					json_object_set_new(range, "kind", json_string(kind.c_str()));
					json_array_append_new(ranges, range);
				}

				// Recurse into children
				for (size_t i = 0; i < node->childCount(); i++) {
					findFoldingRanges(node->child(i));
				}
			};

			// Process all top-level nodes
			for (size_t i = 0; i < root->childCount(); i++) {
				findFoldingRanges(root->child(i));
			}
		}
	}

	sendResult(id, ranges);
}

void QuadrateLSP::handleDocumentHighlight(
		const std::string& id, const std::string& uri, size_t line, size_t character) {
	std::string documentText = getDocumentText(uri);
	json_t* highlights = json_array();

	std::string word = documentText.empty() ? "" : getWordAtPosition(documentText, line, character);
	if (!word.empty()) {
		SourceAst ast;
		Qd::IAstNode* root = ast.generate(documentText.c_str(), false, nullptr);

		if (root && !ast.hasErrors()) {
			for (const NameOccurrence& occurrence :
					findNameOccurrences(uri, documentText, root, word, line, character)) {
				json_t* location = makeLocationAt(uri, occurrence.line, occurrence.column, occurrence.length);
				json_t* highlight = json_object();
				json_object_set(highlight, "range", json_object_get(location, "range"));
				// DocumentHighlightKind: 1 = Text, 2 = Read, 3 = Write
				json_object_set_new(highlight, "kind", json_integer(occurrence.declaration ? 3 : 2));
				json_decref(location);
				json_array_append_new(highlights, highlight);
			}
		}
	}

	sendResult(id, highlights);
}

void QuadrateLSP::handleReferences(
		const std::string& id, const std::string& uri, size_t line, size_t character, bool includeDeclaration) {
	std::string documentText = getDocumentText(uri);
	json_t* locations = json_array();

	std::string word = documentText.empty() ? "" : getWordAtPosition(documentText, line, character);
	if (!word.empty()) {
		SourceAst ast;
		Qd::IAstNode* root = ast.generate(documentText.c_str(), false, nullptr);

		if (root && !ast.hasErrors()) {
			for (const NameOccurrence& occurrence :
					findNameOccurrences(uri, documentText, root, word, line, character)) {
				if (occurrence.declaration && !includeDeclaration) {
					continue;
				}
				json_array_append_new(
						locations, makeLocationAt(uri, occurrence.line, occurrence.column, occurrence.length));
			}
		}
	}

	sendResult(id, locations);
}

static bool isValidIdentifier(const std::string& name) {
	if (name.empty() || !(std::isalpha(static_cast<unsigned char>(name[0])) || name[0] == '_')) {
		return false;
	}
	return std::all_of(name.begin(), name.end(), isIdentifierChar);
}

bool QuadrateLSP::findRenameTarget(const std::string& uri, const std::string& documentText, size_t line,
		size_t character, std::string& word, std::vector<NameOccurrence>& occurrences, bool& isLocal,
		std::string& error) {
	word = documentText.empty() ? "" : getWordAtPosition(documentText, line, character);
	if (word.empty()) {
		error = "No symbol to rename at this position";
		return false;
	}
	if (word.find("::") != std::string::npos) {
		error = "Cannot rename a module-qualified name";
		return false;
	}
	if (lspIsReservedName(word)) {
		error = "Cannot rename built-in '" + word + "'";
		return false;
	}

	SourceAst ast;
	Qd::IAstNode* root = ast.generate(documentText.c_str(), false, nullptr);
	if (!root || ast.hasErrors()) {
		error = "Cannot rename while the document has errors";
		return false;
	}

	occurrences = findNameOccurrences(uri, documentText, root, word, line, character, &isLocal);
	bool atCursor = std::any_of(occurrences.begin(), occurrences.end(),
			[&](const NameOccurrence& occurrence) { return occurrenceContains(occurrence, line, character); });
	if (!atCursor) {
		error = "No renameable symbol at this position";
		return false;
	}
	return true;
}

void QuadrateLSP::handlePrepareRename(const std::string& id, const std::string& uri, size_t line, size_t character) {
	std::string documentText = getDocumentText(uri);
	std::string word;
	std::vector<NameOccurrence> occurrences;
	bool isLocal = false;
	std::string error;
	json_t* result = json_null();

	if (findRenameTarget(uri, documentText, line, character, word, occurrences, isLocal, error)) {
		for (const NameOccurrence& occurrence : occurrences) {
			if (occurrenceContains(occurrence, line, character)) {
				json_t* location = makeLocationAt(uri, occurrence.line, occurrence.column, occurrence.length);
				json_decref(result);
				result = json_object();
				json_object_set(result, "range", json_object_get(location, "range"));
				json_object_set_new(result, "placeholder", json_string(word.c_str()));
				json_decref(location);
				break;
			}
		}
	}

	sendResult(id, result);
}

void QuadrateLSP::handleRename(
		const std::string& id, const std::string& uri, size_t line, size_t character, const std::string& newName) {
	if (!isValidIdentifier(newName)) {
		sendError(id, -32602, "'" + newName + "' is not a valid identifier");
		return;
	}
	if (lspIsReservedName(newName)) {
		sendError(id, -32602, "'" + newName + "' is a reserved name");
		return;
	}

	std::string documentText = getDocumentText(uri);
	std::string word;
	std::vector<NameOccurrence> occurrences;
	bool isLocal = false;
	std::string error;
	if (!findRenameTarget(uri, documentText, line, character, word, occurrences, isLocal, error)) {
		sendError(id, -32803, error);
		return;
	}

	json_t* changes = json_object();
	auto addEdits = [&](const std::string& editUri, const std::vector<NameOccurrence>& found) {
		if (found.empty()) {
			return;
		}
		json_t* edits = json_array();
		for (const NameOccurrence& occurrence : found) {
			json_t* location = makeLocationAt(editUri, occurrence.line, occurrence.column, occurrence.length);
			json_t* edit = json_object();
			json_object_set(edit, "range", json_object_get(location, "range"));
			json_object_set_new(edit, "newText", json_string(newName.c_str()));
			json_decref(location);
			json_array_append_new(edits, edit);
		}
		json_object_set_new(changes, editUri.c_str(), edits);
	};

	addEdits(uri, occurrences);

	// An edited file takes along the files it shares a program with, such as every program beside a helper file
	std::vector<std::string> pending; // URIs
	std::set<std::string> visited;
	auto visit = [&](const std::string& path) { // By real path, as an editor may spell a URI in its own way
		std::error_code ec;
		return visited.insert(std::filesystem::weakly_canonical(path, ec).string()).second;
	};
	const std::string filePath = lspUriToPath(uri);
	if (!isLocal && !filePath.empty()) {
		visit(filePath);
		pending.push_back(uri);
	}
	while (!pending.empty()) {
		const std::string editedUri = pending.back();
		pending.pop_back();
		for (const auto& path : programFilesOf(editedUri)) {
			if (!visit(path)) {
				continue;
			}
			const std::string otherUri = lspPathToUri(path);
			const std::string text = getDocumentText(otherUri);
			if (text.find(word) == std::string::npos) {
				continue;
			}

			SourceAst ast;
			Qd::IAstNode* root = ast.generate(text.c_str(), false, nullptr);
			if (!root || ast.hasErrors()) {
				continue;
			}

			const auto groups = nameGroups(root, word, [&] { return isGlobalInOtherFile(otherUri, word); });
			const std::vector<NameOccurrence> found = nameOccurrences(text, groups[0], word, false);
			if (!found.empty()) {
				addEdits(otherUri, found);
				pending.push_back(otherUri);
			}
		}
	}

	json_t* workspaceEdit = json_object();
	json_object_set_new(workspaceEdit, "changes", changes);
	sendResult(id, workspaceEdit);
}
