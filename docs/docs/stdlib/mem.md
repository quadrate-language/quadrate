# `use` mem

<!-- doccheck: page-context use mem -->

<!-- doccheck: page-setup 1024 mem::alloc! -> Buf -->

<!-- doccheck: page-setup 1024 mem::alloc! -> Dst -->

<!-- doccheck: page-setup 1024 mem::alloc! -> Src -->

<!-- doccheck: page-setup 1024 mem::alloc! -> OtherBuf -->

<!-- doccheck: page-setup 0 -> Idx -->

<!-- doccheck: page-setup 4 -> Len -->

<!-- doccheck: page-setup 42 -> Elem -->

<!-- doccheck: page-setup 1 mem::new_slots! -> Storage -->

Low-level memory allocation and manipulation.

SAFETY: These are unsafe operations with no bounds checking.
Improper use can cause segmentation faults and memory corruption. A null address, or a
negative size, is a runtime error.

Allocation failure is reported as ErrAlloc, so a program with something useful to do when
memory runs out can handle it like any other error. The standard library does not: its own
allocation sites use `!`, which aborts with a message naming the allocation. See
specification 11.1 -- a library function has no way to report the failure that would not make
every one of its callers fallible for a condition none of them can act on.

## Constants

| Name | Value | Description |
|------|-------|-------------|
| `AnySize` | `16` | Size in bytes of one `set_any`/`get_any` slot: eight bytes of value and eight of type tag. A container over a type parameter sizes its storage with this rather than with `sizeof<T>`, since one body has to hold every T. |
| `ErrAlloc` | `2` | Allocation failure error code |
| `ErrInvalidArg` | `3` | Invalid argument error code |

## Functions

### `fn` alloc

Allocate memory.

**Signature:** `(bytes:i64 -- address:ptr)!`

| Parameter | Type | Description |
|-----------|------|-------------|
| `bytes` | `i64` | Number of bytes to allocate |

| Output | Type | Description |
|--------|------|-------------|
| `address` | `ptr` | Allocated memory address |

| Error | Description |
|-------|-------------|
| `mem::ErrAlloc` | Allocation failed |
| `mem::ErrInvalidArg` | Invalid size (negative) |

**Example:**

```qd
1024 mem::alloc!  // Buf
```

---

### `fn` alloc_aligned

Allocate aligned memory. The returned pointer is aligned to the specified boundary. Use standard mem::free to deallocate.

**Signature:** `(alignment:i64 bytes:i64 -- address:ptr)!`

| Parameter | Type | Description |
|-----------|------|-------------|
| `alignment` | `i64` | Alignment boundary (must be power of 2, e.g., 16, 32, 64) |
| `bytes` | `i64` | Number of bytes to allocate |

| Output | Type | Description |
|--------|------|-------------|
| `address` | `ptr` | Aligned memory address |

| Error | Description |
|-------|-------------|
| `mem::ErrAlloc` | Allocation failed |
| `mem::ErrInvalidArg` | Invalid alignment or size |

**Example:**

```qd
64 1024 mem::alloc_aligned!  // 64-byte aligned buf
```

---

### `fn` clear_any

Release what the slot holds and zero it.

**Signature:** `(address:ptr offset:i64 -- )`

| Parameter | Type | Description |
|-----------|------|-------------|
| `address` | `ptr` | Base address |
| `offset` | `i64` | Byte offset from base, a multiple of AnySize |

**Example:**

```qd
Buf Idx mem::AnySize * mem::clear_any
```

---

### `fn` copy

Copy bytes between memory regions.

**Signature:** `(dst:ptr src:ptr bytes:i64 -- )`

| Parameter | Type | Description |
|-----------|------|-------------|
| `dst` | `ptr` | Destination address |
| `src` | `ptr` | Source address |
| `bytes` | `i64` | Number of bytes to copy |

**Example:**

```qd
Dst Src 100 mem::copy
```

---

### `fn` fill

Fill memory region with byte value.

**Signature:** `(value:i64 address:ptr bytes:i64 -- )`

| Parameter | Type | Description |
|-----------|------|-------------|
| `value` | `i64` | Fill value (0-255) |
| `address` | `ptr` | Base address |
| `bytes` | `i64` | Number of bytes to fill |

**Example:**

```qd
0xFF Buf 1024 mem::fill
```

---

### `fn` free

Free allocated memory.

**Signature:** `(address:ptr -- )`

