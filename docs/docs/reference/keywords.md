# Keywords

Language keywords for declarations, control flow, and more.

## Overview

| Keyword | Description |
|---------|-------------|
| [`fn`](#fn) | Declares a function with a stack signature |
| [`pub`](#pub) | Makes a function, constant, or struct visible to other modules |
| [`def`](#def) | Declares a function whose inputs are bound to their names instead of staying on the stack |
| [`inline`](#inline) | Requests the compiler to inline a function at call sites |
| [`const`](#const) | Declares a compile-time constant value |
| [`var`](#var) | Declares a module-level mutable global variable |
| [`struct`](#struct) | Declares a structured data type with named fields |
| [`packed`](#packed) | Struct modifier: fields laid out adjacent with no padding |
| [`use`](#use) | Imports a module |
| [`if`](#if) | Conditional execution |
| [`else`](#else) | Alternative block when if condition is false |
| [`for`](#for) | Iteration with counter |
| [`loop`](#loop) | Infinite loop |
| [`while`](#while) | Leave the loop if the flag is false |
| [`until`](#until) | Leave the loop if the flag is true |
| [`break`](#break) | Exit loop |
| [`continue`](#continue) | Skip to next iteration |
| [`return`](#return) | Exit function |
| [`defer`](#defer) | Schedule cleanup code |
| [`switch`](#switch) | Multi-way branching |
| [`->`](#arrow-) | Variable binding |
| [`test`](#test) | Declares a test block |
| [`import`](#import) | Imports a native C library |
| [`enum`](#enum) | Declares an enumeration type |
| [`type`](#type) | Declares a type alias |
| [`as`](#as) | Names the module in an `import` |
| [`null`](#null) | Null pointer literal (0) |
| [`$"..."`](#string-interpolation) | String interpolation |
| [`Ok`](#ok) | The status of a call that succeeded (0) |
| [`Err`](#err) | The generic error code (1) |
| [`true`](#true) | Boolean true (1) |
| [`false`](#false) | Boolean false (0) |

---

## Declarations

### fn

Declares a function with a stack signature. Its inputs stay on the stack for the body to work on,
and the names in the signature are documentation.

```qd
fn sum(a:i64 b:i64 -- s:i64) {
	+
}
```

Written without a name it is an anonymous function, and every rule here applies to it unchanged —
the inputs stay on the stack (`def` binds them), `!` makes it fallible, and the body must leave
what the signature declares:

```qd
fn main() {
	5 fn (x:i64 -- r:i64) { 2 * } call print nl  // 10
}
```

### pub

Makes a function, constant, or struct visible to other modules.

```qd
pub fn greet() {
	"Hello" print nl
}
```

### def

Declares a function like `fn`, except that each input parameter is bound as a local at entry and
taken off the stack, so the body reads its inputs by name. Every input must be named, since each
is bound, and a `def` must declare at least one input.

```qd
def scaled(value:i64 factor:i64 -- result:i64) {
	value factor *
}

fn main() {
	7 3 scaled print nl  // 21
	3 4 def (a:i64 b:i64 -- r:i64) { a b + } call print nl  // 7
}
```

### inline

Requests the compiler to inline a function at call sites, eliminating function call overhead. Can be combined with `pub`.

A direct call by name is replaced by the body. A stack `fn`, generic or with locals of its own
included, is spliced into the caller before code generation, so a word factored into smaller words
costs what it would written out in one piece. Its locals stay its own, whatever names the caller
uses. Not spliced are a fallible `fn`, a method, a `def`, and a body with a `return`, a `defer`, an
array literal, a struct construction, an interpolated string, or a function value that is not
written in place for a combinator. Any such
`inline` function is marked for LLVM to inline. A recursive call, or a call through a function
value with `call`, is not inlined.

Best suited for thin wrappers such as those in `sys`, and for larger generic `fn`s: a call to a
generic function that is not spliced keeps its caller from compiling to native code, which is costly
in a loop. A small generic `fn` is spliced by the same rules without the keyword, where that makes
its caller native. Small ordinary functions rarely need it: at `-O2` LLVM inlines them anyway, and
at `-O0` it can save some call overhead.

```qd
inline fn double(x:i64 -- result:i64) {
	2 *
}

pub inline fn incr(x:i64 -- result:i64) {
	1 +
}
```

### const

Declares a compile-time constant value.

```qd
const Pi = 3.14159
```

### var

Declares a module-level mutable global variable. The initializer is required; the `:type` annotation is optional — when omitted, the type is inferred from the initializer. Reads use the bare name; writes use `->`. Unlike `const`, the value can change across function calls. Use `pub var` to export.

```qd
var Counter = 0           // inferred i64
var Ratio = 3.14          // inferred f64
var Label = "hello"       // inferred str
pub var Magic:i64 = 42    // explicit type still supported

fn bump() {
	Counter 1 + -> Counter
}
```

**Inference rules:** integer literal, `true`, `false`, `Ok` or `Err` → `i64`, float literal → `f64`, string literal → `str`, const-reference → the const's type (derived from its value shape). Write `:type` explicitly when the inferred default isn't what you want (e.g. `var Handle:ptr = null`).

Supported types: `i64`, `f64`, `d128`, `str`, `ptr`, any struct type, any array type, any function type and `any`, which keeps the type of whatever was stored last. Sized integer types are rejected here — a global is a 64-bit slot, so the width would describe nothing (see [sized integer types](types.md#sized-integer-types)). Initializers accept a literal, a reference to a previously-declared `const`, a struct construction (`var P = Point { x = 1.0 y = 2.0 }`, `var B = Box<i64> { v = 3 }`), an array literal (`var Cells:[]f64 = [1024]f64`, or `var Seen = []i64`, whose element type says the global's), or a function (`var Show:fn(i64 --) = &plain`). An array or function global needs its type written unless the literal names its element type, and is checked against it: a store of another type is an error, and so is a function that takes or leaves something else. String, struct and array initializers run once before `main` and are stored as a reference-counted pointer in the global; a `str` global that has not been assigned reads as the empty string.

`pub var` exports the global, as `pub fn` exports a function. The symbol is `qd_global_<name>`, which is the name assembly writes — useful in `--freestanding` builds, where a value shared with an interrupt handler or a boot stub can live in Quadrate instead of a `.S` file:

```qd
pub var TickCount:i64 = 0    // assembly refers to it as qd_global_TickCount
```

Without `pub` the global has internal linkage and is visible only inside the compiled module. A `-> Name` assignment inside any function always writes to the matching module-level var — locals never shadow globals; pick a different name if you need a local.


### struct

Declares a structured data type with named fields.

```qd
struct Point {
	x:f64
	y:f64
}
```

### packed

Struct modifier: fields are laid out back-to-back at their exact widths with no padding between them. Use for parsing on-disk binary formats (WAD lumps, PNG chunks, network protocol headers) where the memory layout must match a byte-exact specification. Combines with `pub`: `pub packed struct ...`.

```qd
packed struct FileLump {
	offset:u32
	size:u32
	name:u64       // 8 raw bytes
}
// sizeof = 16 bytes; a plain `struct` would round each field to 8 bytes for 24.
```

Without `packed`, each field is rounded up to an 8-byte slot for uniform alignment. With `packed`, `struct FileLump` above is exactly 16 bytes wide.

### use

Imports a module, making its functions available with `module::function` syntax.

```qd
use strings

fn main() {
	"hello" len print nl  // 5
}
```

---

## Control flow

### if

Executes a block if the top of stack is true (non-zero).

```qd
5 3 > if {
	"yes" print
}
```

### else

Provides an alternative block when the if condition is false.

```qd
X 0 > if {
	"positive"
} else {
	"non-positive"
}
```

### for

Iterates from start to end with a step, binding the iterator variable.

```qd
0 10 1 for i {
	i print nl
}
```

The iterator cannot be a reserved word such as `if` or `true`. Write `_` for one the body does not need.

### loop

Repeats a block indefinitely until break is called.

```qd
loop {
	"forever"
	print nl
}
```

### while

Inside a `loop` or `for`: takes a flag and leaves the innermost loop when it is false. The
condition is whatever precedes it, so at the top of the body it makes a classic while loop.

```qd
0
loop {
	dup 5 < while
	dup print nl
	1 +
}
drop
```

### until

Inside a `loop` or `for`: takes a flag and leaves the innermost loop when it is true. At the end
of the body it makes a do-while loop, which runs at least once.

```qd
0
loop {
	1 +
	dup 3 >= until
}
drop
```

### break

Exits the innermost loop immediately.

```qd
loop {
	X 10 > if {
		break
	}
}
```

### continue

Skips to the next iteration of the innermost loop.

```qd
0 10 1 for i {
	i 5 == if {
		continue
	}
	i print nl
}
```

### return

Exits the current function immediately.

```qd
fn do_work( -- ) {
	"working" print nl
	return
	"not reached" print
}
```

`return` exits the enclosing function from anywhere — including inside `if`, `else`, `for`,
`loop` and `switch` arms — which makes the guard-clause style available:

```qd
fn classify(n:i64 -- label:str) {
	dup 0 < if {
		drop "negative"
		return
	}
	0 == if {
		"zero"
		return
	}
	"positive"
}

fn main() {
	-5 classify print nl
	0 classify print nl
	7 classify print nl
}
```

A function that declares outputs must leave them on the stack before returning, on every path
that returns. Deferred blocks registered before the `return` still run (see [defer](#defer)).

### switch

Branches based on matching the top of stack against case values. Use `_` as the default case when no other case matches.

```qd
switch {
	1 {
		"one"
	}
	2 {
		"two"
	}
	_ {
		"other"
	}
}
```

---

## Other keywords

### defer

Schedules a block to run when the function exits, in LIFO order.

```qd
defer {
	File io::close
}
```

### test

Declares a test block. Tests are run with `quad test` or `quadc --test`.

```qd
use testing

test "addition works" {
	1 2 + 3 testing::assert_eq
}
```

### import

Imports a native C library for use in a module. Used with `as` to specify the module namespace.

```qd
import "libmath.a" as "math" {
	pub fn sqrt(x:f64 -- result:f64)
}
```

### as

Names the module an `import` declares its words in. See [import](#import). It used to also
narrow a `ptr` to a struct type; a `ptr` is raw memory now and never holds one, so that use
has been removed.

### enum

Declares an enumeration with named integer constants. Values auto-increment from 0 unless explicitly assigned.

```qd
enum Color { Red Green Blue }
enum Token { Int Float Str = 10 Ident }
```

Access variants with `EnumName::Variant`. Use `pub enum` to export from a module.

<!-- doccheck: continues -->
```qd
Color::Red print nl     // 0
Color::Blue print nl    // 2
```

### type

Declares a type alias. The alias is resolved at compile time with no runtime cost.

```qd
type Predicate = fn(i64 -- i64)
type IntArray = []i64
type Number = i64
```

Use `pub type` to export from a module, which other modules then name as `mod::Number`. An alias of
a struct constructs it too: with `type Q = Point`, `Q { x = 1 y = 2 }` and `1 2 Q` are Points.

The type has to exist, and may be declared further down. A name already taken by another alias, a
struct, a built-in type or, in a program, a builtin such as `swap` is an error, and so is an alias that leads back to itself. An enum is not
a type, so it has no alias.

<!-- doccheck: skip signature shown with its body elided -->
```qd
fn keep_if(arr:IntArray pred:Predicate -- result:IntArray) { ... }
```

### null

Pushes 0 with pointer semantics. Used to represent the absence of a value in nullable fields (`?T`).

```qd
struct Node { value:i64 next:?Node }
Node { value = 10 next = null } -> N
null 0 == if { "true" print nl }   // "true"
```

### String interpolation

The `$"..."` syntax embeds values in strings. Each `{...}` names a local, global or constant (`{Name}` or `{mod::Name}`), whose value is converted to a string. It is a name, not an expression: compute the value into a local first.

```qd
"World" -> Name
42 -> Age
$"Hello, {Name}! Age: {Age}" print nl
```

Desugars to `sb::new` / `sb::append` / `sb::finish` calls. The `sb` module is auto-imported.

### Ok

Literal `0`: the status a fallible call leaves when it succeeded. Used in `switch` to match the
success case.

```qd
"test.txt" io::read_file switch {
	Ok { print }
	_ { drop "error" print nl }
}
```

### Err

Literal `1`: the generic error code, which `"message" Err panic` raises. Used in `switch` to
match that code.

```qd
"test.txt" io::read_file switch {
	Ok { print }
	Err { drop "generic error" print nl }
	_ { drop "error reading file" print nl }
}
```

### arrow (->)

Pops a value from the stack and binds it to a local variable.

```qd
42 -> X
```

### true

Pushes 1 onto the stack.

```qd
true if {
	"yes" print
}
```

### false

Pushes 0 onto the stack.

```qd
false if {
} else {
	"no" print
}
```
