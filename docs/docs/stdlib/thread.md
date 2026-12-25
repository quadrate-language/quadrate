# `use` thread

<!-- doccheck: page-context use thread -->

<!-- doccheck: page-context fn worker() { } -->

<!-- doccheck: page-context fn init_stuff() { } -->

<!-- doccheck: page-setup thread::mutex_new! -> M -->

<!-- doccheck: page-setup thread::chan_new! -> Ch -->

<!-- doccheck: page-setup thread::wg_new! -> Wg -->

<!-- doccheck: page-setup thread::once_new! -> O -->

<!-- doccheck: page-setup 2 thread::barrier_new! -> B -->

<!-- doccheck: page-setup thread::rwlock_new! -> Rw -->

<!-- doccheck: page-setup &worker thread::spawn! -> T -->

Thread module - threading primitives using C11 threads.

Provides:
- Thread: spawn, join, detach threads
- Mutex: mutual exclusion locks
- Channel: Go-style channels for thread communication
- WaitGroup: wait for multiple threads to complete

## Example

    use thread

    fn worker() {
        "Hello from thread!" print nl
    }

    fn main() {
        // Spawn and join a thread
        &worker thread::spawn! join!

        // Mutex for synchronization
        thread::mutex_new! -> M
        M lock!
        M unlock!
        M release

        // Channel for communication
        10 thread::chan_buffered! -> Ch
        Ch 42 send!
        Ch recv! -> Val
        Ch release

        // WaitGroup to wait for multiple threads
        thread::wg_new! -> Wg
        Wg 2 add
        Wg done
        Wg done
        Wg wait!
        Wg release
    }

## Constants

| Name | Value | Description |
|------|-------|-------------|
| `ErrChannel` | `6` | Error: Channel operation failed. |
| `ErrClosed` | `7` | Error: Channel is closed. |
| `ErrCreate` | `2` | Error: Failed to create thread. |
| `ErrDetach` | `4` | Error: Failed to detach thread. |
| `ErrJoin` | `3` | Error: Failed to join thread. |
| `ErrMutex` | `5` | Error: Mutex operation failed. |
| `ErrTimeout` | `8` | Error: Operation timed out. |

## Functions

### `fn` cpu_count

Get the number of online CPUs/cores. Useful for determining how many threads to spawn. 

**Signature:** `( -- count:i64)`

| Output | Type | Description |
|--------|------|-------------|
| `count` | `i64` | Number of CPUs |

**Example:**

```qd
thread::cpu_count  // N
```

---

### `fn` self

Get the current thread's ID. The ID is implementation-defined but can be used for comparison. 

**Signature:** `( -- id:i64)`

| Output | Type | Description |
|--------|------|-------------|
| `id` | `i64` | Current thread ID |

**Example:**

```qd
thread::self  // Id
```

---

### `fn` sleep

Sleep the current thread for the specified duration in milliseconds. 

**Signature:** `(ms:i64 -- )`

| Parameter | Type | Description |
|-----------|------|-------------|
| `ms` | `i64` | Sleep duration in milliseconds |

**Example:**

```qd
1000 thread::sleep  // Sleep 1 second
```

---

### `fn` yield

Yield the CPU to allow other threads to run. 

**Signature:** `()`

**Example:**

```qd
thread::yield
```
## Barrier

A Barrier synchronizes multiple threads at a point.

### Struct

| Field | Type | Description |
|-------|------|-------------|
| `handle` | `ptr` |  |

### Constructors

#### `fn` barrier_new

Create a new Barrier for n threads. 

**Signature:** `(n:i64 -- b:Barrier)!`

| Parameter | Type | Description |
|-----------|------|-------------|
| `n` | `i64` | Number of threads that must reach the barrier |

| Output | Type | Description |
|--------|------|-------------|
| `b` | `Barrier` | New Barrier handle |

| Error | Description |
|-------|-------------|
| `thread::ErrCreate` | Failed to create Barrier |

**Example:**

```qd
4 thread::barrier_new!  // B
```

### Methods

#### `fn` release

Free the Barrier. 

**Signature:** `(b:Barrier) release()`

