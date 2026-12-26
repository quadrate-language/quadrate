# Structs

Structs group related data together into custom types.

## Defining structs

```qd
struct Point {
	x:f64
	y:f64
}

struct Person {
	name:str
	age:i64
}
```

## Creating instances

Use the struct name with field initializers:

```qd
struct Point {
	x:f64
	y:f64
}

fn main() {
	Point {
		x = 10.0
		y = 20.0
	}
	dup <<x print nl  // 10
	<<y print nl      // 20
}
```

### From the stack

A struct's name used as a word builds one from values already on the stack, one per field in
the order the struct declares them. It is the stack-style constructor: a function whose inputs
are the fields needs no body but the name.

```qd
struct Point {
	x:f64
	y:f64
}

fn new_point(x:f64 y:f64 -- p:Point) {
	Point
}

fn main() {
	3.0 4.0 Point <<y print nl  // 4
	1.0 2.0 new_point <<x print nl  // 1
}
```

Every field has to be given, defaults included; use the named form when only some are, or when
the values are not already on the stack in field order.

## Reading fields

Use `<<fieldname` to read:

```qd
struct Rectangle {
	width:f64
	height:f64
}

fn area(rect:Rectangle -- a:f64) {
	fn { <<width } fn { <<height } bi *
}

fn main() {
	Rectangle {
		width = 5.0
		height = 3.0
	} area print nl  // 15
}
```

### Structs are passed with their type

A parameter that takes a struct is declared with that struct's type. A `ptr` is raw memory --
what `mem::alloc` hands back -- and never holds a struct, so a struct passed where a `ptr` is
taken is a compile error:

```qd
struct Config {
	debug:i64
}

fn handler(data:Config -- ) {
	<<debug print nl
}

fn main() {
	Config { debug = 1 } handler   // prints: 1
}
```

## Writing fields

Use `>>fieldname` to write. Two variants:

- `>>field` — writes the field and pushes the same struct back, so writes chain
- `>>field drop` — writes the field, then discards the struct reference

A struct is a reference, and `>>field` writes through it rather than producing a new
struct. Two names for one struct see each other's writes:

```qd
struct Counter { value:i64 }

Counter { value = 1 } -> C
C -> Same
Same 10 >>value drop
C <<value print nl  // 10 — written through `Same`, visible through `C`
```

`clone` is how you ask for an independent one:

```qd
struct Counter { value:i64 }

Counter { value = 10 } -> C
C clone -> Copy
Copy 99 >>value drop
C <<value print nl     // 10 — untouched
Copy <<value print nl  // 99
```

The copy is shallow, and the word means exactly one thing: a new struct of the same type
with the fields copied. What a field *points to* is shared, not copied. For a `str` field
that is invisible, because a string is immutable and a shared one cannot be told from a
copy. For an array or a nested struct it is visible, and deliberately so — a struct is a
reference, so a field holding one behaves on `clone` the same way `C -> Same` does:

```qd
struct Tally { counts:[]i64  name:str }

Tally { counts = [0 0] name = "first" } -> T
T clone -> U
U <<counts 0 5 set
T <<counts 0 nth print nl  // 5 — the array is shared
```

To give the array its own copy, build one: `clone` never recurses, so there is no
question of how deep it goes and no way for it to loop on a structure that points at
itself.

```qd
struct Counter {
	value:i64
}

fn main() {
	Counter {
		value = 0
	} -> C

	C <<value print nl  // 0

	// >>field drop for standalone mutation
	C 10 >>value drop
	C <<value print nl  // 10

	// >>field with rebind
	C C <<value ++ >>value -> C
	C <<value print nl  // 11
}
```

Chain writes during construction:
```qd
Point { x = 0.0 y = 0.0 } 1.0 >>x 2.0 >>y -> P
```

## Nested structs

Structs can contain other structs:

```qd
struct Point {
	x:f64
	y:f64
}

struct Line {
	start:Point
	end:Point
}

fn main() {
	0.0 0.0 Point
	10.0 10.0 Point
	Line

	dup <<start <<x print nl  // 0
	<<end <<x print nl        // 10
}
```

## Structs with arrays

```qd
struct Point {
	x:f64
	y:f64
}

struct Polygon {
	points:[]Point
}

fn main() {
	[]Point
	Point {
		x = 0.0
		y = 0.0
	} append
	Point {
		x = 1.0
		y = 0.0
	} append
	Point {
		x = 0.5
		y = 1.0
	} append
	Polygon

	<<points len print nl  // 3
}
```

`[]Point` starts the array empty and `append` grows it. The sized form `[3]Point` is available
too, but it builds three real `Point {}` instances up front, so it needs every field of `Point`
to declare a default:

```qd
struct Point { x:f64 = 0.0  y:f64 = 0.0 }

fn main() {
	[3]Point
	dup 0 nth <<x print nl   // 0 -- a real Point, not an empty slot
	dup 1 nth 2.5 >>y drop   // each element is its own instance
	dup 0 nth <<y print nl   // 0
	1 nth <<y print nl       // 2.5
}
```

## Struct methods

Methods are functions that operate on a specific struct type. Define them using receiver syntax:

```qd
use math

struct Point {
	x:f64
	y:f64
}

// Method with receiver syntax: fn (receiver:Type) name(params -- returns)
fn (p:Point) magnitude( -- m:f64) {
	p <<x dup * p <<y dup * + math::sqrt
}

fn (p:Point) move(dx:f64 dy:f64 -- ) {
	-> Dy -> Dx
	p p <<x Dx + >>x drop
	p p <<y Dy + >>y drop
}

fn main() {
	Point { x = 3.0 y = 4.0 } -> Pt

	// Call method on struct - receiver is popped from stack
	Pt magnitude print nl  // 5

	// Methods can also work on inline struct construction
	Point { x = 5.0 y = 12.0 } magnitude print nl  // 13

	// Method with parameters
	Pt 1.0 1.0 move
	Pt <<x print nl  // 4
}
```

