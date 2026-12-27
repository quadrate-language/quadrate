// Shared helpers for ast parser implementation files
// Not part of public API

#ifndef QD_QC_AST_PARSE_H
#define QD_QC_AST_PARSE_H

#include "ast_node_block.h"
#include "ast_node_comment.h"
#include "source_utils.h"
#include <quadrate/qc/instructions.h>
#include <quadrate/qc/numeric_literal.h>
#include <quadrate/qc/type_names.h>

#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <memory>
#include <quadrate/qc/ast.h>
#include <quadrate/qc/ast_node.h>
#include <quadrate/qc/ast_node_anonymous_function.h>
#include <quadrate/qc/ast_node_array_literal.h>
#include <quadrate/qc/ast_node_break.h>
#include <quadrate/qc/ast_node_conditional_break.h>
#include <quadrate/qc/ast_node_constant.h>
#include <quadrate/qc/ast_node_continue.h>
#include <quadrate/qc/ast_node_defer.h>
#include <quadrate/qc/ast_node_enum.h>
#include <quadrate/qc/ast_node_for.h>
#include <quadrate/qc/ast_node_function.h>
#include <quadrate/qc/ast_node_function_pointer.h>
#include <quadrate/qc/ast_node_identifier.h>
#include <quadrate/qc/ast_node_if.h>
#include <quadrate/qc/ast_node_import.h>
#include <quadrate/qc/ast_node_instruction.h>
#include <quadrate/qc/ast_node_literal.h>
#include <quadrate/qc/ast_node_local.h>
#include <quadrate/qc/ast_node_loop.h>
#include <quadrate/qc/ast_node_parameter.h>
#include <quadrate/qc/ast_node_program.h>
#include <quadrate/qc/ast_node_return.h>
#include <quadrate/qc/ast_node_scoped.h>
#include <quadrate/qc/ast_node_string_interpolation.h>
#include <quadrate/qc/ast_node_struct.h>
#include <quadrate/qc/ast_node_switch.h>
#include <quadrate/qc/ast_node_test.h>
#include <quadrate/qc/ast_node_type_alias.h>
#include <quadrate/qc/ast_node_use.h>
#include <quadrate/qc/colors.h>
#include <quadrate/qc/error_reporter.h>
#include <u8t/scanner.h>
#include <vector>

// RAII guard for temporary AST node vectors — deletes unflushed nodes on scope exit
class TempNodeGuard {
	std::vector<Qd::IAstNode*>& mNodes;

public:
	explicit TempNodeGuard(std::vector<Qd::IAstNode*>& nodes) : mNodes(nodes) {
	}

	~TempNodeGuard() {
		for (auto* node : mNodes) {
			delete node;
		}
	}

	// Call after flushing nodes to parent — clears without deleting
	void release() {
		mNodes.clear();
	}
};

namespace Qd {

	// Maximum recursive-descent nesting depth. The recursive parse functions
	// (block bodies, nested struct construction) have no natural bound, so
	// pathologically nested input would overflow the native stack and crash.
	// This caps the depth well below an 8 MB stack while staying far above any
	// realistic hand-written nesting.
	inline constexpr int kMaxParseDepth = 512;

	// Current recursive-descent depth, per thread (the parser is used from
	// multiple threads, e.g. the language server).
	inline thread_local int gParseDepth = 0;

	// RAII guard: increments the recursion depth on entry to a recursive parse
	// function and restores it on exit. Construct one at the top of each
	// recursive parser and bail out cleanly when exceeded() is true.
	class ParseDepthGuard {
	public:
		ParseDepthGuard() {
			++gParseDepth;
		}

		~ParseDepthGuard() {
			--gParseDepth;
		}

		ParseDepthGuard(const ParseDepthGuard&) = delete;
		ParseDepthGuard& operator=(const ParseDepthGuard&) = delete;

		bool exceeded() const {
			return gParseDepth > kMaxParseDepth;
		}
	};

} // namespace Qd

namespace Qd {

	// SourceMaps, tCurrentSourceMaps and the fast* lookups live in source_utils.h.

	// Helper to set position on a node from scanner - uses optimized maps if available
	/** @brief Source line of the token the scanner is currently on (1-based). */
	inline size_t currentScannerLine(u8t_scanner* scanner, const char* src) {
		size_t charPos = u8t_scanner_token_start(scanner);
		size_t line, column;
		if (tCurrentSourceMaps) {
			size_t bytePos = tCurrentSourceMaps->charByteMap.getByteOffset(charPos);
			tCurrentSourceMaps->lineMap.getLineColumn(bytePos, &line, &column);
		} else {
			size_t bytePos = fastCharToByteOffset(src, charPos);
			fastLineColumn(src, bytePos, &line, &column);
		}
		return line;
	}

	// Line and column of the token just scanned.
	inline void tokenPosition(u8t_scanner* scanner, const char* src, size_t* line, size_t* column) {
		size_t charPos = u8t_scanner_token_start(scanner);

		if (tCurrentSourceMaps) {
			// O(log n) lookup using precomputed tables
			size_t bytePos = tCurrentSourceMaps->charByteMap.getByteOffset(charPos);
			tCurrentSourceMaps->lineMap.getLineColumn(bytePos, line, column);
		} else {
			// Fallback: O(n) lookup
			size_t bytePos = fastCharToByteOffset(src, charPos);
			fastLineColumn(src, bytePos, line, column);
		}
	}

	inline void setNodePosition(IAstNode* node, u8t_scanner* scanner, const char* src) {
		size_t line, column;
		tokenPosition(scanner, src, &line, &column);
		node->setPosition(line, column);
	}

	// Check if an identifier is a built-in type name (used for unnamed parameter disambiguation)
	inline bool isTypeName(const std::string& name) {
		return isPrimitiveTypeName(name) || !builtinTypeAliasTarget(name).empty();
	}

	// Where the first unterminated block comment in the current parse started, or
	// {0, 0} when there is none. parseComment cannot reach the ErrorReporter -- it is
	// called from seven places that do not all hold one -- so it records the position
	// here and Ast::generate reports it once the parse is done. Per thread, like
	// gParseDepth, because the language server parses from several.
	inline thread_local size_t gUnterminatedBlockCommentLine = 0;
	inline thread_local size_t gUnterminatedBlockCommentColumn = 0;

	// Where the first unterminated string literal in the current parse started, or
	// {0, 0} when there is none. Recorded rather than reported for the same reason as
	// the block comment above: most of the sites that consume a U8T_STRING token have
	// no ErrorReporter to hand.
	inline thread_local size_t gUnterminatedStringLine = 0;
	inline thread_local size_t gUnterminatedStringColumn = 0;

