# Function values

A function is a value like any other: it can be stored in a local, passed to another function,
kept in a struct field or an array, and called later. Its type is written `fn(...)` with the
signature inside, such as `fn(i64 -- i64)`.

You have used function values since chapter 2: the quotation `fn { 2 * }` is one. This page is
about named functions as values, and about writing words of your own that take one.

## Getting a function value

Use `&` in front of a function's name to get it as a value:

```qd
fn double(x:i64 -- result:i64) {
	2 *
}

fn main() {
	&double -> F
	// F now holds double as a value of type fn(i64 -- i64)
}
```

A function value is a counted value, like a struct or an array. `&name` gives a static one: it
refers to the named function and carries nothing else. An
[anonymous function](anonymous-functions.md) that captures locals carries them with it.

## Calling function values

Use `call` to invoke a function value:

```qd
fn double(x:i64 -- result:i64) {
	2 *
}

fn main() {
	5 &double call print nl  // 10
}
```

## Passing functions as arguments

```qd
fn apply(x:i64 f:fn(i64 -- i64) -- result:i64) {
	call
}

fn double(x:i64 -- result:i64) { 2 * }
fn square(x:i64 -- result:i64) { dup * }
fn increment(x:i64 -- result:i64) { 1 + }

fn main() {
	5 &double apply print nl  // 10
	5 &square apply print nl  // 25
	5 &increment apply print nl     // 6
}
```

`apply` needs no names: the value and the function are on the stack in the order `call` wants
them.

A combinator takes a named function too, so `&square map` and `fn { square } map` do the same:

```qd
fn square(x:i64 -- result:i64) { dup * }

fn main() {
	[1 2 3] &square map print nl  // [1 4 9]
}
```

## Storing in arrays

`[4]fn(i64 i64 -- i64)` makes a function table: an array of four function values with that
signature.

```qd
fn addition(a:i64 b:i64 -- r:i64) {
	+
}

fn subtraction(a:i64 b:i64 -- r:i64) {
	-
}

fn multiplication(a:i64 b:i64 -- r:i64) {
	*
}

fn div_op(a:i64 b:i64 -- r:i64) {
	/
}

fn main() {
	[4]fn(i64 i64 -- i64)
	dup 0 &addition set
	dup 1 &subtraction set
	dup 2 &multiplication set
	dup 3 &div_op set

	// Run every operation on 10 and 5
	fn { 10 5 rot call print " " print } each nl  // 15 5 50 2
}
```

When the functions are known up front, a literal is shorter: `[&addition &subtraction]`.

## Callbacks

A function that takes a function value lets its caller decide what happens. Here the caller
decides what to do with each even number:

```qd
fn for_each_even(arr:[]i64 callback:fn(i64 --) -- ) {
	fn { fn { 2 % 0 == } filter } dip each
}

fn print_item(x:i64 -- ) {
	print " " print
}

fn main() {
	[1 2 3 4 5 6] &print_item for_each_even nl  // 2 4 6
}
```

The callback is on top of the array, so `dip` filters the array under it. Then the array and the
callback are what `each` takes.

## Writing your own combinators

A word that takes a function value is a combinator, and the ones you write are used just like the
builtins (see [Higher-order functions](higher-order-functions.md)). Build them from the builtins
where you can.

### twice

`twice` runs a function value two times. All it adds to `times` is the count:

```qd
fn twice(x:i64 f:fn(i64 -- i64) -- result:i64) {
	2 swap times
}

fn main() {
	5 fn { 3 * } twice print nl  // 45
}
```

### How map and filter work

`map` and `filter` are builtins, so you never have to write them. They make good examples all the
same, since each is a line on top of `each`:

```qd
fn map_ints(arr:[]i64 f:fn(i64 -- i64) -- result:[]i64) {
	-> F
	[]i64 swap fn { F call append } each
}

fn filter_ints(arr:[]i64 pred:fn(i64 -- i64) -- result:[]i64) {
	-> Pred
	[]i64 swap fn { dup Pred call if { append } else { drop } } each
}

fn main() {
	[1 2 3 4 5] fn { 2 * } map_ints print nl          // [2 4 6 8 10]
	[1 2 3 4 5 6] fn { 2 % 0 == } filter_ints print nl  // [2 4 6]
}
```

The new array starts empty under the old one, and each run appends to it. The function value is
bound to a local because the inner quotation calls it for every element.

### How fold works

```qd
fn fold_ints(arr:[]i64 initial:i64 f:fn(i64 i64 -- i64) -- result:i64) {
	fn { swap } dip   // [initial, arr, f]
	each
}

fn main() {
	[1 2 3 4 5] 0 fn { + } fold_ints print nl  // 15
}
```

With the initial value moved under the array, this is the running total from
[Combinators](../2-stack/combinators.md#each-once-for-every-element).

## Storing in structs

```qd
struct Handler {
	name:str
	func:fn(str --)
}

fn greet(name:str -- ) {
	"Hello, " print print nl
}

fn farewell(name:str -- ) {
	"Goodbye, " print print nl
}

fn main() {
	Handler {
		name = "greeter"
		func = &greet
	} -> H1
	Handler {
		name = "fareweller"
		func = &farewell
	} -> H2

	"Alice" H1 <<func call
	"Bob" H2 <<func call
}
```

## Function tables

Dispatch based on a selector:

```qd
fn handle_cmd(cmd:i64 -- ) {
	dup 0 3 within if {
		[&cmd_help &cmd_list &cmd_add &cmd_quit] swap nth call
	} else {
		drop "Unknown command" print nl
	}
}

fn cmd_help() {
	"Help message" print nl
}

fn cmd_list() {
	"Listing items" print nl
}

fn cmd_add() {
	"Adding item" print nl
}

fn cmd_quit() {
	"Quitting" print nl
}
```

## Type aliases

Use `type` to create readable names for function types:

<!-- doccheck: skip signature shown with its body elided -->
```qd
type Predicate = fn(i64 -- i64)
type Reducer = fn(i64 i64 -- i64)

fn keep_if(arr:[]i64 pred:Predicate -- result:[]i64) { ... }
```

## What's next?

Learn about [Anonymous Functions](anonymous-functions.md) for inline function definitions.
