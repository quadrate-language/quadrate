#ifndef QUADLSP_LSP_IMPL_H
#define QUADLSP_LSP_IMPL_H

#include "lsp_input.h"
#include "lsp_types.h"
#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <jansson.h>
#include <map>
#include <memory>
#include <optional>
#include <quadrate/cli/file_utils.h>
#include <quadrate/qc/ast.h>
#include <quadrate/qc/ast_node.h>
#include <quadrate/qc/ast_node_function.h>
#include <quadrate/qc/ast_node_import.h>
#include <quadrate/qc/ast_node_local.h>
#include <quadrate/qc/ast_node_struct_declaration.h>
#include <quadrate/qc/error_reporter.h>
#include <set>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

// Default error span length in characters for diagnostic highlighting
static const int ERROR_SPAN_LENGTH = 10;

// An LSP Range object ({start: {line, character}, end: {line, character}}), 0-based
inline json_t* lspMakeRange(size_t startLine, size_t startChar, size_t endLine, size_t endChar) {
	json_t* start = json_object();
	json_object_set_new(start, "line", json_integer(static_cast<json_int_t>(startLine)));
	json_object_set_new(start, "character", json_integer(static_cast<json_int_t>(startChar)));
	json_t* end = json_object();
	json_object_set_new(end, "line", json_integer(static_cast<json_int_t>(endLine)));
	json_object_set_new(end, "character", json_integer(static_cast<json_int_t>(endChar)));
	json_t* range = json_object();
	json_object_set_new(range, "start", start);
	json_object_set_new(range, "end", end);
	return range;
}

// Return the word at the given line/character position, including '::'
// for scoped identifiers. Returns "" if the position is out of range or
// no word exists there. Free function so it can be linked into fuzz
// targets without the rest of the LSP server.
std::string lspGetWordAtPosition(const std::string& text, size_t line, size_t character);

// Convert a column within one line between UTF-8 bytes (what the server
// works in) and UTF-16 code units (what LSP clients send by default).
// Columns past the end of the line map one-to-one.
size_t lspByteToUtf16Column(const std::string& lineText, size_t byteColumn);
size_t lspUtf16ToByteColumn(const std::string& lineText, size_t utf16Column);

// True for the characters an identifier is made of: letters, digits and '_'.
bool isWordChar(char c);

// Where the identifier that ends at byte `end` of `line` begins; `end` itself if there is none.
size_t lspIdentifierStart(const std::string& line, size_t end);

// Index the words of a text in one pass.
WordIndex lspIndexWords(const std::string& text);

// Count the whole-word occurrences of `name` in `text`, given the text's index.
// `name` ends in a word but may be qualified, as in `namespace::function`.
size_t lspCountWholeWord(const std::string& text, const WordIndex& index, const std::string& name);

// True if `name` is spelled at byte `offset` of `text` as a whole identifier, not as part of
// a longer one. False for an empty name.
bool nameAtOffset(const std::string& text, size_t offset, const std::string& name);

// `text` with its comments blanked out, and with `blankStrings` what is between the quotes of its
// strings too. Every other byte, and every newline, stays where it was.
std::string withoutComments(const std::string& text, bool blankStrings = false);

// Find where a local or parameter is named, given the 0-based byte position its diagnostics point
// at: the `->` of a local, the last token of a parameter's type. Moves the position to the name,
// or returns false if `name` is not declared there.
bool lspFindDeclaredName(const std::string& text, size_t& line, size_t& column, const std::string& name);

// Convert a file:// URI to a filesystem path, percent-decoding it. Returns ""
// for anything that is not a file URI.
std::string lspUriToPath(const std::string& uri);

// Convert a filesystem path to a percent-encoded file:// URI.
std::string lspPathToUri(const std::string& path);

// Find the module name on a `use <module>` line. `use` must be preceded only
// by whitespace and followed by whitespace. A bare name may contain letters,
// digits, '_', '/', ':', '-' and '.'; a quoted name (`use "github.com/x/y"`)
// runs to the closing quote, which is excluded from the span. Returns the
// [start, end) byte span of the name, or nullopt if the line is not a use.
std::optional<std::pair<size_t, size_t>> lspFindUseModuleSpan(const std::string& line);

