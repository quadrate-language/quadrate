#include <quadrate/llvmgen/lib_paths.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <system_error>

extern "C" {
#include "src/platform/exe_path_platform.h"
}

namespace fs = std::filesystem;

namespace Qd {

	std::string findStaticLib(const std::string& libDir, const std::string& name) {
		const fs::path dir(libDir);
		const std::string file = "lib" + name + ".a";
		const std::string staticFile = "lib" + name + "_static.a";
		const fs::path candidates[] = {
				dir / "quadrate" / file,					// installed / dist layout
				dir / name / staticFile,					// build tree
				dir / name / file,							// build tree
				dir.parent_path() / "stdlib" / name / file, // build tree stdlib
				dir / file,									// legacy flat layout
				dir / staticFile,							// legacy flat layout
		};
		std::error_code ec;
		for (const auto& candidate : candidates) {
			if (fs::exists(candidate, ec)) {
				return candidate.string();
			}
		}
		return "";
	}

	std::string staticLibBaseName(const std::string& fileName) {
		std::string name = fileName;
		if (startsWith(name, "lib")) {
			name.erase(0, 3);
		}
		if (endsWith(name, ".a")) {
			name.resize(name.size() - 2);
		}
		if (endsWith(name, "_static")) {
			name.resize(name.size() - 7);
		}
		return name;
	}

	std::string resolveStaticLibrary(const std::string& fileName, const std::string& libDir) {
		std::string found = findStaticLib(libDir, staticLibBaseName(fileName));
		if (!found.empty()) {
			return found;
		}
		std::error_code ec;
		for (const fs::path& candidate : {fs::path(libDir) / "quadrate" / fileName, fs::path(libDir) / fileName}) {
			if (fs::exists(candidate, ec)) {
				return candidate.string();
			}
		}
		return "";
	}

	static void appendWords(std::vector<std::string>& out, const std::string& text) {
		std::istringstream words(text);
		std::string word;
		while (words >> word) {
			out.push_back(word);
		}
	}

	static std::string trim(const std::string& s) {
		const char* ws = " \t\r\n";
		size_t begin = s.find_first_not_of(ws);
		if (begin == std::string::npos) {
			return "";
		}
		return s.substr(begin, s.find_last_not_of(ws) + 1 - begin);
	}

	static std::string expandEnvVars(std::string line) {
		size_t pos = 0;
		while ((pos = line.find("${", pos)) != std::string::npos) {
			size_t endPos = line.find('}', pos);
			if (endPos == std::string::npos) {
				break;
			}
			const char* value = std::getenv(line.substr(pos + 2, endPos - pos - 2).c_str());
			std::string replacement = value ? value : "";
			line.replace(pos, endPos - pos + 1, replacement);
			pos += replacement.size();
		}
		return line;
	}

	void collectDeps(const std::string& libPath, const std::string& libDir, StaticLibDeps& out) {
		if (!out.processed.insert(libPath).second || !endsWith(libPath, ".a")) {
			return;
		}

		std::ifstream depsFile(libPath.substr(0, libPath.size() - 2) + ".deps");
		std::string line;
		while (std::getline(depsFile, line)) {
			line = trim(line);
			if (line.empty()) {
				continue;
			}
			line = expandEnvVars(line);

			if (startsWith(line, "/") && endsWith(line, ".a")) {
				// Absolute path to a static library (transitive native dependency). When it does
				// not exist (e.g. the .deps file was written on another machine), look for a library
				// of the same name under libDir.
				std::string dep = line;
				std::error_code ec;
				if (!fs::exists(dep, ec)) {
					std::string resolved = resolveStaticLibrary(fs::path(dep).filename().string(), libDir);
					if (!resolved.empty()) {
						dep = resolved;
					}
				}
				out.deps.push_back(dep);
				collectDeps(dep, libDir, out);
			} else if (startsWith(line, "-l") && line.size() > 2) {
				// A Quadrate library links by full path; anything else is a system library.
				std::string dep = findStaticLib(libDir, line.substr(2));
				if (!dep.empty()) {
					out.deps.push_back(dep);
					collectDeps(dep, libDir, out);
				} else {
					appendWords(out.deps, line);
				}
			} else {
				appendWords(out.deps, line);
			}
		}
	}

	std::optional<CrtDirs> findCrtDirs() {
		std::error_code ec;
		CrtDirs dirs;
		for (const char* dir : {"/usr/lib", "/usr/lib64", "/usr/lib/x86_64-linux-gnu"}) {
			if (fs::exists(fs::path(dir) / "crt1.o", ec)) {
				dirs.crtDir = dir;
				break;
			}
		}

		for (const char* gccRoot : {"/usr/lib64/gcc/x86_64-pc-linux-gnu", "/usr/lib/gcc/x86_64-pc-linux-gnu",
					 "/usr/lib/gcc/x86_64-linux-gnu"}) {
			if (!fs::exists(gccRoot, ec)) {
				continue;
			}
			for (const auto& entry : fs::directory_iterator(gccRoot, ec)) {
				if (entry.is_directory(ec) && fs::exists(entry.path() / "crtbeginS.o", ec)) {
					dirs.gccCrtDir = entry.path().string();
					break;
				}
			}
			if (!dirs.gccCrtDir.empty()) {
				break;
			}
		}

		if (dirs.crtDir.empty() || dirs.gccCrtDir.empty()) {
			return std::nullopt;
		}
		return dirs;
	}

	static bool hasRuntime(const fs::path& dir) {
		std::error_code ec;
		return !findStaticLib(dir.string(), "rt").empty() || fs::exists(dir / "libqdrt.so", ec);
	}

	std::string findLibraryDir(const std::string& buildRoot) {
		std::error_code ec;

		if (const char* env = std::getenv("QUADRATE_LIBDIR")) {
			fs::path path = fs::absolute(env, ec);
			if (!ec && fs::exists(path, ec)) {
				return path.string();
			}
		}

		if (!buildRoot.empty() && hasRuntime(fs::path(buildRoot) / "lib")) {
			return (fs::path(buildRoot) / "lib").string();
		}

		fs::path distLib = fs::absolute("dist/lib", ec);
		if (!ec && hasRuntime(distLib)) {
			return distLib.string();
		}

		char exePathBuf[4096];
		int len = exe_path_platform_get(exePathBuf, sizeof(exePathBuf));
		if (len > 0 && static_cast<size_t>(len) < sizeof(exePathBuf)) {
			fs::path exePath = fs::canonical(exePathBuf, ec);
			if (!ec) {
				fs::path installedLib = exePath.parent_path() / ".." / "lib";
				if (hasRuntime(installedLib)) {
					return installedLib.string();
				}
			}
		}

		if (const char* home = std::getenv("HOME")) {
			fs::path localLib = fs::path(home) / ".local" / "lib";
			if (hasRuntime(localLib)) {
				return localLib.string();
			}
		}

#ifdef __HAIKU__
		return "/boot/system/lib";
#else
		if (!hasRuntime("/usr/lib") && hasRuntime("/usr/local/lib")) {
			return "/usr/local/lib";
		}
		return "/usr/lib";
#endif
	}

} // namespace Qd
