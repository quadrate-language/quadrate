// pm_utils.cc - Utility functions for quadpm

#include "pm_impl.h"
#include <array>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <quadrate/qc/module_resolver.h>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;

int pmError(const std::string& message) {
	std::cerr << COLOR_RED << "quadpm:" << COLOR_RESET << " " << message << "\n";
	return 1;
}

void pmWarn(const std::string& message) {
	std::cerr << COLOR_YELLOW << "quadpm:" << COLOR_RESET << " warning: " << message << "\n";
}

int pmUsageError(const std::string& message) {
	pmError(message);
	std::cerr << "Try 'quadpm --help' for more information.\n";
	return 1;
}

// Get home directory
std::string getHomeDir() {
	const char* home = getenv("HOME");
	if (!home) {
		pmError("HOME environment variable not set");
		exit(1);
	}
	return std::string(home);
}

// Where modules are installed: the directory every tool resolves `use` against
std::string getModulesDir() {
	const std::string dir = Qd::packagesDirectory();
	if (dir.empty()) {
		pmError("HOME environment variable not set");
		exit(1);
	}
	return dir;
}

// Check if a directory contains any .qd files
bool hasQuadrateFiles(const std::string& dirPath) {
	if (!fs::exists(dirPath) || !fs::is_directory(dirPath)) {
		return false;
	}

	for (const auto& entry : fs::directory_iterator(dirPath)) {
		if (entry.is_regular_file() && entry.path().extension() == ".qd") {
			return true;
		}
	}
	return false;
}

// Execute a command safely using fork/exec (no shell interpretation)
// Returns exit status, captures stdout in 'output' if provided
// May be called from several threads at once
int execCommandSafe(const std::vector<std::string>& args, std::string* output, bool showOutput) {
	if (args.empty()) {
		return -1;
	}

	// Convert args to char* array. Done before the fork: with other threads running,
	// the child should not allocate.
	std::vector<char*> argv;
	for (const auto& arg : args) {
		argv.push_back(const_cast<char*>(arg.c_str()));
	}
	argv.push_back(nullptr);

	// A child forked by another thread must not keep this pipe's write end open, or the
	// read below would wait for that child too. Close-on-exec takes care of that, and the
	// lock keeps another thread from forking before the flag is set.
	static std::mutex forkMutex;
	std::unique_lock<std::mutex> forkLock(forkMutex);

	// Create pipe for capturing output
	int pipefd[2] = {-1, -1};
	if (output || showOutput) {
		if (pipe(pipefd) == -1) {
			return -1;
		}
		fcntl(pipefd[0], F_SETFD, FD_CLOEXEC);
		fcntl(pipefd[1], F_SETFD, FD_CLOEXEC);
	}

	pid_t pid = fork();
	if (pid == -1) {
		if (pipefd[0] != -1) {
			close(pipefd[0]);
			close(pipefd[1]);
		}
		return -1;
	}

	if (pid == 0) {
		// Child process
		if (pipefd[1] != -1) {
			close(pipefd[0]);
			dup2(pipefd[1], STDOUT_FILENO);
			dup2(pipefd[1], STDERR_FILENO);
			close(pipefd[1]);
		}

		execvp(argv[0], argv.data());
		_exit(127); // exec failed
	}

	// Parent process
	forkLock.unlock();
	if (pipefd[1] != -1) {
		close(pipefd[1]);
	}

	// Read output
	if (pipefd[0] != -1) {
		std::array<char, 256> buffer;
		ssize_t n;
		while ((n = read(pipefd[0], buffer.data(), buffer.size())) > 0) {
			if (output) {
				output->append(buffer.data(), static_cast<size_t>(n));
			}
			if (showOutput) {
				std::cout.write(buffer.data(), n);
			}
		}
		close(pipefd[0]);
	}

	int status;
	waitpid(pid, &status, 0);

	if (WIFEXITED(status)) {
		return WEXITSTATUS(status);
	}
	return -1;
}

// Execute command and capture output (throws on failure)
std::string execCommand(const std::vector<std::string>& args) {
	std::string output;
	int status = execCommandSafe(args, &output, false);
	if (status != 0) {
		throw std::runtime_error("Command failed with status: " + std::to_string(status));
	}
	return output;
}

// Execute command showing output in real-time
int execCommandLive(const std::vector<std::string>& args) {
	return execCommandSafe(args, nullptr, true);
}

// Run a command line through /bin/sh, in workingDir
int execShellIn(const std::string& command, const std::string& workingDir) {
	pid_t pid = fork();
	if (pid == -1) {
		return -1;
	}

	if (pid == 0) {
		if (chdir(workingDir.c_str()) != 0) {
			_exit(127);
		}
		execl("/bin/sh", "sh", "-c", command.c_str(), static_cast<char*>(nullptr));
		_exit(127);
	}

	int status = 0;
	if (waitpid(pid, &status, 0) == -1) {
		return -1;
	}

	if (WIFEXITED(status)) {
		return WEXITSTATUS(status);
	}
	return -1;
}

