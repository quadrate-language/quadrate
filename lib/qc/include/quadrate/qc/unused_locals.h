#ifndef QD_QC_UNUSED_LOCALS_H
#define QD_QC_UNUSED_LOCALS_H

#include "ast_node.h"

#include <functional>
#include <string>
#include <vector>

namespace Qd {
	struct UnusedBinding {
		const IAstNode* node; ///< The first `-> name`, or the parameter
		std::string name;
		bool isParameter; ///< An input of a `def`, rather than a `-> name`
	};

	// The locals and `def` inputs of every body under `root` that nothing reads, in source order.
	// This is the one rule quadc and quadlint both warn by.
	//
	// A name is judged once for its whole function, whichever blocks bind it: one read anywhere
	// in the function uses it, and with none only the first binding is reported. A rebind is not
	// a read.
	// An anonymous function has variables of its own: a name it does not bind is the enclosing
	// function's, captured. Names starting with `_` are deliberately unused, and `isGlobal` says
	// which names `->` stores to rather than binds.
	std::vector<UnusedBinding> findUnusedBindings(
			const IAstNode* root, const std::function<bool(const std::string&)>& isGlobal);
}

#endif
