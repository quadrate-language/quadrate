#include <algorithm>
#include <cstddef>
#include <quadrate/qc/source_text.h>

namespace Qd {

	std::string blankComments(const std::string& text, bool blankStrings) {
		std::string blanked = text;
		size_t depth = 0; // of nested block comments
		bool inString = false;
		bool inLineComment = false;
		for (size_t i = 0; i < text.size(); i++) {
			if (text[i] == '\n') {
				inLineComment = false;
			} else if (inLineComment) {
				blanked[i] = ' ';
			} else if (inString) {
				if (text[i] == '"') {
					inString = false;
					continue;
				}
				const size_t last = text[i] == '\\' ? std::min(i + 1, text.size() - 1) : i;
				for (; blankStrings && i <= last; i++) {
					blanked[i] = text[i] == '\n' ? '\n' : ' ';
				}
				i = last;
			} else if (text.compare(i, 2, "/*") == 0 || (depth > 0 && text.compare(i, 2, "*/") == 0)) {
				depth = text[i] == '/' ? depth + 1 : depth - 1;
				blanked[i] = blanked[i + 1] = ' ';
				i++;
			} else if (depth > 0) {
				blanked[i] = ' ';
			} else if (text.compare(i, 2, "//") == 0) {
				inLineComment = true;
				blanked[i] = ' ';
			} else if (text[i] == '"') {
				inString = true;
			}
		}
		return blanked;
	}

} // namespace Qd
