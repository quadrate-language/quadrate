# `use` sort

<!-- doccheck: page-context use sort -->

<!-- doccheck: page-context fn by_length(a:i64 b:i64 -- order:i64) { - } -->

<!-- doccheck: page-context fn ascending(a:i64 b:i64 -- order:i64) { - } -->

<!-- doccheck: page-setup [5 2 8 1] -> Arr -->

Sorting algorithms for arrays.
Every function takes a `[]T` and no count beside it, since the array carries its length. The
sorts, `reverse` and `unique` work in place; the rest only read.

`asc`, `desc`, `is_sorted`, `search`, `smallest` and `largest` use the natural order, which
`i64`, `f64`, `d128` and `str` have: numbers by value, strings by their bytes, as
`strings::compare` does. A NaN comes after every number, infinity included, and ties with any
other NaN: `asc` puts it last, `desc` first, and `search` and `unique` find it equal to itself,
unlike `==`.

Other elements, such as structs, have no natural order, and sorting them that way is an error.
The functions ending in `by` take a comparator and work for any type.

## Functions

### `fn` asc

Sort an array in ascending order.

**Signature:** `(arr:[]T -- )`

| Parameter | Type | Description |
|-----------|------|-------------|
| `arr` | `[]T` | Array of i64, f64, d128 or str |

**Example:**

```qd
Arr sort::asc
```

---

### `fn` by

Sort an array by a comparator. The comparator returns a negative value if `a` sorts before `b`, zero if they tie, and a positive value if `a` sorts after `b` -- the same convention as C's `qsort`. Sorting structs, or by a key, by several fields, or in descending order are all just comparators. Not stable.

**Signature:** `(arr:[]T cmp:fn(T T -- i64) -- )`

| Parameter | Type | Description |
|-----------|------|-------------|
| `arr` | `[]T` | Array of any element type |
| `cmp` | `fn(T T -- i64)` | Comparator (a b -- ordering) |

**Example:**

```qd
Arr &by_length sort::by
```

---

### `fn` desc

Sort an array in descending order.

**Signature:** `(arr:[]T -- )`

| Parameter | Type | Description |
|-----------|------|-------------|
| `arr` | `[]T` | Array of i64, f64, d128 or str |

**Example:**

```qd
Arr sort::desc
```

---

### `fn` is_sorted

Whether an array is sorted in ascending order.

**Signature:** `(arr:[]T -- sorted:i64)`

| Parameter | Type | Description |
|-----------|------|-------------|
| `arr` | `[]T` | Array of i64, f64, d128 or str |

| Output | Type | Description |
|--------|------|-------------|
| `sorted` | `i64` | 1 if sorted, 0 otherwise |

**Example:**

```qd
Arr sort::is_sorted  // Result
```

---

### `fn` is_sorted_by

Whether an array is sorted according to a comparator.

**Signature:** `(arr:[]T cmp:fn(T T -- i64) -- sorted:i64)`

| Parameter | Type | Description |
|-----------|------|-------------|
| `arr` | `[]T` | Array of any element type |
| `cmp` | `fn(T T -- i64)` | Comparator (a b -- ordering) |

| Output | Type | Description |
|--------|------|-------------|
| `sorted` | `i64` | 1 if sorted, 0 otherwise |

**Example:**

```qd
Arr &by_length sort::is_sorted_by print nl
```

---

### `fn` largest

Find the largest element of an array.

**Signature:** `(arr:[]T -- elem:T)`

| Parameter | Type | Description |
|-----------|------|-------------|
| `arr` | `[]T` | Array of i64, f64, d128 or str (must not be empty) |

| Output | Type | Description |
|--------|------|-------------|
| `elem` | `T` | Largest element |

**Example:**

```qd
Arr sort::largest  // Val
```

---

### `fn` lower_bound_by

Find the index of the first element not ordered before `needle` (binary search lower bound). The array must already be sorted by the same comparator. Returns the array's length when every element sorts before `needle`.

**Signature:** `(arr:[]T needle:T cmp:fn(T T -- i64) -- idx:i64)`

| Parameter | Type | Description |
|-----------|------|-------------|
| `arr` | `[]T` | Array of any element type, sorted by `cmp` |
| `needle` | `T` | Value to locate |
| `cmp` | `fn(T T -- i64)` | Comparator (a b -- ordering) |

| Output | Type | Description |
|--------|------|-------------|
| `idx` | `i64` | Index of the first element not ordered before `needle` |

**Example:**

```qd
Arr 42 &ascending sort::lower_bound_by print nl
```

---

### `fn` reverse

Reverse an array in place.

**Signature:** `(arr:[]T -- )`

| Parameter | Type | Description |
|-----------|------|-------------|
| `arr` | `[]T` | Array of any element type |

**Example:**

```qd
Arr sort::reverse
```

---

### `fn` search

Binary search for a value in an array sorted in ascending order.

**Signature:** `(arr:[]T needle:T -- idx:i64)`

| Parameter | Type | Description |
|-----------|------|-------------|
| `arr` | `[]T` | Sorted array of i64, f64, d128 or str |
| `needle` | `T` | Value to find |

| Output | Type | Description |
|--------|------|-------------|
| `idx` | `i64` | Index if found, -1 otherwise |

**Example:**

```qd
Arr 42 sort::search  // Idx
```

---

### `fn` smallest

Find the smallest element of an array.

**Signature:** `(arr:[]T -- elem:T)`

| Parameter | Type | Description |
|-----------|------|-------------|
| `arr` | `[]T` | Array of i64, f64, d128 or str (must not be empty) |

| Output | Type | Description |
|--------|------|-------------|
| `elem` | `T` | Smallest element |

**Example:**

```qd
Arr sort::smallest  // Val
```

---

### `fn` unique

Move the distinct elements of a sorted array to its front. Of adjacent equal elements the first is kept. The array keeps its length, and what it holds from `new_count` on is of no use. Structs are equal when they are the same struct, as for `==`.

**Signature:** `(arr:[]T -- new_count:i64)`

| Parameter | Type | Description |
|-----------|------|-------------|
| `arr` | `[]T` | Sorted array of any element type |

| Output | Type | Description |
|--------|------|-------------|
| `new_count` | `i64` | Number of unique elements |

**Example:**

```qd
Arr sort::unique  // NewCount
```
