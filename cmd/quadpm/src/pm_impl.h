#ifndef QUADPM_IMPL_H
#define QUADPM_IMPL_H

#include "git_ref.h"
#include "semver.h"
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

// ANSI color codes for pretty output
bool pmColorEnabled();
void pmSetColorEnabled(bool enabled);
#define COLOR_RESET (pmColorEnabled() ? "\033[0m" : "")
#define COLOR_BOLD (pmColorEnabled() ? "\033[1m" : "")
#define COLOR_RED (pmColorEnabled() ? "\033[31m" : "")
#define COLOR_GREEN (pmColorEnabled() ? "\033[32m" : "")
#define COLOR_YELLOW (pmColorEnabled() ? "\033[33m" : "")
#define COLOR_CYAN (pmColorEnabled() ? "\033[36m" : "")

// Diagnostics. Every Quadrate tool writes "<tool>: <message>" in lower case on
// stderr, so quadpm does too rather than the capitalised "Error:"/"Warning:"
// prefixes it used to print. The prefix is coloured when colour is on; the text
// after it is not, so output stays greppable.
// pmError returns 1 so a caller can `return pmError(...)`.
int pmError(const std::string& message);
void pmWarn(const std::string& message);
// A usage error: adds the referral line the other tools print.
int pmUsageError(const std::string& message);

// Lockfile format version
extern const int LOCKFILE_VERSION;

// Native build configuration from qd.json
struct NativeConfig {
	std::vector<std::string> link;	 // Libraries to link with (-l flags)
	std::vector<std::string> cflags; // Extra flags for the module's own C, after quadpm's
};

// Scripts section from qd.json
struct ScriptsConfig {
	std::string prebuild; // Run in the module directory before its C is compiled
};

// Dependency from [dependencies] section
struct Dependency {
	std::string name;	 // Module name (key in TOML)
	std::string url;	 // Git URL or local path
	std::string version; // Version range (^1.0.0, ~2.0.0, >=1.0.0, etc.) or branch/tag
	std::string sha256;	 // Optional integrity hash
	bool isPath;		 // true if local path, false if git URL
	bool isSemVer;		 // true if version is a semver range
};

// Locked dependency - resolved and pinned version
struct LockedDependency {
	std::string name;		  // Module name
	std::string url;		  // Original Git URL
	std::string ref;		  // Git ref (branch/tag)
	std::string resolvedRef;  // Resolved commit hash
	std::string integrity;	  // SHA256 of commit
	bool isPath;			  // true if local path
	std::string resolvedPath; // Absolute path for local deps
};

// A package found in the modules directory, at <hostPath>@<version>
struct InstalledPackage {
	std::string path;	  // Full filesystem path
	std::string hostPath; // e.g., "github.com/klahr/collections"
	std::string name;	  // Last component of hostPath, e.g., "collections"
	std::string version;  // e.g., "v1.0.0"
};

// Result of installing a single dependency
struct InstallResult {
	std::string modulePath; // Path to installed module
	std::string actualRef;	// Actual ref installed (may differ from requested)
	std::string commitHash; // Git commit hash
	bool success;
};

// ============================================================================
// Utility functions (pm_utils.cc)
// ============================================================================

// Get home directory
std::string getHomeDir();

// Get modules directory path
std::string getModulesDir();

// Check if a directory contains any .qd files
bool hasQuadrateFiles(const std::string& dirPath);

// Execute a command safely using fork/exec (no shell interpretation)
// Returns exit status, captures stdout in 'output' if provided
int execCommandSafe(const std::vector<std::string>& args, std::string* output = nullptr, bool showOutput = false);

// Execute command and capture output (throws on failure)
std::string execCommand(const std::vector<std::string>& args);

// Execute command showing output in real-time
int execCommandLive(const std::vector<std::string>& args);

// Run a command line through /bin/sh in workingDir, output unfiltered
int execShellIn(const std::string& command, const std::string& workingDir);

// Check if a command exists in PATH
bool commandExists(const std::string& cmd);

// Get the path to a local module's directory
std::string resolveLocalPath(const std::string& path, const std::string& basePath);

// Get current platform name for platform-specific config
std::string getPlatformName();

// Get the installed directory name for a module@ref
std::string getInstalledDirName(const std::string& hostPath, const std::string& ref);

// Directory under the modules dir where checkouts are staged before being moved into place
#define STAGING_DIR_NAME ".quadpm-tmp"

// Check that modulesDir/installedDirName is a plain relative path that stays inside the modules dir
bool isSafeInstalledDirName(const std::string& installedDirName);

// Check that a module (dependency) name is a plain [A-Za-z0-9_.-]+ token not starting with '-' or '.',
// so it cannot steer the library paths built from it outside the module
bool isSafeModuleName(const std::string& moduleName);

// Check that a library name is a plain token that can follow -l
bool isSafeLinkName(const std::string& lib);

// Write content to a file that must not exist yet; never follows a symlink at path
bool writeNewFile(const std::string& path, const std::string& content);

// Create a fresh empty staging directory inside the modules dir; empty string on failure
std::string makeStagingDir();

// Get the namespaces directory path
std::string getNamespacesDir();

