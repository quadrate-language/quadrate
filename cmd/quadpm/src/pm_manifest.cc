// pm_manifest.cc - Manifest parsing and lockfile operations for quadpm

#include "pm_impl.h"
#include <filesystem>
#include <iostream>
#include <jansson.h>

namespace fs = std::filesystem;

// Lockfile format version
const int LOCKFILE_VERSION = 1;

// Parse scripts section from qd.json
ScriptsConfig parseScriptsConfig(const std::string& manifestPath) {
	ScriptsConfig config;

	json_error_t error;
	json_t* root = json_load_file(manifestPath.c_str(), 0, &error);
	if (!root) {
		return config;
	}

	json_t* scripts = json_object_get(root, "scripts");
	if (scripts && json_is_object(scripts)) {
		json_t* prebuild = json_object_get(scripts, "prebuild");
		if (prebuild && json_is_string(prebuild)) {
			config.prebuild = json_string_value(prebuild);
		}
	}

	json_decref(root);
	return config;
}

// Parse native section from qd.json
NativeConfig parseNativeConfig(const std::string& manifestPath) {
	NativeConfig config;

	json_error_t error;
	json_t* root = json_load_file(manifestPath.c_str(), 0, &error);
	if (!root) {
		return config;
	}

	json_t* native = json_object_get(root, "native");
	if (native && json_is_object(native)) {
		// Parse common link libraries
		json_t* link = json_object_get(native, "link");
		if (link && json_is_array(link)) {
			size_t index;
			json_t* value;
			json_array_foreach(link, index, value) {
				if (json_is_string(value)) {
					config.link.push_back(json_string_value(value));
				}
			}
		}

		// Parse extra compile flags
		json_t* cflags = json_object_get(native, "cflags");
		if (cflags && json_is_array(cflags)) {
			size_t index;
			json_t* value;
			json_array_foreach(cflags, index, value) {
				if (json_is_string(value)) {
					config.cflags.push_back(json_string_value(value));
				}
			}
		}

		// Parse platform-specific compile flags (e.g., cflags_haiku, cflags_linux)
		std::string cflagsKey = "cflags_" + getPlatformName();
		json_t* platformCflags = json_object_get(native, cflagsKey.c_str());
		if (platformCflags && json_is_array(platformCflags)) {
			size_t index;
			json_t* value;
			json_array_foreach(platformCflags, index, value) {
				if (json_is_string(value)) {
					config.cflags.push_back(json_string_value(value));
				}
			}
		}

		// Parse platform-specific link libraries (e.g., link_haiku, link_linux)
		std::string platformKey = "link_" + getPlatformName();
		json_t* platformLink = json_object_get(native, platformKey.c_str());
		if (platformLink && json_is_array(platformLink)) {
			size_t index;
			json_t* value;
			json_array_foreach(platformLink, index, value) {
				if (json_is_string(value)) {
					config.link.push_back(json_string_value(value));
				}
			}
		}
	}

	json_decref(root);
	return config;
}

// Parse module name from qd.json
std::string parseModuleName(const std::string& manifestPath) {
	json_error_t error;
	json_t* root = json_load_file(manifestPath.c_str(), 0, &error);
	if (!root) {
		return "";
	}

	std::string result;
	json_t* name = json_object_get(root, "name");
	if (name && json_is_string(name)) {
		result = json_string_value(name);
	}

	json_decref(root);
	return result;
}

// Parse namespace from qd.json
// Returns the namespace (for use in code), defaulting to module name if not specified
std::string parseNamespace(const std::string& manifestPath) {
	json_error_t error;
	json_t* root = json_load_file(manifestPath.c_str(), 0, &error);
	if (!root) {
		return "";
	}

	std::string result;
	json_t* ns = json_object_get(root, "namespace");
	if (ns && json_is_string(ns)) {
		result = json_string_value(ns);
	}

	json_decref(root);
	return result;
}

