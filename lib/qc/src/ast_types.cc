#include "ast_parse.h"
#include <optional>
#include <quadrate/qc/ast_node_array_literal.h>
#include <quadrate/qc/numeric_literal.h>

namespace Qd {

	IAstNode* parseEnumDeclaration(u8t_scanner* scanner, ErrorReporter* errorReporter, const char* src, bool isPublic) {
		size_t n;
		const char* start = scanner->_str;
		std::optional<SignatureScope> signature(src);
		char32_t token = scanTypeToken(scanner);
		if (token != U8T_IDENTIFIER) {
			errorReporter->reportError(scanner, "Expected enum name after 'enum'");
			synchronize(scanner, errorReporter, src);
			return nullptr;
		}

		const char* name = u8t_scanner_token_text(scanner, &n);
		auto enumDecl = std::make_unique<AstNodeEnumDeclaration>(name, isPublic);
		setNodePosition(enumDecl.get(), scanner, src);

		token = scanTypeToken(scanner);
		if (token != '{') {
			errorReporter->reportError(scanner, "Expected '{' after enum name");
			synchronize(scanner, errorReporter, src);
			return nullptr;
		}

		if (signature->sawComment()) {
			// Up to the '{' just scanned
			enumDecl->setCommentedSource(std::string(start, scanner->_str - 1));
		}
		signature.reset();

		int64_t nextValue = 0;
		bool atMaximum = false; // the variant before has INT64_MAX, so there is no next value
		size_t slashPos = SIZE_MAX;
		size_t lastVariantLine = 0; // for deciding whether a comment trails a variant
		bool recovering = false;	// after an error, until the next variant: one mistake is one error
		bool closed = false;
		const size_t errorsBeforeBody = errorReporter->errorCount();
		while ((token = u8t_scanner_scan(scanner)) != U8T_EOF) {
			if (token == '}') {
				closed = true;
				break;
			}

			// Handle comments
			auto comment = std::unique_ptr<AstNodeComment>(parseComment(scanner, src, slashPos, token));
			if (comment != nullptr) {
				// Keep it for the formatter, tagged with where it sits relative to the variants.
				enumDecl->addBodyComment(comment->text(), comment->commentType() == AstNodeComment::CommentType::BLOCK,
						enumDecl->variants().size(), lastVariantLine != 0 && comment->line() == lastVariantLine);
				slashPos = SIZE_MAX;
				continue;
			}
			slashPos = SIZE_MAX;
			const char32_t next = token == '/' ? peekNextChar(scanner, src) : 0;
			if (next == '/' || next == '*') {
				slashPos = u8t_scanner_token_start(scanner);
				continue;
			}

			if (token == U8T_IDENTIFIER) {
				recovering = false;
				const char* variantName = u8t_scanner_token_text(scanner, &n);
				std::string variantNameStr(variantName);
				lastVariantLine = currentScannerLine(scanner, src);
				size_t nameLine, nameColumn;
				tokenPosition(scanner, src, &nameLine, &nameColumn);

				// Check for explicit value: Name = <integer>
				bool hasExplicitValue = false;
				std::string valueText;
				std::string valueSource;
				if (peekPastComments(scanner, true) == '=') {
					const char* valueStart = scanner->_str;
					SignatureScope value(src);
					value.scan(scanner); // Consume '='
					token = value.scan(scanner);
					bool negative = false;
					if (token == '-') {
						negative = true;
						token = value.scan(scanner);
					}
					if (noteDigitSeparator(scanner, errorReporter, src, token)) {
						// Reported. Taking the digits before the `_` would have been a silent
						// wrong number, and the identifier it left behind read as the next
						// variant: `A = 1_000` compiled clean as A = 1 and a variant `_000`.
						recovering = true;
						continue;
					}
					if (token == U8T_INTEGER) {
						const char* valText = u8t_scanner_token_text(scanner, &n);
						// A sign written apart from its digits -- `= - 5` -- reaches here as two
						// tokens, so the text may still need one put back on the front.
						valueText = negative ? "-" + std::string(valText) : std::string(valText);
						int64_t val = 0;
						if (parseIntegerLiteral(valueText, val)) {
							hasExplicitValue = true;
							nextValue = val;
							lastVariantLine = currentScannerLine(scanner, src);
							if (value.sawComment()) {
								valueSource = std::string(valueStart, scanner->_str);
							}
						} else {
							const std::string message = "Enum value '" + valueText + "' is not an integer i64 can hold";
							errorReporter->reportError(scanner, message.c_str());
						}
					} else {
						errorReporter->reportError(scanner, "Expected integer value after '=' in enum");
						if (token == '}') {
							closed = true;
							break; // It closes the enum all the same
						}
						recovering = true;
					}
				}

				if (hasExplicitValue) {
					enumDecl->addVariant(variantNameStr, nextValue, valueText, valueSource);
				} else {
					enumDecl->addVariant(variantNameStr, nextValue);
					if (atMaximum) {
						enumDecl->setLastVariantOverflows();
					}
				}
				enumDecl->setLastVariantPosition(nameLine, nameColumn);
				atMaximum = nextValue == INT64_MAX;
				if (!atMaximum) {
					nextValue++;
				}
			} else if (!recovering) {
				errorReporter->reportError(scanner, token == ',' ? "Commas are not used between enum variants. "
																   "Use whitespace or newlines to separate them."
																 : "Expected a variant name or '}' in enum");
				// A comma stands alone; what follows it is checked on its own
				recovering = token != ',';
			}
		}

		// Accepted in silence, quadfmt wrote the missing '}' itself. An error in the body may have
		// taken the '}' with it, and is report enough.
		if (!closed && errorReporter->errorCount() == errorsBeforeBody) {
			errorReporter->reportError(scanner, "Expected '}' to close enum (reached end of file)");
		}

		return enumDecl.release();
	}

