# Arrays

Arrays store multiple values of the same type.

## Creating arrays

### Array literals

```qd
fn main() {
	[1 2 3 4 5] len print nl  // 5
	[1 2 3 4 5] print nl      // [1 2 3 4 5]
}
```

Each element is one term that leaves one value: a literal, a local, a call without arguments.
Compute anything longer first and bind it:

```qd
fn main() {
	7 -> i
	i cast<str> -> s
	[s "xyz"] len print nl  // 2
}
```

### Sized arrays

Put the element type right after the closing bracket and the brackets hold a *size* instead
of elements. Every element starts at the zero value of that type.

```qd
fn main() {
	[10]i64 -> arr     // Array of 10 integers, each 0
	[5]f64 -> floats   // Array of 5 floats, each 0.0
	[3]str -> strings  // Array of 3 strings, each ""
	[]i64 -> empty     // Size left out, so none of them: an empty []i64
}
```

The type name has to touch the `]`. With a space it is an ordinary literal again, so `[10]i64`
is ten zeros while `[10]` is a one-element array holding the number 10.

The size can be any expression that leaves one integer:

```qd
fn main() {
	[1 2 3] -> src
	[src len]i64 -> dst    // As long as src
	dst len print nl       // 3
}
```

It must leave exactly one, and cannot use values from outside the brackets: `[1 2]i64` is a
compile error.

## Accessing elements

Use `nth` to read elements (0-indexed):

```qd
fn main() {
	[10 20 30 40 50]
	dup 0 nth print nl  // 10 (first)
	dup 2 nth print nl  // 30 (third)
	4 nth print nl      // 50 (last)
}
```

## Setting elements

Use `set` to write elements:

```qd
fn main() {
	[5]i64
	dup 0 100 set  // Set first element to 100
	dup 1 200 set  // Set second element to 200

	dup 0 nth print nl  // 100
	1 nth print nl      // 200
}
```

## Array length

Use `len` to get the length:

```qd
fn main() {
	[1 2 3 4 5] len print nl  // 5

	[10]i64 len print nl      // 10
}
```

## Appending elements

Use `append` to add elements to an array:

```qd
fn main() {
	[]i64                 // Start with an empty []i64
	10 append             // Append 10
	20 append             // Append 20
	30 append             // Append 30

	dup len print nl      // 3
	dup 0 nth print nl    // 10
	2 nth print nl        // 30
}
```

`append` returns the modified array, so you can chain appends or reassign with `->`.

## Visiting every element

`each` runs a quotation with each element on top of the stack. It works for any element type:

```qd
fn main() {
	[10 20 30] fn { print " " print } each nl     // 10 20 30
	[1.5 2.5] fn { 2.0 * print " " print } each nl  // 3 5
	["apple" "banana"] fn { print " " print } each nl  // "apple banana"
}
```

## Working on whole arrays

Three more combinators work on arrays. Like `each`, they take the array and a quotation, and need
no index.

### map - change every element

`map` makes a new array of what the quotation leaves for each element:

```qd
fn main() {
	[1 2 3] fn { dup * } map print nl     // [1 4 9]
	["a" "bbb"] fn { len } map print nl   // [1 3]
}
```

### filter - keep some elements

`filter` makes a new array of the elements for which the quotation leaves a true flag:

```qd
fn main() {
	[1 2 -3 -4 5] fn { 0 > } filter print nl  // [1 2 5]
}
```

### fold - combine the elements into one value

`fold` takes a starting value as well. The quotation runs with the result so far and the next
element, and leaves the new result:

```qd
fn main() {
	[1 2 3 4] 0 fn { + } fold print nl  // 10
	[1 2 3 4] 1 fn { * } fold print nl  // 24
}
```

The quotations of `map` and `filter` see one element and nothing else on the stack, and that of
`fold` sees two values. If one needs another value, bind that value to a local first, as `count_of`
does below.

## Typed array parameters

Use `[]T` to declare the element type in function signatures:

```qd
fn total(arr:[]i64 -- sum:i64) {
	0 fn { + } fold
}

fn print_names(arr:[]str -- ) {
	fn { print nl } each
}
```

The compiler checks that you pass the right array type and that `nth` returns the correct element type.

## Array operations

### Sum

```qd
fn sum(arr:[]i64 -- total:i64) {
	0 fn { + } fold
}

fn main() {
	[1 2 3 4 5] sum print nl  // 15
}
```

### Find maximum

Start from the first element, and keep the larger of two each time:

```qd
fn larger(a:i64 b:i64 -- c:i64) {
	dup2 < if { nip } else { drop }
}

fn max(arr:[]i64 -- result:i64) {
	dup 0 nth fn { larger } fold
}

fn main() {
	[3 1 4 1 5 9 2 6] max print nl  // 9
}
```

An empty array has no first element, so `max` must be given at least one.

### Count matches

Keep the ones that match, and ask how many there are:

```qd
fn count_of(arr:[]i64 value:i64 -- count:i64) {
	-> value
	fn { value == } filter len
}

fn main() {
	[1 2 1 3 1 4 1] 1 count_of print nl  // 4
}
```

### Several steps

Each step leaves an array for the next, so they read as a pipeline:

```qd
fn main() {
	// The sum of the squares of the even numbers
	[1 2 3 4 5 6]
	fn { 2 % 0 == } filter  // [2 4 6]
	fn { dup * } map        // [4 16 36]
	0 fn { + } fold
	print nl                // 56
}
```

## Copying arrays

Arrays are references: `dup` and `->` give another name for the same array, not another array. Use
`clone` to get a copy:

```qd
fn main() {
	[1 2 3] -> original
	original clone -> copied

	// Modifying the copy doesn't affect the original
	copied 0 99 set
	original print nl  // [1 2 3]
	copied print nl    // [99 2 3]
}
```

The copy is shallow: if the elements are arrays or structs themselves, both arrays refer to the
same ones.

`map` and `filter` always make a new array, so there is no need to `clone` before them.

## Building an array

Start with an empty array and `append` to it. Here `times` repeats the append:

```qd
fn filled(n:i64 value:i64 -- arr:[]i64) {
	-> value
	[]i64 swap fn { value append } times
}

fn main() {
	5 42 filled print nl  // [42 42 42 42 42]
}
```

## When the index matters

Sometimes the position is part of the problem, and then an indexed `for` loop is the right tool.
Here each element is set from its position:

```qd
fn main() {
	[5]i64
	0 over len 1 for i {
		dup i i i * set
	}
	print nl  // [0 1 4 9 16]
}
```

Reversing an array in place swaps the element at `i` with the one equally far from the end:

```qd
// Reads both elements before it stores either
fn swap_at(arr:[]i64 i:i64 j:i64 -- ) {
	-> j -> i -> arr
	arr i arr j nth
	arr j arr i nth
	set set
}

fn reverse(arr:[]i64 -- ) {
	-> arr
	0 arr len 2 / 1 for i {
		arr i arr len 1 - i - swap_at
	}
}

fn main() {
	[1 2 3 4 5] dup reverse print nl  // [5 4 3 2 1]
}
```

The names are worth it here: the array and both positions are each needed several times.

## What's next?

Learn about [Structs](structs.md) to create custom data types.