// Parse dependencies from qd.json
// Supports:
//   "name": "https://github.com/user/repo@ref"  (git URL with branch/tag)
//   "name": "https://github.com/user/repo"      (git URL, default branch)
//   "name": "../local/path"                      (local path)
//   "name": "^1.0.0"                             (semver range, uses default registry)
//   "name": { "url": "...", "version": "^1.0.0" }  (expanded form with semver)
//   "name": { "url": "...", "commit": "<git commit id>" }  (expanded form)
std::vector<Dependency> parseDependencies(const std::string& manifestPath) {
	std::vector<Dependency> deps;

	json_error_t error;
	json_t* root = json_load_file(manifestPath.c_str(), 0, &error);
	if (!root) {
		return deps;
	}

	json_t* dependencies = json_object_get(root, "dependencies");
	if (dependencies && json_is_object(dependencies)) {
		const char* key;
		json_t* value;
		json_object_foreach(dependencies, key, value) {
			if (!isSafeModuleName(key)) {
				pmError(std::string("invalid dependency name (allowed: letters, digits, '_', '-' and '.', not leading "
									"'-' or '.'): ") +
						key);
				continue;
			}
			Dependency dep;
			dep.name = key;
			dep.isPath = false;
			dep.isSemVer = false;

			if (json_is_string(value)) {
				std::string strValue = json_string_value(value);

				// Check if it's a local path (starts with /, ./, ../, or ~/)
				if (strValue.size() > 0 && (strValue[0] == '/' || strValue[0] == '.' ||
												   (strValue.size() > 1 && strValue[0] == '~' && strValue[1] == '/'))) {
					dep.url = strValue;
					dep.isPath = true;
				}
				// Check if it looks like a URL
				else if (strValue.find("://") != std::string::npos || strValue.substr(0, 4) == "git@") {
					// It's a URL - extract version if present
					GitRef gitRef = parseGitUrl(strValue);
					dep.url = gitRef.url;
					dep.version = gitRef.ref;
					// Check if the ref looks like semver
					dep.isSemVer = isSemVerRange(dep.version);
				}
				// Otherwise treat as version constraint (semver range)
				else {
					dep.version = strValue;
					dep.isSemVer = isSemVerRange(strValue);
					// URL will need to be looked up - leave empty for now
				}
			} else if (json_is_object(value)) {
				// Expanded form: { "url": "...", "version": "...", "commit": "<git commit id>" }
				json_t* url = json_object_get(value, "url");
				if (url && json_is_string(url)) {
					std::string urlStr = json_string_value(url);
					// Check if URL has inline version (@tag)
					GitRef gitRef = parseGitUrl(urlStr);
					dep.url = gitRef.url;
					dep.version = gitRef.ref;
					dep.isPath = (dep.url.size() > 0 &&
								  (dep.url[0] == '/' || dep.url[0] == '.' ||
										  (dep.url.size() > 1 && dep.url[0] == '~' && dep.url[1] == '/')));
				}

				// Version field overrides inline @version
				json_t* version = json_object_get(value, "version");
				if (version && json_is_string(version)) {
					dep.version = json_string_value(version);
				}

				dep.isSemVer = isSemVerRange(dep.version);

				// The pinned value is compared against the resolved *git commit id*,
				// not a content hash -- so the accurate spelling is "commit". The
				// older "integrity" key (with its misleading npm-style "sha256-"
				// prefix) is still accepted so existing manifests keep working.
				json_t* pin = json_object_get(value, "commit");
				if (!pin) {
					pin = json_object_get(value, "integrity");
				}
				if (pin && json_is_string(pin)) {
					std::string pinStr = json_string_value(pin);
					if (pinStr.size() > 7 && pinStr.substr(0, 7) == "sha256-") {
						pinStr = pinStr.substr(7);
					}
					dep.sha256 = pinStr;
				}
			}

			if (!dep.url.empty() || !dep.version.empty()) {
				deps.push_back(dep);
			}
		}
	}

	json_decref(root);
	return deps;
}

static bool isSamePackage(const std::string& targetA, const std::string& targetB) {
	std::string a = fs::path(targetA).lexically_normal().generic_string();
	std::string b = fs::path(targetB).lexically_normal().generic_string();
	size_t atA = a.rfind('@');
	size_t atB = b.rfind('@');
	return atA != std::string::npos && atB != std::string::npos && a.substr(0, atA) == b.substr(0, atB);
}