	// u8t ends a string token at EOF exactly as it does at a closing quote, so an
	// unterminated literal silently swallows the rest of the file and the parser then
	// blames whatever is missing at the last line -- or, for `use "abc`, accepts the
	// rest of the file as a module name. Returns false for such a token and records
	// where it started, so Ast::generate can report it once for the whole parse.
	// Every place that consumes a U8T_STRING has to call this.
	inline bool noteUnterminatedString(u8t_scanner* scanner, const char* src) {
		const size_t startChar = u8t_scanner_token_start(scanner);
		const size_t lenChars = u8t_scanner_token_len(scanner);
		const size_t endByte = fastCharToByteOffset(src, startChar + lenChars);
		const size_t srcLen = strlen(src);
		if (lenChars >= 2 && endByte != 0 && endByte <= srcLen && src[endByte - 1] == '"') {
			// ...and that quote closes the literal rather than sitting inside it. In `use "\"`
			// the last character is a quote but an escaped one, so the literal runs to the end
			// of the file; an odd number of backslashes before it means it is escaped.
			size_t backslashes = 0;
			while (backslashes + 1 < endByte && src[endByte - 2 - backslashes] == '\\') {
				backslashes++;
			}
			if (backslashes % 2 == 0) {
				return true;
			}
		}
		if (gUnterminatedStringLine == 0) {
			size_t line, column;
			if (tCurrentSourceMaps) {
				size_t bytePos = tCurrentSourceMaps->charByteMap.getByteOffset(startChar);
				tCurrentSourceMaps->lineMap.getLineColumn(bytePos, &line, &column);
			} else {
				fastLineColumn(src, fastCharToByteOffset(src, startChar), &line, &column);
			}
			gUnterminatedStringLine = line;
			gUnterminatedStringColumn = column;
		}
		return false;
	}

	// The end of the block comment whose text starts at `text`, just past its opening: its closing
	// `*/`, or the end of the source when there is none. Block comments nest.
	inline const char* blockCommentEnd(const char* text) {
		int nestingDepth = 1;
		// text[1] is always safe to read while text[0] is not the NUL.
		while (*text != '\0') {
			if (text[0] == '/' && text[1] == '*') {
				nestingDepth++;
				text += 2;
			} else if (text[0] == '*' && text[1] == '/') {
				if (--nestingDepth == 0) {
					break;
				}
				text += 2;
			} else {
				text++;
			}
		}
		return text;
	}

	// Helper to parse a comment (// or /* */)
	// Returns the comment node, or nullptr if not a comment
	// firstSlashPos: character position of the first slash (SIZE_MAX if no slash was seen)
	inline AstNodeComment* parseComment(u8t_scanner* scanner, const char* src, size_t firstSlashPos, char32_t token) {
		if (firstSlashPos == SIZE_MAX) {
			return nullptr;
		}

		// Check that the current token is adjacent to the first slash (no whitespace between them)
		size_t currentTokenPos = u8t_scanner_token_start(scanner);
		if (currentTokenPos != firstSlashPos + 1) {
			// There's whitespace between the slashes - not a comment
			return nullptr;
		}

		AstNodeComment::CommentType commentType;
		if (token == '/') {
			commentType = AstNodeComment::CommentType::LINE;
		} else if (token == '*') {
			commentType = AstNodeComment::CommentType::BLOCK;
		} else {
			return nullptr;
		}

		// Capture comment start position - use optimized maps if available
		size_t commentStartCharPos = firstSlashPos;
		size_t commentStartBytePos;
		size_t commentLine, commentColumn;
		if (tCurrentSourceMaps) {
			commentStartBytePos = tCurrentSourceMaps->charByteMap.getByteOffset(commentStartCharPos);
			tCurrentSourceMaps->lineMap.getLineColumn(commentStartBytePos, &commentLine, &commentColumn);
		} else {
			commentStartBytePos = fastCharToByteOffset(src, commentStartCharPos);
			fastLineColumn(src, commentStartBytePos, &commentLine, &commentColumn);
		}

		// Get character position and convert to byte offset for content start
		size_t charPos = u8t_scanner_token_start(scanner);
		size_t tokenLen = u8t_scanner_token_len(scanner);
		size_t bytePos;
		if (tCurrentSourceMaps) {
			bytePos = tCurrentSourceMaps->charByteMap.getByteOffset(charPos + tokenLen);
		} else {
			bytePos = fastCharToByteOffset(src, charPos + tokenLen);
		}

		// Read comment text directly from source
		const char* commentStart = src + bytePos;
		const char* commentEnd = commentStart;

		if (commentType == AstNodeComment::CommentType::LINE) {
			// Read until end of line
			while (*commentEnd != '\0' && *commentEnd != '\n' && *commentEnd != '\r') {
				commentEnd++;
			}
		} else {
			commentEnd = blockCommentEnd(commentStart);
			if (*commentEnd == '\0' && gUnterminatedBlockCommentLine == 0) {
				gUnterminatedBlockCommentLine = commentLine;
				gUnterminatedBlockCommentColumn = commentColumn;
			}
		}

		std::string commentText(commentStart, static_cast<size_t>(commentEnd - commentStart));

		// Advance scanner past the comment by directly updating the internal pointer
		// This avoids the scanner interpreting special characters (like ") inside comments
		// NOTE: The scanner's _token_start tracks character positions (codepoints), not bytes
		// So we must count UTF-8 characters when advancing the position
		if (commentType == AstNodeComment::CommentType::LINE) {
			size_t skipChars = countUtf8Chars(commentStart, commentEnd);
			scanner->_str = commentEnd;
			scanner->_token_start += skipChars;
			// Set _token_len to 1 to simulate having scanned the last character
			// This matches the behavior of the original loop-based approach
			scanner->_token_len = 1;
		} else {
			// For block comments, advance past the closing */
			const char* blockEnd = commentEnd;
			if (*blockEnd == '*' && *(blockEnd + 1) == '/') {
				blockEnd += 2;
			}
			size_t skipChars = countUtf8Chars(commentStart, blockEnd);
			scanner->_str = blockEnd;
			scanner->_token_start += skipChars;
			scanner->_token_len = 1;
		}

		// Create and return comment node with pre-captured position
		AstNodeComment* comment = new AstNodeComment(commentText, commentType);
		comment->setPosition(commentLine, commentColumn);
		return comment;
	}

	// Helper to peek the immediate next character from source (no whitespace skip)
	// Returns the character or 0 if end of string
	inline char32_t peekNextChar(u8t_scanner* scanner, const char* src) {
		// Get current position after last token
		size_t tokenStart = u8t_scanner_token_start(scanner);
		size_t tokenLen = u8t_scanner_token_len(scanner);
		size_t pos = tokenStart + tokenLen;

		// Convert character index to byte offset
		size_t bytePos = fastCharToByteOffset(src, pos);

		if (src[bytePos] != '\0') {
			return static_cast<char32_t>(static_cast<unsigned char>(src[bytePos]));
		}
		return 0;
	}

	// Skips the comment that starts at `token`, the token just scanned, for a loop that has
	// nowhere to keep one. Returns false, with nothing consumed, when `token` does not start a
	// comment: a '/' that divides is still the caller's.
	inline bool skipComment(u8t_scanner* scanner, const char* src, char32_t token) {
		if (token != U'/') {
			return false;
		}
		const char32_t next = peekNextChar(scanner, src);
		if (next != U'/' && next != U'*') {
			return false;
		}
		const size_t slashPos = u8t_scanner_token_start(scanner);
		const char32_t second = u8t_scanner_scan(scanner);
		const std::unique_ptr<AstNodeComment> comment(parseComment(scanner, src, slashPos, second));
		return comment != nullptr;
	}