// True for keywords, type names and built-in instructions, none of which can
// be used as a user-defined name.
bool lspIsReservedName(const std::string& name);

// The names with `separator` between them
std::string joinNames(const std::vector<std::string>& names, const char* separator);

// "<T, U>" for a generic declaration, nothing otherwise
std::string typeParamSuffix(bool isGeneric, const std::vector<std::string>& typeParams);

// Completion and hover information for a declared function: its signature as written
// (receiver, `<…>` parameters, `( … -- … )` list, `!`), its parameters and call snippet
FunctionInfo lspMakeFunctionInfo(const Qd::AstNodeFunctionDeclaration* funcNode);

// The same for a function an `import` block declares. `namePrefix` ("namespace::" or "") goes
// before the name in `name` and the snippet; the signature shows the name as declared.
FunctionInfo lspMakeImportedFunctionInfo(const Qd::ImportedFunction& func, const std::string& namePrefix);

// Completion and hover information for a declared struct: its type parameters, fields,
// signature and 0-based line
StructInfo lspMakeStructInfo(const Qd::AstNodeStructDeclaration* structNode);

// The Ast the server parses with. What it says about a file must not depend on the environment
// the editor was started in, so `env("X")` with X unset is no error, in diagnostics either.
class SourceAst : public Qd::Ast {
public:
	SourceAst() {
		setAllowUnsetEnv(true);
	}
};

// Read a module file from disk (regular files only, via qdcli::readFile) and parse it into
// `ast`. Returns the PROGRAM root, or nullptr if the file cannot be read or has parse errors.
// The source text is stored in `text` when given, for mapping nodes back to positions.
Qd::IAstNode* lspParseModuleFile(const std::string& path, SourceAst& ast, std::string* text = nullptr);

// Every source file of the module that `modulePath` is a file of, that file first: a module is its
// whole directory.
std::vector<std::string> lspModuleFiles(const std::string& modulePath);

// The text of a 0-based line, without its newline. "" past the last line.
std::string lineAt(const std::string& text, size_t line);

// Where a symbol's name is spelled in a document, as a byte range on one line
struct NameOccurrence {
	size_t line = 0;
	size_t column = 0;
	size_t length = 0;
	bool declaration = false;
};

// What a node does to the stack: how many values it takes and leaves
struct StackEffect {
	size_t inputs = 0;
	size_t outputs = 0;
	// For an output that is one of the inputs, its depth from the top after and before
	std::map<size_t, size_t> copies;
	bool throws = false;
};

// LSP Server using jansson for JSON handling
class QuadrateLSP {
public:
	QuadrateLSP() = default;

	void run();

private:
	enum class DispatchResult {
		Handled,
		InvalidParams,
		UnknownMethod
	};

	using Clock = std::chrono::steady_clock;

	// Core messaging
	void waitForInput();
	bool readMessage(std::string& content);
	void sendMessage(json_t* json);
	void sendError(const std::string& id, int code, const std::string& message);
	// Answers request `id` with `result`, taking ownership of `result`.
	void sendResult(const std::string& id, json_t* result);
	std::string getJsonString(json_t* obj, const char* key);
	json_t* getJsonObject(json_t* obj, const char* key);
	json_t* makeResponseId(const std::string& id) const;
	void handleMessage(const std::string& message);
	DispatchResult dispatchMessage(const std::string& method, const std::string& id, json_t* params);

	// Position encoding: the server works in UTF-8 byte columns; clients
	// speak UTF-16 code units unless they negotiate UTF-8.
	std::string getDocumentText(const std::string& uri);
	void convertPositions(json_t* node, const std::string& uri, bool toClient);
	void convertPositionsIn(json_t* node, const std::string& uri, bool toClient);
	const std::vector<std::string>* positionLines(const std::string& uri);
	void applyContentChanges(const std::string& uri, json_t* contentChanges);

