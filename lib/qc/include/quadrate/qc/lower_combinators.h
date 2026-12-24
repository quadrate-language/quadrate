#ifndef QD_QC_LOWER_COMBINATORS_H
#define QD_QC_LOWER_COMBINATORS_H

#include "ast_node.h"

#include <string>
#include <unordered_set>

namespace Qd {
	// Rewrites every combinator in the tree -- dip, keep, bi, tri, both, times, each, map,
	// filter, fold -- into what a backend already runs: locals, `for`, `call`. A function value
	// written in place before one is inlined when its body can stand in the enclosing function
	// unchanged; otherwise it is bound and called. Runs after validation, which is where a
	// combinator's types are checked, and before code generation or interpretation. Running it
	// twice changes nothing.
	//
	// Also settles which instructions are a local that shares a builtin's name: one written where
	// no such local is in scope is marked neverLocal. `bound` names the locals already in scope
	// around the whole tree, as an interpreter's earlier lines leave them.
	void lowerCombinators(IAstNode* root, const std::unordered_set<std::string>& bound = {});
}

#endif
