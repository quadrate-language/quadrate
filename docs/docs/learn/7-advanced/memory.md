# Memory management

Quadrate provides manual memory management through the `mem` module.

## The mem module

```qd
use mem
```

The `mem` module provides functions for allocating, freeing, and manipulating memory.

## Allocating memory

Use `mem::alloc` to allocate bytes:

```qd
use mem

fn main() {
	1024 mem::alloc! -> Buf  // Allocate 1024 bytes
	defer {
		Buf mem::free  // Free when function exits
	}

	// Use buffer...
}
```

Always pair `alloc` with `free`. Use `defer` to ensure cleanup.

## Reading and writing memory

### Write byte

```qd
use mem

fn main() {
	10 mem::alloc!

	65 over 0 mem::set_byte  // Write 'A' at offset 0
	66 over 1 mem::set_byte  // Write 'B' at offset 1

	dup 0 mem::get_byte print nl  // 65
	dup 1 mem::get_byte print nl  // 66

	mem::free
}
```

### Write integers

```qd
use mem

fn main() {
	8 mem::alloc!

	42 over 0 mem::set_i64
	dup 0 mem::get_i64 print nl  // 42

	mem::free
}
```

## Memory copy

Copy memory between buffers:

```qd
use mem

fn main() {
	10 mem::alloc! -> Src
	10 mem::alloc! -> Dst
	defer {
		Src mem::free Dst mem::free
	}

	// Fill source
	0 10 1 for i {
		i Src i mem::set_byte
	}

	// Copy to destination
	Dst Src 10 mem::copy

	// Verify
	Dst 5 mem::get_byte print nl  // 5
}
```

## Memory fill

Fill memory with a value:

```qd
use mem

fn main() {
	100 mem::alloc! -> Buf
	defer {
		Buf mem::free
	}

	0 Buf 100 mem::fill  // Zero all bytes

	Buf 50 mem::get_byte print nl  // 0
}
```

## Resizing memory

Use `mem::realloc` to resize:

```qd
use mem

fn main() {
	10 mem::alloc!

	// Grow buffer
	100 mem::realloc!

	// Use larger buffer...

	mem::free
}
```

## Common patterns

### Dynamic string buffer

```qd
use mem

struct StringBuffer {
	data:ptr
	len:i64
	capacity:i64
}

fn sb_new(capacity:i64 -- sb:StringBuffer) {
	-> Capacity
	Capacity mem::alloc! -> Data
	StringBuffer {
		data = Data
		len = 0
		capacity = Capacity
	}
}

fn sb_free(sb:StringBuffer -- ) {
	<<data mem::free
}

fn sb_append_byte(sb:StringBuffer byte:i64 -- ) {
	-> Byte -> Sb
	Sb <<len Sb <<capacity >= if {
		// Need to grow
		Sb  Sb <<data Sb <<capacity 2 * mem::realloc!  >>data drop
		Sb  Sb <<capacity 2 *  >>capacity drop
	}
	Byte Sb <<data Sb <<len mem::set_byte
	Sb  Sb <<len 1 +  >>len drop
}

fn main() {
	16 sb_new -> Sb
	defer {
		Sb sb_free
	}

	// Append "Hello"
	Sb 72 sb_append_byte   // H
	Sb 101 sb_append_byte  // e
	Sb 108 sb_append_byte  // l
	Sb 108 sb_append_byte  // l
	Sb 111 sb_append_byte  // o

	// Print length and contents
	"len: " print Sb <<len print nl
	Sb <<data Sb <<len mem::to_string print nl  // "Hello"
}
```

### Memory pool

```qd
use mem

struct Pool {
	memory:ptr
	size:i64
	used:i64
}

fn pool_new(size:i64 -- pool:Pool) {
	-> Size
	Size mem::alloc! -> Memory
	Pool {
		memory = Memory
		size = Size
		used = 0
	}
}

fn pool_alloc(pool:Pool bytes:i64 -- offset:i64) {
	-> Bytes -> MemPool
	MemPool <<used Bytes + MemPool <<size <= if {
		MemPool <<used
		MemPool MemPool <<used Bytes + >>used drop
	} else {
		-1  // Out of memory
	}
}

fn pool_reset(pool:Pool -- ) {
	0 >>used drop
}

fn pool_free(pool:Pool -- ) {
	<<memory mem::free
}

fn main() {
	1024 pool_new -> MemPool
	defer {
		MemPool pool_free
	}

	// Allocate from pool (returns offset)
	MemPool 100 pool_alloc -> Off1
	MemPool 200 pool_alloc -> Off2

	"off1: " print Off1 print nl          // "off1: 0"
	"off2: " print Off2 print nl          // "off2: 100"
	"pool used: " print MemPool <<used print nl  // "pool used: 300"

	// Write to allocated regions
	42 MemPool <<memory Off1 mem::set_i64
	99 MemPool <<memory Off2 mem::set_i64

	// Read back
	MemPool <<memory Off1 mem::get_i64 print nl  // 42
	MemPool <<memory Off2 mem::get_i64 print nl  // 99

	// Reset pool for reuse
	MemPool pool_reset
	"after reset: " print MemPool <<used print nl  // "after reset: 0"
}
```

## What's next?

Learn about [FFI (C Interop)](ffi.md) to call C functions from Quadrate.
