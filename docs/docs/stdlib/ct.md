# `use` ct

<!-- doccheck: page-context use ct -->

<!-- doccheck: page-setup ct::Vec<i64> {} -> V -->

<!-- doccheck: page-setup ct::Map<i64> {} -> M -->

<!-- doccheck: page-setup ct::Set {} -> S -->

<!-- doccheck: page-setup ct::Queue<i64> {} -> Q -->

<!-- doccheck: page-setup ct::Deque<i64> {} -> D -->

<!-- doccheck: page-setup ct::Pair<i64, str> { first = 42 second = "hello" } -> P -->

Generic container types: Vec, Map, Set, Queue, Deque and Pair.

An empty Vec is `ct::Vec<i64> {}`, and a Map, Set, Queue or Deque is made the same way. The first
insertion allocates. A method that changes a container returns it, and that result must be used:
chain the next call on it (`10 push! 20 push!`) or re-bind it (`V 10 push! -> V`).

A container frees its memory, and gives back its elements, when the last reference to it goes; its
`release` only does so sooner. A `clone` is a container of its own.

**Example:**

```qd
use ct

fn main() {
	ct::Vec<i64> {} 10 push! 20 push!
	0 get! print nl                         // 10

	ct::Map<i64> {}
	"alice" 42 insert!
	"alice" get! print nl                   // 42

	ct::Set {}
	"alice" add!
	"alice" contains print nl               // 1

	ct::Queue<i64> {}
	1 enqueue! 2 enqueue!
	dequeue! drop print nl                  // 1

	ct::Deque<i64> {}
	1 push_back! 0 push_front!
	peek_front! print nl                    // 0

	ct::Pair<i64, str> { first = 42 second = "hello" }
	unpack swap print " " print print nl    // "42 hello"
}
```

## Deque

Double-ended queue with elements of type T. `Deque<T> {}` is an empty one.

### Struct

| Field | Type | Description |
|-------|------|-------------|
| `data` | `?Slots` | Circular buffer (`mem::Slots`), null until the first push |
| `head` | `i64` | Index of front element |
| `tail` | `i64` | Index after last element |
| `len` | `i64` | Number of elements |
| `cap` | `i64` | Buffer capacity |

### Methods

#### `fn` is_empty

Check if the deque is empty.

**Signature:** `(d:Deque<T>) is_empty<T>( -- b:i64)`

**Example:**

```qd
D is_empty if { "empty!" print nl }
```

---

#### `fn` length

Get the number of elements.

**Signature:** `(d:Deque<T>) length<T>( -- n:i64)`

**Example:**

```qd
D length  // N
```

---

#### `fn` peek_back

View the back element without removing it.

**Signature:** `(d:Deque<T>) peek_back<T>( -- val:T)!`

**Example:**

```qd
D peek_back!  // Val
```

---

#### `fn` peek_front

View the front element without removing it.

**Signature:** `(d:Deque<T>) peek_front<T>( -- val:T)!`

**Example:**

```qd
D peek_front!  // Val
```

---

#### `fn` pop_back

Remove and return the back element.

**Signature:** `(d:Deque<T>) pop_back<T>( -- val:T d2:Deque<T>)!`

**Example:**

```qd
D pop_back!  // Val D2
```

---

#### `fn` pop_front

Remove and return the front element.

**Signature:** `(d:Deque<T>) pop_front<T>( -- val:T d2:Deque<T>)!`

**Example:**

```qd
D pop_front!  // Val D2
```

---

#### `fn` push_back

Push an element to the back.

**Signature:** `(d:Deque<T>) push_back<T>(val:T -- d2:Deque<T>)!`

**Example:**

```qd
D 42 push_back! -> D  // re-bind the returned deque
```

---

#### `fn` push_front

Push an element to the front.

**Signature:** `(d:Deque<T>) push_front<T>(val:T -- d2:Deque<T>)!`

**Example:**

```qd
D 42 push_front! -> D  // re-bind the returned deque
```

---

#### `fn` release

Free the deque's memory now, leaving the deque empty. Optional: the memory is freed anyway when the last reference to the deque goes. Every name for this deque sees it emptied; a `clone` keeps its elements. Releasing twice is harmless, and pushing to a released deque starts it afresh.

**Signature:** `(d:Deque<T>) release<T>()`

**Example:**

```qd
D release
```

## Map

Hash map with string keys and values of any type V -- i64, f64, str, ptr or a struct. A value lives in a tagged slot (mem::set_any), so it reads back as what was inserted, and the map holds a reference to a string or a struct for as long as the entry is in it. `Map<V> {}` is an empty one.

### Struct

| Field | Type | Description |
|-------|------|-------------|
| `keys` | `?Slots` | String keys (`mem::Slots`), null until the first insert |
| `values` | `?Slots` | V values (`mem::Slots`), null until the first insert |
| `states` | `?Slots` | Slot states (0=empty, 1=occupied, 2=deleted), null until the first insert |
| `len` | `i64` | Number of entries |
| `cap` | `i64` | Allocated capacity |
| `used` | `i64` | Number of slots not empty: occupied plus deleted |