**Example:**

```qd
B release
```

---

#### `fn` wait

Wait at the barrier until all threads arrive. Returns 1 for exactly one thread (the "serial thread"), 0 for all other threads. This can be used to have one thread perform serial work after the barrier. 

**Signature:** `(b:Barrier) wait( -- is_serial:i64)`

| Output | Type | Description |
|--------|------|-------------|
| `is_serial` | `i64` | 1 for serial thread, 0 otherwise |

**Example:**

```qd
B wait  // Serial
```

## Channel

A channel for thread communication.

### Struct

| Field | Type | Description |
|-------|------|-------------|
| `handle` | `ptr` |  |

### Constructors

#### `fn` chan_buffered

Create a new buffered channel. 

**Signature:** `(capacity:i64 -- ch:Channel)!`

| Parameter | Type | Description |
|-----------|------|-------------|
| `capacity` | `i64` | Buffer size |

| Output | Type | Description |
|--------|------|-------------|
| `ch` | `Channel` | New channel handle |

| Error | Description |
|-------|-------------|
| `thread::ErrChannel` | Failed to create channel |

**Example:**

```qd
10 thread::chan_buffered!  // Ch
```

---

#### `fn` chan_new

Create a new unbuffered (synchronous) channel.  A send on it waits until another thread has received the value. 

**Signature:** `( -- ch:Channel)!`

| Output | Type | Description |
|--------|------|-------------|
| `ch` | `Channel` | New channel handle |

| Error | Description |
|-------|-------------|
| `thread::ErrChannel` | Failed to create channel |

**Example:**

```qd
thread::chan_new!  // Ch
```

### Methods

#### `fn` cap

Get channel capacity. 

**Signature:** `(ch:Channel) cap( -- c:i64)`

| Output | Type | Description |
|--------|------|-------------|
| `c` | `i64` | Buffer capacity (0 for unbuffered) |

**Example:**

```qd
Ch cap  // C
```

---

#### `fn` close

Close the channel. 

**Signature:** `(ch:Channel) close()`

**Example:**

```qd
Ch close
```

---

#### `fn` is_closed

Check if the channel is closed. 

**Signature:** `(ch:Channel) is_closed( -- closed:i64)`

| Output | Type | Description |
|--------|------|-------------|
| `closed` | `i64` | 1 if closed, 0 if open |

**Example:**

```qd
Ch is_closed  // Done
```

---

#### `fn` len

Get number of values in channel buffer. 

**Signature:** `(ch:Channel) len( -- n:i64)`

| Output | Type | Description |
|--------|------|-------------|
| `n` | `i64` | Number of buffered values |

**Example:**

```qd
Ch len  // N
```

---

#### `fn` recv

Receive a value from the channel. 

**Signature:** `(ch:Channel) recv( -- val:i64)!`

| Output | Type | Description |
|--------|------|-------------|
| `val` | `i64` | Received value |

| Error | Description |
|-------|-------------|
| `thread::ErrClosed` | Channel closed with no values |

**Example:**

```qd
Ch recv!  // Val
```

---

#### `fn` release

Free the channel. 

**Signature:** `(ch:Channel) release()`

**Example:**

```qd
Ch release
```

---

#### `fn` send

Send a value on the channel.  Waits while a buffered channel is full. On an unbuffered channel, waits until another thread has received the value. 

**Signature:** `(ch:Channel) send(val:i64 -- )!`

| Parameter | Type | Description |
|-----------|------|-------------|
| `val` | `i64` | Value to send |

| Error | Description |
|-------|-------------|
| `thread::ErrClosed` | The channel was closed before the value could be sent or received |

**Example:**

```qd
Ch 42 send!
```

---

#### `fn` try_recv

Try to receive without blocking. 

**Signature:** `(ch:Channel) try_recv( -- val:i64 success:i64)`

| Output | Type | Description |
|--------|------|-------------|
| `val` | `i64` | Received value (0 if failed) |
| `success` | `i64` | 1 if received, 0 if would block |

**Example:**

```qd
Ch try_recv  // Val Success
```

---

#### `fn` try_send

