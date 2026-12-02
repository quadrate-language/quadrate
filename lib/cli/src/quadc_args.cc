#include "quadrate/cli/quadc_args.h"

#include <filesystem>
#include <system_error>

namespace fs = std::filesystem;

namespace qdcli {

	static const char* const quadcValueOptions[] = {
			"-o",
			"--output",
			"-I",
			"--include",
			"-l",
			"--module",
			"-s",
			"--stack-size",
			"--target",
			"--default-float",
	};

	bool quadcOptionTakesValue(const std::string& arg) {
		for (const char* option : quadcValueOptions) {
			if (arg == option) {
				return true;
			}
		}
		return false;
	}

	bool resolveProgramInput(const std::string& arg, std::string& resolved) {
		// error_code overloads throughout: the throwing is_directory() aborts
		// the process on a path longer than NAME_MAX, before any diagnostic.
		std::error_code ec;
		if (arg != "-" && fs::is_directory(arg, ec) && !ec) {
			fs::path mainQd = fs::path(arg) / "main.qd";
			if (fs::exists(mainQd, ec) && !ec) {
				resolved = mainQd.string();
				return true;
			}
			return false;
		}
		resolved = arg;
		return true;
	}

} // namespace qdcli