	IAstNode* parseStructDeclaration(
			u8t_scanner* scanner, ErrorReporter* errorReporter, const char* src, bool isPublic) {
		size_t n;
		const char* start = scanner->_str;
		std::optional<SignatureScope> signature(src);
		char32_t token = scanTypeToken(scanner);
		if (token != U8T_IDENTIFIER) {
			errorReporter->reportError(scanner, "Expected struct name after 'struct'");
			synchronize(scanner, errorReporter, src);
			return nullptr;
		}

		const char* name = u8t_scanner_token_text(scanner, &n);
		auto structDecl = std::make_unique<AstNodeStructDeclaration>(name, isPublic);
		setNodePosition(structDecl.get(), scanner, src);

		// Check for generic type parameters: struct Name<T, U> { ... }
		char32_t peek = peekPastComments(scanner, true);
		if (peek == '<') {
			scanTypeToken(scanner); // Consume '<'
			while (true) {
				token = scanTypeToken(scanner);
				if (token == '>') {
					break;
				}
				if (token == U8T_IDENTIFIER) {
					const char* typeParam = u8t_scanner_token_text(scanner, &n);
					structDecl->addTypeParam(std::string(typeParam));

					// Check for comma or closing >
					peek = peekPastComments(scanner, true);
					if (peek == ',') {
						scanTypeToken(scanner); // Consume ','
					}
				} else if (token != ',') {
					errorReporter->reportError(scanner, "Expected type parameter or '>' in generic struct");
					break;
				}
			}
		}

		token = scanTypeToken(scanner);
		if (token != '{') {
			errorReporter->reportError(scanner, "Expected '{' after struct name");
			synchronize(scanner, errorReporter, src);
			return nullptr;
		}

		if (signature->sawComment()) {
			// Up to the '{' just scanned
			structDecl->setCommentedSource(std::string(start, scanner->_str - 1));
		}
		signature.reset();

		// Parse struct fields
		size_t slashPos = SIZE_MAX;
		size_t lastFieldLine = 0; // for deciding whether a comment trails a field
		bool recovering = false;  // as for an enum
		bool closed = false;
		const size_t errorsBeforeBody = errorReporter->errorCount();
		while ((token = u8t_scanner_scan(scanner)) != U8T_EOF) {
			// Handle comments, the same way the enum and struct-construction loops do. Without
			// this a trailing `// note` on a field line reaches the field parser as a stray
			// token and reports "Expected ':' after field name".
			auto comment = std::unique_ptr<AstNodeComment>(parseComment(scanner, src, slashPos, token));
			if (comment != nullptr) {
				// Keep it for the formatter, tagged with where it sits relative to the fields.
				structDecl->addBodyComment(comment->text(),
						comment->commentType() == AstNodeComment::CommentType::BLOCK, structDecl->fields().size(),
						lastFieldLine != 0 && comment->line() == lastFieldLine);
				slashPos = SIZE_MAX;
				continue;
			}
			slashPos = SIZE_MAX;
			const char32_t next = token == '/' ? peekNextChar(scanner, src) : 0;
			if (next == '/' || next == '*') {
				slashPos = u8t_scanner_token_start(scanner);
				continue;
			}

			if (token == '}') {
				closed = true;
				break;
			}

			if (token == U8T_IDENTIFIER) {
				const char* fieldName = u8t_scanner_token_text(scanner, &n);
				std::string fieldNameStr(fieldName);
				const size_t errorsBeforeField = errorReporter->errorCount();
				recovering = false;
				lastFieldLine = currentScannerLine(scanner, src);

				// Expect ':' and then type
				const char* afterName = scanner->_str;
				std::optional<SignatureScope> declaration(src);
				token = scanTypeToken(scanner);
				if (token != ':') {
					errorReporter->reportError(scanner, "Expected ':' after field name");
					if (token == '}') {
						closed = true;
						break; // It closes the struct all the same
					}
					recovering = true;
					continue;
				}

				token = scanTypeToken(scanner);
				const std::string fieldType = parseTypeFrom(token, scanner, errorReporter);
				if (fieldType.empty()) {
					if (token == '}') {
						closed = true;
						break;
					}
					recovering = true;
					continue;
				}

				AstNodeStructField* field = new AstNodeStructField(fieldNameStr, fieldType);
				setNodePosition(field, scanner, src);
				field->setParent(structDecl.get());
				if (declaration->sawComment()) {
					field->setCommentedSource(std::string(afterName, scanner->_str));
				}
				lastFieldLine = currentScannerLine(scanner, src);

				// Check for default value: field:type = expr
				// The value is one literal, name or array literal, not an expression
				if (peekPastComments(scanner, true) == '=') {
					scanTypeToken(scanner); // Consume '='

					std::vector<IAstNode*> defaultNodes;

					char32_t valToken = scanTypeToken(scanner);
					if (noteDigitSeparator(scanner, errorReporter, src, valToken)) {
						// Reported; the field keeps no default rather than the digits before
						// the `_`.
					} else if (valToken == U8T_INTEGER || valToken == U8T_FLOAT) {
						defaultNodes.push_back(makeNumericLiteral(
								scanner, errorReporter, src, valToken, u8t_scanner_token_text(scanner, &n)));
					} else if (valToken == U8T_STRING) {
						noteUnterminatedString(scanner, src);
						const char* strText = u8t_scanner_token_text(scanner, &n);
						AstNodeLiteral* strNode = new AstNodeLiteral(strText, AstNodeLiteral::LiteralType::STRING);
						setNodePosition(strNode, scanner, src);
						defaultNodes.push_back(strNode);
					} else if (valToken == U8T_IDENTIFIER || valToken == '[') {
						// A name, `Limit` or `en::Color::Green`, or an array, `[]i64`, `[4]i64` or
						// `[1 2 3]`, read as it is anywhere else
						declaration.reset(); // an expression reads its own comments
						const size_t errorsBefore = errorReporter->errorCount();
						std::unique_ptr<IAstNode> value(
								parseBlockStatement(valToken, scanner, errorReporter, &n, src, false));
						const auto isValue = [](IAstNode::Type type) {
							return type == IAstNode::Type::LITERAL || type == IAstNode::Type::IDENTIFIER ||
								   type == IAstNode::Type::SCOPED_IDENTIFIER || type == IAstNode::Type::ARRAY_LITERAL;
						};
						if (value && isValue(value->type())) {
							defaultNodes.push_back(value.release());
						} else if (errorReporter->errorCount() == errorsBefore) {
							// `break`, `dup`, `P { x = 1 }`
							errorReporter->reportError(
									scanner, "A field default must be a literal, a name or an array literal");
						}
					} else if (valToken == '-') {
						// Negative number
						char32_t numToken = scanTypeToken(scanner);
						if (noteDigitSeparator(scanner, errorReporter, src, numToken)) {
							// Reported, as above.
						} else if (numToken == U8T_INTEGER || numToken == U8T_FLOAT) {
							const char* numText = u8t_scanner_token_text(scanner, &n);
							defaultNodes.push_back(makeNumericLiteral(
									scanner, errorReporter, src, numToken, std::string("-") + numText));
						} else {
							errorReporter->reportError(scanner, "Expected a number after '-' in a field default");
						}
					} else {
						// The token has been scanned and cannot be pushed back, so dropping it
						// swallowed it: in `struct c{e:i=}` the `}` that closed the declaration
						// went with it, and the struct ran on into whatever followed.
						errorReporter->reportError(scanner, "Expected a default value after '='");
						closed = valToken == '}';
					}

					if (!defaultNodes.empty()) {
						field->setDefaultValue(std::move(defaultNodes));
					}
				}

				structDecl->addField(field);
				if (closed) {
					break;
				}
				recovering = errorReporter->errorCount() != errorsBeforeField;
			} else if (!recovering) {
				errorReporter->reportError(scanner, token == ',' ? "Commas are not used between struct fields. "
																   "Use whitespace or newlines to separate them."
																 : "Expected a field name or '}' in struct");
				// A comma stands alone; what follows it is checked on its own
				recovering = token != ',';
			}
		}

		// As for an enum. `struct P { x: }` is one whose '}' went with the error.
		if (!closed && errorReporter->errorCount() == errorsBeforeBody) {
			errorReporter->reportError(scanner, "Expected '}' to close struct (reached end of file)");
		}

		return structDecl.release();
	}