Try to send without blocking. 

**Signature:** `(ch:Channel) try_send(val:i64 -- success:i64)`

| Parameter | Type | Description |
|-----------|------|-------------|
| `val` | `i64` | Value to send |

| Output | Type | Description |
|--------|------|-------------|
| `success` | `i64` | 1 if sent, 0 if would block (on an unbuffered channel, unless a receiver is waiting) |

**Example:**

```qd
Ch 42 try_send  // Sent
```

## Mutex

A mutual exclusion lock.

### Struct

| Field | Type | Description |
|-------|------|-------------|
| `handle` | `ptr` |  |

### Constructors

#### `fn` mutex_new

Create a new mutex. 

**Signature:** `( -- m:Mutex)!`

| Output | Type | Description |
|--------|------|-------------|
| `m` | `Mutex` | New mutex handle |

| Error | Description |
|-------|-------------|
| `thread::ErrMutex` | Failed to create mutex |

**Example:**

```qd
thread::mutex_new!  // M
```

### Methods

#### `fn` lock

Lock the mutex. 

**Signature:** `(m:Mutex) lock()!`

**Example:**

```qd
M lock!
```

---

#### `fn` release

Free the mutex. 

**Signature:** `(m:Mutex) release()`

**Example:**

```qd
M release
```

---

#### `fn` try_lock

Try to lock the mutex without blocking. 

**Signature:** `(m:Mutex) try_lock( -- success:i64)`

| Output | Type | Description |
|--------|------|-------------|
| `success` | `i64` | 1 if locked, 0 if already held |

**Example:**

```qd
M try_lock  // Got
```

---

#### `fn` unlock

Unlock the mutex. 

**Signature:** `(m:Mutex) unlock()!`

**Example:**

```qd
M unlock!
```

## Once

A Once ensures a function is executed only once.

### Struct

| Field | Type | Description |
|-------|------|-------------|
| `handle` | `ptr` |  |

### Constructors

#### `fn` once_new

Create a new Once. 

**Signature:** `( -- o:Once)!`

| Output | Type | Description |
|--------|------|-------------|
| `o` | `Once` | New Once handle |

| Error | Description |
|-------|-------------|
| `thread::ErrCreate` | Failed to create Once |

**Example:**

```qd
thread::once_new!  // O
```

### Methods

#### `fn` do

Execute the function exactly once. If multiple threads call this concurrently, only one will execute the function; the others will wait until it completes. 

**Signature:** `(o:Once) do(func:fn(--) -- )`

| Parameter | Type | Description |
|-----------|------|-------------|
| `func` | `fn(--)` | Function to execute once |

**Example:**

```qd
O &init_stuff do
```

---

#### `fn` is_done

Check if the function has been executed. 

**Signature:** `(o:Once) is_done( -- done:i64)`

| Output | Type | Description |
|--------|------|-------------|
| `done` | `i64` | 1 if executed, 0 if not yet |

**Example:**

```qd
O is_done  // Executed
```

---

#### `fn` release

Free the Once. 

**Signature:** `(o:Once) release()`

**Example:**

```qd
O release
```

## RwLock

A RwLock allows multiple readers or one writer. Writers are prioritized to prevent starvation.

### Struct

| Field | Type | Description |
|-------|------|-------------|
| `handle` | `ptr` |  |

### Constructors

#### `fn` rwlock_new

Create a new RwLock. 

**Signature:** `( -- rw:RwLock)!`

| Output | Type | Description |
|--------|------|-------------|
| `rw` | `RwLock` | New RwLock handle |

| Error | Description |
|-------|-------------|
| `thread::ErrCreate` | Failed to create RwLock |

**Example:**

```qd
thread::rwlock_new!  // Rw
```

### Methods

#### `fn` read_lock

Acquire a read lock. Multiple threads can hold read locks simultaneously. Blocks if a writer is active or waiting. 

**Signature:** `(rw:RwLock) read_lock()!`

**Example:**

```qd
Rw read_lock!
```

---

#### `fn` read_unlock

Release a read lock. 

**Signature:** `(rw:RwLock) read_unlock()!`