// Create or update a namespace symlink
// Returns true on success, false on conflict (different package already owns namespace)
bool createNamespaceSymlink(const std::string& namespaceName, const std::string& targetPath) {
	// namespaceName comes from a downloaded package's manifest. Reject anything
	// that is not a plain single path component so a malicious manifest cannot
	// place the symlink outside the _namespaces directory (path traversal).
	if (namespaceName.empty() || namespaceName == "." || namespaceName == ".." ||
			namespaceName.find('/') != std::string::npos || namespaceName.find('\\') != std::string::npos ||
			namespaceName.find("..") != std::string::npos) {
		pmError("invalid namespace name: " + namespaceName);
		return false;
	}

	std::string namespacesDir = getNamespacesDir();
	fs::create_directories(namespacesDir);

	std::string symlinkPath = namespacesDir + "/" + namespaceName;

	// Check if symlink already exists
	if (fs::exists(symlinkPath) || fs::is_symlink(symlinkPath)) {
		// Check if it points to the same target
		try {
			std::string existingTarget = fs::read_symlink(symlinkPath).string();
			// Normalize for comparison (both should be relative to namespaces dir)
			if (existingTarget == targetPath || fs::weakly_canonical(namespacesDir + "/" + existingTarget) ==
														fs::weakly_canonical(namespacesDir + "/" + targetPath)) {
				return true; // Same target, no conflict
			}
			// A dangling link, or one to another version of the same package, is replaced
			if (fs::exists(symlinkPath) && !isSamePackage(existingTarget, targetPath)) {
				return false;
			}
			fs::remove(symlinkPath);
		} catch (const std::exception&) {
			// If we can't read symlink, remove and recreate
			fs::remove(symlinkPath);
		}
	}

	// Create relative symlink
	// Target should be relative to _namespaces/ directory
	try {
		fs::create_symlink(targetPath, symlinkPath);
		return true;
	} catch (const std::exception& e) {
		pmError(std::string("could not create the namespace symlink: ") + e.what());
		return false;
	}
}

std::vector<InstalledPackage> listInstalledPackages(const fs::path& root) {
	std::vector<InstalledPackage> packages;
	if (!fs::exists(root)) {
		return packages;
	}

	for (auto it = fs::recursive_directory_iterator(root); it != fs::recursive_directory_iterator(); ++it) {
		const auto& entry = *it;
		if (!entry.is_directory()) {
			continue;
		}

		// _namespaces holds a symlink to every module, so walking it would find
		// each one a second time under its bare name. A staged checkout is not
		// installed yet, or is on its way out.
		std::string dirname = entry.path().filename().string();
		if (it.depth() == 0 && (dirname == "_namespaces" || dirname == STAGING_DIR_NAME)) {
			it.disable_recursion_pending();
			continue;
		}

		// The path is host/user/repo@ref. A ref may contain slashes, so the '@'
		// is not always in the last component.
		std::string relativePath = entry.path().lexically_relative(root).generic_string();
		size_t atPos = relativePath.rfind('@');
		if (atPos == std::string::npos) {
			continue;
		}
		std::string path = entry.path().string();
		if (!hasQuadrateFiles(path) && !fs::exists(path + "/qd.json") && !fs::exists(path + "/.git")) {
			continue;
		}

		// A module is not a place to look for more modules. What it holds is its
		// own business -- a prebuild script that vendors an upstream tree leaves
		// one behind, and that must not be listed, updated or removed as if it
		// were installed.
		it.disable_recursion_pending();

		InstalledPackage package;
		package.path = path;
		package.hostPath = relativePath.substr(0, atPos);
		package.name = package.hostPath.substr(package.hostPath.find_last_of('/') + 1);
		package.version = relativePath.substr(atPos + 1);
		packages.push_back(package);
	}

	return packages;
}

// Find which packages provide a given namespace
std::vector<std::string> findPackagesWithNamespace(const std::string& namespaceName) {
	std::vector<std::string> packages;
	for (const auto& package : listInstalledPackages(getModulesDir())) {
		std::string manifestPath = package.path + "/qd.json";
		std::string ns = parseNamespace(manifestPath);

		// If namespace not specified, use module name
		if (ns.empty()) {
			ns = parseModuleName(manifestPath);
		}

		if (ns == namespaceName) {
			packages.push_back(package.hostPath + "@" + package.version);
		}
	}

	return packages;
}

// Read an optional string field of a qd.lock entry. False if it is there but is not a string
static bool readLockedString(json_t* pkg, const char* key, std::string& out) {
	json_t* value = json_object_get(pkg, key);
	if (!value) {
		return true;
	}
	if (!json_is_string(value)) {
		return false;
	}
	out = json_string_value(value);
	return true;
}