| Parameter | Type | Description |
|-----------|------|-------------|
| `address` | `ptr` | Memory to free (null is safe) |

**Example:**

```qd
Buf mem::free
```

---

### `fn` from_string

Convert string to buffer.

**Signature:** `(text:str -- buffer:ptr length:i64)`

| Parameter | Type | Description |
|-----------|------|-------------|
| `text` | `str` | Source string |

| Output | Type | Description |
|--------|------|-------------|
| `buffer` | `ptr` | Allocated buffer |
| `length` | `i64` | String length |

**Example:**

```qd
"hello" mem::from_string  // Buf Len
```

---

### `fn` get_any

Read back a value stored by set_any, with the type it was stored as.

**Signature:** `(address:ptr offset:i64 -- value:any)`

| Parameter | Type | Description |
|-----------|------|-------------|
| `address` | `ptr` | Base address |
| `offset` | `i64` | Byte offset from base, a multiple of AnySize |

| Output | Type | Description |
|--------|------|-------------|
| `value` | `any` | Stored value |

**Example:**

```qd
Buf Idx mem::AnySize * mem::get_any  // Elem
```

---

### `fn` get_byte

Get a byte at offset.

**Signature:** `(address:ptr offset:i64 -- value:i64)`

| Parameter | Type | Description |
|-----------|------|-------------|
| `address` | `ptr` | Base address |
| `offset` | `i64` | Byte offset from base |

| Output | Type | Description |
|--------|------|-------------|
| `value` | `i64` | Byte value (0-255) |

**Example:**

```qd
Buf 0 mem::get_byte  // B
```

---

### `fn` get_f64

Get a 64-bit float at offset.

**Signature:** `(address:ptr offset:i64 -- value:f64)`

| Parameter | Type | Description |
|-----------|------|-------------|
| `address` | `ptr` | Base address |
| `offset` | `i64` | Byte offset from base |

| Output | Type | Description |
|--------|------|-------------|
| `value` | `f64` | Float value |

**Example:**

```qd
Buf 0 mem::get_f64  // X
```

---

### `fn` get_i16

Get a signed 16-bit integer at offset (sign-extended to i64).

**Signature:** `(address:ptr offset:i64 -- value:i64)`

---

### `fn` get_i32

Get a signed 32-bit integer at offset (sign-extended to i64).

**Signature:** `(address:ptr offset:i64 -- value:i64)`

---

### `fn` get_i64

Get a 64-bit integer at offset.

**Signature:** `(address:ptr offset:i64 -- value:i64)`

| Parameter | Type | Description |
|-----------|------|-------------|
| `address` | `ptr` | Base address |
| `offset` | `i64` | Byte offset from base |

| Output | Type | Description |
|--------|------|-------------|
| `value` | `i64` | Integer value |

**Example:**

```qd
Buf 0 mem::get_i64  // N
```

---

### `fn` get_i8

Get a signed 8-bit integer at offset (sign-extended to i64).

**Signature:** `(address:ptr offset:i64 -- value:i64)`

| Output | Type | Description |
|--------|------|-------------|
| `value` | `i64` | Sign-extended value (-128..127) |

---

### `fn` get_ptr

Get a raw pointer at offset. Nothing is counted for it: a `ptr` is raw memory.

**Signature:** `(address:ptr offset:i64 -- value:ptr)`

| Parameter | Type | Description |
|-----------|------|-------------|
| `address` | `ptr` | Base address |
| `offset` | `i64` | Byte offset from base |

| Output | Type | Description |
|--------|------|-------------|
| `value` | `ptr` | Pointer value |

**Example:**

```qd
Buf 0 mem::get_ptr  // P
```

---

### `fn` get_u16

Get an unsigned 16-bit integer at offset (zero-extended to i64).

**Signature:** `(address:ptr offset:i64 -- value:i64)`

---

### `fn` get_u32

Get an unsigned 32-bit integer at offset (zero-extended to i64).

**Signature:** `(address:ptr offset:i64 -- value:i64)`

---

### `fn` get_u8

Get an unsigned 8-bit integer at offset (zero-extended to i64).

**Signature:** `(address:ptr offset:i64 -- value:i64)`

| Output | Type | Description |
|--------|------|-------------|
| `value` | `i64` | Zero-extended value (0..255) |

---

### `fn` hash_string

