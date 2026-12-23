// Cross-platform filesystem operations using C++17 std::filesystem
// Provides C-compatible interface for use from os.c

#include "os_fs.h"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <system_error>
#include <unordered_set>
#include <vector>

namespace fs = std::filesystem;

// Read a directory's entries into `entries`, in one pass, so the result is consistent even when
// the directory changes meanwhile. What was read before an error is kept.
static std::error_code read_dir(const fs::path& path, std::vector<fs::directory_entry>& entries) {
	std::error_code ec;
	// A failed open or increment gives the end iterator, so `ec` is only of use after the loop
	for (fs::directory_iterator it(path, ec), end; !ec && it != end; it.increment(ec)) {
		entries.push_back(*it);
	}
	return ec;
}

// A malloc'd, NULL-terminated copy of `strings`, or nullptr when out of memory
static char** to_c_list(const std::vector<std::string>& strings) {
	char** list = static_cast<char**>(malloc((strings.size() + 1) * sizeof(char*)));
	if (!list) {
		return nullptr;
	}
	for (size_t i = 0; i < strings.size(); i++) {
		list[i] = strdup(strings[i].c_str());
		if (!list[i]) {
			for (size_t j = 0; j < i; j++) {
				free(list[j]);
			}
			free(list);
			return nullptr;
		}
	}
	list[strings.size()] = nullptr;
	return list;
}