	// In scope while the tokens of a declaration outside its body are parsed (its modifiers, a
	// function's signature, a struct's field), where a comment may stand between any two. quadfmt
	// writes a declaration back from the AST, which would delete a skipped comment from the file, so
	// a scope records that it had one, and quadfmt keeps its source.
	class SignatureScope {
	public:
		explicit SignatureScope(const char* src) : mSrc(src), mOuter(tCurrent) {
			tCurrent = this;
		}

		~SignatureScope() {
			tCurrent = mOuter;
		}

		SignatureScope(const SignatureScope&) = delete;
		SignatureScope& operator=(const SignatureScope&) = delete;

		bool sawComment() const {
			return mSawComment;
		}

		static SignatureScope* current() {
			return tCurrent;
		}

		// Scans the next token that is not a comment
		char32_t scan(u8t_scanner* scanner) {
			char32_t token = u8t_scanner_scan(scanner);
			while (skipComment(scanner, mSrc, token)) {
				mSawComment = true;
				token = u8t_scanner_scan(scanner);
			}
			return token;
		}

	private:
		static inline thread_local SignatureScope* tCurrent = nullptr;

		const char* mSrc;
		SignatureScope* mOuter;
		bool mSawComment = false;
	};

	// Scans the next token of a declaration or a type, past any comment when in a SignatureScope
	inline char32_t scanTypeToken(u8t_scanner* scanner) {
		SignatureScope* signature = SignatureScope::current();
		return signature != nullptr ? signature->scan(scanner) : u8t_scanner_scan(scanner);
	}

	// The next character that is not in a comment, or in whitespace either with `skipSpace`.
	// Returns 0 at the end of the source. Consumes nothing.
	inline char32_t peekPastComments(const u8t_scanner* scanner, bool skipSpace) {
		const char* next = scanner->_str;
		while (true) {
			if (skipSpace) {
				next += strspn(next, " \t\r\n");
			}
			if (next[0] == '/' && next[1] == '/') {
				next += strcspn(next, "\r\n");
			} else if (next[0] == '/' && next[1] == '*') {
				next = blockCommentEnd(next + 2);
				next += *next == '\0' ? 0 : 2;
			} else {
				return static_cast<char32_t>(static_cast<unsigned char>(*next));
			}
		}
	}

	// The character straight after the token just scanned, past any comment when in a
	// SignatureScope. Whitespace is not skipped: `[10]i64 < x` is a comparison, not type arguments.
	inline char32_t peekTypeChar(u8t_scanner* scanner) {
		return SignatureScope::current() != nullptr ? peekPastComments(scanner, false) : u8t_scanner_peek(scanner);
	}

	// `!` (abort on failure) or `?` (propagate it) written straight after an instruction's name,
	// as `v 0 get!` on a method that shares a builtin's name. Identifiers take theirs as they
	// are parsed; an instruction's used to be attached only at a function body's top level, so
	// in a test, or inside an `if` or a loop, the `!` was dropped and a failure went unchecked.
	// `!=` is the comparison, not a suffix.
	template <typename Node>
	inline void parseErrorSuffix(Node* node, u8t_scanner* scanner, const char* src) {
		const char32_t next = peekNextChar(scanner, src);
		if (next != '!' && next != '?') {
			return;
		}
		const size_t after =
				fastCharToByteOffset(src, u8t_scanner_token_start(scanner) + u8t_scanner_token_len(scanner)) + 1;
		if (next == '!' && src[after] == '=') {
			return;
		}
		u8t_scanner_scan(scanner);
		if (next == '!') {
			node->setAbortOnError(true);
		} else {
			node->setPropagateOnError(true);
		}
	}

	// Reports a `_` written into a number, having just scanned one. The language has no
	// digit separator, so `1_000` is the integer 1 followed by the identifier `_000`, and
	// left alone that is a silent wrong answer rather than an error: an enum took the
	// digits before the `_` for its value and read the rest as its next variant, and a
	// struct field default took the same wrong number. Returns true when it reported,
	// having taken the identifier with it so that one bad number is one error.
	inline bool noteDigitSeparator(
			u8t_scanner* scanner, ErrorReporter* errorReporter, const char* src, char32_t token) {
		if ((token != U8T_INTEGER && token != U8T_FLOAT) || peekNextChar(scanner, src) != U'_') {
			return false;
		}
		size_t numberLen = 0;
		const char* numberText = u8t_scanner_token_text(scanner, &numberLen);
		std::string spelling(numberText != nullptr ? numberText : "", numberLen);
		size_t line = 0;
		size_t column = 0;
		fastLineColumn(src, fastCharToByteOffset(src, u8t_scanner_token_start(scanner)), &line, &column);
		if (u8t_scanner_scan(scanner) == U8T_IDENTIFIER) {
			size_t restLen = 0;
			const char* rest = u8t_scanner_token_text(scanner, &restLen);
			spelling.append(rest != nullptr ? rest : "", restLen);
		}

		// `1_000` has a number behind it to name; `1_x` has not, and "write '1x'" would be
		// worse than saying nothing. Neither is `1_000.5` named in full -- the fraction is
		// a token away -- so the suggestion is dropped rather than made short of it.
		const char32_t after = peekNextChar(scanner, src);
		const bool numberContinues =
				after == U'.' || after == U'e' || after == U'E' || (after >= U'0' && after <= U'9');
		std::string withoutSeparators;
		for (const char c : spelling) {
			if (c != '_') {
				withoutSeparators += c;
			}
		}
		int64_t asInteger = 0;
		double asFloat = 0.0;
		const bool reads = !numberContinues && (readIntegerLiteral(withoutSeparators, asInteger) == std::errc() ||
													   readFloatLiteral(withoutSeparators, asFloat) == std::errc());

		std::string message = "Invalid numeric literal '" + spelling + "': digit separators are not supported";
		if (reads) {
			message += "; write '" + withoutSeparators + "'";
		}
		errorReporter->reportError(line, column, message.c_str());
		return true;
	}

	// Whether this parse reads a decimal float written without a `d` as a d128, for
	// Ast::setDefaultFloatD128. Set by Ast::generate for the length of one parse.
	inline thread_local bool parseFloatsAsD128 = false;

	// Ast::setAllowUnsetEnv. Set by Ast::generate for the length of one parse.
	inline thread_local bool parseAllowsUnsetEnv = false;