// Check if a command exists in PATH
bool commandExists(const std::string& cmd) {
	std::string output;
	int status = execCommandSafe({"which", cmd}, &output, false);
	return status == 0;
}

// Get the path to a local module's directory
std::string resolveLocalPath(const std::string& path, const std::string& basePath) {
	fs::path resolvedPath(Qd::expandTilde(path));
	if (resolvedPath.is_relative()) {
		resolvedPath = fs::path(basePath) / resolvedPath;
	}

	std::error_code ec;
	fs::path normalized = fs::weakly_canonical(resolvedPath, ec);
	return ec ? resolvedPath.string() : normalized.string();
}

// Get current platform name for platform-specific config
std::string getPlatformName() {
#if defined(__HAIKU__)
	return "haiku";
#elif defined(__linux__)
	return "linux";
#elif defined(__APPLE__)
	return "darwin";
#elif defined(_WIN32)
	return "windows";
#elif defined(__FreeBSD__)
	return "freebsd";
#elif defined(__OpenBSD__)
	return "openbsd";
#elif defined(__NetBSD__)
	return "netbsd";
#else
	return "unknown";
#endif
}

// Get the installed directory name for a module@ref
// For Go-style paths, this returns host/user/repo@ref format
std::string getInstalledDirName(const std::string& hostPath, const std::string& ref) {
	// Use "HEAD" for empty ref (repo's default branch)
	std::string actualRef = ref.empty() ? "HEAD" : ref;

	// Extract the repo name (last component)
	size_t lastSlash = hostPath.find_last_of('/');
	if (lastSlash != std::string::npos) {
		// Return host/user/repo@ref format
		std::string prefix = hostPath.substr(0, lastSlash + 1);
		std::string repoName = hostPath.substr(lastSlash + 1);
		return prefix + repoName + "@" + actualRef;
	}
	return hostPath + "@" + actualRef;
}

bool isSafeModuleName(const std::string& moduleName) {
	if (moduleName.empty() || moduleName[0] == '-' || moduleName[0] == '.') {
		return false;
	}
	for (char c : moduleName) {
		if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_' && c != '-' && c != '.') {
			return false;
		}
	}
	return true;
}

bool isSafeLinkName(const std::string& lib) {
	if (lib.empty() || lib[0] == '-') {
		return false;
	}
	for (char c : lib) {
		if (!std::isalnum(static_cast<unsigned char>(c)) && std::string("-_.+:").find(c) == std::string::npos) {
			return false;
		}
	}
	return true;
}

bool writeNewFile(const std::string& path, const std::string& content) {
	int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0666);
	if (fd == -1) {
		return false;
	}
	size_t written = 0;
	while (written < content.size()) {
		ssize_t n = write(fd, content.data() + written, content.size() - written);
		if (n == -1 && errno == EINTR) {
			continue;
		}
		if (n <= 0) {
			close(fd);
			return false;
		}
		written += static_cast<size_t>(n);
	}
	return close(fd) == 0;
}

bool isSafeInstalledDirName(const std::string& installedDirName) {
	if (installedDirName.empty() || installedDirName[0] == '/') {
		return false;
	}

	size_t start = 0;
	bool first = true;
	while (true) {
		size_t slash = installedDirName.find('/', start);
		std::string component =
				installedDirName.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
		if (component.empty() || component == "." || component == "..") {
			return false;
		}
		if (first && (component == "_namespaces" || component == STAGING_DIR_NAME)) {
			return false;
		}
		for (char c : component) {
			if (c == '\\' || static_cast<unsigned char>(c) < 0x20) {
				return false;
			}
		}
		if (slash == std::string::npos) {
			break;
		}
		start = slash + 1;
		first = false;
	}

	std::error_code ec;
	fs::path base = fs::weakly_canonical(getModulesDir(), ec);
	if (ec) {
		return false;
	}
	fs::path target = fs::weakly_canonical(base / installedDirName, ec);
	if (ec) {
		return false;
	}
	fs::path rel = target.lexically_relative(base);
	return !rel.empty() && *rel.begin() != ".." && rel != ".";
}

std::string makeStagingDir() {
	std::string stagingRoot = getModulesDir() + "/" + STAGING_DIR_NAME;
	std::error_code ec;
	fs::create_directories(stagingRoot, ec);
	if (ec) {
		return "";
	}
	std::string pattern = stagingRoot + "/XXXXXX";
	std::vector<char> buffer(pattern.begin(), pattern.end());
	buffer.push_back('\0');
	if (!mkdtemp(buffer.data())) {
		return "";
	}
	return std::string(buffer.data());
}

// Get the namespaces directory path
std::string getNamespacesDir() {
	return getModulesDir() + "/_namespaces";
}