	// Initialization
	void handleInitialize(const std::string& id, json_t* initOptions);
	void setDocument(const std::string& uri, const std::string& text);
	void handleDidOpen(const std::string& uri, const std::string& text);
	void handleDidClose(const std::string& uri);
	void handleShutdown(const std::string& id);

	// Structure to hold lint warnings
	struct LintWarning {
		size_t line;
		size_t column;
		std::string message;

		bool operator==(const LintWarning&) const = default;
	};

	// What was last found in an open document
	struct DocumentDiagnostics {
		std::vector<Qd::ErrorInfo> errors;
		std::vector<LintWarning> warnings;
	};

	// A running quadlint. Destroying it kills the process and removes its directory.
	struct LintJob {
		std::string uri;
		std::filesystem::path dir;
		long pid = -1;
		int outputFd = -1;
		std::string output;
		Clock::time_point deadline;

		LintJob() = default;
		LintJob(const LintJob&) = delete;
		LintJob& operator=(const LintJob&) = delete;
		~LintJob();
	};

	// Strip ANSI escape codes from a string
	static std::string stripAnsiCodes(const std::string& input);

	// Run quadlint on an open document in the background
	void startLint(const std::string& uri);
	void readLintOutput();
	void finishLint(bool complete);
	static std::vector<LintWarning> parseLintOutput(const std::string& output);

	// Diagnostics and formatting
	void validateDocument(const std::string& uri);
	void publishDiagnostics(const std::string& uri);
	// Drop the validation and lint that are due or running for one document, or for all
	void cancelDiagnostics(const std::string& uri);
	void cancelDiagnostics();
	void handleFormatting(const std::string& id, const std::string& uri);
	bool formatDocument(const std::string& uri, const std::string& source, std::string& formatted);

	// Completion (implemented in lsp_completion.cc)
	void handleCompletion(const std::string& id, const std::string& uri, size_t line, size_t character);
	void addTypeCompletions(
			json_t* items, const std::string& documentText, Qd::IAstNode* root, const std::string& sourceDir);
	void addFieldCompletions(json_t* items, const std::string& documentText, Qd::IAstNode* root,
			const std::string& variable, size_t line, const std::string& sourceDir);
	void addModuleCompletions(
			json_t* items, Qd::IAstNode* root, const std::string& module, const std::string& sourceDir);
	void addBodyCompletions(json_t* items, const std::string& documentText, Qd::IAstNode* root, bool topLevel);
	std::string getModulePrefixAtPosition(const std::string& text, size_t line, size_t character);
	std::string getFieldAccessVariableAtPosition(const std::string& text, size_t line, size_t character);
	std::vector<std::pair<std::string, std::string>> findStructFields(
			const std::string& structType, const std::string& documentText, const std::string& sourceDir);
	std::vector<FunctionInfo> extractModuleFunctions(const std::string& modulePath);
	std::vector<StructInfo> extractModuleStructs(const std::string& modulePath);
	std::vector<ConstantInfo> extractModuleConstants(const std::string& modulePath);

	// Document features
	void handleHover(const std::string& id, const std::string& uri, size_t line, size_t character);
	void handleSignatureHelp(const std::string& id, const std::string& uri, size_t line, size_t character);
	void handleDocumentSymbols(const std::string& id, const std::string& uri);

	// Navigation features (implemented in lsp_navigation.cc)
	void handleDefinition(const std::string& id, const std::string& uri, size_t line, size_t character);
	void handleFoldingRange(const std::string& id, const std::string& uri);
	void handleDocumentHighlight(const std::string& id, const std::string& uri, size_t line, size_t character);
	void handleReferences(
			const std::string& id, const std::string& uri, size_t line, size_t character, bool includeDeclaration);
	void handleRename(
			const std::string& id, const std::string& uri, size_t line, size_t character, const std::string& newName);
	void handlePrepareRename(const std::string& id, const std::string& uri, size_t line, size_t character);

	// Code actions (quick fixes)
	void handleCodeAction(const std::string& id, const std::string& uri, size_t startLine, size_t startChar,
			size_t endLine, size_t endChar, json_t* diagnostics);

