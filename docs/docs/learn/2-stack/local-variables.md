# Local variables

A local variable gives a value a name. Most Quadrate code needs few of them: small words and
[combinators](combinators.md) keep values moving without names. This page shows how locals work,
and when they are worth it.

## The `->` operator

Pop a value and store it in a named variable:

```qd
fn main() {
	42 -> x     // Pop 42, store in x
	x print nl  // Push x, print it
}
```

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
	-> y -> x
	x y - x y + *
}
```

Both are fine. The first is a line with nothing to look up; the second reads like the formula.
When a function is this small, start with the stack.

## Storing multiple values

You can store multiple values:

```qd
fn main() {
	1 2 3
	-> c -> b -> a  // a=1, b=2, c=3
	a print nl
	b print nl
	c print nl
}
```

## Variables in expressions

Use variables like any other value:

```qd
fn main() {
	5 -> x
	10 -> y

	x y + print nl      // 15
	x y * print nl      // 50
	x x * print nl      // 25 (x squared)
}
```

## Reassigning variables

You can update a variable:

```qd
fn main() {
	0 -> count

	count print nl      // 0
	count 1 + -> count  // increment
	count print nl      // 1
	count 1 + -> count
	count print nl      // 2
}
```

## Scope

Variables are scoped to their function:

```qd
fn foo() {
	42 -> x
	x print nl  // Works: x is in scope
}

fn bar() {
	// x is NOT available here
}
```

## Block scope

Some words are followed by a block of code in braces. `if`, for example, takes a value off the
stack and runs its block when that value is true; [Conditionals](../4-control-flow/conditionals.md)
explains it properly. A variable defined inside a block is only visible within that block:

```qd
fn main() {
	true if {
		42 -> x
		x print nl  // Works: x is in scope
	}
	// x is NOT available here - it's out of scope
}
```

If you need a variable after the block, define it before:

```qd
fn main() {
	0 -> result
	true if {
		42 -> result
	}
	result print nl  // Works: result was defined outside the block
}
```

## Common patterns

### A formula with several inputs

Four inputs, one of them used twice and none in the order they arrived. On the stack this would
be all shuffling, so names win:

```qd
fn quadratic(a:f64 b:f64 c:f64 x:f64 -- result:f64) {
	-> x -> c -> b -> a
	a x dup * * -> ax2   // ax^2
	b x * -> bx         // bx
	ax2 bx + c +        // ax^2 + bx + c
}
```

### A value used inside a quotation

A quotation can use the locals around it. That is handy when it needs a value that would otherwise
be in the way under the array:

```qd
fn main() {
	10 -> factor
	[1 2 3] fn { factor * print " " print } each nl  // 10 20 30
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
- a value that a quotation needs, like `factor` above
- a value that must still be reachable at the end of the function, such as a file to close
  (see [Defer](../7-advanced/defer.md))

## What's next?

Put it all together in [Thinking in stack-based](thinking-in-stack.md).
