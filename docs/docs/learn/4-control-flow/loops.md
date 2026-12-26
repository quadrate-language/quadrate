# Loops

Most repetition in Quadrate needs no loop statement: `times` and `each` from
[Combinators](../2-stack/combinators.md) do it. For the rest there are `for`, which counts, and
`loop`, which runs until you leave it.

| To | Use |
|----|-----|
| repeat something a number of times | `times` |
| visit every element of an array | `each` |
| search an array | `any`, `all`, `find`, `index` |
| count, and use the number | `for` |
| go on until something happens | `loop` |

## times - repeat

```qd
fn main() {
	3 fn { "tick " print } times nl  // "tick tick tick"
}
```

What is under the count is carried from one run to the next:

```qd
fn power(base:i64 exponent:i64 -- result:i64) {
	-> Exponent -> Base
	1 Exponent fn { Base * } times
}

fn main() {
	2 10 power print nl  // 1024
}
```

`Base` is a local because the quotation needs it on every run, when the result is on top of the
stack.

## each - every element

`each` runs a quotation with each element of an array on top:

```qd
fn main() {
	[1 2 3 4 5] fn { print " " print } each nl
	// Output: 1 2 3 4 5
}
```

### Building a result

Put a starting value under the array, and let each run update it:

```qd
fn sum_array(arr:[]i64 -- total:i64) {
	0 swap fn { + } each
}

fn count_positive(arr:[]i64 -- count:i64) {
	0 swap fn { 0 > if { 1 + } } each
}

fn main() {
	[1 2 3 4 5] sum_array print nl      // 15
	[3 -1 4 -1 5] count_positive print nl  // 3
}
```

[Arrays](../5-data-structures/arrays.md) shows `fold`, `filter` and `map`, which say this more
directly still.

## Searching

`any` tells whether some element passes a test, and `index` where the first one is, or `-1`. The
quotation takes one element and leaves a flag. Both stop at the first element that passes:

```qd
fn contains(arr:[]i64 value:i64 -- found:i64) {
	-> Value
	fn { Value == } any
}

fn main() {
	[1 2 3 4 5] 3 contains print nl     // 1
	[1 2 3 4 5] 9 contains print nl     // 0
	[5 8 13 21] fn { 10 > } index print nl  // 2
}
```

## for loops

`for` counts through a range and gives you the number:

```qd
fn main() {
	0 5 1 for i {
		i print nl
	}
	// Output: 0 1 2 3 4, one per line
}
```

The syntax is `start end step for <iterator> { body }`:

- **start** - Initial value (inclusive)
- **end** - Final value (exclusive)
- **step** - Increment per iteration
- **iterator** - A named variable (e.g., `i`) that holds the current value and is accessible inside the loop body

The range is `[start, end)` - includes start, excludes end.

Use it when the body needs the number. If the body never mentions `i`, you want `times`.

## for with step

Specify a custom step:

```qd
fn main() {
	0 10 2 for i {
		i print nl
	}
	// Output: 0 2 4 6 8, one per line
}
```

## Counting down

Use negative step:

```qd
fn main() {
	5 0 -1 for i {
		i print nl
	}
	// Output: 5 4 3 2 1, one per line
}
```

The step cannot be 0: a literal 0 is a compile error, and a computed one a fatal error.

## Counting in fractions

The bounds are integers or floats. If any of the three is a float, so is the iterator:

```qd
fn main() {
	0 2 0.5 for x {
		x print nl
	}
	// Output: 0 0.5 1 1.5, one per line
}
```

## for with an accumulator

As with `times` and `each`, a value under the range is carried along:

```qd
fn sum_to_n(n:i64 -- sum:i64) {
	0 1 rot ++ 1 for i {    // [0] under the range 1 to n+1
		i +
	}
}

fn main() {
	10 sum_to_n print nl  // 55
}
```

## for over an array

When the position matters as well as the element, count through the positions. `len` gives the
number of elements and `nth` the element at a position, starting from 0:

```qd
fn main() {
	["gold" "silver" "bronze"]
	0 over len 1 for i {
		i 1 + print ": " print
		dup i nth print nl
	}
	drop
	// Output:
	// 1: gold
	// 2: silver
	// 3: bronze
}
```

The array stays on the stack under the loop, and `dup i nth` reads one element of it. When only
the element matters, use `each`: it has no index to get wrong.

## loop - infinite loop

Use `loop` with `break`:

```qd
fn main() {
	0
	loop {
		dup print nl
		++
		dup 5 >= if {
			break
		}
	}
	drop
	// Output: 0 1 2 3 4, one per line
}
```

## while and until - conditional exits

Inside a `loop`, `while` takes a flag and leaves the loop when it is false:

```qd
fn main() {
	0
	loop {
		dup 5 < while
		dup print nl
		1 +
	}
	drop
	// Output: 0 1 2 3 4, one per line
}
```

`until` is the same with the flag the other way round: it leaves when the flag is true. Pick
whichever lets you write the condition without `not`.

Where you put the word decides the shape of the loop. At the top the body may run no times; at
the bottom it runs at least once:

```qd
fn main() {
	0
	loop {
		1 +
		dup 3 >= until
	}
	print nl
	// Output: 3
}
```

In the middle, the loop leaves between the two halves of an iteration:

```qd
fn main() {
	0
	loop {
		1 +
		dup 4 == until    // the line below does not run on the last pass
		dup print nl
	}
	drop
	// Output: 1 2 3, one per line
}
```

Both are just a conditional `break`, so they also work in a `for`, and they leave the innermost
loop. Since the condition is simply what comes before the word, a value waiting on the stack
under the loop is left alone:

```qd
fn main() {
	42                     // still there after the loop
	0
	loop {
		dup 3 < while
		1 +
	}
	drop
	print nl
	// Output: 42
}
```

## break - exit loop

Exit immediately:

```qd
fn main() {
	0 10 1 for i {
		i 5 == if {
			break
		}
		i print nl
	}
	// Output: 0 1 2 3 4, one per line
}
```

## continue - skip iteration

Skip to next iteration:

```qd
fn main() {
	0 10 1 for i {
		i 2 % 0 == if {
			continue
		}
		i print nl
	}
	// Output: 1 3 5 7 9, one per line (odd numbers only)
}
```

`break` and `continue` belong to `for` and `loop`. A quotation run by `times` or `each` cannot
leave the combinator early, so when you need to stop halfway, use a loop or one of the searching
words.

## Nested loops

Loops can be nested:

```qd
fn main() {
	1 4 1 for i {
		1 4 1 for j {
			i print " * " print j print " = " print
			i j * print nl
		}
	}
}
```

## What's next?

Learn about [Switch Statements](switch.md) for multi-way branching.
