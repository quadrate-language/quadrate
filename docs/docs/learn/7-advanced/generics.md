# Generics

Generics let you write functions and structs that work with any type.

## Generic functions

Add type parameters in angle brackets after the function name:

```qd
fn identity<T>(x:T -- y:T) { }

fn main() {
	42 identity print nl         // 42
	3.14 identity print nl       // 3.14
	"hello" identity print nl    // "hello"
}
```

The compiler infers the type `T` from the argument at each call site. No explicit type annotation is needed when calling.

## Multiple type parameters

Functions can have more than one type parameter:

```qd
fn pair<A, B>(a:A b:B -- a:A b:B) { }

fn main() {
	1 "one" pair
	print nl   // "one"
	print nl   // 1
}
```

## Generic structs

Structs can also be generic:

```qd
struct Box<T> {
	value:T
}

fn main() {
	Box<i64> { value = 42 } <<value print nl  // 42
}
```

A value given to a field, or a default used for it, must have the type the arguments say: `Box<str> { value = 42 }` is an error.

Write the type arguments to use the struct where they are declared: `Box { value = 42 }` is a `Box` whose field can be set to a value of any type, and a `Box<i64>` parameter, result, field or global refuses it.

## Built-in generic operations

### Sized arrays

`[N]T` makes an array of `N` elements of type `T`:

```qd
[10]i64 -> Ints      // Array of 10 integers
[5]f64 -> Floats     // Array of 5 floats
[3]str -> Strings    // Array of 3 strings
```

See [Arrays](../5-data-structures/arrays.md) for more on array operations.

### cast

Convert between types:

```qd
fn main() {
	3.14 cast<i64> print nl    // 3 (truncates)
	42 cast<f64> print nl      // 42
	100 cast<str> print nl     // 100
}
```

String to number is deliberately absent: it can fail, and `cast` has no way to say so.
Use `strconv::atoi` or `strconv::parse_float`, which are fallible.

| From | To | Behavior |
|------|----|----------|
| `f64` | `i64` | Truncates decimal |
| `i64` | `f64` | Exact conversion |
| `i64` | `str` | Decimal string |
| `f64` | `str` | Decimal string |
| `str` | `i64` | **Not allowed** -- use `strconv::atoi` |
| `str` | `f64` | **Not allowed** -- use `strconv::parse_float` |

## How it works

Generics are **erased**: one version of a generic function is compiled, and values of a type parameter travel as ordinary tagged stack values. Types are checked at compile time at each call site.

## What's next?

Learn about [Memory Management](memory.md) for manual memory control.
