# Defer

The `defer` statement schedules code to run when the function exits.

## Basic usage

```qd
fn main() {
	"start" print nl

	defer {
		"cleanup" print nl
	}

	"middle" print nl
}
// Output:
// start
// middle
// cleanup
```

The deferred code runs after the function body completes.

## Guaranteed cleanup

Defers run when the function returns normally, when it panics, and when a `?` passes an error
on to the caller. They do not run when a `!` aborts the program: an abort ends the process on
the spot. Inside a fallible function, use `?` so the cleanup still happens:

```qd
use io
use mem

fn process_file(path:str -- )! {
	io::Read io::open? -> File
	defer {
		// Runs even if the read fails
		File io::close
	}

	64 mem::alloc? -> Buf
	defer { Buf mem::free }

	// Even if this fails, the file is closed and the buffer freed
	File Buf 64 io::read? drop
}
```

A `?` or `panic` inside a `defer` ends that defer; the others still run, and the function then
fails. If it was already failing, it keeps its first error code.

A `defer` in a loop body runs at the end of the iteration that reached it. It cannot `break` or
`continue` that loop, nor use `while` or `until` on it; a loop inside the `defer` may use all four.

## LIFO order

Multiple defers execute in reverse order (last in, first out):

```qd
fn main() {
	defer {
		"first" print nl
	}
	defer {
		"second" print nl
	}
	defer {
		"third" print nl
	}
}
// Output:
// third
// second
// first
```

## A defer inside a defer

It runs when the defer around it ends:

```qd
fn main() {
	defer {
		"last" print nl
	}
	defer {
		defer {
			"inner" print nl
		}
		"outer" print nl
	}
}
// Output:
// outer
// inner
// last
```

## Resource management

Use defer to manage resources:

```qd
use mem

fn with_buffer() {
	1024 mem::alloc! -> Buf
	defer {
		Buf mem::free
	}

	// Use buffer...
	// It will be freed when function exits
}
```

## Multiple resources

```qd
use io
use mem

fn copy_file(src:str dst:str -- )! {
	swap io::Read io::open? -> SrcFile
	defer { SrcFile io::close }

	io::Write io::open? -> DstFile
	defer { DstFile io::close }

	4096 mem::alloc? -> Buf
	defer { Buf mem::free }

	// Copy data...
}
```

Resources are released in reverse order of acquisition.

## Defer with variables

A defer reads variables when it runs, not when it is declared:

```qd
fn main() {
	0 -> X

	defer {
		"x = " print X print nl
	}

	42 -> X  // Changes X

	// Defer uses X's value at time of execution (42)
}
// Output: x = 42
```

## Common patterns

### Transaction

<!-- doccheck: skip pattern sketch: begin_transaction, rollback and commit stand for a program's own words -->
```qd
fn transaction()! {
	begin_transaction
	defer {
		is_error if {
			rollback
		} else {
			commit
		}
	}

	// Perform operations...
}
```

### Logging

```qd
fn traced_operation(name:str -- ) {
	-> Name
	"Entering " print Name print nl
	defer {
		"Exiting " print Name print nl
	}

	// Do work...
}
```

## Defer vs finally

Unlike try/finally in other languages, defer is simpler:

- No special syntax for try blocks
- Just add defer where you acquire a resource
- Cleanup runs on every return, panic and `?`; only a `!` abort skips it

<!-- doccheck: skip comparison sketch: open_file and close_file stand for a program's own words -->
```qd
// Other languages:
// try {
//     file = open(...)
//     ...
// } finally {
//     file.close()
// }

// Quadrate:
fn example() {
	"file.txt" open_file -> File
	defer {
		File close_file
	}
	// ... use file
}
```

## Nested functions

Defers only apply to their own function:

```qd
fn outer() {
	defer {
		"outer cleanup" print nl
	}

	inner  // inner's defers run during inner

	"outer continues" print nl
}

fn inner() {
	defer {
		"inner cleanup" print nl
	}
	"inner work" print nl
}

fn main() {
	outer
}
// Output:
// inner work
// inner cleanup
// outer continues
// outer cleanup
```

## What's next?

Learn about [Function values](function-pointers.md) for passing behaviour through your program.