Hash a string's bytes, for a hash table. Equal strings hash equal within one run of a program; the hash is keyed (SipHash-1-3) with a random key drawn once per process, so nobody can prepare strings that collide. Do not store it: the next run gives another.

**Signature:** `(text:str -- hash:i64)`

| Parameter | Type | Description |
|-----------|------|-------------|
| `text` | `str` | String to hash |

| Output | Type | Description |
|--------|------|-------------|
| `hash` | `i64` | Hash, never negative |

**Example:**

```qd
"hello" mem::hash_string 64 %  // Bucket
```

---

### `fn` is_not_null

Check if pointer is not null.

**Signature:** `(address:ptr -- not_null:i64)`

| Parameter | Type | Description |
|-----------|------|-------------|
| `address` | `ptr` | Pointer to check |

| Output | Type | Description |
|--------|------|-------------|
| `not_null` | `i64` | 1 if not null, 0 otherwise |

**Example:**

```qd
Buf mem::is_not_null print  // 1
```

---

### `fn` is_null

Check if pointer is null.

**Signature:** `(address:ptr -- is_null:i64)`

| Parameter | Type | Description |
|-----------|------|-------------|
| `address` | `ptr` | Pointer to check |

| Output | Type | Description |
|--------|------|-------------|
| `is_null` | `i64` | 1 if null, 0 otherwise |

**Example:**

```qd
Buf mem::is_null print  // 0
```

---

### `fn` ptr_add

Pointer arithmetic: base + offset.

**Signature:** `(base:ptr offset:i64 -- result:ptr)`

| Parameter | Type | Description |
|-----------|------|-------------|
| `base` | `ptr` | Base pointer |
| `offset` | `i64` | Byte offset to add |

| Output | Type | Description |
|--------|------|-------------|
| `result` | `ptr` | Offset pointer |

---

### `fn` realloc

Reallocate memory to new size.

**Signature:** `(address:ptr new_bytes:i64 -- new_address:ptr)!`

| Parameter | Type | Description |
|-----------|------|-------------|
| `address` | `ptr` | Existing allocation (or null for new alloc) |
| `new_bytes` | `i64` | New size in bytes |

| Output | Type | Description |
|--------|------|-------------|
| `new_address` | `ptr` | Reallocated memory address |

| Error | Description |
|-------|-------------|
| `mem::ErrAlloc` | Reallocation failed |
| `mem::ErrInvalidArg` | Invalid size (negative) |

**Example:**

```qd
Buf 2048 mem::realloc!  // Buf
```

---

### `fn` set_any

Store a value of any type, with its type, in the slot at offset.  The slot takes over the reference the value came with, and gives it back when the slot is overwritten or cleared, so a string or a struct kept in one stays alive as long as the slot does. A d128, sixteen bytes, is kept in a copy of its own that the slot owns. The region must be zeroed before first use -- `mem::zero` does it, and a zeroed slot reads back as the integer 0.

**Signature:** `(value:any address:ptr offset:i64 -- )`

| Parameter | Type | Description |
|-----------|------|-------------|
| `value` | `any` | Value to store |
| `address` | `ptr` | Base address |
| `offset` | `i64` | Byte offset from base, a multiple of AnySize |

**Example:**

```qd
Elem Buf Idx mem::AnySize * mem::set_any
```

---

### `fn` set_byte

Set a byte at offset.

**Signature:** `(value:i64 address:ptr offset:i64 -- )`

| Parameter | Type | Description |
|-----------|------|-------------|
| `value` | `i64` | Byte value (0-255) |
| `address` | `ptr` | Base address |
| `offset` | `i64` | Byte offset from base |

**Example:**

```qd
65 Buf 0 mem::set_byte
```

---

### `fn` set_f64

Set a 64-bit float at offset.

**Signature:** `(value:f64 address:ptr offset:i64 -- )`

| Parameter | Type | Description |
|-----------|------|-------------|
| `value` | `f64` | Float value |
| `address` | `ptr` | Base address |
| `offset` | `i64` | Byte offset from base |

**Example:**

```qd
3.14 Buf 0 mem::set_f64
```

---

### `fn` set_i16

Set a signed 16-bit integer at offset. Stored as low 2 bytes of `value`.

**Signature:** `(value:i64 address:ptr offset:i64 -- )`

---

### `fn` set_i32

Set a signed 32-bit integer at offset. Stored as low 4 bytes of `value`.

**Signature:** `(value:i64 address:ptr offset:i64 -- )`

