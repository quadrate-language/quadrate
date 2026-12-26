// Copies of the nodes a function body is made of, with what the validator left on them.

#ifndef QD_QC_AST_COPY_H
#define QD_QC_AST_COPY_H

#include <string>

#include <quadrate/qc/ast_node.h>

namespace Qd {

	class AstNodeAnonymousFunction;
	class AstNodeIdentifier;
	class AstNodeInstruction;

	class AstCopier {
	public:
		virtual ~AstCopier() = default;

		// The caller owns the copy, whose parent is not set. It has the children the original has,
		// in the same order.
		IAstNode* copy(const IAstNode* node);

		// The copy has no secondRun() of its own
		AstNodeAnonymousFunction* copyFunction(const AstNodeAnonymousFunction* function);

	protected:
		// What a local or a `for` iterator is called in the copy
		virtual std::string rename(const std::string& name) const;
		virtual IAstNode* makeIdentifier(const AstNodeIdentifier* node);
		virtual IAstNode* makeInstruction(const AstNodeInstruction* node);

	private:
		IAstNode* make(const IAstNode* node);
		IAstNode* copyInto(IAstNode* parent, const IAstNode* node);
	};

} // namespace Qd

#endif // QD_QC_AST_COPY_H
