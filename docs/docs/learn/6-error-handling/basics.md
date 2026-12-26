# Error handling basics

Quadrate has a robust error handling system built around **fallible functions**.

## Fallible functions

A fallible function is one that might fail. Mark it with `!` after the signature:

<!-- doccheck: skip signature shown with its body elided -->
```qd
fn divide(a:i64 b:i64 -- result:i64)! {
	// This function can fail
}
```

The `!` tells the compiler this function can return an error.

## Signaling errors with panic

Use the `panic` instruction to signal an error:

```qd
fn divide(a:i64 b:i64 -- result:i64)! {
	dup 0 == if {
		"division by zero" -1 panic
	}
	/
}
```

The `panic` instruction takes (in push order):

1. An error message (string)
2. An error code (integer)

## Handling errors

A fallible call leaves its outputs and then a **status**: `Ok` (0) when it succeeded, the error
code when it failed. `ok` turns the status into a flag for `if`, and `fail` into the opposite one:

```qd
fn divide(a:i64 b:i64 -- result:i64)! {
	dup 0 == if {
		"division by zero" -1 panic
	}
	/
}

fn main() {
	10 2 divide ok if {
		// Success: the result is on the stack
		"Result: " print print nl
	} else {
		// Failure: the result is a placeholder 0, which nothing wants
		drop
		"Division failed!" print nl
	}
}
```

An `if` straight after the call, without `ok` or `fail`, is a compile error: the status is 0 on
success, so it would take its first arm when the call failed. So is `when` or `unless` with the
bare status as its condition: write `ok fn { ... } when`. You can also handle the error with
`switch` (below), use `!` to abort, or `?` to propagate.

## How it works

A fallible call leaves the same shape whichever way it went:

- **Success**: the function's outputs, then `Ok` (0)
- **Failure**: a zero value in place of each output (`0`, `0.0`, `""`, `null`), then the error code

The arm that does not use the outputs drops them. Because the status is an ordinary value, it can
also be kept and tested later:

```qd
fn divide(a:i64 b:i64 -- result:i64)! {
	dup 0 == if {
		"division by zero" -1 panic
	}
	/
}

fn main() {
	10 0 divide -> Status -> Q
	Status ok if { Q print nl } else { "failed with code " print Status print nl }
}
```

## Complete example

```qd
fn divide(a:i64 b:i64 -- result:i64)! {
	dup 0 == if {
		"division by zero" -1 panic
	}
	/
}

fn main() {
	// This will fail
	1 0 divide ok if {
		"1 / 0 = " print print nl
	} else {
		drop
		"Error: Cannot divide by zero!" print nl
	}

	// This will succeed
	10 2 divide ok if {
		"10 / 2 = " print print nl
	} else {
		drop
		"Unexpected error" print nl
	}
}
```

Output:
```
Error: Cannot divide by zero!
10 / 2 = 5
```

## Aborting on error with `!`

Call a fallible function with `!` to abort the program on error:

<!-- doccheck: continues -->
```qd
fn divide_and_double(a:i64 b:i64 -- result:i64)! {
	divide!  // Aborts if divide fails
	2 *
}
```

**Warning**: If `divide` fails, the program will panic. Only use `!` when you're certain the call won't fail.

## Propagating errors with `?`

Call a fallible function with `?` to automatically propagate errors to the caller. The enclosing function must itself be fallible:

<!-- doccheck: continues -->
```qd
fn divide_and_double(a:i64 b:i64 -- result:i64)! {
	divide?  // If divide fails, return the error to our caller
	2 *
}
```

This is equivalent to the more verbose:

<!-- doccheck: continues -->
```qd
fn divide_and_double(a:i64 b:i64 -- result:i64)! {
	divide switch {
		Ok { }
		_ { drop err panic }
	}
	2 *
}
```

The `?` operator is useful when you want to let the caller handle the error instead of handling it locally. Errors chain naturally:

<!-- doccheck: skip pattern sketch: step1, step2 and step3 stand for a program's own fallible words -->
```qd
fn pipeline(x:i64 -- result:i64)! {
	step1?     // propagates step1 errors
	step2?     // propagates step2 errors
	step3?     // propagates step3 errors
}
```

**Note**: `?` can only be used inside a fallible function (one marked with `!`). Using `?` in a non-fallible function is a compile error.

## Stack behavior

Both arms start with the function's outputs on the stack. On failure they are zero values, one
per output, so a failure arm drops as many values as the function has outputs.

```qd
fn get_two( -- a:i64 b:i64)! {
	"failed" 1 panic
}

fn main() {
	get_two ok if {
		// Success: the outputs are on the stack
		swap print nl print nl
	} else {
		// Failure: two zero placeholders, one per output
		drop drop
		"Function failed" print nl
	}
}
```

## Standard library errors

Many standard library functions are fallible:

```qd
use io

fn main() {
	"test.txt" io::Read io::open switch {
		Ok {
			"File opened" print nl
			io::close
		}
		_ {
			drop
			"Could not open file" print nl
		}
	}
}
```

