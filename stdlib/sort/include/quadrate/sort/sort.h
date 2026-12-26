/**
 * @file sort.h
 * @brief Natural-order helpers behind the sort:: module
 *
 * The generic functions of sort.qd call these. Each reads the element type from the array, so
 * one word serves every type. The natural order is by value for i64, f64 and d128, with every
 * NaN equal to the others and after every number, and by bytes for str. Anything else has no
 * natural order, and the words that need one raise.
 */

#ifndef QD_QDSORT_SORT_H
#define QD_QDSORT_SORT_H

#include <quadrate/rt/context.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Sort in place. @par Stack Effect: ( arr:[]T descending:i -- ) */
int usr_sort_natural_sort(qd_context* ctx);

/** @brief Whether the array ascends. @par Stack Effect: ( arr:[]T -- sorted:i ) */
int usr_sort_natural_sorted(qd_context* ctx);

/** @brief Binary search, -1 when absent. @par Stack Effect: ( arr:[]T needle:T -- idx:i ) */
int usr_sort_natural_search(qd_context* ctx);

/**
 * @brief Index of the first smallest or largest element, 0 for an empty array
 * @par Stack Effect: ( arr:[]T largest:i -- idx:i )
 */
int usr_sort_natural_extreme(qd_context* ctx);

/** @brief Move the first of each run of equals to the front. @par Stack Effect: ( arr:[]T -- count:i ) */
int usr_sort_dedup(qd_context* ctx);

/** @brief Reverse in place, any element type. @par Stack Effect: ( arr:[]T -- ) */
int usr_sort_reverse_any(qd_context* ctx);

/**
 * @brief Register the module's native words with an interpreter context
 * @return true on success, false on allocation failure
 */
bool qd_sort_register(qd_context* ctx);

#ifdef __cplusplus
}
#endif

#endif