// Fill locked from the root of a parsed qd.lock. Returns what is wrong with it, or an empty string
static std::string parseLockfile(json_t* root, std::vector<LockedDependency>& locked) {
	json_t* version = json_object_get(root, "version");
	if (!version || !json_is_integer(version)) {
		return "it has no lockfile version";
	}
	if (json_integer_value(version) != LOCKFILE_VERSION) {
		return "it has lockfile version " + std::to_string(json_integer_value(version)) +
			   ", but this quadpm supports only version " + std::to_string(LOCKFILE_VERSION);
	}

	json_t* packages = json_object_get(root, "packages");
	if (!packages || !json_is_array(packages)) {
		return "it has no 'packages' array";
	}

	// An entry that is skipped is a pin that is dropped, so a malformed one is an error too
	size_t index;
	json_t* pkg;
	json_array_foreach(packages, index, pkg) {
		LockedDependency dep;
		if (!readLockedString(pkg, "name", dep.name) || dep.name.empty()) {
			return "entry " + std::to_string(index + 1) + " in 'packages' has no name";
		}
		if (!readLockedString(pkg, "url", dep.url) || !readLockedString(pkg, "ref", dep.ref) ||
				!readLockedString(pkg, "resolved", dep.resolvedRef) ||
				!readLockedString(pkg, "integrity", dep.integrity) ||
				!readLockedString(pkg, "resolvedPath", dep.resolvedPath)) {
			return "the entry for '" + dep.name + "' has a field that should be a string but is not";
		}
		dep.isPath = json_is_true(json_object_get(pkg, "isPath"));
		locked.push_back(dep);
	}
	return "";
}

// Read lockfile (qd.lock)
std::optional<std::vector<LockedDependency>> readLockfile(const std::string& lockfilePath) {
	std::vector<LockedDependency> locked;

	std::error_code ec;
	if (fs::status(lockfilePath, ec).type() == fs::file_type::not_found) {
		return locked;
	}

	std::string problem;
	json_error_t error;
	json_t* root = json_load_file(lockfilePath.c_str(), 0, &error);
	if (root) {
		problem = parseLockfile(root, locked);
		json_decref(root);
	} else {
		problem = error.text;
		if (error.line > 0) {
			problem = "line " + std::to_string(error.line) + ": " + problem;
		}
	}

	if (!problem.empty()) {
		pmError("cannot read qd.lock: " + problem);
		std::cerr << "Repair or restore it. Deleting it drops its pins, and every dependency is resolved afresh.\n";
		return std::nullopt;
	}
	return locked;
}

// Write lockfile (qd.lock)
bool writeLockfile(const std::string& lockfilePath, const std::vector<LockedDependency>& locked) {
	json_t* root = json_object();
	if (!root) {
		return false;
	}

	// Add version
	json_object_set_new(root, "version", json_integer(LOCKFILE_VERSION));

	// Add packages array
	json_t* packages = json_array();
	for (const auto& dep : locked) {
		json_t* pkg = json_object();

		json_object_set_new(pkg, "name", json_string(dep.name.c_str()));

		if (!dep.url.empty()) {
			json_object_set_new(pkg, "url", json_string(dep.url.c_str()));
		}

		if (!dep.ref.empty()) {
			json_object_set_new(pkg, "ref", json_string(dep.ref.c_str()));
		}

		if (!dep.resolvedRef.empty()) {
			json_object_set_new(pkg, "resolved", json_string(dep.resolvedRef.c_str()));
		}

		if (!dep.integrity.empty()) {
			json_object_set_new(pkg, "integrity", json_string(dep.integrity.c_str()));
		}

		json_object_set_new(pkg, "isPath", dep.isPath ? json_true() : json_false());

		if (!dep.resolvedPath.empty()) {
			json_object_set_new(pkg, "resolvedPath", json_string(dep.resolvedPath.c_str()));
		}

		json_array_append_new(packages, pkg);
	}

	json_object_set_new(root, "packages", packages);

	// Write to file with pretty formatting
	int result = json_dump_file(root, lockfilePath.c_str(), JSON_INDENT(2) | JSON_SORT_KEYS);
	json_decref(root);

	return result == 0;
}

// Get commit hash for an installed module
std::string getModuleCommitHash(const std::string& moduleDir) {
	std::string gitDir = moduleDir + "/.git";
	if (!fs::exists(gitDir)) {
		return "";
	}

	try {
		std::string hash = execCommand({"git", "-C", moduleDir, "rev-parse", "HEAD"});
		hash.erase(hash.find_last_not_of(" \t\r\n") + 1);
		return hash;
	} catch (...) {
		return "";
	}
}
