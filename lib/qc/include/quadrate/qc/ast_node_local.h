#ifndef QD_QC_AST_NODE_LOCAL_H
#define QD_QC_AST_NODE_LOCAL_H

#include "ast_node_base.h"
#include "ast_types.h"
#include <memory>
#include <string>
#include <vector>

namespace Qd {

	/**
	 * @brief AST node representing local variable declaration(s) or discard
	 *
	 * Syntax: -> variableName
	 *         -> var1 var2 var3  (multiple assignment)
	 *         -> _               (discard/drop - pops and discards value)
	 *
	 * Single assignment pops the top value from the stack and stores it in a named local variable.
	 * Multiple assignment pops multiple values: -> a b c pops 3 values, assigns top to a, next to b, etc.
	 * References to the variable name later will push a copy of the value to the stack.
	 *
	 * Special case: When the variable name is "_", the value is discarded (equivalent to drop).
	 * This is useful for ignoring return values:
	 *   json::get_string -> _ -> value   // discard found flag, keep value
	 *   get_triple -> _ -> mid -> _      // keep only middle return value
	 *
	 * Splicing an `inline fn` (inline_words.h) closes each copy with a node of this type that
	 * binds nothing: there the word's own locals, which are the caller's by then, end.
	 */
	class AstNodeLocal : public AstNodeBase<IAstNode::Type::LOCAL> {
	public:
		explicit AstNodeLocal(const std::string& name) : mNames{name} {
		}

		explicit AstNodeLocal(const std::vector<std::string>& names) : mNames(names) {
		}

		// What a caller with a spliced word in it may still have a native version of
		enum class NativeCaller {
			Any,	 // Whatever it could be without the word
			Numbers, // One that takes no pointers: the word compares values of a type left open
			None	 // None: the word may put a value where one of another type is or was
		};

		// The end of a spliced word: `names` are released, as they are when a called word returns
		static AstNodeLocal* wordEnd(const std::vector<std::string>& names, NativeCaller nativeCaller) {
			auto* end = new AstNodeLocal(names);
			end->mWordEnd = true;
			end->mNativeCaller = nativeCaller;
			return end;
		}

		bool isWordEnd() const {
			return mWordEnd;
		}

		NativeCaller nativeCaller() const {
			return mNativeCaller;
		}

		// For backwards compatibility - returns first name
		const std::string& name() const {
			return mNames[0];
		}

		// Get all names for multiple assignment
		// Name resolution qualifies a store into a module's own global
		void rename(size_t index, const std::string& name) {
			mNames[index] = name;
		}

		const std::vector<std::string>& names() const {
			return mNames;
		}

		// A store the validator could not check, a value of unknown type into a local that other code
		// reads as one type: the ANY_TO_* the value must hold when the store runs, and the local's
		// name as written, which a spliced copy no longer has.
		struct StoreCheck {
			CastDirection type = CastDirection::NONE;
			std::string name;
		};

		void setStoreCheck(size_t index, CastDirection type) {
			mStoreChecks.resize(mNames.size());
			mStoreChecks[index] = {type, mNames[index]};
		}

		void setStoreChecks(const std::vector<StoreCheck>& checks) {
			mStoreChecks = checks;
		}

		// By name index, or empty when no store needs one
		const std::vector<StoreCheck>& storeChecks() const {
			return mStoreChecks;
		}

		// For a word spliced on trial (inline_words.h): the call its copy stands for, and how many
		// nodes right before this one are the copy. Not a child: the walks see the copy alone.
		void setReplacedCall(std::unique_ptr<IAstNode> call, size_t copySize) {
			mReplacedCall = std::move(call);
			mCopySize = copySize;
		}

		const IAstNode* replacedCall() const {
			return mReplacedCall.get();
		}

		std::unique_ptr<IAstNode> releaseReplacedCall() {
			return std::move(mReplacedCall);
		}

		size_t copySize() const {
			return mCopySize;
		}

		size_t childCount() const override {
			return 0;
		}

		IAstNode* child(size_t) const override {
			return nullptr;
		}

	private:
		std::vector<std::string> mNames;
		std::vector<StoreCheck> mStoreChecks;
		bool mWordEnd = false;
		NativeCaller mNativeCaller = NativeCaller::Any;
		std::unique_ptr<IAstNode> mReplacedCall;
		size_t mCopySize = 0;
	};

} // namespace Qd

#endif // QD_QC_AST_NODE_LOCAL_H
