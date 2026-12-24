# Thinking in stack-based

If you're coming from C, Python, Go, or JavaScript, Quadrate will feel backwards
at first. This guide shows how to translate your mental model so code stops
looking alien. It uses the stack words, combinators and locals from the previous
pages, and gives a first look at things that get their own chapter later.

## The core shift: arguments come before the call

In most languages, you write the function name first and pass arguments in
parentheses:

```python
# Python
add(3, 4)
print(add(3, 4))
```

In Quadrate, arguments are pushed onto the stack *first*, then the function
consumes them:

```qd
// Quadrate
3 4 +           // push 3, push 4, add them
3 4 + print     // push 3, push 4, add, print
```

Read Quadrate code **left to right** as a sequence of stack operations. There
are no nested parentheses to untangle.

## Translating common patterns

### Variable assignment

```c
// C
int x = 42;
int y = x * 2;
```

The direct translation computes each value first, then binds it with `->`:

```qd
42 -> X
X 2 * -> Y
```

But most variables in other languages exist only to carry a value to the next
line. On the stack it is already there, so usually you need no name at all:
`42 2 *` leaves the same result.

### If/else

```python
# Python
if x > 10:
    print("big")
else:
    print("small")
```

The condition is computed first, then `if` pops it and branches
([Conditionals](../4-control-flow/conditionals.md) has the details):

```qd
X 10 > if {
    "big" print nl
} else {
    "small" print nl
}
```

### Function calls with multiple arguments

```go
// Go
result := clamp(value, 0, 100)
```

Push args, then call:

```qd
Value 0 100 clamp
```

### Method calls

```python
# Python
text = "hello".upper()
```

The receiver comes first, then the function. `strings::upper` is the function
`upper` from the module `strings` ([Modules](../3-functions/modules.md)):

```qd
"hello" strings::upper
```

### Chained method calls

```python
# Python
result = " hello ".strip().upper()
```

Each call consumes the previous result and produces a new one. Chains read
left-to-right like a pipeline:

```qd
" hello " strings::trim strings::upper
```

### Conditional expressions

```rust
// Rust
let color = if x > 0 { "positive" } else { "negative" };
```

`if` can leave a value on the stack:

```qd
X 0 > if { "positive" } else { "negative" }
```

## Reading the stack

When you're confused, track what's on the stack at each step:

```qd
use math

fn hypot(a:f64 b:f64 -- result:f64) {
	                    // Stack: [a, b]
	fn { dup * } both   // Stack: [a*a, b*b]
	+                   // Stack: [a*a + b*b]
	math::sqrt          // Stack: [sqrt(a*a + b*b)]
}
```

The comment format `// Stack: [...]` is a convention used throughout the
stdlib. It documents the stack state after each line.

## When you lose track

If you find yourself tracking "which value is which" in a long chain, the chain
is doing too much. Work through these in order.

### 1. Factor into small words

Take a function that turns a temperature in Fahrenheit into a rounded number of
degrees Celsius and prints it. Each step is a word:

```qd
use math

fn celsius(fahrenheit:f64 -- c:f64) {
	32.0 - 5.0 * 9.0 /
}

fn show_degrees(c:f64 -- ) {
	math::round print " C" print nl
}

fn main() {
	212.0 celsius show_degrees  // 100 C
	70.0 celsius show_degrees   // 21 C
}
```

Inside each word there is one value to think about, and its name is in the
signature. In the caller, the names of the words tell the story.

### 2. Use a combinator

Many variables exist for a reason that has a combinator:

| You want to | Instead of a variable |
|-------------|-----------------------|
| use a value again after a calculation | `keep` |
| calculate two things from one value | `bi` |
| do the same to two values | `both` |
| work on a value that is not on top | `dip` |
| repeat something | `times` |
| visit every element of an array | `each` |

```python
# Python
low = x * 90 / 100
high = x * 110 / 100
```

```qd
fn margins(x:i64 -- low:i64 high:i64) {
	fn { 90 * 100 / } fn { 110 * 100 / } bi
}
```

### 3. Name what is left

Some code has several values that are each used more than once, in an order of
their own. That is where locals earn their place:

```qd
use math

fn distance(x1:f64 y1:f64 x2:f64 y2:f64 -- d:f64) {
	-> Y2 -> X2 -> Y1 -> X1
	X2 X1 -  Y2 Y1 -
	fn { dup * } both + math::sqrt
}
```

Even here the names only feed the subtractions. Once the two differences are on
the stack, a combinator does the rest.

## A worked example

Translate this Python function to Quadrate:

```python
# Python
def average_of_squares(nums):
    total = 0
    for n in nums:
        total += n * n
    return total / len(nums)
```

Two separate things happen here: a sum, and a division by the length. So write
two words. (`[]i64` is the type of an array of integers, `len` gives its number
of elements, and `cast<f64>` converts an integer to a float.)

```qd
fn sum_of_squares(nums:[]i64 -- total:i64) {
	0 swap fn { dup * + } each
}

fn average_of_squares(nums:[]i64 -- result:f64) {
	fn { sum_of_squares } fn { len } bi
	fn { cast<f64> } both /
}

fn main() {
	[1 2 3 4] average_of_squares print nl  // 7.5
}
```

Walkthrough:

- `0 swap` puts the running total under the array: `[0, nums]`
- `fn { dup * + } each` runs with each element on top of the total. `dup *`
  squares the element and `+` adds it
- `fn { sum_of_squares } fn { len } bi` gets two results from the one array:
  `[total, length]`
- `fn { cast<f64> } both` converts them both, and `/` divides

The Python version has three names: `nums`, `total` and `n`. Here `nums` and
`total` only document the signatures, and `n` is gone. So is the loop: there is
no index and no array bound to a name to read elements from.

## The key insight

**Stack-based code is a pipeline, not a tree.** Most languages build a tree of
nested expressions; Quadrate builds a linear pipeline of operations that push
and pop values. Once the mental model clicks, reading becomes easier because
there's no structure to parse -- just follow the flow.

The biggest hurdle is *writing* at first, not *reading*. When writing, you
think bottom-up ("what do I need on the stack before calling `+`?"), which
feels unnatural until it becomes habit.

## What's next?

Now let's learn about [Values and Types](../1-basics/values-types.md).
