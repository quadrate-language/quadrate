/**
 * @file source_text.h
 * @brief The one scanner for searching source text without its comments and strings.
 */

#pragma once

#include <string>

namespace Qd {

	/**
	 * @brief `text` with its comments blanked out, for a search that must only see code.
	 *
	 * Block comments nest, a comment marker inside a string is text, and a backslash in a
	 * string escapes the character after it. A comment or string that is never closed runs
	 * to the end of the text.
	 *
	 * @param text The source as written; it need not parse.
	 * @param blankStrings Also blank what is between the quotes of each string.
	 * @return The text at the same length: every other byte, and every newline, stays where it was.
	 */
	std::string blankComments(const std::string& text, bool blankStrings = false);

} // namespace Qd
