#include "ast_parse.h"

#include <optional>
#include <type_traits>

namespace Qd {

	namespace {

		// Append a parsed parameter to the inputs or the outputs of `func`.
		template <typename Func>
		void addParameter(Func* func, AstNodeParameter* param, bool isOutput, u8t_scanner* scanner, const char* src) {
			setNodePosition(param, scanner, src);
			param->setParent(func);
			if (isOutput) {
				func->addOutputParameter(param);
			} else {
				func->addInputParameter(param);
			}
		}

		/**
		 * Parse a signature's `( name:type … -- … )` after its '(' has been consumed, up to and
		 * including the closing ')'. Shared by named and anonymous functions; only a named function
		 * (AstNodeFunctionDeclaration) takes `..a` stack variables.
		 *
		 * Returns true when parameters were given without the `--` separator, for the caller to
		 * report with an example in its own spelling.
		 */
		template <typename Func>
		bool parseParameterList(Func* func, u8t_scanner* scanner, ErrorReporter* errorReporter, const char* src) {
			constexpr bool allowStackVariables = std::is_same_v<Func, AstNodeFunctionDeclaration>;
			bool isOutput = false;
			bool hasSeparator = false;
			bool hasParams = false;
			bool reportedStray = false;
			size_t n;
			char32_t token;
			// Reported once per list: what follows a stray token is usually part of the same mistake.
			// The scan goes on to the ')', so that the body is still read as one.
			const auto reportStrayToken = [&]() {
				if (!reportedStray) {
					reportedStray = true;
					const std::string text(u8t_scanner_token_text(scanner, &n));
					errorReporter->reportError(scanner, ("Unexpected '" + text + "' in parameter list").c_str());
				}
			};
			while ((token = scanTypeToken(scanner)) != U8T_EOF) {
				if (token == ')') {
					break;
				}

				// A brace, or a slash that starts no comment, can never appear in a parameter list,
				// and carrying on past one -- as the loop below does past other stray tokens, once
				// reported -- would let `fn n(){fn(}){}}` swallow the body's braces. Everything downstream that counts
				// braces (the formatter most of all) then disagreed with the parser about where the body was. Stop here
				// instead, leaving the scanner on the offending token for the body parse.
				if (token == '{' || token == '}' || token == '/') {
					errorReporter->reportError(scanner, "Unexpected '{', '}' or '/' in parameter list");
					break;
				}

				if (token == '-') {
					char32_t nextToken = scanTypeToken(scanner);
					if (nextToken == '-') {
						isOutput = true;
						hasSeparator = true;
					} else {
						// A lone '-' is not the `--` separator and nothing else spells it. The token
						// after has already been scanned, so accepting this in silence swallowed it:
						// `fn m(){fn(-}){}}` lost the brace that closed the signature's block.
						errorReporter->reportError(scanner, "Expected '--' between inputs and outputs");
						break;
					}
				} else if (token == '.') {
					if constexpr (allowStackVariables) {
						// A stack variable, `..a`, at the bottom of the inputs or the outputs
						const std::string variable = scanStackVariableTail(scanner);
						if (variable.empty()) {
							errorReporter->reportError(scanner, "Expected a stack variable such as '..a'");
							break;
						}
						const bool listStarted =
								isOutput ? !func->outputParameters().empty() : !func->inputParameters().empty();
						const std::string& already =
								isOutput ? func->outputStackVariable() : func->inputStackVariable();
						if (listStarted || !already.empty()) {
							errorReporter->reportError(
									scanner, ("The stack variable '" + variable +
													 "' must come first in its list, and a list has at most one")
													 .c_str());
						} else if (isOutput) {
							func->setOutputStackVariable(variable);
						} else {
							func->setInputStackVariable(variable);
						}
					} else {
						reportStrayToken();
					}
				} else if (token == U8T_IDENTIFIER) {
					hasParams = true;
					const std::string paramNameStr(u8t_scanner_token_text(scanner, &n));

					// Check if there's a type annotation
					const char32_t paramPeek = peekTypeChar(scanner);
					if (peekPastComments(scanner, true) == ':') {
						// Consume the ':'
						scanTypeToken(scanner);
						// A malformed type has been scanned by the time parseType reports it, so
						// carrying on here loses whatever came next: `fn a(){def(n:}--){}}` used to
						// lose the brace that closed the signature's block and still parse clean.
						const std::string paramTypeStr = parseType(scanner, errorReporter);
						if (paramTypeStr.empty()) {
							break;
						}
						addParameter(func, new AstNodeParameter(paramNameStr, paramTypeStr, isOutput), isOutput,
								scanner, src);
					} else if (paramPeek == '<' && !isTypeName(paramNameStr)) {
						// Unnamed generic type parameter (e.g., def foo(Vec<i64> -- ))
						std::string typeStr = paramNameStr;
						scanTypeToken(scanner); // consume '<'
						if (!parseTypeArgumentList(scanner, errorReporter, typeStr)) {
							break;
						}
						addParameter(func, new AstNodeParameter("", typeStr, isOutput), isOutput, scanner, src);
					} else {
						// Unnamed parameter (e.g., def foo(i64 P -- i64)) -- a bare identifier in a
						// parameter list can only be a type, since a name is always written
						// `name:type`. This used to store it as the *name* with an empty type, so
						// `def f(P -- r:i64)` over a struct reported "Invalid type ''" and then a
						// cascade from the body.
						addParameter(func, new AstNodeParameter("", paramNameStr, isOutput), isOutput, scanner, src);
					}
				} else if (token == '[') {
					// Unnamed array type parameter: []T
					const std::string typeStr = parseTypeFrom(token, scanner, errorReporter);
					if (typeStr.empty()) {
						break;
					}
					addParameter(func, new AstNodeParameter("", typeStr, isOutput), isOutput, scanner, src);
				} else if (token != ',') {
					// A ',' is tolerated between parameters. Skipping anything else in silence read
					// `def f(Box <i64> -- )` as taking two parameters, `Box` and `i64`.
					reportStrayToken();
				}
			}
			return hasParams && !hasSeparator;
		}

	} // namespace

