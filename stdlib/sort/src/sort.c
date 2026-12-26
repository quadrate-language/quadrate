// Natural order over an array of any element type. A generic Quadrate body cannot ask for `<`:
// the operators order numbers only, and it runs on tagged values, slowly. The array knows what
// its elements are, so these look once and then work on the buffer itself.
//
// Sorting and reversing move references without touching their counts, since each ends up in the
// array exactly as often as before. Only dedup copies an element over another.

#include <quadrate/rt/array.h>
#include <quadrate/rt/d128.h>
#include <quadrate/rt/qd_string.h>
#include <quadrate/rt/qd_struct.h>
#include <quadrate/rt/runtime.h>
#include <quadrate/sort/sort.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static int order_i64(const void* a, const void* b) {
	const int64_t x = *(const int64_t*)a;
	const int64_t y = *(const int64_t*)b;
	return (x > y) - (x < y);
}

// qsort needs a total order, and `<` is none once a NaN is involved: all NaNs tie, after +inf
static int order_f64(const void* a, const void* b) {
	const double x = *(const double*)a;
	const double y = *(const double*)b;
	if (x < y) {
		return -1;
	}
	if (x > y) {
		return 1;
	}
	return (x != x) - (y != y);
}

static int order_d128(const void* a, const void* b) {
	const qd_d128_t x = *(const qd_d128_t*)a;
	const qd_d128_t y = *(const qd_d128_t*)b;
	const int order = qd_d128_compare(x, y);
	return order != 2 ? order : (int)qd_d128_is_nan(x) - (int)qd_d128_is_nan(y);
}

// As strings::compare, and where that finds a tie, past a NUL byte, so that only strings `==` calls
// equal tie. An element never set is null, which reads as "".
static int order_str(const void* a, const void* b) {
	const qd_string_t* x = *(qd_string_t* const*)a;
	const qd_string_t* y = *(qd_string_t* const*)b;
	const int order = strcmp(x != NULL ? x->data : "", y != NULL ? y->data : "");
	if (order != 0) {
		return order;
	}
	const size_t xlen = x != NULL ? x->length : 0;
	const size_t ylen = y != NULL ? y->length : 0;
	const size_t common = xlen < ylen ? xlen : ylen;
	const int rest = common > 0 ? memcmp(x->data, y->data, common) : 0;
	return rest != 0 ? rest : (xlen > ylen) - (xlen < ylen);
}

// Not an order: whether two references are the same one, which is what `==` asks of structs
static int differ_ptr(const void* a, const void* b) {
	return *(void* const*)a != *(void* const*)b;
}

#define DESCENDING(name)                                                                                               \
	static int name##_desc(const void* a, const void* b) {                                                             \
		return name(b, a);                                                                                             \
	}
DESCENDING(order_i64)
DESCENDING(order_f64)
DESCENDING(order_d128)
DESCENDING(order_str)

typedef int (*order_fn)(const void*, const void*);

// The natural order of the array's elements, or NULL if they have none
static order_fn natural_order(const qd_array_t* arr, bool descending) {
	switch (arr->elemType) {
	case QD_ARRAY_TYPE_INT:
		return descending ? order_i64_desc : order_i64;
	case QD_ARRAY_TYPE_FLOAT:
		return descending ? order_f64_desc : order_f64;
	case QD_ARRAY_TYPE_D128:
		return descending ? order_d128_desc : order_d128;
	case QD_ARRAY_TYPE_STR:
		return descending ? order_str_desc : order_str;
	default:
		return NULL;
	}
}

static size_t elem_size(const qd_array_t* arr) {
	return arr->elemType == QD_ARRAY_TYPE_D128 ? sizeof(qd_d128_t) : sizeof(void*);
}

static const char* elem_at(const qd_array_t* arr, size_t i) {
	return (const char*)arr->data.p + i * elem_size(arr);
}

static void check_array(qd_context* ctx, const char* op, const qd_array_t* arr) {
	if (!qd_array_is_valid(arr)) {
		qd_fatal_raise(ctx, op, "expected an array");
	}
}

