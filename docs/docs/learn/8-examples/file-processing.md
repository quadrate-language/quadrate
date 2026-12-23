# Example: file processing

Working with files in Quadrate.

## Reading a file

The simplest way to read a file is with `io::read_file`:

```qd
use io

fn main() {
	"/etc/hostname" io::read_file switch {
		Ok { "Hostname: " print print }
		_ { drop err drop drop "Could not read file" print nl }
	}
}
```

## Writing a file

Use `io::write_file` to write string contents:

```qd
use io

fn main() {
	"/tmp/hello.txt" "Hello, World!\n" io::write_file switch {
		Ok { "File written successfully" print nl }
		_ { err drop drop "Failed to write file" print nl }
	}
}
```

## Reading with low-level API

For more control, use `io::open`, `io::read` and the rest. Inside a fallible function, call
them with `?`, so a failure is passed on to the caller and the defers still run:

<!-- doccheck: compile-only reads a file that only exists on the reader's machine -->
```qd
use io
use mem

fn read_file(path:str -- content:str)! {
	io::Read io::open? -> file
	defer { file io::close }

	file 0 io::SeekEnd io::seek? -> size
	file 0 io::SeekSet io::seek? drop

	size mem::alloc? -> buf
	defer { buf mem::free }

	file buf size io::read? -> bytes_read
	buf bytes_read mem::to_string
}

fn main() {
	"test.txt" read_file switch {
		Ok { "File contents:" print nl print nl }
		_ { drop err drop drop "Could not read file" print nl }
	}
}
```

## Writing with low-level API

```qd
use io
use mem

fn write_file(path:str content:str -- )! {
	swap io::Write io::open? -> file
	defer { file io::close }

	mem::from_string -> size -> buf
	defer { buf mem::free }

	file buf size io::write? drop
}

fn main() {
	"output.txt" "Hello, World!\n" write_file switch {
		Ok { "File written successfully" print nl }
		_ { err drop drop "Failed to write file" print nl }
	}
}
```

## Line-by-line processing

```qd
use io
use strings

// Prints a line after its number, and leaves the number of the next one
fn process_line(num:i64 line:str -- next:i64) {
	over print ": " print print nl
	++
}

fn main() {
	"data.txt" io::read_file switch {
		Ok {
			1 swap strings::lines! fn { process_line } each
			drop
		}
		_ { drop err drop drop "Could not read file" print nl }
	}
}
```

`strings::lines` splits on `\n`, so a file that ends in a newline, as most do, gives one
more, empty, line at the end.

The line number starts at 1 under the array of lines, and `each` carries it from one line to the
next.

## Word count

<!-- doccheck: compile-only reads a file that only exists on the reader's machine -->
```qd
use io
use strings

fn count_words(text:str -- words:i64)! {
	strings::words? len
}

fn count_lines(text:str -- lines:i64)! {
	strings::lines? len
}

fn count_file(path:str -- words:i64 lines:i64 chars:i64)! {
	io::read_file?
	dup count_words? swap
	dup count_lines? swap
	len
}

fn show(label:str count:i64 -- ) {
	swap print print nl
}

fn main() {
	"document.txt" count_file switch {
		Ok {
			"Chars: " swap show
			"Lines: " swap show
			"Words: " swap show
		}
		_ { drop2 drop err drop2 "Could not count" print nl }
	}
}
```

Each count is a word of its own. `count_file` keeps the text on top while the results collect under
it: `dup count_words? swap` leaves the number of words with the text above it, ready for the next
count. This is what `keep` does, written out, because a quotation cannot contain `?`.

## Copy file

<!-- doccheck: compile-only reads a file that only exists on the reader's machine -->
```qd
use io
use mem

const BufferSize = 4096

fn copy_file(src:str dst:str -- total:i64)! {
	swap io::ReadBinary io::open? -> src_file
	defer { src_file io::close }

	io::WriteBinary io::open? -> dst_file
	defer { dst_file io::close }

	BufferSize mem::alloc? -> buf
	defer { buf mem::free }

	0
	loop {
		src_file buf BufferSize io::read? -> bytes_read
		bytes_read 0 == if { break }
		dst_file buf bytes_read io::write? drop
		bytes_read +
	}
}

fn main() {
	"input.txt" "output.txt" copy_file switch {
		Ok { "Copied " print print " bytes" print nl }
		_ { drop err drop drop "Copy failed" print nl }
	}
}
```

## Key concepts

1. **Fallible functions** - Mark with `!` after the signature; inside one, call other fallible functions with `?` to pass their errors to the caller
2. **defer for cleanup** - Files and buffers are cleaned up on return, on a panic and on `?`; only a `!` abort skips the defers
3. **Error handling** - Use `switch { Ok { } _ { } }` to handle success/failure
4. **High-level vs low-level** - Use `io::read_file`/`io::write_file` for simple cases

## What's next?

Learn about [User Input](user-input.md) to build interactive programs.
