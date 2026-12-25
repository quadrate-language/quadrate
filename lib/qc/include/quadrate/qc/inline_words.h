#ifndef QD_QC_INLINE_WORDS_H
#define QD_QC_INLINE_WORDS_H

#include "ast_node.h"

#include <string>
#include <vector>

namespace Qd {
	// Replaces each call to an `inline fn` declared in the same tree with a copy of its body,
	// as a Forth word is the words it is made of. Only a word whose body can stand in its
	// caller is spliced: a stack `fn`, neither fallible nor a method, with no `return` or `defer`
	// and no loop exit but from a loop of its own, built of statements and words alone (no array
	// literal, struct construction, interpolated string or function value). A word is not spliced into itself, and not
	// where the caller declares a local of a name the body uses for something else.
	//
	// The word's locals and iterators become the caller's, under names of the copy's own that no
	// source can spell, so a copy neither captures a local of the caller nor shares one with
	// another copy. The copy ends in a node (AstNodeLocal::wordEnd) that releases them, as the
	// return of a call would, rather than when the caller returns. A word in which one name is a
	// local here and a builtin or a declaration there is left a call.
	//
	// Generics are erased: one body runs for every type, reading the types off the stack, so a
	// generic word's copy needs nothing filled in for its call site there. Native code is what
	// has no types to read. The end node therefore also says whether the caller may still have a
	// native version, which it may when the word is shuffles, locals, arithmetic, comparisons and
	// `if`s, and no value of an open type meets one of another type in a local or after an `if`.
	//
	// Spliced, a factored word costs nothing, not even the call its native version would be.
	// Across files: a word of a file merged from the program's directory is spliced as one of
	// the program's own, sharing its names, and a module's word wherever it is called as
	// `module::name`: resolveNames has named everything in it qualified, so it means the same
	// in any caller.
	//
	// A small generic word is spliced without being declared `inline` as well, by the same rules,
	// but on trial. Its body runs on tagged values, so a call to one costs the caller its native
	// version, which a copy may not; where the caller has none anyway, a copy only makes it
	// larger. So such a copy keeps the call it stands for (AstNodeLocal::replacedCall), and the
	// code generator, which knows what became native, puts the call back in every other body with
	// restoreCalls.
	//
	// Runs after validation and lowerCombinators, before code generation.
	struct InlineModule {
		std::string name;
		IAstNode* root;
		bool merged;
	};

	void inlineWords(IAstNode* root, const std::vector<InlineModule>& modules = {});

	// Undoes the splices made on trial in `body`
	void restoreCalls(IAstNode* body);
}

#endif
