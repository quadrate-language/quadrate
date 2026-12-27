#ifndef QD_QC_AST_TYPES_H
#define QD_QC_AST_TYPES_H

#include <string>
#include <utility>
#include <vector>

namespace Qd {
	// What a value needs to become the type wanted of it: an implicit cast between numeric types,
	// or the run-time check of an `any`
	struct CastDirection {
		enum Kind {
			NONE,
			INT_TO_FLOAT, // casti -> castf
			FLOAT_TO_INT, // castf -> casti
			INT_TO_D128,  // casti -> castd, exact: every i64 fits in 34 digits
			// An `any` argument, checked when the call runs: it must hold the parameter's type, or
			// an i64 where the parameter takes f64 or d128, which widens
			ANY_TO_INT,
			ANY_TO_FLOAT,
			ANY_TO_D128,
			ANY_TO_STR,
			ANY_TO_PTR
		};

		Kind kind = NONE;
		// For ANY_TO_PTR, the pointer type wanted: `ptr`, `[]T`, `fn(...)` or a struct, without
		// its type arguments. Empty when it is not known.
		std::string pointee;

		CastDirection() = default;

		CastDirection(Kind k, std::string type = "") : kind(k), pointee(std::move(type)) {
		}

		operator Kind() const {
			return kind;
		}
	};

	// A node where a function returns: a declaration, whose body ends there, or a `return`.
	class ReturnSite {
	public:
		// The run-time checks of results of unknown type, by output; empty when none needs one
		const std::vector<CastDirection>& resultCasts() const {
			return mResultCasts;
		}

		void setResultCasts(const std::vector<CastDirection>& casts) {
			mResultCasts = casts;
		}

	private:
		std::vector<CastDirection> mResultCasts;
	};
}

#endif // QD_QC_AST_TYPES_H
