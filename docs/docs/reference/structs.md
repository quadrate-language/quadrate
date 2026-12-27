# Structs

Custom data types that group related fields together.

## Overview

| Syntax | Description |
|--------|-------------|
| `struct Name { fields }` | Define a struct |
| `pub struct Name { fields }` | Define a public struct (visible to other modules) |
| `struct Name<T> { fields }` | Define a generic struct |
| `Name { field = value }` | Create an instance |
| `<<field` | Read a field |
| `struct value >>field` | Write a field (pushes modified struct back for chaining) |
| `struct value >>field drop` | Write a field and discard the struct (standalone mutation) |
| `clone` | A new struct of the same type, fields copied (shallow); copies an array too |
| `fn (s:Name) method(...)` | Define a method (`def` binds the inputs as locals) |

---

## Defining structs

```qd
struct Point {
	x:f64
	y:f64
}
```

Field types can be any valid type: `i64`, `f64`, `str`, `ptr`, another struct (`StructName`), or a nullable struct (`?StructName`), which holds a `StructName` or `null`. A plain `StructName` field rejects `null`.

### Default values

Fields can have default values:

```qd
struct Config {
	debug:i64 = 0
	verbose:i64 = 0
	max_retries:i64 = 3
}

fn main() {
	Config {} <<max_retries print nl  // 3
}
```

A default is a literal, a name or an array literal. A name may be qualified, as in `color:i64 = Color::Green` or `limit:i64 = config::Limit`, and is looked up where the struct is declared.

A default must be one value of the field's type, as a value given in a construction must. The default of a type parameter's field, `v:T = 9`, is checked where the struct is constructed without the field: `Box<str> {}` is an error.

### Public structs

Use `pub` to export a struct from a module:

```qd
pub struct Vec2 {
	x:f64
	y:f64
}
```

---

## Creating instances

Push field values with `field = expr` inside braces:

```qd
Point { x = 3.0 y = 4.0 } -> P
```

All fields without defaults must be provided. Order does not matter.

---

## Field access (read)

Use `<<fieldname` to read a field value. The struct is consumed from the stack and the field value is pushed. The `<<` indicates data flows left (out of the struct).

**Syntax:** `struct <<field` → pushes field value

```qd
P <<x print nl  // read x from P
```

### Chained access

For nested structs, chain `<<` operators:

```qd
struct Line {
	start:Point
	end:Point
}

Edge <<start <<x print nl  // read x from start point of Edge
```

### Structs are not `ptr`

A struct is passed with its own type: a `ptr` is raw memory and never holds one (see
[`ptr` is raw memory](types.md#ptr-is-raw-memory)). An http handler takes the context it is given
as `http::Ctx`:

```qd
use http

fn handler(c:http::Ctx -- ) {
	<<body -> Body
}
```

---

## Field set (write)

Use `>>fieldname` to write a field value. The struct must be on the stack, followed by the value. The `>>` indicates data flows right (into the struct). The modified struct is pushed back onto the stack.

**Syntax:** `struct value >>field` — returns modified struct (for chaining)

```qd
// Chaining — struct stays on stack
Point { x = 0.0 y = 0.0 } 1.0 >>x 2.0 >>y -> P

// Rebind after write
P 5.0 >>x -> P
```

Add `drop` when you don't need the struct back — for standalone mutations:

**Syntax:** `struct value >>field drop` — discards the struct after the write

```qd
P 99 >>x drop           // mutate, don't push struct back
S Sz 1 + >>size drop    // common in imperative code
```

---

## Copying with clone

A struct is a reference: `P -> Q` gives a second name for the same struct, so a write
through one is seen through the other. `clone` makes a new struct of the same type with the
fields copied. The copy is shallow: a field that holds a string, array or struct still
points to the same one. An array is copied the same way, `[1 2 3] clone`.

**Signature:** `(x -- x2)`

```qd
struct Point {
	x:i64
	y:i64
}

fn main() {
	Point { x = 1 y = 2 } -> P
	P clone -> Q
	Q 10 >>x drop
	P <<x print nl  // 1
	Q <<x print nl  // 10
}
```

---

## Methods

Methods are functions with a receiver parameter. The receiver uses a special syntax before the function name.

**Syntax:** `fn (receiver:StructType) name(params -- returns) { body }`

The receiver is always bound as a local. Write `def` instead of `fn` to bind the other inputs
as locals too; a `def` method needs at least one input besides the receiver, so a method with
none is an `fn`.

```qd
struct Circle {
	radius:f64
}

fn (c:Circle) area( -- a:f64) {
	c <<radius dup * 3.14159 *
}

fn main() {
	Circle { radius = 5.0 } area print nl  // 78.5397
}
```

### Method calls

When a struct is on the stack and you call a function name, the compiler checks for a matching method on that struct type first:

```qd
C area       // calls (c:Circle) area
```

The struct is consumed from the stack as the receiver.

### Methods with parameters

```qd
struct Point {
	x:f64
	y:f64
}

fn (p:Point) translate(dx:f64 dy:f64 -- result:Point) {
	-> Dy -> Dx
	p p <<x Dx + >>x p <<y Dy + >>y
}

fn main() {
	Point { x = 1.0 y = 2.0 } 3.0 4.0 translate
	dup <<x print nl  // 4
	<<y print nl      // 6
}
```

### Method resolution

Methods take precedence over global functions with the same name:

```qd
struct Counter {
	value:i64
}

fn (c:Counter) bump( -- result:i64) {
	c <<value 1 +
}

fn bump( -- result:i64) {
	999
}

fn main() {
	Counter { value = 10 } bump print nl  // 11 (method)
	bump print nl    // 999 (global)
}
```

A method cannot take the name of a builtin such as `drop`, `dup`, `free` or `print`: it would change
what the word does to its callers' structs, so it is a compile error. The words for numbers and
arrays, such as `len`, `neg`, `append` and `set`, mean nothing on a struct, and a method may be
called one of those. The [specification](../specification.md#74-methods) lists them.

A struct that owns something the language does not count, such as raw memory or a handle, lets go of it
in a method called `release`. The builtin `free` does not run that method, so the compiler warns about
`free` on a struct that has one.

---

## Generic structs

Structs can have type parameters:

```qd
struct Box<T> {
	value:T
}

fn main() {
	Box<i64> { value = 42 } <<value print nl  // 42
}
```

Write the type arguments to use the struct where they are declared: `Box { value = 42 }` is a `Box` whose field can be set to a value of any type, and a `Box<i64>` parameter, result, field or global refuses it.

Multiple type parameters:

```qd
struct Pair<A, B> {
	first:A
	second:B
}
```

---

## See also

- [Structs](../learn/5-data-structures/structs.md) in the Learn section
- [Generics](generics.md) for generic struct details