// Find the library directory for a dependency by name
// Searches: 1) qd_modules/_namespaces/<name>, 2) sibling directories ../<name>
// currentModuleDir is used to find sibling directories
// Returns empty string if not found
std::string findDependencyLibDir(const std::string& depName, const std::string& currentModuleDir) {
	// First check qd_modules/_namespaces
	std::string namespacesDir = getNamespacesDir();
	std::string symlinkPath = namespacesDir + "/" + depName;

	std::string moduleDir;

	if (fs::exists(symlinkPath)) {
		// Resolve symlink to get actual module directory
		try {
			if (fs::is_symlink(symlinkPath)) {
				fs::path resolved = fs::read_symlink(symlinkPath);
				if (resolved.is_relative()) {
					moduleDir = fs::canonical(namespacesDir / resolved).string();
				} else {
					moduleDir = resolved.string();
				}
			} else {
				moduleDir = symlinkPath;
			}
		} catch (const std::exception&) {
			// Fall through to sibling check
		}
	}

	// If not found in namespaces, check sibling directories
	if (moduleDir.empty() && !currentModuleDir.empty()) {
		fs::path parentDir = fs::path(currentModuleDir).parent_path();
		std::string siblingPath = (parentDir / depName).string();
		if (fs::exists(siblingPath) && fs::is_directory(siblingPath)) {
			moduleDir = siblingPath;
		}
	}

	if (moduleDir.empty()) {
		return "";
	}

	std::string libDir = moduleDir + "/lib";
	if (fs::exists(libDir) && fs::is_directory(libDir)) {
		return libDir;
	}
	return "";
}

static bool isInsideDir(const fs::path& path, const fs::path& dir) {
	std::error_code ec;
	fs::path base = fs::weakly_canonical(dir, ec);
	if (ec) {
		return false;
	}
	fs::path target = fs::weakly_canonical(path, ec);
	if (ec) {
		return false;
	}
	fs::path rel = target.lexically_relative(base);
	return !rel.empty() && *rel.begin() != "..";
}

// Check a static library path taken from a dependency: a .a file in the modules directory, or
// beside the dependency, where findDependencyLibDir looks for siblings. A control character
// would let a file name add lines of its own to the .deps file.
static bool isSafeStaticLib(const std::string& path, const fs::path& depModuleDir) {
	for (char c : path) {
		if (static_cast<unsigned char>(c) < 0x20) {
			return false;
		}
	}
	fs::path lib(path);
	return lib.is_absolute() && lib.extension() == ".a" &&
		   (isInsideDir(lib, getModulesDir()) || isInsideDir(lib, depModuleDir.parent_path()));
}

// Collect transitive native dependencies from a module's qd.json
// moduleDir is the directory containing qd.json (used for sibling lookup)
void collectTransitiveDeps(const std::string& manifestPath, const std::string& moduleDir,
		std::vector<std::string>& staticLibs, std::vector<std::string>& linkFlags, std::set<std::string>& visited) {
	std::vector<Dependency> deps = parseDependencies(manifestPath);

	for (const auto& dep : deps) {
		if (visited.count(dep.name)) {
			continue; // Avoid cycles
		}
		visited.insert(dep.name);

		std::string libDir = findDependencyLibDir(dep.name, moduleDir);
		if (libDir.empty()) {
			continue; // Dependency not installed or has no lib
		}

		// The actual module dir is one level up from libDir
		fs::path depModuleDir = fs::path(libDir).parent_path();

		// Find the static library
		std::string staticLib;
		std::string depsFile;
		for (const auto& entry : fs::directory_iterator(libDir)) {
			std::string filename = entry.path().filename().string();
			if (filename.find("_static.a") != std::string::npos) {
				staticLib = entry.path().string();
			} else if (filename.find("_static.deps") != std::string::npos) {
				depsFile = entry.path().string();
			}
		}

		// Add static library path
		if (!staticLib.empty()) {
			if (isSafeStaticLib(staticLib, depModuleDir)) {
				staticLibs.push_back(staticLib);
			} else {
				pmWarn("ignoring the static library of '" + dep.name + "': not a .a file inside the modules directory");
			}
		}

		// Read and add deps file contents
		if (!depsFile.empty()) {
			std::ifstream ifs(depsFile);
			std::string line;
			while (std::getline(ifs, line)) {
				if (line.empty()) {
					continue;
				}
				// The file comes from the dependency, so take only what quadpm itself writes there
				if (line.compare(0, 2, "-l") == 0 && isSafeLinkName(line.substr(2))) {
					linkFlags.push_back(line);
				} else if (isSafeStaticLib(line, depModuleDir)) {
					staticLibs.push_back(line);
				} else {
					pmWarn("ignoring an unexpected line in the .deps file of '" + dep.name + "'");
				}
			}
		}

		// Recursively process this dependency's dependencies
		std::string depManifestPath = (depModuleDir / "qd.json").string();
		if (fs::exists(depManifestPath)) {
			collectTransitiveDeps(depManifestPath, depModuleDir.string(), staticLibs, linkFlags, visited);
		}
	}
}