## Retrieving error information

Use the `err` instruction to retrieve the error message and code:

```qd
fn divide(a:i64 b:i64 -- result:i64)! {
	dup 0 == if {
		"division by zero" 42 panic
	}
	/
}

fn main() {
	10 0 divide ok if {
		print nl
	} else {
		drop
		err -> Code -> Msg
		"Error: " print Msg print " (code " print Code print ")" print nl
	}
}
```

Output:
```
Error: division by zero (code 42)
```

The `err` instruction pushes `(-- msg code)`:
- `msg`: The error message string
- `code`: The error code integer (on top)

This is useful with `switch` to handle different error codes:

```qd
fn some_operation( -- result:i64)! {
	"something went wrong" 2 panic
}

fn main() {
	some_operation ok if {
		// Success
		drop
	} else {
		drop
		err switch {
			1 {
				drop "File not found" print nl
			}
			2 {
				drop "Permission denied" print nl
			}
			_ {
				"Unknown error: " print print nl
			}
		}
	}
}
```

## Using switch for error handling

Instead of `if`/`else`, you can use `switch` with `Ok` and `Err` to handle fallible calls:

```qd
use io

fn main() {
	"test.txt" io::Read io::open switch {
		Ok {
			"File opened" print nl
			io::close
		}
		_ {
			drop
			"Could not open file" print nl
		}
	}
}
```

`switch` reads the status directly: `Ok` (0) is the success arm, and a specific error code, or
`_` for any of them, is a failure arm. Every arm starts with the call's outputs, so the failure
arms drop them.

To inspect the error details, use `err` in the error branch:

```qd
"missing.txt" io::read_file switch {
	Ok {
		print nl
	}
	_ {
		drop
		err -> Code -> Msg
		"Error: " print Msg print " (code " print Code print ")" print nl
	}
}
```

`switch` is the natural choice when different error codes need different handling; `ok if` when
only success or failure matters.

## Keeping an error: the `error` module

`err` hands back two loose values and empties the channel as it is read, so what you get is a
pair you cannot keep together. That is enough to print a failure and move on, and not enough to
store one, return one, collect several, or say where a failure happened on the way past.

`error::last` reads the same thing as one value:

```qd
use error

fn divide(a:i64 b:i64 -- result:i64)! {
	dup 0 == if { "division by zero" 42 panic }
	/
}

fn main() {
	10 0 divide ok if {
		print nl
	} else {
		drop
		error::last "Error: " print dup <<message print " (code " print <<code print ")" print nl
	}
}
```

Output:
```
Error: division by zero (code 42)
```

Read it first in the failure arm — `err` empties the channel and the next fallible call clears
it, so `error::last` has to run before anything else that can fail.

Because it is an ordinary value it outlives the arm, which is what the two loose values could
never do. Several failures can be collected while `each` carries on:

```qd
use error

fn divide(a:i64 b:i64 -- result:i64)! {
	dup 0 == if { "division by zero" 42 panic }
	/
}

fn main() {
	[] [0 2 0]    // the errors so far, under the divisors
	fn {
		100 swap divide ok if {
			drop
		} else {
			drop
			error::last append
		}
	} each
	dup len print nl
	0 nth <<message print nl
}
```

### Saying where it happened

A frame that catches a failure usually knows something the frame that raised it did not.
`wrap` adds that context: the message reads "context: original", the code is the original's — so
a caller matching on it in a `switch` still matches — and `cause` holds the error that was
wrapped.

```qd
use error

fn main() {
	"no such file" 2 error::new "cannot load the config" wrap
	dup <<message print nl
	dup <<code print nl
	root <<message print nl
}
```

Output:
```
cannot load the config: no such file
2
no such file
```

To pass a wrapped error on, re-raise it with the `panic` that was already there — the compiler
reads `panic` as diverging, so the arm needs nothing after it:

<!-- doccheck: skip pattern sketch: 'load' stands for a program's own fallible word -->
```qd
fn read_config(path:str -- text:str)! {
	load fail if {
		drop
		error::last "cannot read the config" wrap
		dup <<message swap <<code panic
	}
}
```

The message and the code cross the frame; the structured chain behind them does not, because
`panic` carries a message and a code. Within one frame the chain is intact, and `root` walks it
back to the error that actually failed.

## Key rules

1. Mark fallible functions with `!` after the signature
2. Use `"message" code panic` to signal panics
3. A bare call leaves its outputs and a status, `Ok` (0) on success and the error code on
   failure: test it with `ok if`/`fail if`, or match it with `switch`; the arm that does not use
   the outputs drops them
4. Use `err` in the error branch to retrieve error details, or `error::last` to read the same
   thing as one value you can keep, pass on, or wrap
5. Use `!` to abort on error (`func!`)
6. Use `?` to propagate errors to the caller (`func?`) — the enclosing function must be fallible
7. An `if`, `when` or `unless` on the status of a bare call is a compile error, since the status is 0 on success

## What's next?

Learn [Error Handling Patterns](patterns.md) for common scenarios.