	// Workspace symbols
	struct FileSymbols {
		std::filesystem::file_time_type modified;
		std::uintmax_t size = 0;
		std::vector<WorkspaceSymbol> symbols;
	};

	std::vector<WorkspaceSymbol> extractWorkspaceSymbols(const std::string& text);
	// Bring fileSymbols_ up to date with the disk, parsing only new and changed files
	void refreshFileSymbols(const std::set<std::string>& openFiles);
	void handleWorkspaceSymbols(const std::string& id, const std::string& query);

	// Inlay hints (inline type/parameter hints)
	void handleInlayHints(const std::string& id, const std::string& uri, size_t startLine, size_t endLine);

	// Semantic tokens (rich syntax highlighting)
	std::set<std::string> collectStructTypeNames(const std::string& documentText, const std::string& uri);
	void handleSemanticTokens(const std::string& id, const std::string& uri);

	// Document links (clickable imports)
	void handleDocumentLinks(const std::string& id, const std::string& uri);

	// Call hierarchy
	void handlePrepareCallHierarchy(const std::string& id, const std::string& uri, size_t line, size_t character);
	void handleIncomingCalls(const std::string& id, const std::string& itemData);
	void handleOutgoingCalls(const std::string& id, const std::string& itemData);

	// Selection range (smart selection expand/shrink)
	void handleSelectionRange(
			const std::string& id, const std::string& uri, const std::vector<std::pair<size_t, size_t>>& positions);

	// Range formatting (format selection)
	void handleRangeFormatting(const std::string& id, const std::string& uri, size_t startLine, size_t startChar,
			size_t endLine, size_t endChar);

	// Code lens (inline info above functions)
	const WordIndex& wordIndexFor(const std::string& uri, const std::string& text);
	void handleCodeLens(const std::string& id, const std::string& uri);

	// Type hierarchy (struct relationships)
	void handlePrepareTypeHierarchy(const std::string& id, const std::string& uri, size_t line, size_t character);
	void handleSupertypes(const std::string& id, const std::string& itemData);
	void handleSubtypes(const std::string& id, const std::string& itemData);

	// On type formatting (auto-indent)
	void handleOnTypeFormatting(
			const std::string& id, const std::string& uri, size_t line, size_t character, const std::string& ch);

	// Linked editing ranges (edit multiple occurrences simultaneously)
	void handleLinkedEditingRange(const std::string& id, const std::string& uri, size_t line, size_t character);

	// Navigation helpers (implemented in lsp_navigation.cc)
	// The nodes that spell `name`: first those where it is no local or parameter, then those of each
	// function's variable of the name, a captured one with the function that declares it. Groups may be empty.
	// `isGlobalElsewhere` tells whether another file of the program declares a global of the name; it is
	// asked only where that matters.
	std::vector<std::vector<Qd::IAstNode*>> nameGroups(
			Qd::IAstNode* root, const std::string& name, const std::function<bool()>& isGlobalElsewhere = nullptr);

	// What the lookups across a program's files need to know of each
	struct ProgramFacts {
		bool declaresMain = false;
		std::unordered_set<std::string> imports; // See qdcli::qdFileImports
		std::unordered_set<std::string> globals; // The names of its `var`s
	};

	struct FileFacts {
		std::filesystem::file_time_type modified;
		std::uintmax_t size = 0;
		ProgramFacts facts;
	};

	static ProgramFacts extractProgramFacts(const std::string& text);
	// Of an open document or a file on disk, parsed only if it is new or has changed. Valid until the
	// next message.
	const ProgramFacts& programFactsOf(const std::string& uri);
	// The paths of the files sharing a program with the document. Valid until the next message.
	const std::vector<std::string>& programFilesOf(const std::string& uri);
	// The first of those that declares a global variable of the name, or ""
	std::string fileDeclaringGlobal(const std::string& uri, const std::string& name);
	// Whether a file sharing a program with the document declares a global variable of the name
	bool isGlobalInOtherFile(const std::string& uri, const std::string& name);
	// Location of the `var` that declares the name in such a file, or null
	json_t* findGlobalInOtherFile(const std::string& uri, const std::string& name);