	// Takes the `d` that makes the number just scanned a d128 literal, as in `0.1d`. Returns
	// true, having appended the `d` to `text`, when there is one -- or when floats default to
	// d128 and this is one, which is then spelled as if the `d` had been written. A number run
	// into some other word -- `1dx` -- is reported and left as it was, as is a hex or binary
	// one: a d128 is decimal by nature, and `0b10d` would say otherwise. A hex number has
	// taken any `d` as a digit before this sees it: `0x10d` is the integer 269.
	inline bool takeD128Suffix(
			u8t_scanner* scanner, ErrorReporter* errorReporter, const char* src, char32_t token, std::string& text) {
		if (token != U8T_INTEGER && token != U8T_FLOAT) {
			return false;
		}
		if (peekNextChar(scanner, src) != U'd') {
			if (parseFloatsAsD128 && token == U8T_FLOAT && !hasRadixPrefix(text)) {
				text += 'd';
				return true;
			}
			return false;
		}
		size_t line = 0;
		size_t column = 0;
		tokenPosition(scanner, src, &line, &column);
		std::string suffix;
		if (u8t_scanner_scan(scanner) == U8T_IDENTIFIER) {
			size_t len = 0;
			const char* word = u8t_scanner_token_text(scanner, &len);
			suffix.assign(word != nullptr ? word : "", len);
		}
		if (suffix != "d") {
			const std::string message = "Invalid numeric literal '" + text + suffix +
										"': the only suffix a number takes is 'd', for a d128";
			errorReporter->reportError(line, column, message.c_str());
			return false;
		}
		if (hasRadixPrefix(text)) {
			const std::string message = "Invalid d128 literal '" + text + "d': a d128 literal is written in decimal";
			errorReporter->reportError(line, column, message.c_str());
			return false;
		}
		text += 'd';
		return true;
	}

	// The literal for the number just scanned, `d` suffix and all: INTEGER, FLOAT or D128.
	inline AstNodeLiteral* makeNumericLiteral(
			u8t_scanner* scanner, ErrorReporter* errorReporter, const char* src, char32_t token, std::string text) {
		size_t line = 0;
		size_t column = 0;
		tokenPosition(scanner, src, &line, &column);
		AstNodeLiteral::LiteralType type =
				token == U8T_FLOAT ? AstNodeLiteral::LiteralType::FLOAT : AstNodeLiteral::LiteralType::INTEGER;
		if (takeD128Suffix(scanner, errorReporter, src, token, text)) {
			type = AstNodeLiteral::LiteralType::D128;
		}
		auto* lit = new AstNodeLiteral(text, type);
		lit->setPosition(line, column);
		return lit;
	}

	// Parses the optional `<Type>` after a builtin instruction name, as in `make<Point>` or
	// `make<mod::Point>`. `typeParam` comes back empty when there is no `<` at all. Returns
	// false on a malformed one, having reported it.
	//
	// Shared because it was written out at each call site and one of them -- the field values
	// of a struct construction -- did not have it, so `P { xs = 4 make<Cell> }` built an
	// instruction with no type parameter and the backend lowered it to a `qd_make` that does
	// not exist, failing at link time.
	inline bool parseInstructionTypeParam(
			u8t_scanner* scanner, const char* src, ErrorReporter* errorReporter, size_t* n, std::string& typeParam) {
		typeParam.clear();
		// peekNextChar does not skip whitespace, which is what distinguishes `make<T>` from `len <`
		if (peekNextChar(scanner, src) != U'<') {
			return true;
		}
		u8t_scanner_scan(scanner); // Consume '<'
		if (u8t_scanner_scan(scanner) != U8T_IDENTIFIER) {
			errorReporter->reportError(scanner, "Expected type name after '<'");
			return false;
		}
		typeParam = u8t_scanner_token_text(scanner, n);

		// Qualified name: module::StructName
		if (u8t_scanner_peek(scanner) == U':') {
			u8t_scanner_scan(scanner); // Consume first ':'
			if (u8t_scanner_peek(scanner) == U':') {
				u8t_scanner_scan(scanner); // Consume second ':'
				if (u8t_scanner_scan(scanner) != U8T_IDENTIFIER) {
					errorReporter->reportError(scanner, "Expected struct name after '::'");
					return false;
				}
				typeParam += "::";
				typeParam += u8t_scanner_token_text(scanner, n);
			}
		}

		if (u8t_scanner_scan(scanner) != U'>') {
			errorReporter->reportError(scanner, "Expected '>' after type parameter");
			return false;
		}
		return true;
	}

	// Reports the token that followed a `[` where an array type was expected. `[10]i64` is the
	// interesting case: it is an expression that builds an array, not a type. Arrays are dynamic
	// and `[]i64` is the only array type there is, so a size in type position is always a
	// mistake -- and saying so beats "Expected ']'", which sends the reader looking for a typo.
	inline void reportArrayTypeBracketError(u8t_scanner* scanner, char32_t token, ErrorReporter* errorReporter) {
		if (token == U8T_INTEGER || token == U8T_IDENTIFIER) {
			errorReporter->reportError(scanner,
					"A size does not belong in an array type: '[]T' is the only array type there is, and '[n]T' is "
					"an expression that builds one");
			return;
		}
		errorReporter->reportError(scanner, "Expected ']' after '[' in an array type");
	}

	inline std::string parseTypeFrom(
			char32_t token, u8t_scanner* scanner, ErrorReporter* errorReporter, size_t fnDepth = 0);

	// Reads the `<...>` of `Type<T>` or `Type<T, U>`, in a declared type and in a construction
	// alike; the caller has consumed the '<'. Each argument is a whole type, read by parseTypeFrom, so
	// nothing in it can be skipped over: `Box<[]i64>` used to be kept as `Box<i64>`, and the
	// formatter wrote that back to the file. Returns false on a malformed list, having reported it.
	// `fnDepth` counts the `fn(...)` types around the list, as in parseTypeFrom.
	inline bool parseTypeArguments(u8t_scanner* scanner, ErrorReporter* errorReporter,
			std::vector<std::string>& typeArgs, size_t fnDepth = 0) {
		// Arguments nest as deep as the source writes them, one parseTypeFrom inside another
		ParseDepthGuard depthGuard;
		if (depthGuard.exceeded()) {
			errorReporter->reportError(scanner, "Type arguments nested too deeply");
			return false;
		}
		while (true) {
			std::string typeArg = parseTypeFrom(scanTypeToken(scanner), scanner, errorReporter, fnDepth);
			if (typeArg.empty()) {
				return false;
			}
			typeArgs.push_back(std::move(typeArg));
			const char32_t token = scanTypeToken(scanner);
			if (token == '>') {
				return true;
			}
			if (token == U8T_EOF) {
				errorReporter->reportError(scanner, "Expected '>' to close the type arguments");
				return false;
			}
			if (token != ',') {
				errorReporter->reportError(scanner, "Expected ',' or '>' after a type argument");
				return false;
			}
		}
	}

	// Type arguments as a type spells them: `<T,[]U>`
	inline std::string typeArgumentList(const std::vector<std::string>& typeArgs) {
		std::string list;
		for (size_t i = 0; i < typeArgs.size(); i++) {
			list += (i == 0 ? "<" : ",") + typeArgs[i];
		}
		return list + ">";
	}

