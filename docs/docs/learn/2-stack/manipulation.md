# Stack manipulation

These operations rearrange values on the stack without changing them.

## dup - duplicate

Copy the top value:

```qd
fn main() {
	5 dup    // Stack: [5, 5]
	print nl // 5
	print nl // 5
}
```

Use `dup` when you need to use a value twice:

```qd
fn main() {
	5 dup * print nl  // 5 * 5 = 25
}
```

## drop - discard

Remove the top value:

```qd
fn main() {
	1 2 3    // Stack: [1, 2, 3]
	drop     // Stack: [1, 2]
	print nl // 2
	print nl // 1
}
```

Use `drop` to discard values you don't need.

## swap - exchange

Swap the top two values:

```qd
fn main() {
	1 2      // Stack: [1, 2]
	swap     // Stack: [2, 1]
	print nl // 1
	print nl // 2
}
```

Use `swap` when values are in the wrong order:

```qd
fn main() {
	3 10     // Want 10 - 3, but 3 is below 10
	swap     // Stack: [10, 3]
	- print nl // 7
}
```

## over - copy second

Copy the second value to the top:

```qd
fn main() {
	1 2      // Stack: [1, 2]
	over     // Stack: [1, 2, 1]
	print nl // 1
	print nl // 2
	print nl // 1
}
```

## rot - rotate three

Rotate the top three values (third moves to top):

```qd
fn main() {
	1 2 3    // Stack: [1, 2, 3]
	rot      // Stack: [2, 3, 1]
	print nl // 1
	print nl // 3
	print nl // 2
}
```

## rrot - rotate three back

The other way round: the top value moves below the next two. `rrot` undoes `rot`:

```qd
fn main() {
	1 2 3    // Stack: [1, 2, 3]
	rrot     // Stack: [3, 1, 2]
	print nl // 2
	print nl // 1
	print nl // 3
}
```

## nip - remove second

Remove the second value:

```qd
fn main() {
	1 2      // Stack: [1, 2]
	nip      // Stack: [2]
	print nl // 2
}
```

`nip` is equivalent to `swap drop`.

## tuck - copy below second

Copy the top value to below the second:

```qd
fn main() {
	1 2      // Stack: [1, 2]
	tuck     // Stack: [2, 1, 2]
	print nl // 2
	print nl // 1
	print nl // 2
}
```

`tuck` is equivalent to `swap over`.

## dup2 and drop2 - work on a pair

A `2` in a name means the word works on the top **two** values. `dup2` duplicates the pair and
`drop2` discards it:

```qd
fn main() {
	1 2      // Stack: [1, 2]
	dup2     // Stack: [1, 2, 1, 2]
	drop2    // Stack: [1, 2]
	print nl // 2
	print nl // 1
}
```

Use `dup2` when two values are both needed twice:

```qd
fn main() {
	7 3          // Stack: [7, 3]
	dup2 +       // Stack: [7, 3, 10]
	rrot -       // Stack: [10, 4]
	* print nl   // 40, which is (7 + 3) * (7 - 3)
}
```

## Reaching deeper

### pick - copy the third value

`pick` reaches one deeper than `over`:

```qd
fn main() {
	10 20 30   // Stack: [10, 20, 30]
	pick       // Stack: [10, 20, 30, 10]
	print nl   // 10
	drop2 drop
}
```

### rot4 and rrot4 - rotate four

`rot4` moves the fourth value to the top. `rrot4` moves the top value below the next three, and
undoes `rot4`:

```qd
fn main() {
	1 2 3 4    // Stack: [1, 2, 3, 4]
	rot4       // Stack: [2, 3, 4, 1]
	rrot4      // Stack: [1, 2, 3, 4]
	print nl   // 4
	drop2 drop
}
```

Four is as deep as the stack words reach. There is no word that takes the depth as a number,
because the compiler could not then say what the code around it leaves on the stack.

### When you need to go deeper

Needing `rot4` is already a hint that one function is juggling too much. Try these, in this order:

1. **Split the function.** A word that takes one or two values rarely has anything to dig for.
2. **Use a combinator.** `dip` and `dip2` run code *under* the top one or two values, so nothing
   has to be moved. They are the subject of the next page.
3. **Name the values** with [local variables](local-variables.md), when the first two do not help.

## Quick reference

| Op | Before | After | Description |
|----|--------|-------|-------------|
| `dup` | [a] | [a, a] | Duplicate top |
| `drop` | [a] | [] | Remove top |
| `swap` | [a, b] | [b, a] | Swap top two |
| `over` | [a, b] | [a, b, a] | Copy second |
| `rot` | [a, b, c] | [b, c, a] | Rotate three |
| `rrot` | [a, b, c] | [c, a, b] | Rotate three back |
| `pick` | [a, b, c] | [a, b, c, a] | Copy third |
| `rot4` | [a, b, c, d] | [b, c, d, a] | Rotate four |
| `rrot4` | [a, b, c, d] | [d, a, b, c] | Rotate four back |
| `tuck` | [a, b] | [b, a, b] | Copy top below second |
| `nip` | [a, b] | [b] | Remove second |
| `dup2` | [a, b] | [a, b, a, b] | Duplicate pair |
| `drop2` | [a, b] | [] | Remove pair |

## What's next?

Moving values around is only half of it. [Combinators](combinators.md) run code on values where they
are, and often save you the moving.
