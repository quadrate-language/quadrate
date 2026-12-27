# Local variables

A local variable gives a value a name. Most Quadrate code needs few of them: small words and
[combinators](combinators.md) keep values moving without names. This page shows how locals work,
and when they are worth it.

## The `->` operator

Pop a value and store it in a named variable:

```qd
fn main() {
	42 -> X     // Pop 42, store in X
	X print nl  // Push X, print it
}
```

## Naming

Variables are PascalCase by convention: `FilePath`, `LineCount`, and `X` for a single letter. The
parameters in a signature stay lowercase, so the two are easy to tell apart:

```qd
fn double(x:i64 -- r:i64) {
	-> X
	X 2 *
}
```

The convention is a recommendation, not something the compiler checks. One rule to remember with
uppercase names: put a space before the `<` operator (`X Y <`), because `X<` starts a list of type
arguments.

## The same function, with and without

Here are two ways to compute `(x - y) * (x + y)`.

**On the stack:** `keep2` subtracts and keeps both values for the addition.

```qd
fn diff_of_squares(x:i64 y:i64 -- result:i64) {
	fn { - } keep2 + *
}
```

**With local variables:** `->` takes the inputs off the stack at the top of the function. The top
of the stack comes off first, so the last input is bound first.

```qd
fn diff_of_squares(x:i64 y:i64 -- result:i64) {
	-> Y -> X
	X Y - X Y + *
}
```

Both are fine. The first is a line with nothing to look up; the second reads like the formula.
When a function is this small, start with the stack.

## Storing multiple values

You can store multiple values:

```qd
fn main() {
	1 2 3
	-> C -> B -> A  // A=1, B=2, C=3
	A print nl
	B print nl
	C print nl
}
```

## Variables in expressions

Use variables like any other value:

```qd
fn main() {
	5 -> X
	10 -> Y

	X Y + print nl      // 15
	X Y * print nl      // 50
	X X * print nl      // 25 (X squared)
}
```

## Reassigning variables

You can update a variable:

```qd
fn main() {
	0 -> Count

	Count print nl      // 0
	Count 1 + -> Count  // increment
	Count print nl      // 1
	Count 1 + -> Count
	Count print nl      // 2
}
```

In straight-line code the new value may be of another type. Inside an `if` or `switch` arm, a loop or a `defer`, a variable from outside keeps its type, since the code after goes by it: `"abc" -> A 1 if { 5 -> A }` is a compile error. An `any` is checked when the program runs, and stops it if it holds another type. The same goes for a variable that a closure or a `defer` uses. Bind a new name instead.

## Scope

Variables are scoped to their function:

```qd
fn foo() {
	42 -> X
	X print nl  // Works: X is in scope
}

fn bar() {
	// X is NOT available here
}
```

## Block scope

Some words are followed by a block of code in braces. `if`, for example, takes a value off the
stack and runs its block when that value is true; [Conditionals](../4-control-flow/conditionals.md)
explains it properly. A variable defined inside a block is only visible within that block:

```qd
fn main() {
	true if {
		42 -> X
		X print nl  // Works: X is in scope
	}
	// X is NOT available here - it's out of scope
}
```

If you need a variable after the block, define it before:

```qd
fn main() {
	0 -> Result
	true if {
		42 -> Result
	}
	Result print nl  // Works: Result was defined outside the block
}
```

## Common patterns

### A formula with several inputs

Four inputs, one of them used twice and none in the order they arrived. On the stack this would
be all shuffling, so names win:

```qd
fn quadratic(a:f64 b:f64 c:f64 x:f64 -- result:f64) {
	-> X -> C -> B -> A
	A X dup * * -> Ax2   // ax^2
	B X * -> Bx         // bx
	Ax2 Bx + C +        // ax^2 + bx + c
}
```

### A value used inside a quotation

A quotation can use the locals around it. That is handy when it needs a value that would otherwise
be in the way under the array:

```qd
fn main() {
	10 -> Factor
	[1 2 3] fn { Factor * print " " print } each nl  // 10 20 30
}
```

## When to use a local

Reach for these in order:

1. **Factor.** Move part of the work into a small word with a good name. Its inputs are then on
   top of the stack, and there is less to keep track of.
2. **Use a combinator.** `keep` instead of naming a value to use it again, `dip` instead of naming
   one to get it out of the way, `bi` instead of naming one to use it twice, `each` instead of
   naming an array to loop over it.
3. **Use a local**, when the names say more than the stack does.

Locals are the right choice for:

- a dense formula, like `quadratic` above, where the inputs are used in an order of their own
- a value that a quotation needs, like `Factor` above
- a value that must still be reachable at the end of the function, such as a file to close
  (see [Defer](../7-advanced/defer.md))

## What's next?

Put it all together in [Thinking in stack-based](thinking-in-stack.md).