	std::vector<NameOccurrence> nameOccurrences(
			const std::string& text, const std::vector<Qd::IAstNode*>& nodes, const std::string& name, bool local);
	std::vector<NameOccurrence> findNameOccurrences(const std::string& uri, const std::string& text, Qd::IAstNode* root,
			const std::string& word, size_t line, size_t character, bool* isLocal = nullptr);
	bool findRenameTarget(const std::string& uri, const std::string& documentText, size_t line, size_t character,
			std::string& word, std::vector<NameOccurrence>& occurrences, bool& isLocal, std::string& error);
	json_t* findLocalDefinition(const std::string& uri, const std::string& text, Qd::IAstNode* root,
			const std::string& word, size_t line, size_t character);
	// Location of the `var` that a use of, or a store to, a global at the position refers to, or null
	json_t* findGlobalDefinition(const std::string& uri, const std::string& text, Qd::IAstNode* root,
			const std::string& word, size_t line, size_t character);
	json_t* makeNameLocation(
			const std::string& uri, const std::string& text, Qd::IAstNode* node, const std::string& name);
	json_t* makeNameLocationAt(
			const std::string& uri, const std::string& text, size_t line, size_t column, const std::string& name);
	Qd::AstNodeFunctionDeclaration* findContainingFunction(Qd::IAstNode* root, size_t line, size_t column);
	Qd::AstNodeLocal* findLocalDeclaration(Qd::IAstNode* startNode, const std::string& varName, size_t requestLine);
	// The lookups of go-to-definition, in the order findDefinition tries them. Each returns a location, or
	// null if what is at the position is not its to find.
	json_t* findDefinition(const std::string& uri, size_t line, size_t character);
	json_t* findUseDefinition(const std::string& uri, const std::string& text, size_t line, size_t character);
	json_t* findFieldDefinitionAt(const std::string& uri, const std::string& text, Qd::IAstNode* root,
			const std::string& word, size_t line, size_t character);
	json_t* findDeclarationInDocument(
			const std::string& uri, const std::string& text, Qd::IAstNode* root, const std::string& word);
	json_t* findLocalOrParameterDefinition(const std::string& uri, const std::string& text, Qd::IAstNode* root,
			const std::string& word, size_t line, size_t character);
	json_t* findDefinitionInImports(
			const std::string& uri, const std::string& text, Qd::IAstNode* root, const std::string& word);
	json_t* findScopedDefinition(const std::string& uri, const std::string& word);
	json_t* findDefinitionInModule(
			const std::string& modulePath, const std::string& symbolName, const std::string& symbolType);
	json_t* findMethodInModule(const std::string& modulePath, const std::string& methodName);
	std::string findStructTypeOfVariable(Qd::IAstNode* root, const std::string& varName, size_t requestLine);

	struct ParsedFile {
		SourceAst ast; // Owns the nodes of `root`
		std::string text;
		Qd::IAstNode* root = nullptr;
	};

	// What one go-to-definition of a field has found out about the files around the document. The walk
	// back from the field asks for the same files and names over and over; each is looked up only once.
	struct FieldLookup {
		FieldLookup(const std::string& documentUri, Qd::IAstNode* documentRoot);

		const std::string uri;
		Qd::IAstNode* const root;
		const std::string filePath;
		const std::string sourceDir;
		std::map<std::string, ParsedFile> files;						 // By path
		std::optional<std::vector<std::string>> siblings;				 // Empty until asked for
		std::map<std::string, std::vector<std::string>> modules;		 // The files of each, none if not found
		std::map<std::string, std::unordered_set<Qd::IAstNode*>> locals; // The nodes that use a local of the name
		std::map<std::string, std::optional<StackEffect>> effects;		 // See declaredStackEffect
	};