**Example:**

```qd
Rw read_unlock!
```

---

#### `fn` release

Free the RwLock. 

**Signature:** `(rw:RwLock) release()`

**Example:**

```qd
Rw release
```

---

#### `fn` try_read

Try to acquire a read lock without blocking. 

**Signature:** `(rw:RwLock) try_read( -- success:i64)`

| Output | Type | Description |
|--------|------|-------------|
| `success` | `i64` | 1 if acquired, 0 otherwise |

**Example:**

```qd
Rw try_read  // Got
```

---

#### `fn` try_write

Try to acquire a write lock without blocking. 

**Signature:** `(rw:RwLock) try_write( -- success:i64)`

| Output | Type | Description |
|--------|------|-------------|
| `success` | `i64` | 1 if acquired, 0 otherwise |

**Example:**

```qd
Rw try_write  // Got
```

---

#### `fn` write_lock

Acquire a write lock. Only one thread can hold the write lock. Blocks until all readers and writers release. 

**Signature:** `(rw:RwLock) write_lock()!`

**Example:**

```qd
Rw write_lock!
```

---

#### `fn` write_unlock

Release a write lock. 

**Signature:** `(rw:RwLock) write_unlock()!`

**Example:**

```qd
Rw write_unlock!
```

## Thread

A thread handle.

### Struct

| Field | Type | Description |
|-------|------|-------------|
| `handle` | `ptr` |  |

### Constructors

#### `fn` spawn

Spawn a new thread running the given function. 

**Signature:** `(func:fn(--) -- t:Thread)!`

| Parameter | Type | Description |
|-----------|------|-------------|
| `func` | `fn(--)` | The function to run (`&name` or a `fn { }`) |

| Output | Type | Description |
|--------|------|-------------|
| `t` | `Thread` | Thread handle |

| Error | Description |
|-------|-------------|
| `thread::ErrCreate` | Failed to create thread |

**Example:**

```qd
&worker thread::spawn!  // T
```

### Methods

#### `fn` detach

Detach the thread. 

**Signature:** `(t:Thread) detach()!`

**Example:**

```qd
T detach!
```

---

#### `fn` is_alive

Check if the thread is still alive. 

**Signature:** `(t:Thread) is_alive( -- alive:i64)`

| Output | Type | Description |
|--------|------|-------------|
| `alive` | `i64` | 1 if running, 0 if completed |

**Example:**

```qd
T is_alive  // Running
```

---

#### `fn` join

Wait for the thread to complete. 

**Signature:** `(t:Thread) join()!`

**Example:**

```qd
T join!
```

## WaitGroup

A WaitGroup waits for a collection of threads to finish.

### Struct

| Field | Type | Description |
|-------|------|-------------|
| `handle` | `ptr` |  |

### Constructors

#### `fn` wg_new

Create a new WaitGroup. 

**Signature:** `( -- wg:WaitGroup)!`

| Output | Type | Description |
|--------|------|-------------|
| `wg` | `WaitGroup` | New WaitGroup handle |

| Error | Description |
|-------|-------------|
| `thread::ErrCreate` | Failed to create WaitGroup |

**Example:**

```qd
thread::wg_new!  // Wg
```

### Methods

#### `fn` add

Add to the WaitGroup counter. 

**Signature:** `(wg:WaitGroup) add(n:i64 -- )`

| Parameter | Type | Description |
|-----------|------|-------------|
| `n` | `i64` | Number to add (usually 1 per thread) |

**Example:**

```qd
Wg 2 add
```

---

#### `fn` done

Mark one unit of work as done. 

**Signature:** `(wg:WaitGroup) done()`

**Example:**

```qd
Wg done
```

---

#### `fn` release

Free the WaitGroup. 

**Signature:** `(wg:WaitGroup) release()`

**Example:**

```qd
Wg release
```

---

#### `fn` wait

Wait for all threads to complete. 

**Signature:** `(wg:WaitGroup) wait()!`

| Error | Description |
|-------|-------------|
| `thread::ErrCreate` | Invalid WaitGroup |

**Example:**

```qd
Wg wait!
```