	// The same, appended to the name in `typeStr` as the type is spelled: `Pair<T,[]U>`
	inline bool parseTypeArgumentList(
			u8t_scanner* scanner, ErrorReporter* errorReporter, std::string& typeStr, size_t fnDepth = 0) {
		std::vector<std::string> typeArgs;
		if (!parseTypeArguments(scanner, errorReporter, typeArgs, fnDepth)) {
			return false;
		}
		typeStr += typeArgumentList(typeArgs);
		return true;
	}

	// Reads the rest of a stack variable, `..name`, the first '.' having been scanned. Returns
	// it with its dots, or "" when what follows is not one.
	inline std::string scanStackVariableTail(u8t_scanner* scanner) {
		if (peekTypeChar(scanner) != '.') {
			return "";
		}
		scanTypeToken(scanner); // the second '.'
		if (scanTypeToken(scanner) != U8T_IDENTIFIER) {
			return "";
		}
		size_t n;
		return std::string("..") + u8t_scanner_token_text(scanner, &n);
	}

	// Appends the `::Name` half of a qualified type name, if one is written. The caller has
	// scanned the first half. Returns false on a `::` with no name after it, having reported it.
	inline bool parseQualifiedTypeTail(u8t_scanner* scanner, ErrorReporter* errorReporter, std::string& typeStr) {
		if (peekTypeChar(scanner) != U':') {
			return true;
		}
		scanTypeToken(scanner); // Consume first ':'
		if (peekTypeChar(scanner) != U':') {
			// A lone ':' after a type name is a mistake in every position a type appears, and
			// the character is already gone, so no caller can report it.
			errorReporter->reportError(scanner, "Unexpected ':' after a type name");
			return false;
		}
		scanTypeToken(scanner); // Consume second ':'
		size_t n;
		if (scanTypeToken(scanner) != U8T_IDENTIFIER) {
			errorReporter->reportError(scanner, "Expected a type name after '::'");
			return false;
		}
		typeStr += "::";
		typeStr += u8t_scanner_token_text(scanner, &n);
		return true;
	}

	// Appends the `::Variant` of `module::Enum::Variant` to `member`, if one is written. The caller has
	// just scanned `Enum`. A lone ':' is left for the caller.
	inline void parseEnumVariantTail(u8t_scanner* scanner, ErrorReporter* errorReporter, std::string& member) {
		if (scanner->_str[0] != ':' || scanner->_str[1] != ':') {
			return;
		}
		u8t_scanner_scan(scanner); // Consume first ':'
		u8t_scanner_scan(scanner); // Consume second ':'
		if (u8t_scanner_scan(scanner) != U8T_IDENTIFIER) {
			// The token is gone and cannot be pushed back, so it has to be reported
			errorReporter->reportError(scanner, "Expected a name after '::'");
			return;
		}
		size_t n;
		member += "::";
		member += u8t_scanner_token_text(scanner, &n);
	}

	// How deep one `fn(...)` type may sit in another. Every level is a stack frame here and in
	// the readers downstream (unifyTypeName), so the cap is what keeps a pathological source a
	// diagnostic rather than a crash, as with array types.
	constexpr size_t kMaxFnTypeDepth = 64;

	// Reads the rest of an `fn(i64 -- i64)` type, the `fn` and the '(' having been scanned:
	//
	//     fntype := 'fn' '(' item* ( '--' item* )? ')'
	//     item   := '..' name | ( name ':' )? type
	//
	// Returns "" on a malformed one, having reported it. Whatever is not an item is an error:
	// skipping it made `fn([]i64 -- i64)` the type `fn(i64 -- i64)`, ended a nested `fn(...)` at
	// the inner ')', and let the list swallow braces and comments that the formatter, which
	// counts them in the source, then read as the body's.
	inline std::string parseFnTypeTail(u8t_scanner* scanner, ErrorReporter* errorReporter, size_t fnDepth) {
		if (fnDepth >= kMaxFnTypeDepth) {
			errorReporter->reportError(scanner, "Function type nested too deeply");
			return "";
		}
		std::string typeStr = "fn(";
		bool hasSeparator = false;
		auto append = [&typeStr](const std::string& item) {
			if (typeStr.back() != '(') {
				typeStr += " ";
			}
			typeStr += item;
		};
		while (true) {
			const char32_t token = scanTypeToken(scanner);
			if (token == ')') {
				return typeStr + ")";
			}
			if (token == U8T_EOF) {
				errorReporter->reportError(scanner, "Expected ')' to close the function type");
				return "";
			}
			if (token == ',') {
				// Tolerated between items, as it is in a parameter list
				continue;
			}
			if (token == '-') {
				if (hasSeparator || peekTypeChar(scanner) != '-') {
					errorReporter->reportError(scanner, "Expected one '--' between inputs and outputs");
					return "";
				}
				scanTypeToken(scanner); // the second '-'
				hasSeparator = true;
				append("--");
				continue;
			}
			if (token == '.') {
				// A stack variable, `..a`, kept in the type string as written
				const std::string variable = scanStackVariableTail(scanner);
				if (variable.empty()) {
					errorReporter->reportError(scanner, "Expected a stack variable such as '..a'");
					return "";
				}
				append(variable);
				continue;
			}
			if (token != U8T_IDENTIFIER || peekTypeChar(scanner) != ':') {
				const std::string type = parseTypeFrom(token, scanner, errorReporter, fnDepth + 1);
				if (type.empty()) {
					return "";
				}
				append(type);
				continue;
			}

			// `name:type`, whose name documents the parameter -- it is kept for display and dropped
			// where the type is read (splitFnType) -- or a qualified type, `mod::T`
			size_t n;
			std::string item = u8t_scanner_token_text(scanner, &n);
			scanTypeToken(scanner); // the ':'
			if (peekTypeChar(scanner) == ':') {
				scanTypeToken(scanner); // the second ':'
				if (scanTypeToken(scanner) != U8T_IDENTIFIER) {
					errorReporter->reportError(scanner, "Expected a type name after '::'");
					return "";
				}
				item += "::";
				item += u8t_scanner_token_text(scanner, &n);
				if (peekTypeChar(scanner) == '<') {
					scanTypeToken(scanner); // the '<'
					if (!parseTypeArgumentList(scanner, errorReporter, item, fnDepth + 1)) {
						return "";
					}
				}
			} else {
				const std::string type = parseTypeFrom(scanTypeToken(scanner), scanner, errorReporter, fnDepth + 1);
				if (type.empty()) {
					return "";
				}
				item += ":" + type;
			}
			append(item);
		}
	}

