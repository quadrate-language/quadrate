# Generic Functions

Generic functions allow you to write type-flexible code that works with multiple types.

## Syntax

Use angle brackets `<T>` to define type parameters:

```qd
fn identity<T>(x:T -- y:T) { }
```

## Basic usage

The compiler automatically infers types based on the arguments:

```qd
fn identity<T>(x:T -- y:T) { }

fn main() {
    42 identity print nl        // 42 (works with i64)
    3.14 identity print nl      // 3.14 (works with f64)
    "hello" identity print nl   // "hello" (works with str)
}
```

## Multiple type parameters

Functions can have multiple type parameters:

```qd
fn pair<A, B>(a:A b:B -- a:A b:B) { }

fn main() {
    1 "one" pair
    swap print " " print print nl  // "1 one"
}
```

## Common patterns

### Exchange

```qd
fn exchange<T>(a:T b:T -- b:T a:T) {
    swap
}

fn main() {
    10 20 exchange      // the stack is now 20 10
    -> top -> below
    below print " " print top print nl  // 20 10
}
```

### Apply

```qd
fn apply<T>(x:T f:fn(T -- T) -- result:T) {
    call
}

fn main() {
    5 fn (n:i64 -- r:i64) { 2 * } apply print nl  // 10
}
```

## Generic arrays

The `[n]T` literal creates typed arrays, and `T` may be a type parameter:

```qd
fn main() {
    [5]i64 -> ints    // Integer array
    [5]f64 -> floats  // Float array
    [5]str -> strings // String array
    [5]ptr -> ptrs    // Raw-memory array
}
```

## Type inference

The compiler infers types at the call site. Each call can use different types:

```qd
fn identity<T>(x:T -- y:T) { }

fn main() {
    42 identity print nl     // 42 (T = i64)
    3.14 identity print nl   // 3.14 (T = f64)
    "hi" identity print nl   // "hi" (T = str)
}
```

## Limitations

- A type parameter stands for any concrete type: `i64`, `f64`, `d128`, `str`, `ptr`, `[]T`,
  a function type or a struct
- No type constraints (all types are accepted)

## Implementation

Generics are erased: one version of a generic function is compiled, and values of a type parameter travel as ordinary tagged stack values. Types are checked at compile time at each call site.