static void release_value(qd_stack_element_t* value) {
	if (value->type == QD_STACK_TYPE_STR) {
		qd_string_release(value->value.s);
	} else if (value->type == QD_STACK_TYPE_PTR && value->ptr_kind == QD_PTR_STRUCT) {
		qd_struct_release(value->value.p);
	} else if (value->type == QD_STACK_TYPE_PTR && value->ptr_kind == QD_PTR_ARRAY) {
		qd_array_release(value->value.p);
	}
}

// The compiler refuses such an array where it knows the element type; this is for where it does
// not, such as in a caller's own generic function.
static void raise_no_order(qd_context* ctx, const char* op, const char* instead) {
	qd_fatal_raise(ctx, op, "the elements have no natural order; use %s with a comparator", instead);
}

// Pops the array for a word that needs no order of an empty one, whose type may be unknown yet
static qd_array_t* pop_ordered(
		qd_context* ctx, const char* op, const char* instead, qd_array_t* arr, bool descending, order_fn* order) {
	check_array(ctx, op, arr);
	*order = natural_order(arr, descending);
	if (*order == NULL && qd_array_length(arr) > 0) {
		qd_array_release(arr);
		raise_no_order(ctx, op, instead);
	}
	return arr;
}

int usr_sort_natural_sort(qd_context* ctx) {
	void* value;
	int64_t descending;
	qd_args(ctx, "sort::asc", "pi", &value, &descending);
	const char* op = descending ? "sort::desc" : "sort::asc";
	order_fn order;
	qd_array_t* arr = pop_ordered(ctx, op, "sort::by", value, descending != 0, &order);
	if (arr->length > 1) {
		qsort(arr->data.p, arr->length, elem_size(arr), order);
	}
	qd_array_release(arr);
	return 0;
}

int usr_sort_natural_sorted(qd_context* ctx) {
	void* value;
	qd_args(ctx, "sort::is_sorted", "p", &value);
	order_fn order;
	qd_array_t* arr = pop_ordered(ctx, "sort::is_sorted", "sort::is_sorted_by", value, false, &order);
	bool sorted = true;
	for (size_t i = 1; sorted && i < arr->length; i++) {
		sorted = order(elem_at(arr, i - 1), elem_at(arr, i)) <= 0;
	}
	qd_array_release(arr);
	return qd_push_i(ctx, sorted);
}

int usr_sort_natural_search(qd_context* ctx) {
	static const char op[] = "sort::search";
	void* value;
	qd_stack_element_t needle;
	qd_args(ctx, op, "pv", &value, &needle);
	check_array(ctx, op, value);
	qd_array_t* arr = value;
	order_fn order = natural_order(arr, false);

	bool matches = arr->length == 0;
	switch (arr->elemType) {
	case QD_ARRAY_TYPE_INT:
		matches = matches || needle.type == QD_STACK_TYPE_INT;
		break;
	case QD_ARRAY_TYPE_FLOAT:
		matches = matches || needle.type == QD_STACK_TYPE_FLOAT;
		break;
	case QD_ARRAY_TYPE_D128:
		matches = matches || needle.type == QD_STACK_TYPE_D128;
		break;
	case QD_ARRAY_TYPE_STR:
		matches = matches || needle.type == QD_STACK_TYPE_STR;
		break;
	default:
		break;
	}
	if (!matches) {
		qd_array_release(arr);
		release_value(&needle);
		if (order == NULL) {
			raise_no_order(ctx, op, "sort::lower_bound_by");
		}
		qd_fatal_raise(ctx, op, "the value is not of the array's element type");
	}

	int64_t found = -1;
	size_t lo = 0;
	size_t hi = arr->length;
	while (lo < hi) {
		const size_t mid = lo + (hi - lo) / 2;
		const int c = order(elem_at(arr, mid), &needle.value);
		if (c == 0) {
			found = (int64_t)mid;
			break;
		}
		if (c < 0) {
			lo = mid + 1;
		} else {
			hi = mid;
		}
	}
	qd_array_release(arr);
	release_value(&needle);
	return qd_push_i(ctx, found);
}