	// The one reader for a type as it is written:
	//
	//     type      := '[' ']' type | 'fn' '(' ... ')' | '?'? qualified generics?
	//                                                 '?' for a type that may be `null`
	//     qualified := name ( '::' name )?
	//     generics  := '<' type ( ',' type )* '>'
	//
	// `token` is the type's first token, which every caller has already scanned -- looking at it
	// is how they know a type is coming at all. Returns "" on a malformed type, having reported
	// it; the caller decides whether to recover or give up on the construct.
	//
	// It recurses, which is the whole point: `[]T` used to be written out at each of the six
	// places a type can appear, none of the copies recursed, and so `[][]i64` had no spelling.
	// A qualified element type, `[]mod::Point`, had none either -- the copies read one
	// identifier and stopped.
	inline std::string parseTypeFrom(
			char32_t token, u8t_scanner* scanner, ErrorReporter* errorReporter, size_t fnDepth) {
		size_t n;

		// The `[]` wrappers are a loop rather than a recursion. Their depth is whatever the
		// source writes, and one stack frame per wrapper turns `[][][]...` repeated across a
		// file into a crash instead of a diagnostic. The cap is what keeps a type the parser
		// accepts from reaching the recursive readers downstream -- isValidTypeName peels one
		// `[]` per frame -- and nothing anyone means to write comes near it.
		constexpr size_t kMaxArrayDepth = 64;
		size_t arrayDepth = 0;
		while (token == '[') {
			const char32_t closing = scanTypeToken(scanner);
			if (closing != ']') {
				reportArrayTypeBracketError(scanner, closing, errorReporter);
				return "";
			}
			++arrayDepth;
			token = scanTypeToken(scanner);
		}
		if (arrayDepth > kMaxArrayDepth) {
			// Reported after the loop rather than inside it, so a pathological type is one
			// diagnostic and not one per bracket pair.
			errorReporter->reportError(scanner, "Array type nested too deeply");
			return "";
		}
		std::string arrayPrefix;
		arrayPrefix.reserve(arrayDepth * 2);
		for (size_t i = 0; i < arrayDepth; i++) {
			arrayPrefix += "[]";
		}

		// `*T` is what `?T` was once written. It is read as one, so that the only error is the one
		// naming the new spelling.
		const bool isOldNullable = token == '*';
		const u8t_scanner atPrefix = *scanner;
		const bool isNullable = token == '?' || isOldNullable;
		if (isNullable) {
			token = scanTypeToken(scanner);
		}
		if (token != U8T_IDENTIFIER) {
			errorReporter->reportError(
					scanner, isOldNullable ? "Expected type name after '*', and a type that may be null is written '?T'"
							 : isNullable  ? "Expected type name after '?'"
										   : "Expected a type name");
			return "";
		}

		std::string typeStr = u8t_scanner_token_text(scanner, &n);
		// With no '(' after it, `fn` is an ordinary name, which a struct may have
		if (!isNullable && typeStr == "fn" && peekTypeChar(scanner) == '(') {
			scanTypeToken(scanner); // consume '('
			const std::string fnType = parseFnTypeTail(scanner, errorReporter, fnDepth);
			return fnType.empty() ? "" : arrayPrefix + fnType;
		}
		if (!parseQualifiedTypeTail(scanner, errorReporter, typeStr)) {
			return "";
		}
		if (peekTypeChar(scanner) == '<') {
			scanTypeToken(scanner); // consume '<'
			if (!parseTypeArgumentList(scanner, errorReporter, typeStr, fnDepth)) {
				return "";
			}
		}
		if (isOldNullable) {
			u8t_scanner at = atPrefix; // the error is at the '*'
			errorReporter->reportError(&at, ("`*" + typeStr + "` is now written `?" + typeStr + "`").c_str());
		}
		return arrayPrefix + (isNullable ? "?" : "") + typeStr;
	}

	// Reads a type at a position where the caller has not scanned its first token yet.
	inline std::string parseType(u8t_scanner* scanner, ErrorReporter* errorReporter) {
		return parseTypeFrom(scanTypeToken(scanner), scanner, errorReporter);
	}

	// Parses the element type written hard against the `]` of an array literal, as in `[10]i64`,
	// `[n]mod::Point` or `[10][]i64`. `elementType` comes back empty when there is no type there
	// at all, which is what keeps `[1 2 3]` and `[] -> x` meaning exactly what they always did.
	// Returns false on a malformed one, having reported it.
	//
	// The adjacency is the whole disambiguation: `[10]i64` is ten zeros, `[10] i64` is a
	// one-element array followed by a stray word. Same discipline as parseInstructionTypeParam,
	// and for the same reason -- peekNextChar does not skip whitespace. It is also what decides
	// a `[` here: `[10][]i64` is ten empty `[]i64`, while the two adjacent literals that could
	// otherwise be read out of it are written `[10] []i64`, with the space.
	inline bool parseArrayLiteralElementType(
			u8t_scanner* scanner, const char* src, ErrorReporter* errorReporter, std::string& elementType) {
		elementType.clear();
		const char32_t next = peekNextChar(scanner, src);
		if (next == U'[') {
			u8t_scanner_scan(scanner); // Consume the '[' that opens the element type
			// `[]` is the only thing an element type can start with. Anything else means two
			// array literals were written against each other, which is the likelier mistake by
			// far -- and reporting it as a size in an array type sends the reader looking for a
			// type they did not write.
			if (u8t_scanner_peek(scanner) != U']') {
				errorReporter->reportError(scanner,
						"Two array literals written against each other: the '[' after a ']' opens the first "
						"one's element type. Separate them with a space");
				return false;
			}
			elementType = parseTypeFrom('[', scanner, errorReporter);
			return !elementType.empty();
		}
		const bool startsTypeName = (next >= U'a' && next <= U'z') || (next >= U'A' && next <= U'Z') || next == U'_';
		if (!startsTypeName) {
			return true;
		}
		elementType = parseTypeFrom(u8t_scanner_scan(scanner), scanner, errorReporter);
		return !elementType.empty();
	}

	// Parse string interpolation: $"hello {name} is {age}" desugars to
	// sb::new "hello " sb::append name sb::append_int " is " sb::append age sb::append_int sb::finish
	// Called after '$' and the string token have both been consumed.
	inline void parseStringInterpolation(
			const std::string& raw, u8t_scanner* scanner, const char* src, std::vector<IAstNode*>& out) {
		// Create a STRING_INTERPOLATION node that preserves the template text.
		// It gets expanded to sb::new/append/finish nodes after parsing (in Ast::generate)
		// so that semantic validation and codegen see the expanded form.
		auto* node = new AstNodeStringInterpolation(raw);
		setNodePosition(node, scanner, src);
		out.push_back(node);
	}

