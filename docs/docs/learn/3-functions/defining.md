# Defining functions

Functions are the building blocks of Quadrate programs. They transform values on the stack.

## Basic syntax

<!-- doccheck: skip syntax template: `inputs`/`outputs` stand for type lists, not types -->
```qd
fn name(inputs -- outputs) {
	// body
}
```

Every function has:

- A **name**
- A **signature** describing stack effects
- A **body** with the implementation

## Your first function

```qd
fn square(x:i64 -- result:i64) {
	dup *
}

fn main() {
	5 square print nl  // 25
}
```

The signature `(x:i64 -- result:i64)` means:

- **Input**: Takes one integer `x` from the stack
- **Output**: Leaves one integer `result` on the stack

## Stack effect signature

The `--` separates inputs from outputs:

```qd
fn sum(a:i64 b:i64 -- result:i64) {
	+
}

fn swap_print(a:i64 b:i64 -- ) {
	print nl print nl
}

fn push_two( -- a:i64 b:i64) {
	1 2
}
```

| Signature | Meaning |
|-----------|---------|
| `(a:i64 -- b:i64)` | 1 input, 1 output |
| `(a:i64 b:i64 -- c:i64)` | 2 inputs, 1 output |
| `(x:i64 --)` | 1 input, no outputs |
| `(-- x:i64)` | No inputs, 1 output |
| `()` | No inputs, no outputs |

## Inputs stay on the stack

A function's inputs are on the stack when its body starts, where the caller put them, and the body
works on them directly. The names in the signature are documentation: they show up in editor
hints, generated docs and error messages, but they are not in scope.

```qd
fn double(x:i64 -- r:i64) {
	2 *       // the value is on the stack
}

fn sum(a:i64 b:i64 -- s:i64) {
	+
}
```

Names are optional, so a short word can say just the types: `fn double(i64 -- i64) { 2 * }`.

## `def` — binding the inputs to names

When a body would rather read its inputs by name, declare it with `def`. Each input is then taken off the
stack at entry and bound as a local of that name, and the body starts on an empty stack:

```qd
use math

def distance(x1:f64 y1:f64 x2:f64 y2:f64 -- d:f64) {
	x2 x1 - dup *  // (x2-x1)^2
	y2 y1 - dup *  // (y2-y1)^2
	+ math::sqrt
}
```

In a `def` every input must be named, since each one is bound. Naming an input in the body of a
`fn` is an error that says to write `def`.

**When to use which:**
- **Plain `fn`** — the default: the body is a stack expression over its inputs, with
  [combinators](../2-stack/combinators.md) such as `keep` and `bi` where a value is used twice
- **`fn` with `->`** — when a few inputs are needed by name: bind them at the top of the body,
  top of stack first (`-> Y2 -> X2` binds the last two inputs and leaves the rest on the stack)
- **`def`** — the exception: when all the inputs are used in an order the stack makes awkward,
  as in the formula above, and names read better than shuffling

Before reaching for names, see if the function is really two. A smaller word has fewer inputs to
keep track of.

The same applies to return types: name them for clarity in public APIs (`-- result:i64`), leave unnamed in lambdas and trivial functions (`-- i64`).

## Multiple outputs

Functions can have multiple outputs:

```qd
fn divmod(a:i64 b:i64 -- quotient:i64 remainder:i64) {
	fn { / } keep2   // quotient, with a and b still on top
	%                // remainder
}

fn main() {
	17 5 divmod
	print nl  // 2 (remainder)
	print nl  // 3 (quotient)
}
```

## Functions without parameters

```qd
fn greet() {
	"Hello, World!" print nl
}

fn get_answer( -- answer:i64) {
	42
}

fn main() {
	greet
	get_answer print nl  // 42
}
```

## The main function

Every program needs a `main` function:

```qd
fn main() {
	// Program starts here
}
```

`main` takes no inputs and has no outputs.

## Function names

Rules for function names:

- Start with a letter or underscore
- Can contain letters, numbers, underscores
- Case-sensitive (`foo` and `Foo` are different)

```qd
fn calculate_total() { }
fn processItem2() { }
```

## Type annotations

Always specify types for parameters:

| Type | Description |
|------|-------------|
| `i64` | 64-bit integer |
| `f64` | 64-bit float |
| `d128` | Decimal with 34 significant digits |
| `str` | String |
| `[]T` | Array of `T`, such as `[]i64` |
| `Point` (a struct name) | A value of that struct type |
| `fn(i64 -- i64)` | A function value with that signature |
| `ptr` | Raw memory address (FFI, `mem`; not structs, arrays, strings or functions) |
| `any` | Any type |

Booleans are represented as `i64` (0 = false, non-zero = true).

<!-- doccheck: skip signature shown with its body elided -->
```qd
fn format_price(price:f64 currency:str -- formatted:str) {
	// ... implementation
}
```

## Documentation comments

Use `///` for documentation:

```qd
/// Calculates the factorial of n
/// @param n The number to calculate factorial of
/// @return The factorial result
fn factorial(n:i64 -- result:i64) {
	dup 1 <= if {
		drop 1
	} else {
		dup 1 - factorial *
	}
}
```

## Inline functions

The `inline` keyword requests the compiler to inline the function body at call sites, eliminating function call overhead. The compiler will inline in most cases, but may decline for recursive functions or indirect calls.

An `inline fn` may be generic and may have locals: they stay its own, whatever names the caller uses. One that can fail, is a method, or has a `return`, a `defer`, an array literal, a struct construction, an interpolated string or a stored function value in its body is still a function to the compiler, and LLVM inlines it later instead.

```qd
inline fn double(x:i64 -- result:i64) {
	2 *
}
```

Can be combined with `pub`:

```qd
pub inline fn incr(x:i64 -- result:i64) {
	1 +
}
```

Small [generic](../7-advanced/generics.md) functions do not need the keyword:

```qd
fn bigger<T>(a:T b:T -- m:T) {
	dup2 > if { drop } else { nip }
}

fn largest(n:i64 -- m:i64) {
	-> N
	0 0 N 1 for I { I 7919 * 10007 % bigger }
}

fn main() {
	1000 largest print nl  // 9997
}
```

A generic function works on tagged stack values, and a call to one keeps its caller from compiling to native code as well, which can make a loop many times slower, even at `-O2`. So the compiler replaces a call to a small generic `fn` that meets the rules above by its body, `inline` or not, where that makes the caller native, as in `largest`. With `inline` a larger one is replaced too. Write such a function as a `fn`: a generic `def` is not replaced early enough to help, with the keyword or without.

Small ordinary functions rarely need the keyword. At `-O2` LLVM inlines them with or without it; at `-O0`, the default, it can still save some call overhead. The standard library's `sys` module uses it for its thin hardware access wrappers.

## What's next?

Now let's learn how to [Call Functions](calling.md) and chain them together.
