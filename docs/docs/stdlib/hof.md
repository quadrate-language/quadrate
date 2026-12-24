# `use` hof

<!-- doccheck: page-context use hof -->

<!-- doccheck: page-setup [1 2 3] -> Arr -->

Higher-Order Function combinators.

The combinators every program uses -- `dip`, `keep`, `bi`, `tri`, `bi_star`, `tri_star`,
`both`, `when`, `unless`, `times`, `each`, `map`, `filter`, `fold`, `find`, `any` and `all` --
are builtins, and need no `use`. This module has the rest: `fold_right`.

## Functions

### `fn` fold_right

Fold an array right to left: `f` runs on each element and the accumulator, last element first, as `fold` runs on the accumulator and each element first to last.

**Signature:** `(arr:[]T acc:A f:fn(T A -- A) -- result:A)`

| Parameter | Type | Description |
|-----------|------|-------------|
| `arr` | `[]T` | Array |
| `acc` | `A` | Initial accumulator |
| `f` | `fn(T A -- A)` | Function value (elem acc -- acc) |

| Output | Type | Description |
|--------|------|-------------|
| `result` | `A` | Final accumulator |

**Example:**

```qd
Arr 0 fn { + } hof::fold_right  // sum of array
```
