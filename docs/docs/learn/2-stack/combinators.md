# Combinators

The stack words move values. A **combinator** runs a piece of code on them: under the top value,
on a copy of it, twice, once for each element of an array. Most of what the stack words make
awkward, a combinator makes short.

This page introduces the five you will use all the time: `dip`, `keep`, `bi`, `times` and `each`.

## Code as a value: `fn { }`

A combinator has to be told what to run. Code between `fn {` and `}` is a value, like a number or
a string: writing it pushes it onto the stack and runs nothing. This is called a **quotation**.
`fn { 2 * }` is a quotation that doubles the top value, and `fn { + }` one that adds the top two.

The code inside works on the stack, like the code outside it. The simplest thing to do with a
quotation is to run it, with `call`:

```qd
fn main() {
	5 fn { 2 * } call print nl  // 10
	3 4 fn { + } call print nl  // 7
}
```

You will rarely write `call` yourself. The combinators run the quotation for you, and they always
come last: first the values, then the quotation, then the combinator.

## dip - work under the top value

`dip` sets the top value aside, runs the quotation on what is left, and puts the value back:

```qd
fn main() {
	10 20            // Stack: [10, 20]
	fn { 1 + } dip   // Stack: [11, 20]
	print nl  // 20
	print nl  // 11
}
```

The quotation can take and leave any number of values. Here it adds the two under the top:

```qd
fn main() {
	1 2 30           // Stack: [1, 2, 30]
	fn { + } dip     // Stack: [3, 30]
	* print nl       // 90
}
```

Use `dip` when the value you want to work on is not on top. Without it, `10 20 swap 1 + swap`
does the same as the first example, but the two `swap`s say nothing about what you meant.

## keep - work on a value and still have it

`keep` runs the quotation on the top value and then puts that value back on top:

```qd
fn main() {
	5                  // Stack: [5]
	fn { dup * } keep  // Stack: [25, 5]
	print nl  // 5
	print nl  // 25
}
```

Use `keep` when a calculation would consume a value you need again afterwards.

## bi - two results from one value

`bi` takes two quotations and runs both on the same value, the first one first:

```qd
fn main() {
	5                         // Stack: [5]
	fn { 2 * } fn { 3 + } bi  // Stack: [10, 8]
	print nl  // 8
	print nl  // 10
}
```

What the quotations leave is ready for the next word. This asks two questions about one number
and combines the answers. (`>` and `<` compare two values and leave `1` for true or `0` for false;
`and` leaves `1` when both its inputs are true.)

```qd
fn main() {
	6 fn { 0 > } fn { 10 < } bi and print nl   // 1 (above 0 and below 10)
	42 fn { 0 > } fn { 10 < } bi and print nl  // 0
}
```

## times - repeat

`times` takes a count and a quotation, and runs the quotation that many times:

```qd
fn main() {
	3 fn { "hi " print } times nl  // "hi hi hi"
}
```

Each run starts on what the last one left, so a value under the count is carried along:

```qd
fn main() {
	1 5 fn { 2 * } times print nl  // 32 (1 doubled five times)
}
```

## each - once for every element

Values between `[` and `]` make an **array**, a single value that holds many of the same type.
[Arrays](../5-data-structures/arrays.md) have their own page; for now it is enough to write one
down. `each` runs a quotation once for each element, with the element on top of the stack:

```qd
fn main() {
	[1 2 3] fn { print " " print } each nl  // 1 2 3
}
```

What is under the array is carried from one element to the next, as with `times`. Put a `0` there
and add each element to it, and you have a sum:

```qd
fn main() {
	0 [1 2 3 4]
	fn { + } each  // 0 1 +, then 2 +, then 3 +, then 4 +
	print nl       // 10
}
```

There is no counter to start, compare and increment, and no index to get wrong.

## Repeated code must balance

`times` and `each` run their quotation again on what it leaves. It must therefore leave the stack
as it found it: as many values, of the same types. `fn { + }` in the sum above takes the total and
an element, and leaves a total. The compiler checks this, so a quotation that would pile up values
does not compile:

<!-- doccheck: expect-error -->
```qd
fn main() {
	[1 2 3] fn { dup } each  // error: must leave the stack as it found it
}
```

`when` and `unless`, which run a quotation only if a flag is true or false, have the same rule,
since the quotation may not run at all. `dip`, `keep` and `bi` run each quotation once, so they
have no such rule.

## Both values, or two at a time

Three relatives are worth knowing already:

- `both` runs one quotation on each of the top two values.
- `dip2` is `dip` with the top **two** values set aside.
- `keep2` is `keep` for the top two values.

```qd
fn main() {
	3 4 fn { dup * } both + print nl  // 25 (3*3 + 4*4)

	1 2 3 fn { 10 * } dip2            // Stack: [10, 2, 3]
	+ + print nl                      // 15

	3 4 fn { * } keep2                // Stack: [12, 3, 4]
	+ + print nl                      // 19
}
```

## Quick reference

| Combinator | Before | After |
|------------|--------|-------|
| `fn { f } dip` | [a, x] | [f(a), x] |
| `fn { f } keep` | [x] | [f(x), x] |
| `fn { f } fn { g } bi` | [x] | [f(x), g(x)] |
| `fn { f } times` | [a, n] | [a], after `f` has run `n` times on it |
| `fn { f } each` | [a, array] | [a], after `f` has run on it with each element |
| `fn { f } both` | [x, y] | [f(x), f(y)] |

A quotation written right before its combinator, as on this page, is compiled in place. It costs
no more than writing the code out by hand.

There are more of them. [Higher-order functions](../7-advanced/higher-order-functions.md) covers
them all, and [Function values](../7-advanced/function-pointers.md) shows how to store a function
and pass it around.

## What's next?

Some code still reads best when a value has a name. Let's look at [Local Variables](local-variables.md).