	/**
	 * Parse an anonymous function: def (params -- outputs) { body }, or fn { body }
	 * Called when 'fn' keyword is followed by '(' or '{' (no identifier name).
	 * The 'fn' keyword has already been consumed.
	 *
	 * Captures are detected automatically during semantic analysis - any variable
	 * referenced inside the anonymous function that is defined in an enclosing
	 * scope will be captured implicitly.
	 */
	IAstNode* parseAnonymousFunction(
			u8t_scanner* scanner, ErrorReporter* errorReporter, const char* src, bool isStack) {
		auto func = std::make_unique<AstNodeAnonymousFunction>();
		setNodePosition(func.get(), scanner, src);
		func->setStack(isStack);

		std::optional<SignatureScope> signature(src);
		char32_t token = scanTypeToken(scanner);
		if (token == '{') {
			// `fn { body }`: no signature. The body works on the stack, and the validator infers
			// its effect.
			func->setHasSignature(false);
			func->setStack(true);
			signature.reset();
			AstNodeBlock* body = new AstNodeBlock();
			setNodePosition(body, scanner, src);
			parseBlockBody(body, scanner, errorReporter, src);
			body->setParent(func.get());
			func->setBody(body);
			return func.release();
		}
		if (token != '(') {
			errorReporter->reportError(scanner, "Expected '(' or '{' after 'fn' for anonymous function");
			return nullptr;
		}

		// Parse parameters: (input:type input2:type -- output:type)
		if (parseParameterList(func.get(), scanner, errorReporter, src)) {
			errorReporter->reportError(scanner, "Function signature requires '--' separator (e.g., 'fn(x:i64 -- )' "
												"or 'fn(x:i64 -- y:i64)')");
		}
		// Whether inputs are bound is carried by `def`, not by whether someone wrote a name, so
		// mixing named and unnamed inputs is not a parse error: in a `fn` the names are partial
		// documentation, and with it the validator reports each unnamed input the way it does
		// for a named function.

		// A '!' before the body marks the function fallible, as it does after a named function's
		// signature.
		token = scanTypeToken(scanner);
		if (token == '!') {
			func->setThrows(true);
			token = scanTypeToken(scanner);
		}

		// Expect '{'
		if (token != '{') {
			errorReporter->reportError(scanner, "Expected '{' after anonymous function signature");
			return nullptr;
		}

		// Parse the body
		signature.reset();
		AstNodeBlock* body = new AstNodeBlock();
		setNodePosition(body, scanner, src);
		parseBlockBody(body, scanner, errorReporter, src);

		body->setParent(func.get());
		func->setBody(body);

		return func.release();
	}