	// Expand a STRING_INTERPOLATION node into sb::new/append/finish nodes.
	// Returns the expanded nodes (caller takes ownership).
	static inline std::vector<IAstNode*> expandStringInterpolation(AstNodeStringInterpolation* interpNode) {
		std::vector<IAstNode*> out;
		const std::string& raw = interpNode->templateString();
		size_t line = interpNode->line();
		size_t col = interpNode->column();

		auto* sbNew = new AstNodeScopedIdentifier("sb", "new");
		sbNew->setPosition(line, col);
		out.push_back(sbNew);

		std::string current;
		for (size_t i = 0; i < raw.size(); i++) {
			if (raw[i] == '{') {
				if (!current.empty()) {
					auto* lit = new AstNodeLiteral("\"" + current + "\"", AstNodeLiteral::LiteralType::STRING);
					lit->setPosition(line, col);
					out.push_back(lit);
					auto* app = new AstNodeScopedIdentifier("sb", "append");
					app->setPosition(line, col);
					out.push_back(app);
				}
				current.clear();
				size_t j = i + 1;
				std::string expr;
				while (j < raw.size() && raw[j] != '}') {
					expr += raw[j];
					j++;
				}
				i = j;
				if (!expr.empty()) {
					auto colonPos = expr.find("::");
					if (colonPos != std::string::npos) {
						std::string mod = expr.substr(0, colonPos);
						std::string func = expr.substr(colonPos + 2);
						auto* scoped = new AstNodeScopedIdentifier(mod, func);
						scoped->setPosition(line, col);
						out.push_back(scoped);
					} else {
						auto* ident = new AstNodeIdentifier(expr);
						ident->setPosition(line, col);
						out.push_back(ident);
					}
					auto* appExpr = new AstNodeScopedIdentifier("sb", "append_any");
					appExpr->setPosition(line, col);
					out.push_back(appExpr);
				}
			} else if (raw[i] == '\\' && i + 1 < raw.size()) {
				current += raw[i];
				current += raw[i + 1];
				i++;
			} else {
				current += raw[i];
			}
		}
		if (!current.empty()) {
			auto* lit = new AstNodeLiteral("\"" + current + "\"", AstNodeLiteral::LiteralType::STRING);
			lit->setPosition(line, col);
			out.push_back(lit);
			auto* app = new AstNodeScopedIdentifier("sb", "append");
			app->setPosition(line, col);
			out.push_back(app);
		}
		auto* sbFinish = new AstNodeScopedIdentifier("sb", "finish");
		sbFinish->setPosition(line, col);
		out.push_back(sbFinish);

		return out;
	}

	// Recursively walk the AST and expand all STRING_INTERPOLATION nodes in blocks
	static inline void expandAllStringInterpolations(IAstNode* node) {
		if (!node) {
			return;
		}

		if (node->type() == IAstNode::Type::BLOCK) {
			auto* block = static_cast<AstNodeBlock*>(node);
			// Walk children in reverse so indices stay valid after replacement
			for (size_t i = block->childCount(); i > 0; i--) {
				IAstNode* child = block->child(i - 1);
				if (!child) {
					// child() returns null for absent optional children (e.g. a loop with no
					// body), so this is reachable, not merely defensive.
					continue;
				}
				if (child->type() == IAstNode::Type::STRING_INTERPOLATION) {
					auto expanded = expandStringInterpolation(static_cast<AstNodeStringInterpolation*>(child));
					for (auto* n : expanded) {
						n->setParent(block);
					}
					block->replaceChildWithMany(i - 1, expanded);
				} else {
					expandAllStringInterpolations(child);
				}
			}
		} else if (node->type() == IAstNode::Type::PROGRAM) {
			// Program children can contain blocks (function bodies, test bodies)
			for (size_t i = 0; i < node->childCount(); i++) {
				expandAllStringInterpolations(node->child(i));
			}
		} else {
			// Recurse into children of other node types
			for (size_t i = 0; i < node->childCount(); i++) {
				expandAllStringInterpolations(node->child(i));
			}
		}
	}