	const ParsedFile& parsedFileOf(FieldLookup& lookup, const std::string& path);
	const std::vector<std::string>& moduleFilesOf(FieldLookup& lookup, const std::string& moduleName);
	std::string fieldOperandType(FieldLookup& lookup, Qd::IAstNode* fieldNode);
	// What a node, or a use of a name that is no local's, does to the stack. std::nullopt if unknown.
	std::optional<StackEffect> nodeStackEffect(FieldLookup& lookup, Qd::IAstNode* node);
	std::optional<StackEffect> nameStackEffect(FieldLookup& lookup, const std::string& name, bool handlesError);
	// The same as the name's declarations have it, without the status that a fallible call may leave
	std::optional<StackEffect> declaredStackEffect(FieldLookup& lookup, const std::string& name);
	// Parse a file for a position in it: the text the editor has open for it, or else the file on disk.
	// `text` is what was parsed. Errors are no reason to give up, as an open file may be half written.
	Qd::IAstNode* parseFile(const std::string& path, SourceAst& ast, std::string& text);

	// Utility functions
	std::string getBuiltInDocumentation(const std::string& word);
	std::string getWordAtPosition(const std::string& text, size_t line, size_t character);
	std::string resolveModulePath(const std::string& moduleName, const std::string& sourceDir);

	// Extraction functions, from source text or the root of an already parsed one
	std::vector<FunctionInfo> extractFunctions(const std::string& text);
	std::vector<FunctionInfo> extractFunctions(Qd::IAstNode* root);
	std::vector<StructInfo> extractStructs(const std::string& text);
	std::vector<StructInfo> extractStructs(Qd::IAstNode* root);

	// Helper to collect .qd files in workspace
	std::vector<std::string> collectWorkspaceFiles(const std::string& dir, int maxDepth = 5);

	// Member variables
	// Largest frame accepted from the client (16 MiB): a header claiming more
	// than this is a broken or hostile client, not a real document.
	static constexpr size_t MAX_CONTENT_LENGTH = 16u * 1024u * 1024u;

	// Most symbols returned for one workspace/symbol query
	static constexpr size_t MAX_WORKSPACE_SYMBOLS = 300;

	// How long a document must go unchanged before it is validated
	static constexpr std::chrono::milliseconds VALIDATION_DELAY{250};

	// How long quadlint may run, and how much it may print, before it is given up on
	static constexpr std::chrono::seconds LINT_TIMEOUT{10};
	static constexpr size_t MAX_LINT_OUTPUT = 1024u * 1024u;

	LspInput input_;
	std::map<std::string, std::string> documents_;
	std::map<std::string, DocumentDiagnostics> diagnostics_;
	// When each changed document is to be validated
	std::map<std::string, Clock::time_point> validationDue_;
	// Documents to lint, one at a time
	std::deque<std::string> lintQueue_;
	std::unique_ptr<LintJob> lintJob_;
	// Workspace symbols of open documents by URI, built on demand and dropped
	// whenever the document changes or closes
	std::map<std::string, std::vector<WorkspaceSymbol>> documentSymbols_;
	// Workspace symbols of files that aren't open, by path
	std::map<std::string, FileSymbols> fileSymbols_;
	// Word indexes of open documents, built on demand and dropped whenever the
	// document changes or closes
	std::map<std::string, WordIndex> wordIndexes_;
	// Program facts of open documents by URI, dropped whenever the document changes or closes
	std::map<std::string, ProgramFacts> documentFacts_;
	// Program facts of files that aren't open, by path
	std::map<std::string, FileFacts> fileFacts_;

	// What the message being handled has looked up already, so that it lists a directory and checks
	// a file for changes only once
	struct ProgramLookups {
		std::map<std::string, std::vector<qdcli::QdFile>> directories; // By path
		std::map<std::string, std::vector<std::string>> programFiles;  // By URI
		std::map<std::string, const ProgramFacts*> facts;			   // By URI
	};

	ProgramLookups lookups_;
	bool currentIdIsString_ = false;
	bool responded_ = false;
	bool shutdownRequested_ = false;
	bool utf8Positions_ = false;
	std::string requestUri_;
	std::map<std::string, std::vector<std::string>> positionLines_;
	std::map<std::string, bool> positionAscii_;
	bool lintEnabled_ = true;
	std::string quadlintPath_; // Set by the client; otherwise the one built with this LSP, or PATH's
	std::string workspaceRoot_;
};

#endif // QUADLSP_LSP_IMPL_H