	IAstNode* parseFunctionDeclaration(
			u8t_scanner* scanner, ErrorReporter* errorReporter, const char* src, bool isPublic) {
		// Check for receiver syntax: def (receiver:Type) name(...) or def (receiver:Type<T>) name(...)
		std::string receiverName;
		std::string receiverType;
		std::vector<std::string> receiverTypeParams;
		size_t receiverLine = 0;
		size_t receiverColumn = 0;
		size_t receiverTypeLine = 0;
		size_t receiverTypeColumn = 0;
		bool hasReceiver = false;

		const char* signatureStart = scanner->_str;
		std::optional<SignatureScope> signature(src);
		char32_t token = scanTypeToken(scanner);

		// If first token is '(', this is receiver syntax
		if (token == '(') {
			hasReceiver = true;

			// Parse receiver name
			token = scanTypeToken(scanner);
			if (token != U8T_IDENTIFIER) {
				errorReporter->reportError(scanner, "Expected receiver name after '(' in method declaration");
				synchronize(scanner, errorReporter, src);
				return nullptr;
			}
			size_t n;
			receiverName = u8t_scanner_token_text(scanner, &n);
			tokenPosition(scanner, src, &receiverLine, &receiverColumn);

			// Expect ':'
			token = scanTypeToken(scanner);
			if (token != ':') {
				errorReporter->reportError(scanner, "Expected ':' after receiver name in method declaration");
				synchronize(scanner, errorReporter, src);
				return nullptr;
			}

			// Parse receiver type (may be qualified like module::Type)
			token = scanTypeToken(scanner);
			if (token != U8T_IDENTIFIER) {
				errorReporter->reportError(scanner, "Expected receiver type after ':' in method declaration");
				synchronize(scanner, errorReporter, src);
				return nullptr;
			}
			receiverType = u8t_scanner_token_text(scanner, &n);
			tokenPosition(scanner, src, &receiverTypeLine, &receiverTypeColumn);

			// Handle qualified types: module::Type
			while (true) {
				char32_t peek1 = peekTypeChar(scanner);
				if (peek1 == ':') {
					scanTypeToken(scanner); // consume first ':'
					char32_t peek2 = peekTypeChar(scanner);
					if (peek2 == ':') {
						scanTypeToken(scanner); // consume second ':'
						token = scanTypeToken(scanner);
						if (token == U8T_IDENTIFIER) {
							receiverType += "::" + std::string(u8t_scanner_token_text(scanner, &n));
						} else {
							errorReporter->reportError(scanner, "Expected type name after '::' in receiver type");
							synchronize(scanner, errorReporter, src);
							return nullptr;
						}
					} else {
						break;
					}
				} else {
					break;
				}
			}

			// Handle generic type parameters: Type<T> or Type<T, U>
			char32_t peekAngle = peekTypeChar(scanner);
			if (peekAngle == '<') {
				scanTypeToken(scanner); // consume '<'
				while (true) {
					token = scanTypeToken(scanner);
					if (token == '>') {
						break;
					}
					if (token == U8T_IDENTIFIER) {
						receiverTypeParams.push_back(std::string(u8t_scanner_token_text(scanner, &n)));
						char32_t peekComma = peekTypeChar(scanner);
						if (peekComma == ',') {
							scanTypeToken(scanner); // consume ','
						}
					} else if (token != ',') {
						errorReporter->reportError(scanner, "Expected type parameter or '>' in receiver type");
						synchronize(scanner, errorReporter, src);
						return nullptr;
					}
				}
			}

			// Expect ')'
			token = scanTypeToken(scanner);
			if (token != ')') {
				errorReporter->reportError(scanner, "Expected ')' after receiver type in method declaration");
				synchronize(scanner, errorReporter, src);
				return nullptr;
			}

			// Now scan the actual function name
			token = scanTypeToken(scanner);
		}

		if (token != U8T_IDENTIFIER) {
			errorReporter->reportError(scanner, "Expected function name after 'fn'");
			synchronize(scanner, errorReporter, src);
			return nullptr;
		}

		size_t n;
		const char* name = u8t_scanner_token_text(scanner, &n);
		auto func = std::make_unique<AstNodeFunctionDeclaration>(name, isPublic);
		setNodePosition(func.get(), scanner, src);

		// Set receiver if present
		if (hasReceiver) {
			func->setReceiver(receiverName, receiverType, receiverTypeParams);
			func->setReceiverPosition(receiverLine, receiverColumn);
			func->setReceiverTypePosition(receiverTypeLine, receiverTypeColumn);
		}

		// Check for generic type parameters: fn name<T, U>(...)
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
					func->addTypeParam(std::string(typeParam));

					// Check for comma or closing >
					peek = peekPastComments(scanner, true);
					if (peek == ',') {
						scanTypeToken(scanner); // Consume ','
					}
				} else if (token == '.') {
					// A stack variable, `..a`, declared beside the type parameters
					const std::string variable = scanStackVariableTail(scanner);
					if (variable.empty()) {
						errorReporter->reportError(
								scanner, "Expected a stack variable such as '..a' in generic function");
						break;
					}
					func->addStackVariable(variable);
					peek = peekPastComments(scanner, true);
					if (peek == ',') {
						scanTypeToken(scanner); // Consume ','
					}
				} else if (token != ',') {
					errorReporter->reportError(scanner, "Expected type parameter or '>' in generic function");
					break;
				}
			}
		}

		token = scanTypeToken(scanner);
		if (token != '(') {
			errorReporter->reportError(scanner, "Expected '(' after function name");
			synchronize(scanner, errorReporter, src);
			return nullptr;
		}

		// Require '--' separator when parameters are present
		if (parseParameterList(func.get(), scanner, errorReporter, src)) {
			errorReporter->reportError(scanner, "Function signature requires '--' separator (e.g., 'fn foo(x:i64 -- )' "
												"or 'fn foo(x:i64 -- y:i64)')");
		}

		// Whether an unnamed input parameter is allowed at all depends on whether this is a
		// `def`, which the caller applies after this returns -- so the check
		// lives in the collect pass (see validateParameterBinding) rather than here.

		// Check for optional '!' marker (fallible function)
		token = scanTypeToken(scanner);
		if (token == '!') {
			func->setThrows(true);
			token = scanTypeToken(scanner);
		}

		if (token != '{') {
			errorReporter->reportError(scanner, "Expected '{' after function signature");
			// Recovery: create empty body and return partial function
			AstNodeBlock* body = new AstNodeBlock();
			setNodePosition(body, scanner, src);
			body->setParent(func.get());
			func->setBody(body);
			synchronize(scanner, errorReporter, src);
			return func.release();
		}

		if (signature->sawComment()) {
			// Up to the '{' just scanned
			func->setCommentedSignature(std::string(signatureStart, scanner->_str - 1));
		}
		signature.reset();

		AstNodeBlock* body = new AstNodeBlock();
		setNodePosition(body, scanner, src);

		// Parse function body — uses shared block parser with function context flag
		parseBlockBody(body, scanner, errorReporter, src, true);
		body->setParent(func.get());
		func->setBody(body);

		return func.release();
	}

	IAstNode* parseTestDeclaration(u8t_scanner* scanner, ErrorReporter* errorReporter, const char* src) {
		const char* start = scanner->_str;
		std::optional<SignatureScope> head(src);
		char32_t token = scanTypeToken(scanner);
		if (token != U8T_STRING) {
			errorReporter->reportError(scanner, "Expected test name (string) after 'test'");
			synchronize(scanner, errorReporter, src);
			return nullptr;
		}

		size_t n;
		noteUnterminatedString(scanner, src);
		const char* nameStr = u8t_scanner_token_text(scanner, &n);
		// Strip quotes from string literal
		std::string testName(nameStr);
		if (testName.length() >= 2 && testName.front() == '"' && testName.back() == '"') {
			testName = testName.substr(1, testName.length() - 2);
		}

		auto test = std::make_unique<AstNodeTest>(testName);
		setNodePosition(test.get(), scanner, src);

		token = scanTypeToken(scanner);
		if (token != '{') {
			errorReporter->reportError(scanner, "Expected '{' after test name");
			synchronize(scanner, errorReporter, src);
			return nullptr;
		}

		if (head->sawComment()) {
			// Up to the '{' just scanned
			test->setCommentedSource(std::string(start, scanner->_str - 1));
		}
		head.reset();

		AstNodeBlock* body = new AstNodeBlock();
		setNodePosition(body, scanner, src);

		parseBlockBody(body, scanner, errorReporter, src);

		body->setParent(test.get());
		test->setBody(body);

		return test.release();
	}

} // namespace Qd