### Method resolution

When a struct is on the stack and you use an identifier, methods take precedence over global functions:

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
	Counter { value = 10 } bump print nl   // 11 (calls method)
	bump print nl                          // 999 (calls global function)
}
```

### Traditional function style

You can also define functions that take structs as parameters:

```qd
use math

struct Point {
	x:f64
	y:f64
}

fn point_distance(p1:Point p2:Point -- d:f64) {
	-> P2 -> P1
	P2 <<x P1 <<x - dup *
	P2 <<y P1 <<y - dup *
	+ math::sqrt
}

fn main() {
	Point { x = 0.0 y = 0.0 }
	Point { x = 3.0 y = 4.0 }
	point_distance print nl  // 5
}
```

## Common patterns

### Builder pattern

```qd
struct Config {
	debug:i64
	verbose:i64
	max_retries:i64
}

fn config_new( -- cfg:Config) {
	Config {
		debug = 0
		verbose = 0
		max_retries = 3
	}
}

fn config_set_debug(cfg:Config value:i64 -- cfg:Config) {
	>>debug
}

fn main() {
	config_new 1 config_set_debug <<debug print nl  // 1
}
```

### Linked list node

```qd
struct Node {
	value:i64
	next:?Node
}

fn node_new(value:i64 -- node:Node) {
	null Node
}

fn main() {
	30 node_new
	20 node_new swap >>next
	10 node_new swap >>next

	// Traverse
	loop {
		dup null != while
		dup <<value print nl
		<<next
	}
	drop
	// Output: 10 20 30, one per line
}
```

### Stack data structure

```qd
struct Stack {
	data:[]i64
	top:i64
	capacity:i64
}

fn stack_new(capacity:i64 -- s:Stack) {
	-> Capacity
	[Capacity]i64 0 Capacity Stack
}

fn stack_push(s:Stack value:i64 -- ) {
	-> Value -> S
	S <<data S <<top Value set
	S S <<top 1 + >>top drop
}

fn stack_pop(s:Stack -- value:i64) {
	dup <<top 1 - >>top
	dup <<data swap <<top nth
}

fn main() {
	10 stack_new -> S
	S 1 stack_push
	S 2 stack_push
	S 3 stack_push

	S stack_pop print nl  // 3
	S stack_pop print nl  // 2
	S stack_pop print nl  // 1
}
```

## Struct equality

Compare structs field by field:

```qd
struct Point {
	x:f64
	y:f64
}

fn points_equal(a:Point b:Point -- equal:i64) {
	-> B -> A
	A <<x B <<x == A <<y B <<y == and
}

fn main() {
	Point { x = 1.0 y = 2.0 }
	dup Point { x = 1.0 y = 2.0 } points_equal print nl  // 1 (true)
	Point { x = 3.0 y = 4.0 } points_equal print nl      // 0 (false)
}
```

## Nullable fields and recursive structs

A struct is a reference, so a field `next:Node` already refers to another node. It has to hold one, though: storing `null` in it is a compile error. Write `next:?Node` for a field that holds a `Node` or `null`. That is what linked lists, trees, and other recursive data structures are built with, since they have to end somewhere.

```qd
struct Node {
	value:i64
	next:?Node
}

fn main() {
	// Build a linked list: 3 -> 2 -> 1 -> null
	1 null Node
	2 swap Node
	3 swap Node

	// Traverse using <<field access
	dup <<value print nl      // 3
	<<next <<value print nl   // 2
}
```

Use `null` for an empty nullable field; anything else that is not a `Node` is a compile error. `?` is written on struct fields only. A parameter `n:Node` currently accepts `null` as it is, so check for null before accessing:

```qd
struct Node {
	value:i64
	next:?Node
}

fn print_list(start:Node -- ) {
	loop {
		dup null != while
		dup <<value print nl
		<<next
	}
	drop
}
```

### Binary tree example

```qd
struct TreeNode {
	value:i64
	left:?TreeNode
	right:?TreeNode
}

fn inorder(n:TreeNode -- ) {
	dup null != if {
		dup <<left inorder
		dup <<value print nl
		<<right inorder
	} else {
		drop
	}
}
```

## Packed structs and sized integers

By default, struct fields are rounded up to 8-byte slots so that pointers, `i64`, and `f64` all share one alignment rule. When you need to parse a binary format — WAD lumps, PNG chunks, network headers — you can declare a **packed struct** that lays fields out back-to-back at their exact widths, plus use **sized integer types** (`i8/i16/i32/u8/u16/u32/u64`) to match the on-disk representation exactly.

```qd
packed struct FileLump {
	offset: u32
	size:   u32
	name:   u64       // 8 raw bytes
}
// sizeof(FileLump) == 16 bytes (a plain struct would be 24).

fn main() {
	FileLump { offset = 100 size = 200 name = 0 }
	dup <<offset print nl      // 100
	<<size print nl            // 200
}
```

Sized integer fields store at their declared width in memory and sign-extend (signed) or zero-extend (unsigned) to `i64` when pushed onto the stack. See [Type casting](../../reference/types.md#sized-integer-types) for the details and the [keywords reference](../../reference/keywords.md#packed) for `packed`.

## What's next?

Learn about [Constants & Enums](constants.md) to define fixed values.