	// Helper to peek the next non-whitespace character from source
	// Returns the character or 0 if end of string
	inline char32_t peekNextNonWhitespace(u8t_scanner* scanner, const char* src) {
		// Get current position after last token
		size_t tokenStart = u8t_scanner_token_start(scanner);
		size_t tokenLen = u8t_scanner_token_len(scanner);
		size_t pos = tokenStart + tokenLen;

		// Convert character index to byte offset
		size_t bytePos = fastCharToByteOffset(src, pos);

		// Skip whitespace
		while (src[bytePos] != '\0') {
			char c = src[bytePos];
			if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
				bytePos++;
			} else {
				return static_cast<char32_t>(static_cast<unsigned char>(c));
			}
		}
		return 0;
	}

	// Whether `==` is what follows the token just scanned. In `S { n = 3 x == }` the `x` is an operand,
	// not the name of a field.
	inline bool equalityFollows(const u8t_scanner* scanner) {
		const char* next = scanner->_str;
		next += strspn(next, " \t\r\n");
		return next[0] == '=' && next[1] == '=';
	}

	// Whether the '<' after `name`, the token just scanned, opens type arguments, as in `Box<i64> { ... }`.
	// They touch the name of a struct, which starts with a capital: `limits::I64Max < x` is a
	// comparison. Nor do `<=` and `<<`, a field read as in `math::Vec3 <<z`, open any.
	inline bool typeArgumentsFollow(const u8t_scanner* scanner, const std::string& name) {
		const char* next = scanner->_str;
		return !name.empty() && std::isupper(static_cast<unsigned char>(name[0])) && next[0] == '<' && next[1] != '=' &&
			   next[1] != '<';
	}

	// Peeks the next whitespace-separated word from the source, without consuming anything.
	// `peekNextNonWhitespace` answers with one character, which is not enough to tell `stack fn (`
	// from an identifier that merely starts with an 'f'.
	inline std::string peekNextWord(u8t_scanner* scanner, const char* src) {
		size_t tokenStart = u8t_scanner_token_start(scanner);
		size_t tokenLen = u8t_scanner_token_len(scanner);
		size_t bytePos = fastCharToByteOffset(src, tokenStart + tokenLen);

		while (src[bytePos] == ' ' || src[bytePos] == '\t' || src[bytePos] == '\n' || src[bytePos] == '\r') {
			bytePos++;
		}
		std::string word;
		while (src[bytePos] != '\0') {
			const char c = src[bytePos];
			const bool isWordChar =
					(c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
			if (!isWordChar) {
				break;
			}
			word += c;
			bytePos++;
		}
		return word;
	}

	// Helper to create boolean/result constant literals (true, false, Ok, Err)
	// Returns nullptr if text is not a boolean/result constant
	inline IAstNode* tryCreateBooleanLiteral(const char* text, u8t_scanner* scanner, const char* src) {
		if (strcmp(text, "true") == 0 || strcmp(text, "Ok") == 0 || strcmp(text, "false") == 0 ||
				strcmp(text, "Err") == 0) {
			IAstNode* node = new AstNodeLiteral(text, AstNodeLiteral::LiteralType::BOOL);
			setNodePosition(node, scanner, src);
			return node;
		}
		if (strcmp(text, "null") == 0) {
			IAstNode* node = new AstNodeLiteral("null", AstNodeLiteral::LiteralType::NULL_PTR);
			setNodePosition(node, scanner, src);
			return node;
		}
		return nullptr;
	}

	// Recovery after an error at the token just scanned (ast_statements.cc)
	void synchronize(u8t_scanner* scanner, ErrorReporter* errorReporter, const char* src);

	// Skips a brace-delimited group, nesting included, starting from the '{' that follows.
	// `synchronize` stops *at* the opening brace, which leaves the group's closing '}' to be read
	// as if it closed the enclosing block -- so diagnosing a removed `name { ... }` construct
	// reported a second, bogus "Unmatched '}' at top level" after the real message. Callers that
	// have just rejected such a construct use this instead, and report one error.
	inline void skipBracedGroup(u8t_scanner* scanner) {
		char32_t token = u8t_scanner_scan(scanner);
		if (token != '{') {
			return;
		}
		int depth = 1;
		while (depth > 0 && (token = u8t_scanner_scan(scanner)) != U8T_EOF) {
			if (token == '{') {
				depth++;
			} else if (token == '}') {
				depth--;
			}
		}
	}

	// Helper to check if a token is an operator alias and create the corresponding instruction node
	// Returns the instruction node if it's an operator, nullptr otherwise
	inline IAstNode* tryParseOperatorAlias(char32_t token, u8t_scanner* scanner, const char* src) {
		// Special handling for '-' to check for '->' (local variable declaration) or '--' (decrement)
		if (token == '-') {
			// Check if the next character in source is '>' (forming '->') or '-' (forming '--')
			size_t tokenStart = u8t_scanner_token_start(scanner);
			size_t tokenLen = u8t_scanner_token_len(scanner);
			size_t tokenEndChar = tokenStart + tokenLen;
			// Convert character index to byte offset for indexing into src
			size_t tokenEndByte = fastCharToByteOffset(src, tokenEndChar);
			// If character immediately after '-' is '>', this is NOT subtraction
			if (tokenEndByte < strlen(src) && src[tokenEndByte] == '>') {
				return nullptr; // Not an operator alias, will be handled as local declaration
			}
			// Check for '--' (decrement)
			char32_t nextToken = u8t_scanner_peek(scanner);
			if (nextToken == '-') {
				// Step over the second '-' by hand. u8t reads a '-' with a digit after it as the
				// sign of a number, so scanning it here took the `-2` of `--2` as one token and
				// the 2 was lost.
				scanner->_token_start += scanner->_token_len;
				scanner->_token_len = 1;
				scanner->_str++;
				IAstNode* node = new AstNodeInstruction("--");
				setNodePosition(node, scanner, src);
				return node;
			}
		}

		// Special handling for '+' to check for '++' (increment)
		if (token == '+') {
			char32_t nextToken = u8t_scanner_peek(scanner);
			if (nextToken == '+') {
				u8t_scanner_scan(scanner); // Consume second '+'
				IAstNode* node = new AstNodeInstruction("++");
				setNodePosition(node, scanner, src);
				return node;
			}
		}

		// Note: << and >> are reserved for field operations (>>field / <<field)
		// They are handled in parseBlockBody, not here as operators.

		// Map of operator tokens to their instruction names
		static const struct {
			char32_t token;
			const char* instruction;
		} OPERATOR_ALIASES[] = {
				{'/', "/"}, // div
				{'*', "*"}, // mul
				{'+', "+"}, // add
				{'-', "-"}, // sub
				{'%', "%"}	// mod
		};

		static const size_t OPERATOR_COUNT = sizeof(OPERATOR_ALIASES) / sizeof(OPERATOR_ALIASES[0]);

		for (size_t i = 0; i < OPERATOR_COUNT; i++) {
			if (token == OPERATOR_ALIASES[i].token) {
				IAstNode* node = new AstNodeInstruction(OPERATOR_ALIASES[i].instruction);
				setNodePosition(node, scanner, src);
				return node;
			}
		}
		return nullptr;
	}

	// Forward declarations for parse functions defined in separate compilation units

	// ast_expressions.cc
	IAstNode* parseSimpleToken(
			char32_t token, u8t_scanner* scanner, ErrorReporter* errorReporter, size_t* n, const char* src);
	IAstNode* parseBlockStatement(char32_t token, u8t_scanner* scanner, ErrorReporter* errorReporter, size_t* n,
			const char* src, bool allowControlFlow = true);

	// ast_statements.cc
	void parseBlockBody(AstNodeBlock* block, u8t_scanner* scanner, ErrorReporter* errorReporter, const char* src,
			bool inFunctionBody = false);
	IAstNode* parseForStatement(u8t_scanner* scanner, ErrorReporter* errorReporter, const char* src);
	IAstNode* parseLoopStatement(u8t_scanner* scanner, ErrorReporter* errorReporter, const char* src);
	IAstNode* parseIfStatement(u8t_scanner* scanner, ErrorReporter* errorReporter, const char* src);
	IAstNode* parseSwitchStatement(u8t_scanner* scanner, ErrorReporter* errorReporter, const char* src);

	// ast_declarations.cc
	IAstNode* parseFunctionDeclaration(
			u8t_scanner* scanner, ErrorReporter* errorReporter, const char* src, bool isPublic = false);
	IAstNode* parseAnonymousFunction(
			u8t_scanner* scanner, ErrorReporter* errorReporter, const char* src, bool isStack = true);

	// Recognises a lambda at the identifier just scanned: `fn (` or `def (`. Returns nullptr
	// when this identifier does not start one, so the caller can carry on with its own
	// dispatch. A `fn` lambda leaves its inputs on the stack and a `def` one binds them, as
	// for named functions. `fn {` is a lambda with no signature, whose effect the validator
	// infers from its body.
	inline IAstNode* tryParseAnonymousFunction(
			u8t_scanner* scanner, ErrorReporter* errorReporter, const char* src, const char* text) {
		if (strcmp(text, "fn") == 0 &&
				(peekPastComments(scanner, true) == '(' || peekPastComments(scanner, true) == '{')) {
			return parseAnonymousFunction(scanner, errorReporter, src, true);
		}
		if (strcmp(text, "def") == 0) {
			if (peekPastComments(scanner, true) == '{') {
				errorReporter->reportError(scanner, "'def { }' has no inputs to bind; write 'fn { }'");
				return parseAnonymousFunction(scanner, errorReporter, src, true);
			}
			if (peekPastComments(scanner, true) != '(') {
				errorReporter->reportError(scanner, "Function declarations not allowed inside blocks. Did you mean "
													"'def (...) { }' for an anonymous function?");
				return nullptr;
			}
			return parseAnonymousFunction(scanner, errorReporter, src, false);
		}
		return nullptr;
	}

	IAstNode* parseTestDeclaration(u8t_scanner* scanner, ErrorReporter* errorReporter, const char* src);

	// ast_types.cc
	IAstNode* parseStructDeclaration(
			u8t_scanner* scanner, ErrorReporter* errorReporter, const char* src, bool isPublic = false);
	IAstNode* parseEnumDeclaration(
			u8t_scanner* scanner, ErrorReporter* errorReporter, const char* src, bool isPublic = false);
	IAstNode* parseTypeAliasDeclaration(
			u8t_scanner* scanner, ErrorReporter* errorReporter, const char* src, bool isPublic = false);
	AstNodeStructConstruction* parseStructConstruction(const std::string& structName,
			const std::vector<std::string>& typeArgs, u8t_scanner* scanner, ErrorReporter* errorReporter,
			const char* src, size_t startPos);

} // namespace Qd

#endif // QD_QC_AST_PARSE_H