	// Parse struct construction body: StructName { field1: expr1 field2: expr2 ... }
	// or StructName<T> { field1: expr1 ... } for generic structs
	// Called after the opening '{' has been consumed
	AstNodeStructConstruction* parseStructConstruction(const std::string& structName,
			const std::vector<std::string>& typeArgs, u8t_scanner* scanner, ErrorReporter* errorReporter,
			const char* src, size_t startPos) {
		ParseDepthGuard depthGuard;
		if (depthGuard.exceeded()) {
			errorReporter->reportError(scanner, "Struct construction nesting too deep");
			return nullptr;
		}
		AstNodeStructConstruction* structConstruct = new AstNodeStructConstruction(structName, typeArgs);
		size_t line, column;
		size_t startPosByte = fastCharToByteOffset(src, startPos);
		fastLineColumn(src, startPosByte, &line, &column);
		structConstruct->setPosition(line, column);

		std::string currentFieldName;
		std::vector<IAstNode*> currentFieldNodes;
		size_t slashPos = SIZE_MAX;
		bool closed = false;

		char32_t token;
		while ((token = u8t_scanner_scan(scanner)) != U8T_EOF) {
			// Handle comments
			AstNodeComment* comment = parseComment(scanner, src, slashPos, token);
			if (comment != nullptr) {
				slashPos = SIZE_MAX;
				delete comment; // Discard comments inside struct construction
				continue;
			}

			if (slashPos != SIZE_MAX) {
				// Previous '/' was not a comment start, treat as division
				AstNodeInstruction* divInstr = new AstNodeInstruction("/");
				setNodePosition(divInstr, scanner, src);
				currentFieldNodes.push_back(divInstr);
				slashPos = SIZE_MAX;
			}

			if (token == '}') {
				// End of struct construction
				// Save any pending field
				if (!currentFieldName.empty()) {
					structConstruct->addFieldInit(currentFieldName, std::move(currentFieldNodes));
					currentFieldNodes.clear();
				} else if (!currentFieldNodes.empty()) {
					// `S { a == 1 }`: there is no field for the value, and dropping it would leave
					// `a` to its default
					errorReporter->reportError(scanner, "Expected 'field = value' in struct construction");
				}
				closed = true;
				break;
			}

			if (token == '/') {
				slashPos = u8t_scanner_token_start(scanner);
				continue;
			}

			if (token == U8T_IDENTIFIER) {
				size_t n;
				const char* text = u8t_scanner_token_text(scanner, &n);

				// An anonymous function is a value, so it may initialise a field. It has to be
				// recognised before the ':' check below, which would otherwise read the lambda's
				// own parameter list -- `fn (x:i64 -- r:i64)` -- as another field written with a
				// colon, and suggest `x = value`. The corpus works around this by binding the
				// lambda first; both forms are accepted now.
				if (IAstNode* anonFunc = tryParseAnonymousFunction(scanner, errorReporter, src, text)) {
					currentFieldNodes.push_back(anonFunc);
					continue;
				}

				// Check if this identifier is followed by '=' (field name in struct construction)
				// Use peekNextNonWhitespace to allow spaces around '='
				char32_t nextToken = peekNextNonWhitespace(scanner, src);
				if (nextToken == '=' && !equalityFollows(scanner)) {
					// Save the field name BEFORE scanning (scan invalidates text pointer)
					std::string fieldName(text);

					// Save previous field if any
					if (!currentFieldName.empty()) {
						structConstruct->addFieldInit(currentFieldName, std::move(currentFieldNodes));
						currentFieldNodes.clear();
					}

					u8t_scanner_scan(scanner); // Consume the '='
					currentFieldName = fieldName;
					continue;
				}

				// Check for common mistake: using ':' instead of '=' for field initializers
				// But don't trigger on '::' (scope operator like math::Vec3)
				if (nextToken == ':') {
					// Save identifier text BEFORE any more scanning (scanner buffer gets reused)
					std::string identText(text);

					// Peek ahead to check if it's '::' (scope operator)
					u8t_scanner_scan(scanner); // Consume the first ':'
					char32_t afterColon = peekNextNonWhitespace(scanner, src);
					if (afterColon != ':') {
						// Single ':' - this is likely the user mistake
						size_t errPos = u8t_scanner_token_start(scanner);
						size_t errLine, errColumn;
						size_t errPosByte = fastCharToByteOffset(src, errPos);
						fastLineColumn(src, errPosByte, &errLine, &errColumn);
						std::string errorMsg = "Use '=' instead of ':' for struct field initializers. ";
						errorMsg += "Expected '" + identText + " = value', not '" + identText + ": value'";
						errorReporter->reportError(errLine, errColumn, errorMsg.c_str());

						// Save previous field if any
						if (!currentFieldName.empty()) {
							structConstruct->addFieldInit(currentFieldName, std::move(currentFieldNodes));
							currentFieldNodes.clear();
						}
						currentFieldName = identText;
						continue;
					}
					// It's '::' - treat current identifier as scoped
					// We already consumed first ':', now consume second ':' and continue as scoped identifier
					u8t_scanner_scan(scanner); // Consume second ':'
					// Now handle as scoped identifier - get the next identifier
					char32_t scopedToken = u8t_scanner_scan(scanner);
					if (scopedToken == U8T_IDENTIFIER) {
						size_t scopedN;
						const char* scopedText = u8t_scanner_token_text(scanner, &scopedN);
						const std::string memberName(scopedText);
						const std::string fullName = identText + "::" + memberName;
						const size_t nestedPos = u8t_scanner_token_start(scanner);
						// Nested struct construction: module::StructName { ... } or module::StructName<T> { ... }
						std::vector<std::string> nestedTypeArgs;
						const bool hasTypeArgs = typeArgumentsFollow(scanner, memberName);
						if (hasTypeArgs) {
							u8t_scanner_scan(scanner); // Consume '<'
							if (!parseTypeArguments(scanner, errorReporter, nestedTypeArgs)) {
								continue;
							}
						}
						if (peekNextNonWhitespace(scanner, src) == '{') {
							u8t_scanner_scan(scanner); // Consume '{'
							AstNodeStructConstruction* nested = parseStructConstruction(
									fullName, nestedTypeArgs, scanner, errorReporter, src, nestedPos);
							if (nested) {
								currentFieldNodes.push_back(nested);
							}
						} else if (hasTypeArgs) {
							errorReporter->reportError(scanner, "Expected '{' after generic type arguments");
						} else {
							// Scoped identifier (function call, constant or enum variant)
							std::string scopedName = memberName;
							parseEnumVariantTail(scanner, errorReporter, scopedName);
							AstNodeScopedIdentifier* scoped = new AstNodeScopedIdentifier(identText, scopedName);
							setNodePosition(scoped, scanner, src);
							// Check for '!' or '?' suffix
							parseErrorSuffix(scoped, scanner, src);
							currentFieldNodes.push_back(scoped);
						}
					} else {
						// The token after `::` has been scanned and cannot be pushed back, so
						// ignoring it swallowed it: `fn s(){a{F::}}}` lost the brace that closed
						// the construction and still parsed clean.
						errorReporter->reportError(scanner, "Expected a name after '::'");
					}
					continue;
				}

				// Not a field name, parse as expression element

				// The `error { ... }` literal is removed -- see the matching diagnostic in
				// ast_expressions.cc. Diagnosed here too, since a field initializer is the other
				// position it could appear in.
				if (strcmp(text, "error") == 0) {
					if (peekNextNonWhitespace(scanner, src) == '{') {
						errorReporter->reportError(
								scanner, "the 'error { ... }' literal has been removed; use 'msg code panic' instead");
						skipBracedGroup(scanner);
						continue;
					}
				}

				// Check if it's a struct construction (nested) - StructName { ... } or StructName<T> { ... }
				char32_t nextNonWs = peekNextNonWhitespace(scanner, src);
				std::vector<std::string> nestedTypeArgs;
				// Copied before the type arguments are scanned: `text` is the scanner's own buffer
				const std::string nestedName(text != nullptr ? text : "");
				if (typeArgumentsFollow(scanner, nestedName)) {
					u8t_scanner_scan(scanner); // Consume '<'
					if (!parseTypeArguments(scanner, errorReporter, nestedTypeArgs)) {
						continue;
					}
					nextNonWs = peekNextNonWhitespace(scanner, src);
					if (nextNonWs != '{') {
						errorReporter->reportError(scanner, "Expected '{' after generic type arguments");
						continue;
					}
				}
				if (nextNonWs == '{') {
					size_t nestedPos = u8t_scanner_token_start(scanner);
					u8t_scanner_scan(scanner); // Consume '{'
					AstNodeStructConstruction* nested =
							parseStructConstruction(nestedName, nestedTypeArgs, scanner, errorReporter, src, nestedPos);
					if (nested) {
						currentFieldNodes.push_back(nested);
					}
					continue;
				}

				// Check for boolean/null literals (true, false, Ok, Err, null)
				if (auto* boolNode = tryCreateBooleanLiteral(text, scanner, src)) {
					currentFieldNodes.push_back(boolNode);
					continue;
				}

				// Check if it's a built-in instruction
				if (isBuiltInInstruction(text)) {
					std::string instrName(text);
					std::string typeParam;
					if (!parseInstructionTypeParam(scanner, src, errorReporter, &n, typeParam)) {
						continue;
					}
					auto* instr = typeParam.empty() ? new AstNodeInstruction(instrName)
													: new AstNodeInstruction(instrName, typeParam);
					setNodePosition(instr, scanner, src);
					parseErrorSuffix(instr, scanner, src);
					currentFieldNodes.push_back(instr);
				} else {
					AstNodeIdentifier* ident = new AstNodeIdentifier(text);
					setNodePosition(ident, scanner, src);
					// Check for '!' or '?' suffix
					parseErrorSuffix(ident, scanner, src);
					currentFieldNodes.push_back(ident);
				}
			} else if (token == U8T_INTEGER || token == U8T_FLOAT) {
				size_t n;
				currentFieldNodes.push_back(
						makeNumericLiteral(scanner, errorReporter, src, token, u8t_scanner_token_text(scanner, &n)));
			} else if (token == U8T_STRING) {
				size_t n;
				noteUnterminatedString(scanner, src);
				const char* text = u8t_scanner_token_text(scanner, &n);
				AstNodeLiteral* lit = new AstNodeLiteral(text, AstNodeLiteral::LiteralType::STRING);
				setNodePosition(lit, scanner, src);
				currentFieldNodes.push_back(lit);
			} else if (token == '&') {
				// Handle '&' as function pointer reference
				size_t ampPos = u8t_scanner_token_start(scanner);
				char32_t nextToken = u8t_scanner_scan(scanner);
				if (nextToken == U8T_IDENTIFIER) {
					size_t n;
					const char* functionName = u8t_scanner_token_text(scanner, &n);
					AstNodeFunctionPointerReference* node = new AstNodeFunctionPointerReference(functionName);
					size_t ampPosByte = fastCharToByteOffset(src, ampPos);
					fastLineColumn(src, ampPosByte, &line, &column);
					node->setPosition(line, column);
					currentFieldNodes.push_back(node);
				} else {
					// The token after '&' has already been scanned, so ignoring it here
					// swallowed it -- `fn t(){p{&}}}` lost a brace and still parsed clean, and
					// no later pass can catch a brace that is gone.
					errorReporter->reportError(scanner, "Expected a function name after '&'");
				}
			} else if (token == '[') {
				// An array literal is read as it is anywhere else
				size_t n;
				if (IAstNode* array = parseBlockStatement(token, scanner, errorReporter, &n, src, false)) {
					currentFieldNodes.push_back(array);
				}
			} else if (token == ',') {
				// Commas are not part of struct instantiation syntax
				size_t errPos = u8t_scanner_token_start(scanner);
				size_t errLine, errColumn;
				size_t errPosByte = fastCharToByteOffset(src, errPos);
				fastLineColumn(src, errPosByte, &errLine, &errColumn);
				errorReporter->reportError(errLine, errColumn,
						"Commas are not used in struct instantiation. "
						"Use whitespace or newlines to separate field initializers.");
			} else {
				// Operators, `<<field` and `>>field` are read as they are anywhere else, and a token
				// with no meaning is reported there. The ones it returns nothing for without a
				// report are reported here: skipping them compiled a different expression.
				const char32_t next = peekNextChar(scanner, src);
				if ((token == '=' || token == '!') && next != '=') {
					errorReporter->reportError(scanner, token == '=' ? "Unexpected '=' in a struct field value"
																	 : "Unexpected '!' in a struct field value");
					continue;
				}
				if (token == '-' && next == '>') {
					errorReporter->reportError(scanner, "'->' cannot bind a local inside a struct field value");
					// Take the name with it, so one mistake is one error
					size_t nameLen;
					const std::unique_ptr<IAstNode> binding(
							parseSimpleToken(token, scanner, errorReporter, &nameLen, src));
					continue;
				}
				size_t n;
				if (IAstNode* node = parseSimpleToken(token, scanner, errorReporter, &n, src)) {
					currentFieldNodes.push_back(node);
				}
			}
		}

		// Reaching end of file rather than the closing '}' used to be accepted in silence,
		// so `var g = r{` parsed clean and the formatter emitted the recorded source text
		// with a newline after it -- which the next pass read back as part of the text,
		// growing it a line at a time.
		if (!closed) {
			errorReporter->reportError(scanner, "Unterminated struct construction (reached end of file)");
		}

		// Clean up any remaining nodes that weren't added to a field
		// (can happen with malformed input)
		for (IAstNode* node : currentFieldNodes) {
			auto cleanup = std::unique_ptr<IAstNode>(node);
		}
		currentFieldNodes.clear();

		return structConstruct;
	}

