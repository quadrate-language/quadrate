#ifndef QD_LLVMGEN_LIB_PATHS_H
#define QD_LLVMGEN_LIB_PATHS_H

#include <optional>
#include <set>
#include <string>
#include <vector>

namespace Qd {

	// std::string::starts_with/ends_with are C++20, but llvm-config's flags put -std=c++17 after
	// the project's -std=c++20 for everything that depends on LLVM.
	inline bool startsWith(const std::string& s, const std::string& prefix) {
		return s.compare(0, prefix.size(), prefix) == 0;
	}

	inline bool endsWith(const std::string& s, const std::string& suffix) {
		return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
	}

	// Finds the directory holding the Quadrate runtime and standard libraries. Tries, in order:
	// QUADRATE_LIBDIR, <buildRoot>/lib (when buildRoot is not empty), ./dist/lib, ../lib next to
	// the executable, ~/.local/lib, then the system locations. Every candidate except
	// QUADRATE_LIBDIR must contain the runtime.
	std::string findLibraryDir(const std::string& buildRoot = "");

	// Finds lib<name>.a (or lib<name>_static.a) under libDir in the installed (quadrate/),
	// build-tree (<name>/) and flat layouts. Returns an empty string when not found.
	std::string findStaticLib(const std::string& libDir, const std::string& name);

	// The name findStaticLib expects for a static library file name:
	// "libnet_static.a" -> "net", "libmath.a" -> "math", "foo.a" -> "foo".
	std::string staticLibBaseName(const std::string& fileName);

	// Resolves a static library file name ("libmath.a") against libDir: findStaticLib on its base
	// name, then <libDir>/quadrate/<fileName>, then <libDir>/<fileName>. Empty when not found.
	std::string resolveStaticLibrary(const std::string& fileName, const std::string& libDir);

	// Transitive link dependencies gathered from the <lib>.deps files next to static libraries.
	struct StaticLibDeps {
		std::set<std::string> processed; // static libraries whose .deps file has been read
		std::vector<std::string> deps;	 // linker arguments, in discovery order
	};

	// Reads the .deps file beside the static library libPath (if any) and, recursively, those of
	// the static libraries it names. Each line is one of: an absolute path to a .a file (resolved
	// against libDir when it does not exist), -l<name> (resolved to a Quadrate static library
	// under libDir when there is one, else kept as a system library flag), or raw linker words.
	// ${VAR} references are expanded from the environment. Libraries already in out.processed
	// are skipped.
	void collectDeps(const std::string& libPath, const std::string& libDir, StaticLibDeps& out);

	// The C runtime start files directories needed to drive ld.lld directly on x86-64 Linux.
	struct CrtDirs {
		std::string crtDir;	   // holds Scrt1.o, crti.o, crtn.o
		std::string gccCrtDir; // holds crtbeginS.o, crtendS.o
	};

	// Finds the system and GCC CRT directories; nullopt when either is missing.
	std::optional<CrtDirs> findCrtDirs();

} // namespace Qd

#endif