---

### `fn` set_i64

Set a 64-bit integer at offset.

**Signature:** `(value:i64 address:ptr offset:i64 -- )`

| Parameter | Type | Description |
|-----------|------|-------------|
| `value` | `i64` | Integer value |
| `address` | `ptr` | Base address |
| `offset` | `i64` | Byte offset from base |

**Example:**

```qd
42 Buf 0 mem::set_i64
```

---

### `fn` set_i8

Set a signed 8-bit integer at offset. Stored value is the low byte of `value`.

**Signature:** `(value:i64 address:ptr offset:i64 -- )`

| Parameter | Type | Description |
|-----------|------|-------------|
| `value` | `i64` | Integer value (low 8 bits used) |
| `address` | `ptr` | Base address |
| `offset` | `i64` | Byte offset from base |

---

### `fn` set_ptr

Set a raw pointer at offset. A struct, array or string is kept with set_any instead, which keeps its type and its reference.

**Signature:** `(value:ptr address:ptr offset:i64 -- )`

| Parameter | Type | Description |
|-----------|------|-------------|
| `value` | `ptr` | Pointer value |
| `address` | `ptr` | Base address |
| `offset` | `i64` | Byte offset from base |

**Example:**

```qd
OtherBuf Buf 0 mem::set_ptr
```

---

### `fn` set_u16

Set an unsigned 16-bit integer at offset. Stored as low 2 bytes of `value`.

**Signature:** `(value:i64 address:ptr offset:i64 -- )`

---

### `fn` set_u32

Set an unsigned 32-bit integer at offset. Stored as low 4 bytes of `value`.

**Signature:** `(value:i64 address:ptr offset:i64 -- )`

---

### `fn` set_u8

Set an unsigned 8-bit integer at offset. Stored value is the low byte of `value`.

**Signature:** `(value:i64 address:ptr offset:i64 -- )`

---

### `fn` to_string

Convert buffer to string.

**Signature:** `(buffer:ptr length:i64 -- text:str)`

| Parameter | Type | Description |
|-----------|------|-------------|
| `buffer` | `ptr` | Source buffer |
| `length` | `i64` | Number of bytes |

| Output | Type | Description |
|--------|------|-------------|
| `text` | `str` | Null-terminated string |

**Example:**

```qd
Buf Len mem::to_string  // S
```

---

### `fn` zero

Zero out memory region.

**Signature:** `(address:ptr bytes:i64 -- )`

| Parameter | Type | Description |
|-----------|------|-------------|
| `address` | `ptr` | Base address |
| `bytes` | `i64` | Number of bytes to zero |

**Example:**

```qd
Buf 1024 mem::zero
```
## Slots

Storage for `count` tagged slots (see `set_any`) with a reference count of its own.  A plain `alloc` buffer has to be freed by hand. A struct with a `Slots` field does not: the field holds a reference like any other, and when the last one goes the slots are cleared and `base` is freed. Make one with `new_slots` -- a `Slots` literal, or a `clone` of one, frees nothing. Its owner may reallocate `base`, storing the new address and count back with the added slots zeroed, and must not `mem::free` it.

### Struct

| Field | Type | Description |
|-------|------|-------------|
| `base` | `ptr` | The first slot, or null when count is 0 |
| `count` | `i64` | Number of slots, `AnySize` bytes each |

### Constructors

#### `fn` new_slots

Allocate `count` zeroed slots that are released with the last reference to them. Fails with ErrAlloc when there is no memory, ErrInvalidArg on a negative or too large count.

**Signature:** `(count:i64 -- slots:Slots)!`

| Parameter | Type | Description |
|-----------|------|-------------|
| `count` | `i64` | Number of slots, 0 for none yet |

| Output | Type | Description |
|--------|------|-------------|
| `slots` | `Slots` | Counted storage |

**Example:**

```qd
8 mem::new_slots!  // Storage
```

---

#### `fn` slots_shared

Whether anything holds these slots besides the one field or local they were read from. Pass the value straight from that place: a second name for it is a second holder.

**Signature:** `(slots:Slots -- shared:i64)`

| Parameter | Type | Description |
|-----------|------|-------------|
| `slots` | `Slots` | Counted storage |

| Output | Type | Description |
|--------|------|-------------|
| `shared` | `i64` | 1 if there is another holder, 0 if not |

**Example:**

```qd
Storage mem::slots_shared print nl  // 0
```

