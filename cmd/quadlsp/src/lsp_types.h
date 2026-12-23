#ifndef QUADLSP_TYPES_H
#define QUADLSP_TYPES_H

#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

// Byte offsets of every word (run of ASCII letters, digits and '_') in a text.
// The keys view that text, so an index must not outlive it.
using WordIndex = std::unordered_map<std::string_view, std::vector<size_t>>;

// Structure to hold constant information for completions
struct ConstantInfo {
	std::string name;
	std::string value;
};

// Structure to hold function information for completions
struct FunctionInfo {
	std::string name;
	std::vector<std::string> inputParams;  // "name:type" format
	std::vector<std::string> outputParams; // "name:type" format
	std::string signature;				   // Full signature string
	std::string snippet;				   // LSP snippet with placeholders
	size_t line = 0;					   // Line number where function is defined
	size_t nameColumn = 3;				   // Column of its name on that line, 0-based
	bool binds = false;					   // Declared `def`, which binds its inputs

	// Generic type support
	std::vector<std::string> typeParams; // Type parameters: "T", "U", etc.
	bool isGeneric = false;				 // True if function has type params

	// Method support (receiver-first convention)
	bool isMethod = false;						 // True if function has receiver
	std::string receiverName;					 // Receiver parameter name (e.g., "v")
	std::string receiverType;					 // Receiver struct type (e.g., "Vec")
	std::vector<std::string> receiverTypeParams; // Receiver type params if generic
};

// Structure to hold struct information for completions
struct StructInfo {
	std::string name;
	std::vector<std::pair<std::string, std::string>> fields; // field name -> type
	std::string signature;									 // Full struct declaration
	size_t line = 0;										 // Line number where struct is defined, 0-based

	// Generic type support
	std::vector<std::string> typeParams; // Type parameters: "T", "U", etc.
	bool isGeneric = false;				 // True if struct has type params
};

// A function or struct as listed by workspace/symbol
struct WorkspaceSymbol {
	std::string name;
	std::string lowerName; // Lower-cased, for matching
	int kind = 0;		   // LSP SymbolKind
	size_t line = 0;
};

#endif // QUADLSP_TYPES_H