	IAstNode* parseTypeAliasDeclaration(
			u8t_scanner* scanner, ErrorReporter* errorReporter, const char* src, bool isPublic) {
		size_t n;
		const char* start = scanner->_str;
		SignatureScope signature(src);
		char32_t token = scanTypeToken(scanner);
		if (token != U8T_IDENTIFIER) {
			errorReporter->reportError(scanner, "Expected type alias name after 'type'");
			synchronize(scanner, errorReporter, src);
			return nullptr;
		}

		const char* name = u8t_scanner_token_text(scanner, &n);
		std::string aliasName(name);
		size_t nameLine, nameColumn;
		tokenPosition(scanner, src, &nameLine, &nameColumn);

		// Expect '='
		token = scanTypeToken(scanner);
		if (token != '=') {
			errorReporter->reportError(scanner, "Expected '=' after type alias name");
			synchronize(scanner, errorReporter, src);
			return nullptr;
		}

		// Parse the target type
		const std::string targetType = parseType(scanner, errorReporter);

		if (targetType.empty()) {
			// parseType has already reported what was wrong with it.
			synchronize(scanner, errorReporter, src);
			return nullptr;
		}

		auto alias = std::make_unique<AstNodeTypeAlias>(aliasName, targetType, isPublic);
		setNodePosition(alias.get(), scanner, src);
		alias->setNamePosition(nameLine, nameColumn);
		if (signature.sawComment()) {
			alias->setCommentedSource(std::string(start, scanner->_str));
		}
		return alias.release();
	}

} // namespace Qd
