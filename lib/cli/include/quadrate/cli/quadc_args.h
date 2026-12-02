// SPDX-License-Identifier: GPL-3.0-or-later
// quadc's command-line conventions, shared with quad, which forwards to quadc
// and so has to split its arguments the way quadc will read them.

#ifndef QDCLI_QUADC_ARGS_H
#define QDCLI_QUADC_ARGS_H

#include <string>

namespace qdcli {

	// True for a quadc option that consumes the next argument as its value
	// (-o, -I, -l, -s, --target, --default-float, and their long forms).
	// quadc's parser checks for the missing value through this, so an option
	// added there without an entry here fails quadc's own tests.
	bool quadcOptionTakesValue(const std::string& arg);

	// Resolves a program input argument: a directory stands for the main.qd
	// inside it; anything else (including "-" and paths that do not exist) is
	// returned unchanged, to be reported later as the missing file it is.
	// Returns false when arg is a directory with no main.qd.
	bool resolveProgramInput(const std::string& arg, std::string& resolved);

} // namespace qdcli

#endif // QDCLI_QUADC_ARGS_H