### Methods

#### `fn` get

Get the value for a key. Returns an error if the key is not found.

**Signature:** `(m:Map<V>) get<V>(key:str -- value:V)!`

**Example:**

```qd
M "alice" get!  // Age
```

---

#### `fn` has

Check if a key exists in the map.

**Signature:** `(m:Map<V>) has<V>(key:str -- exists:i64)`

**Example:**

```qd
M "alice" has if { "found!" print nl }
```

---

#### `fn` insert

Insert a key-value pair into the map. If the key already exists, the value is updated. Returns the updated map which must be captured.

**Signature:** `(m:Map<V>) insert<V>(key:str value:V -- m2:Map<V>)!`

**Example:**

```qd
M "alice" 42 insert! -> M  // re-bind the returned map
```

---

#### `fn` is_empty

Check if the map is empty.

**Signature:** `(m:Map<V>) is_empty<V>( -- b:i64)`

**Example:**

```qd
M is_empty if { "empty!" print nl }
```

---

#### `fn` length

Get the number of entries in the map.

**Signature:** `(m:Map<V>) length<V>( -- n:i64)`

**Example:**

```qd
M length  // N
```

---

#### `fn` release

Free the map's memory now, leaving the map empty. Optional: the memory is freed anyway when the last reference to the map goes. Every name for this map sees it emptied; a `clone` keeps its entries. Releasing twice is harmless, and inserting into a released map starts it afresh.

**Signature:** `(m:Map<V>) release<V>()`

**Example:**

```qd
M release
```

---

#### `fn` remove

Remove a key from the map. Returns error if the key is not found. Returns the updated map which must be captured.

**Signature:** `(m:Map<V>) remove<V>(key:str -- m2:Map<V>)!`

**Example:**

```qd
M "alice" remove! -> M  // re-bind the returned map
```

## Pair

A pair of two values.

### Struct

| Field | Type | Description |
|-------|------|-------------|
| `first` | `T` | The first element of type T |
| `second` | `U` | The second element of type U |

### Methods

#### `fn` first

Get the first element of a pair.

**Signature:** `(p:Pair<T, U>) first<T, U>( -- a:T)`

**Example:**

```qd
P first  // A
```

---

#### `fn` second

Get the second element of a pair.

**Signature:** `(p:Pair<T, U>) second<T, U>( -- b:U)`

**Example:**

```qd
P second  // B
```

---

#### `fn` unpack

Unpack a pair onto the stack. Returns both elements: first is deeper, second on top.

**Signature:** `(p:Pair<T, U>) unpack<T, U>( -- a:T b:U)`

**Example:**

```qd
P unpack  // A B
```

## Queue

FIFO Queue with elements of type T. `Queue<T> {}` is an empty one.

### Struct

| Field | Type | Description |
|-------|------|-------------|
| `data` | `?Slots` | Circular buffer (`mem::Slots`), null until the first enqueue |
| `head` | `i64` | Index of front element |
| `tail` | `i64` | Index after last element |
| `len` | `i64` | Number of elements |
| `cap` | `i64` | Buffer capacity |

### Methods

#### `fn` dequeue

Remove and return the front element. Returns error if queue is empty. Returns the value and updated queue.

**Signature:** `(q:Queue<T>) dequeue<T>( -- val:T q2:Queue<T>)!`

**Example:**

```qd
Q dequeue!  // Val Q2
```

---

#### `fn` enqueue

Add an element to the back of the queue. Returns the updated queue which must be captured.

**Signature:** `(q:Queue<T>) enqueue<T>(val:T -- q2:Queue<T>)!`

**Example:**

```qd
Q 42 enqueue! -> Q  // re-bind the returned queue
```

---

#### `fn` is_empty

Check if the queue is empty.

**Signature:** `(q:Queue<T>) is_empty<T>( -- b:i64)`

**Example:**

```qd
Q is_empty if { "empty!" print nl }
```

---

#### `fn` length

Get the number of elements in the queue.

**Signature:** `(q:Queue<T>) length<T>( -- n:i64)`

**Example:**

```qd
Q length  // N
```

---

#### `fn` peek

View the front element without removing it. Returns error if queue is empty.

**Signature:** `(q:Queue<T>) peek<T>( -- val:T)!`

**Example:**

```qd
Q peek!  // Val
```

---

#### `fn` release

Free the queue's memory now, leaving the queue empty. Optional: the memory is freed anyway when the last reference to the queue goes. Every name for this queue sees it emptied; a `clone` keeps its elements. Releasing twice is harmless, and enqueueing to a released queue starts it afresh.

**Signature:** `(q:Queue<T>) release<T>()`

**Example:**

```qd
Q release
```

## Set

Set of unique string elements. `Set {}` is an empty one.

