// SPDX-License-Identifier: GPL-3.0-or-later
// Common file utilities for Quadrate CLI tools

#ifndef QDCLI_FILE_UTILS_H
#define QDCLI_FILE_UTILS_H

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

namespace Qd {
	class IAstNode;
}

namespace qdcli {

	// Collect all .qd files from a path (file or directory)
	// If path is a directory, recursively finds all .qd files
	// If path is a file, returns a vector with just that file
	// A directory below path for which skipDirectory returns true is not entered
	std::vector<std::string> collectFiles(
			const std::string& path, const std::function<bool(const std::filesystem::path&)>& skipDirectory = nullptr);

	// Report any path that does not exist, and return false if one did.
	// collectFiles() passes an unknown path straight through to the caller, which
	// leaves each tool to notice on its own -- quadfmt happens to fail
	// when the read fails, while quadlint silently linted nothing and exited 0.
	// Call this before collecting so a mistyped path is an error everywhere.
	bool checkPathsExist(const std::vector<std::string>& paths, const char* toolName);

	// Read entire file contents into a string
	// Throws std::runtime_error if file cannot be opened
	std::string readFile(const std::string& filename);

	// Like readFile, but returns std::nullopt on failure and, if err is given,
	// stores the reason there. Refuses directories and anything that is not a
	// regular file (a character device such as /dev/zero would stream forever).
	std::optional<std::string> tryReadFile(const std::string& filename, std::string* err = nullptr);

	// Write string contents to a file
	// Throws std::runtime_error if file cannot be written
	void writeFile(const std::string& filename, const std::string& content);

	// Validate UTF-8 encoding of a string
	// Returns false if string contains invalid UTF-8 or null bytes
	bool isValidUtf8(const std::string& source);

	// The file names of the .qd files a parsed file imports with `use "name.qd"`
	std::unordered_set<std::string> qdFileImports(Qd::IAstNode* root);

	struct QdFile {
		std::string path; // In the directory as the caller spelled it
		std::string canonicalPath;
	};

	// The .qd files directly in a directory, in no particular order. Empty if it cannot be read.
	std::vector<QdFile> listQdFiles(const std::string& directory);

	// The .qd files a program's directory adds to it: every one beside filePath that is
	// neither filePath itself, a *_test.qd, a program with its own main(), nor a file linked
	// to filePath by a `use`, which brings it in already. Sorted. quadc merges these into the
	// program and quadlsp checks an open file against them, so both see the same program.
	// Canonical paths, or with SiblingPaths::AS_WRITTEN paths in filePath's own directory as
	// filePath spells it, for a caller that shows them to someone who opened filePath.
	// `text` is what filePath holds in an editor, used rather than the file on disk, which
	// then need not exist.
	enum class SiblingPaths {
		CANONICAL,
		AS_WRITTEN
	};
	std::vector<std::string> getSiblingQdFiles(const std::string& filePath,
			SiblingPaths paths = SiblingPaths::CANONICAL, const std::optional<std::string>& text = std::nullopt);

	// The .qd files beside filePath that share some program with it: its siblings, and the
	// programs and *_test.qd files it is itself a sibling of. Paths as with AS_WRITTEN.
	// Reads nothing itself, so that a caller asking often can keep what it needs: `directoryFiles`
	// is listQdFiles() of filePath's directory, and the functions tell whether a file, filePath or
	// one of those by its `path`, declares main() and what qdFileImports() finds in it.
	std::vector<std::string> getProgramQdFiles(const std::string& filePath, const std::vector<QdFile>& directoryFiles,
			const std::function<bool(const std::string&)>& declaresMain,
			const std::function<std::unordered_set<std::string>(const std::string&)>& importsOf);

	// The module search paths the qd.json in `directory` adds: each local dependency's
	// directory, and each git dependency quadpm has installed. Empty without a qd.json.
	// A local dependency's path keeps the symlinks `directory` is spelled with, so that quadlsp
	// names its files as the editor does.
	std::vector<std::string> manifestIncludePaths(const std::string& directory);

} // namespace qdcli

#endif // QDCLI_FILE_UTILS_H