extern "C" {

// Check if a file or directory exists
// Returns 1 if exists, 0 if not
int os_fs_exists(const char* path) {
	try {
		return fs::exists(path) ? 1 : 0;
	} catch (...) {
		return 0;
	}
}

// Check if path is a directory
// Returns 1 if directory, 0 if not
int os_fs_is_dir(const char* path) {
	try {
		return fs::is_directory(path) ? 1 : 0;
	} catch (...) {
		return 0;
	}
}

// Check if path is a regular file
// Returns 1 if regular file, 0 if not
int os_fs_is_file(const char* path) {
	try {
		return fs::is_regular_file(path) ? 1 : 0;
	} catch (...) {
		return 0;
	}
}

// Create a directory
// Returns 0 on success, error code on failure
int os_fs_mkdir(const char* path) {
	try {
		std::error_code ec;
		if (fs::create_directory(path, ec)) {
			return 0; // Success
		}
		return ec.value() ? ec.value() : 1; // Return error code or generic error
	} catch (...) {
		return EIO; // An errno value like the rest: 1 would read as EPERM
	}
}

// Create a directory and all parent directories (mkdir -p)
// Returns 0 on success, error code on failure
int os_fs_mkdir_p(const char* path) {
	try {
		std::error_code ec;
		fs::create_directories(path, ec);
		if (ec) {
			return ec.value();
		}
		return 0; // Success
	} catch (...) {
		return EIO; // An errno value like the rest: 1 would read as EPERM
	}
}

// Remove a directory and all its contents recursively (rm -rf)
// Returns 0 on success, error code on failure
int os_fs_rmdir_r(const char* path) {
	try {
		std::error_code ec;
		// remove_all takes a missing path as nothing to do, but os::rmdir documents ErrNotFound.
		// symlink_status, so a dangling link still counts as there (and is removed).
		if (!fs::exists(fs::symlink_status(path, ec))) {
			return ec && ec != std::errc::no_such_file_or_directory ? ec.value() : ENOENT;
		}
		fs::remove_all(path, ec);
		if (ec) {
			return ec.value();
		}
		return 0; // Success
	} catch (...) {
		return EIO; // An errno value like the rest: 1 would read as EPERM
	}
}

// List directory contents
// Returns NULL-terminated array of strings on success; on failure NULL, with the errno in *err
// Caller must free the array and all strings using os_fs_free_list()
char** os_fs_list_dir(const char* path, size_t* count, int* err) {
	*count = 0;
	*err = 0;

	try {
		std::vector<fs::directory_entry> entries;
		const std::error_code ec = read_dir(path, entries);
		if (ec) {
			*err = ec.value();
			return nullptr;
		}

		std::vector<std::string> names;
		names.reserve(entries.size());
		for (const auto& entry : entries) {
			names.push_back(entry.path().filename().string());
		}

		char** list = to_c_list(names);
		if (!list) {
			*err = ENOMEM;
			return nullptr;
		}
		*count = names.size();
		return list;

	} catch (...) {
		*err = EIO;
		return nullptr;
	}
}

// Free the list returned by os_fs_list_dir()
void os_fs_free_list(char** list) {
	if (!list) {
		return;
	}

	for (size_t i = 0; list[i] != nullptr; i++) {
		free(list[i]);
	}
	free(list);
}

// Helper for recursive walk
static int walk_recursive(const fs::path& dir_path, os_fs_walk_callback callback, void* user_data, int depth) {
	std::error_code ec;
	fs::directory_iterator it(dir_path, ec);
	if (ec == std::errc::no_such_file_or_directory && depth > 0) {
		return 0; // Removed since its parent was read, perhaps by the callback itself
	}

	for (const fs::directory_iterator end; !ec && it != end; it.increment(ec)) {
		const fs::directory_entry entry = *it;
		std::string path_str = entry.path().string();
		std::error_code type_ec; // A dangling link is no directory, and no reason to stop
		int is_dir = entry.is_directory(type_ec) ? 1 : 0;
		const bool descend = is_dir && !entry.is_symlink(type_ec); // A link may lead back up the tree

		// Call the callback
		int result = callback(path_str.c_str(), is_dir, depth, user_data);
		if (result != 0) {
			return result; // Stop walking
		}

		// Recurse into directories
		if (descend) {
			int recurse_result = walk_recursive(entry.path(), callback, user_data, depth + 1);
			if (recurse_result != 0) {
				return recurse_result;
			}
		}
	}

	// Opening the directory or reading on in it failed, which also ends the loop
	return ec.value();
}

// Walk a directory tree recursively. Links to directories are reported but not followed.
// Returns 0 on success, error code on failure
int os_fs_walk(const char* path, os_fs_walk_callback callback, void* user_data) {
	try {
		std::error_code ec;

		if (!fs::is_directory(path, ec)) {
			return ec.value() ? ec.value() : ENOTDIR;
		}

		return walk_recursive(path, callback, user_data, 0);
	} catch (...) {
		return EIO;
	}
}

// Helper to check if a string matches a glob pattern
static bool glob_match(const std::string& pattern, const std::string& str) {
	size_t pi = 0, si = 0;
	size_t star_pi = std::string::npos, star_si = 0;

	while (si < str.size()) {
		if (pi < pattern.size() && (pattern[pi] == '?' || pattern[pi] == str[si])) {
			pi++;
			si++;
		} else if (pi < pattern.size() && pattern[pi] == '*') {
			star_pi = pi++;
			star_si = si;
		} else if (star_pi != std::string::npos) {
			pi = star_pi + 1;
			si = ++star_si;
		} else {
			return false;
		}
	}

	while (pi < pattern.size() && pattern[pi] == '*') {
		pi++;
	}

	return pi == pattern.size();
}

static const char* const GLOB_CHARS = "*?[";

// Add everything below `dir`, or only the directories, to `out`. Links to directories are not
// followed, so a cycle ends. `seen` keeps out what an overlapping `dir` has added already.
static void glob_descend(
		const fs::path& dir, bool dirs_only, std::unordered_set<std::string>& seen, std::vector<fs::path>& out) {
	std::vector<fs::directory_entry> entries;
	read_dir(dir, entries); // As in a shell, an unreadable directory matches nothing
	for (const auto& entry : entries) {
		std::error_code ec;
		const bool descend = entry.is_directory(ec) && !entry.is_symlink(ec);
		if ((dirs_only && !descend) || !seen.insert(entry.path().string()).second) {
			continue;
		}
		out.push_back(entry.path());
		if (descend) {
			glob_descend(entry.path(), dirs_only, seen, out);
		}
	}
}

// The paths that one pattern component gives from the directories in `dirs`. Unless the component
// is the last, only directories are of use.
static std::vector<fs::path> glob_component(
		const std::vector<fs::path>& dirs, const std::string& component, bool last) {
	std::vector<fs::path> out;
	std::unordered_set<std::string> seen;
	for (const auto& dir : dirs) {
		std::error_code ec;
		if (component == "**") {
			// Any number of directories, so none too
			if (!last && seen.insert(dir.string()).second) {
				out.push_back(dir);
			}
			glob_descend(dir, !last, seen, out);
		} else if (component.find_first_of(GLOB_CHARS) == std::string::npos) {
			const fs::path path = dir / component;
			if (last ? fs::exists(path, ec) : fs::is_directory(path, ec)) {
				out.push_back(path);
			}
		} else {
			std::vector<fs::directory_entry> entries;
			read_dir(dir, entries);
			for (const auto& entry : entries) {
				if (glob_match(component, entry.path().filename().string()) && (last || entry.is_directory(ec))) {
					out.push_back(entry.path());
				}
			}
		}
	}
	return out;
}

// Glob pattern matching
// Returns NULL-terminated array of matching paths, NULL on failure or when nothing matches
// Caller must free using os_fs_free_list()
char** os_fs_glob(const char* pattern, size_t* count) {
	*count = 0;

	try {
		std::vector<std::string> matches;
		const std::string pat = pattern;
		const size_t first_glob = pat.find_first_of(GLOB_CHARS);

		if (first_glob == std::string::npos) {
			// No glob chars - just check if file exists
			if (fs::exists(pattern)) {
				matches.push_back(pat);
			}
		} else {
			// The base directory is everything before the first component with a glob character
			fs::path base_dir = ".";
			size_t pos = 0;
			const size_t last_sep = pat.rfind('/', first_glob);
			if (last_sep != std::string::npos) {
				base_dir = last_sep == 0 ? "/" : pat.substr(0, last_sep);
				pos = last_sep + 1;
			}

			// Match the rest one component at a time. A trailing separator asks for directories:
			// no component is then the last one.
			std::vector<fs::path> paths = {base_dir};
			while (pos < pat.size() && !paths.empty()) {
				const size_t sep = pat.find('/', pos);
				const bool last = sep == std::string::npos;
				const std::string component = pat.substr(pos, last ? sep : sep - pos);
				if (!component.empty()) {
					paths = glob_component(paths, component, last);
				}
				pos = last ? pat.size() : sep + 1;
			}
			for (const auto& path : paths) {
				matches.push_back(path.string());
			}
		}

		if (matches.empty()) {
			return nullptr;
		}

		char** result = to_c_list(matches);
		if (result) {
			*count = matches.size();
		}
		return result;

	} catch (...) {
		return nullptr;
	}
}

} // extern "C"
