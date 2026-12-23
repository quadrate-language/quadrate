# Conditionals

Control the flow of your program with `if` and `else`.

## The if statement

Execute code when a condition is true:

```qd
fn main() {
	5 3 > if {
		"5 is greater than 3" print nl
	}
}
```

The `if` pops a value from the stack. If non-zero (true), it executes the block.

## if-else

Handle both cases:

```qd
fn main() {
	10 dup 5 > if {
		print " is greater than 5" print nl
	} else {
		print " is 5 or less" print nl
	}
}
```

## Conditional expressions

`if` works on the values already on the stack:

```qd
fn abs(x:i64 -- result:i64) {
	dup 0 < if {
		neg
	}
}

fn main() {
	-5 abs print nl  // 5
	7 abs print nl   // 7
}
```

Both branches must leave the same number of values on the stack, and an `if` without `else`
must leave as many as it found.

## Combining conditions

Use the logical operators `and`, `or` and `not`. Give a combined condition a name of its own and
the `if` reads like a sentence:

```qd
// AND: both must be true. The age is under the flag, so dip tests it there
fn can_enter(age:i64 has_id:i64 -- yes:i64) {
	fn { 18 >= } dip and
}

// OR: either can be true. bi asks two questions about one age
fn half_price(age:i64 -- yes:i64) {
	fn { 18 < } fn { 65 >= } bi or
}

fn main() {
	18 true can_enter if {
		"Can enter" print nl      // "Can enter"
	}

	70 half_price if {
		"Half price" print nl     // "Half price"
	}

	// NOT: invert condition
	16 true can_enter not if {
		"Cannot enter" print nl   // "Cannot enter"
	}
}
```

## Comparison operators

| Operator | Meaning |
|----------|---------|
| `==` | Equal |
| `!=` | Not equal |
| `<` | Less than |
| `<=` | Less or equal |
| `>` | Greater than |
| `>=` | Greater or equal |

```qd
fn main() {
	5 5 == if { 
		"equal" print nl
	}
	5 3 != if {
		"not equal" print nl
	}
	3 5 < if {
		"less than" print nl
	}
}
```

## Common patterns

### Guard clauses

Handle edge cases first with `if`/`else`:

```qd
fn process(x:i64 -- result:i64) {
	dup 0 < if {
		drop 0         // Return 0 for invalid input
	} else {
		dup *          // Normal processing
	}
}
```

### Default values

```qd
fn get_or_default(value:i64 default:i64 -- result:i64) {
	over 0 == if {
		nip
	} else {
		drop
	}
}
```

### Range checking

```qd
fn is_valid_age(age:i64 -- valid:i64) {
	fn { 0 >= } fn { 150 <= } bi and
}

fn main() {
	25 is_valid_age print nl   // 1 (true)
	-5 is_valid_age print nl   // 0 (false)
	200 is_valid_age print nl  // 0 (false)
}
```

## What's next?

Learn about [Loops](loops.md) to repeat operations, or [Switch](switch.md) for multi-way branching.