### Struct

| Field | Type | Description |
|-------|------|-------------|
| `keys` | `?Slots` | String elements (`mem::Slots`), null until the first add |
| `states` | `?Slots` | Slot states (0=empty, 1=occupied, 2=deleted), null until the first add |
| `len` | `i64` | Number of elements |
| `cap` | `i64` | Allocated capacity |
| `used` | `i64` | Number of slots not empty: occupied plus deleted |

### Methods

#### `fn` add

Add an element to the set. If the element already exists, the set is unchanged. Returns the updated set which must be captured.

**Signature:** `(s:Set) add(key:str -- s2:Set)!`

**Example:**

```qd
S "alice" add! -> S  // re-bind the returned set
```

---

#### `fn` contains

Check if an element exists in the set.

**Signature:** `(s:Set) contains(key:str -- exists:i64)`

**Example:**

```qd
S "alice" contains if { "found!" print nl }
```

---

#### `fn` is_empty

Check if the set is empty.

**Signature:** `(s:Set) is_empty( -- b:i64)`

**Example:**

```qd
S is_empty if { "empty!" print nl }
```

---

#### `fn` length

Get the number of elements in the set.

**Signature:** `(s:Set) length( -- n:i64)`

**Example:**

```qd
S length  // N
```

---

#### `fn` release

Free the set's memory now, leaving the set empty. Optional: the memory is freed anyway when the last reference to the set goes. Every name for this set sees it emptied; a `clone` keeps its elements. Releasing twice is harmless, and adding to a released set starts it afresh.

**Signature:** `(s:Set) release()`

**Example:**

```qd
S release
```

---

#### `fn` remove

Remove an element from the set. Returns error if the element is not found. Returns the updated set which must be captured.

**Signature:** `(s:Set) remove(key:str -- s2:Set)!`

**Example:**

```qd
S "alice" remove! -> S  // re-bind the returned set
```

## Vec

Dynamic array (vector) structure. `Vec<T> {}` is an empty one.

### Struct

| Field | Type | Description |
|-------|------|-------------|
| `data` | `?Slots` | Element storage (`mem::Slots`), null until the first push |
| `len` | `i64` | Current number of elements (0 to cap) |
| `cap` | `i64` | Allocated capacity in elements |

### Methods

#### `fn` capacity

Get the allocated capacity. Capacity is always >= length. The vector can hold up to 'capacity' elements before needing to reallocate.

**Signature:** `(v:Vec<T>) capacity<T>( -- n:i64)`

**Example:**

```qd
V capacity  // Cap
```

---

#### `fn` get

Get element at index. Panics if index is out of bounds (< 0 or >= len).

**Signature:** `(v:Vec<T>) get<T>(idx:i64 -- elem:T)!`

**Example:**

```qd
V 0 get!  // First
```

---

#### `fn` is_empty

Check if the vector is empty (length == 0).

**Signature:** `(v:Vec<T>) is_empty<T>( -- b:i64)`

**Example:**

```qd
V is_empty if { "empty!" print nl }
```

---

#### `fn` length

Get the number of elements in the vector.

**Signature:** `(v:Vec<T>) length<T>( -- n:i64)`

**Example:**

```qd
V length  // N
```

---

#### `fn` pop

Pop and return the last element. Panics if the vector is empty. Returns both the element and the updated vector.

**Signature:** `(v:Vec<T>) pop<T>( -- elem:T v2:Vec<T>)!`

**Example:**

```qd
V pop!  // Elem V2
```

---

#### `fn` push

Push an element to the end of the vector. Automatically grows capacity when full (doubles size, starting at 8). Returns the updated vector which must be captured.

**Signature:** `(v:Vec<T>) push<T>(elem:T -- v2:Vec<T>)!`

**Example:**

```qd
V 42 push! -> V  // re-bind the returned vector
```

---

#### `fn` release

Free the vector's memory now, leaving the vector empty. Optional: the memory is freed anyway when the last reference to the vector goes. Every name for this vector sees it emptied; a `clone` keeps its elements. Releasing twice is harmless, and pushing to a released vector starts it afresh.

**Signature:** `(v:Vec<T>) release<T>()`

**Example:**

```qd
V release
```

---

#### `fn` reset

Remove all elements, keeping allocated capacity. Useful for reusing a vector without reallocating. The one exception is a vector that shares its storage with a `clone`: it leaves the storage to the clone and starts from capacity 0.

**Signature:** `(v:Vec<T>) reset<T>( -- v2:Vec<T>)`

**Example:**

```qd
V reset -> V  // re-bind the returned vector
```

---

#### `fn` set

Set element at index. Panics if index is out of bounds (< 0 or >= len). Returns the updated vector which must be captured.

**Signature:** `(v:Vec<T>) set<T>(idx:i64 elem:T -- v2:Vec<T>)!`

**Example:**

```qd
V 0 100 set! -> V  // re-bind the returned vector
```