int usr_sort_natural_extreme(qd_context* ctx) {
	void* value;
	int64_t largest;
	qd_args(ctx, "sort::smallest", "pi", &value, &largest);
	order_fn order;
	qd_array_t* arr =
			pop_ordered(ctx, largest ? "sort::largest" : "sort::smallest", "sort::by", value, largest != 0, &order);
	size_t best = 0;
	for (size_t i = 1; i < arr->length; i++) {
		if (order(elem_at(arr, i), elem_at(arr, best)) < 0) {
			best = i;
		}
	}
	qd_array_release(arr);
	return qd_push_i(ctx, (int64_t)best);
}

// Element `from` over element `to`: the array holds the one reference more and the other less
static void copy_elem(qd_array_t* arr, size_t to, size_t from) {
	if (arr->elemType == QD_ARRAY_TYPE_STR || arr->elemType == QD_ARRAY_TYPE_PTR) {
		void* kept = arr->data.p[from];
		void* lost = arr->data.p[to];
		arr->data.p[to] = kept;
		if (arr->elemType == QD_ARRAY_TYPE_STR) {
			if (kept != NULL) {
				qd_string_retain(kept);
			}
			if (lost != NULL) {
				qd_string_release(lost);
			}
		} else if (arr->elemKind == QD_PTR_STRUCT) {
			qd_struct_retain(kept);
			qd_struct_release(lost);
		} else if (arr->elemKind == QD_PTR_ARRAY) {
			qd_array_retain(kept);
			qd_array_release(lost);
		}
	} else if (arr->elemType == QD_ARRAY_TYPE_D128) {
		arr->data.d[to] = arr->data.d[from];
	} else if (arr->elemType == QD_ARRAY_TYPE_FLOAT) {
		arr->data.f[to] = arr->data.f[from];
	} else {
		arr->data.i[to] = arr->data.i[from];
	}
}

int usr_sort_dedup(qd_context* ctx) {
	void* value;
	qd_args(ctx, "sort::unique", "p", &value);
	check_array(ctx, "sort::unique", value);
	qd_array_t* arr = value;
	order_fn order = natural_order(arr, false);
	if (order == NULL) {
		order = differ_ptr; // only equality is asked for, and structs have that
	}
	size_t kept = arr->length > 0 ? 1 : 0;
	for (size_t i = 1; i < arr->length; i++) {
		if (order(elem_at(arr, i), elem_at(arr, kept - 1)) != 0) {
			if (i != kept) {
				copy_elem(arr, kept, i);
			}
			kept++;
		}
	}
	qd_array_release(arr);
	return qd_push_i(ctx, (int64_t)kept);
}

int usr_sort_reverse_any(qd_context* ctx) {
	void* value;
	qd_args(ctx, "sort::reverse", "p", &value);
	check_array(ctx, "sort::reverse", value);
	qd_array_t* arr = value;
	const size_t n = arr->length;
	for (size_t i = 0; i < n / 2; i++) {
		const size_t j = n - 1 - i;
		if (arr->elemType == QD_ARRAY_TYPE_D128) {
			const qd_d128_t t = arr->data.d[i];
			arr->data.d[i] = arr->data.d[j];
			arr->data.d[j] = t;
		} else if (arr->elemType == QD_ARRAY_TYPE_INT) {
			const int64_t t = arr->data.i[i];
			arr->data.i[i] = arr->data.i[j];
			arr->data.i[j] = t;
		} else if (arr->elemType == QD_ARRAY_TYPE_FLOAT) {
			const double t = arr->data.f[i];
			arr->data.f[i] = arr->data.f[j];
			arr->data.f[j] = t;
		} else {
			void* t = arr->data.p[i];
			arr->data.p[i] = arr->data.p[j];
			arr->data.p[j] = t;
		}
	}
	qd_array_release(arr);
	return 0;
}