// Find the library directory for a dependency by name
std::string findDependencyLibDir(const std::string& depName, const std::string& currentModuleDir = "");

// Collect transitive native dependencies from a module's qd.json
void collectTransitiveDeps(const std::string& manifestPath, const std::string& moduleDir,
		std::vector<std::string>& staticLibs, std::vector<std::string>& linkFlags, std::set<std::string>& visited);

// ============================================================================
// Manifest parsing functions (pm_manifest.cc)
// ============================================================================

// Parse native section from qd.json
NativeConfig parseNativeConfig(const std::string& manifestPath);

// Parse scripts section from qd.json
ScriptsConfig parseScriptsConfig(const std::string& manifestPath);

// Parse module name from qd.json
std::string parseModuleName(const std::string& manifestPath);

// Parse namespace from qd.json
std::string parseNamespace(const std::string& manifestPath);

// Parse dependencies from qd.json
std::vector<Dependency> parseDependencies(const std::string& manifestPath);

// Create or update a namespace symlink
bool createNamespaceSymlink(const std::string& namespaceName, const std::string& targetPath);

// Ensure namespace symlink exists for an installed module
// Parses qd.json to determine namespace, creates symlink if needed
// Returns true on success
bool ensureNamespaceSymlink(
		const std::string& installedDir, const std::string& installedDirName, const std::string& fallbackModuleName);

// Find every installed package under root: the one rule for what counts as installed.
// Skips _namespaces and the staging directory, and does not look inside a package it has found
std::vector<InstalledPackage> listInstalledPackages(const std::filesystem::path& root);

// Find which packages provide a given namespace, as paths relative to the modules directory
std::vector<std::string> findPackagesWithNamespace(const std::string& namespaceName);

// Read lockfile (qd.lock). A missing file is an empty list. One that is there but cannot be used is
// reported, and gives nothing: its pins are unknown, so the caller must stop
std::optional<std::vector<LockedDependency>> readLockfile(const std::string& lockfilePath);

// Write lockfile (qd.lock)
bool writeLockfile(const std::string& lockfilePath, const std::vector<LockedDependency>& locked);

// Get commit hash for an installed module
std::string getModuleCommitHash(const std::string& moduleDir);

// ============================================================================
// Command implementations (pm_commands.cc)
// ============================================================================

// Options for gitClone
struct CloneOptions {
	std::string expectedCommit;					// Fail unless the checkout is at this commit
	std::string mismatchLabel;					// Headline printed when expectedCommit does not match
	std::string mismatchHint;					// Advice printed after the two commits, if any
	bool replaceExisting = false;				// Reinstall even if the module directory exists
	std::string* registeredNamespace = nullptr; // Set to the namespace if it was registered
};

// Clone a Git repository to the modules directory
std::string gitClone(const GitRef& gitRef, const CloneOptions& options = CloneOptions());

// A module directory whose C sources were never built is not installed
bool isInstallComplete(const std::string& moduleDir);

// Check if C source files use Quadrate name mangling convention
bool usesQuadrateNaming(const std::vector<std::string>& cFiles, const std::string& moduleName);

// Compile C sources in a module directory
bool compileCsources(const std::string& moduleDir, const std::string& moduleName, const NativeConfig& nativeConfig);

// Run a module's prebuild script, if it declares one, echoing the command first
// Returns false only if the script failed; --no-scripts skips it and succeeds,
// since the point of that flag is to install without executing
bool runPrebuild(const std::string& moduleDir, const std::string& moduleName);

// Cleared by --no-scripts
void setScriptsEnabled(bool enabled);
bool scriptsEnabled();

// List installed modules
void listModules();

// Update a single module (semver re-resolution or git pull); newRef receives the ref now installed
bool updateModule(const InstalledPackage& package, const Dependency* dep, std::string* newRef);

// Build a module in the current directory
int buildModule();

// List all tags from a remote git repository
std::vector<std::pair<std::string, std::string>> listRemoteTags(const std::string& gitUrl);

// Check if a dependency version is a semver range
bool isSemVerRange(const std::string& version);

// Resolve a semver range to a specific tag
std::string resolveSemVerRange(const std::string& gitUrl, const std::string& range);

// Install a single dependency
InstallResult installSingleDependency(const Dependency& dep, const std::string& basePath,
		const std::map<std::string, LockedDependency>& lockedByName, bool frozen);

// Install dependencies from qd.json
int installDependencies(bool frozen = false);

// Generate/update lockfile without installing
int generateLockfile();

// Update installed modules
int updateModules(const std::string& targetModuleName);

// Remove an installed module
int removeModule(const std::string& targetModuleName);

// Show outdated packages with available updates
int showOutdated();

// Version conflict information
struct VersionConflict {
	std::string packageName;
	std::vector<std::pair<std::string, std::string>> requirements; // (requirer, version_range)
};

// Check for version conflicts in dependencies
// Returns empty vector if no conflicts, otherwise list of conflicts
std::vector<VersionConflict> detectVersionConflicts(
		const std::vector<Dependency>& deps, const std::string& basePath, std::set<std::string>& visited);

#endif // QUADPM_IMPL_H
