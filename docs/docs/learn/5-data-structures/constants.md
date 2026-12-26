# Constants & Enums

Constants and enums define fixed values that cannot change.

## Defining constants

```qd
const Pi = 3.14159265358979
const MaxSize = 1000
const Greeting = "Hello, World!"
```

Constants are defined at the top level, outside functions.

## Using constants

```qd
const Pi = 3.14159265358979

fn circle_area(r:f64 -- area:f64) {
	dup * Pi *
}

fn circle_circumference(r:f64 -- c:f64) {
	2.0 * Pi *
}

fn main() {
	5.0 circle_area print nl           // 78.5398
	5.0 circle_circumference print nl  // 31.4159
}
```

## Constant types

Constants can be any basic type:

```qd
// Integer constants
const MaxRetries = 3
const BufferSize = 4096
const InvalidId = -1

// Flags are integers too: true is 1, false is 0
const Debug = true

// Float constants
const Pi = 3.14159265358979
const E = 2.71828182845905
const Epsilon = 0.00001

// String constants
const Version = "1.0.0"
const AppName = "MyApp"
```

## Constants vs variables

| Feature | Constant | Local variable | Module-level `var` |
|---------|----------|----------------|--------------------|
| Defined at | Top level | Inside functions | Top level |
| Can change | No | Yes | Yes |
| Scope | Global | Function | Global |
| Syntax | `const Name = value` | `value -> Name` | `var Name = init` |

## Module-level `var`

Use `var` when you need a mutable value that lives across function calls. The initializer is required; the `:type` annotation is optional — when you omit it, the type is inferred from the initializer (integer literal → `i64`, float literal → `f64`, string literal → `str`, or the shape of a referenced `const`'s value). `pub var` exports it.

```qd
var Counter = 0            // inferred i64
pub var Greeting = "hi"    // inferred str
var Port:i64 = 8080        // explicit type when the initializer is not enough

fn bump() {
	Counter 1 + -> Counter
}

fn main() {
	bump bump bump
	Counter print nl    // 3
}
```

Write `:type` explicitly to force a specific type; inference only chooses between `i64`, `f64` and `str`, and `var P = null` makes a `ptr` that starts empty. A global is a 64-bit slot, so a sized integer type such as `u8` is rejected there.

A global can also hold an array or a function value. Write its type, unless an array literal names its element type:

```qd
var Cells:[]f64 = [4]f64           // four zeros
var Seen = []i64                   // empty; the literal says []i64
var Show:fn(i64 --) = &plain

fn plain(n:i64 -- ) { print nl }
fn loud(n:i64 -- ) { "!" print print nl }

fn main() {
	Cells 1 2.5 set
	Seen 7 append -> Seen
	Cells len print nl          // 4
	Seen 0 nth Show call        // prints: 7
	&loud -> Show
	Seen 0 nth Show call        // prints: !7
}
```

Each is checked by its type: storing a `[]i64` in `Cells`, or a function that takes two values in `Show`, is a compile error.

Writes use the same `-> Name` syntax as locals — if `Name` matches a module-level `var`, the write always targets the global; locals never shadow globals. Pick a different name if you need a local.

## Built-in constants

| Constant | Value | Type | Description |
|----------|-------|------|-------------|
| `true` | 1 | i64 | Boolean true |
| `false` | 0 | i64 | Boolean false |
| `Ok` | 0 | i64 | The status of a call that succeeded |
| `Err` | 1 | i64 | The generic error code (a failed call's status is its own error code, which may be another value) |
| `null` | 0 | ptr | Null pointer |

Use `null` for an empty nullable field, `?T`, in a struct:

```qd
struct Node {
	value:i64
	next:?Node
}

Node { value = 1 next = null }
<<next null == if { "end of list" print nl }
```

## Naming convention

Use PascalCase for constants and variables, both locals and module-level `var`s:

```qd
const MaxConnections = 100
const DefaultTimeout = 30
const ApiBaseUrl = "https://api.example.com"

var OpenConnections = 0

fn connect(max_wait:i64 -- ok:i64) {
	-> MaxWait
	OpenConnections 1 + -> OpenConnections
	MaxWait DefaultTimeout <=
}
```

Function names, function parameters and struct fields are snake_case, and structs are PascalCase.

## Constants for configuration

```qd
const DebugMode = 1
const LogLevel = 2
const MaxThreads = 8

fn main() {
	DebugMode if {
		"Debug mode enabled" print nl
	}

	LogLevel 2 >= if {
		"Verbose logging" print nl
	}
}
```

## Constants for magic numbers

Replace magic numbers with named constants:

### Before (unclear)

```qd
fn is_valid_port(port:i64 -- valid:i64) {
	fn { 0 > } fn { 65535 <= } bi and
}
```

### After (clear)

```qd
const MinPort = 1
const MaxPort = 65535

fn is_valid_port(port:i64 -- valid:i64) {
	fn { MinPort >= } fn { MaxPort <= } bi and
}
```

## Constants for error codes

```qd
const ErrNone = 0
const ErrNotFound = 1
const ErrPermission = 2
const ErrTimeout = 3

fn handle_error(code:i64 -- ) {
	switch {
		ErrNone { "Success" print nl }
		ErrNotFound { "Not found" print nl }
		ErrPermission { "Permission denied" print nl }
		ErrTimeout { "Timeout" print nl }
		_ { "Unknown error" print nl }
	}
}
```

## Constants for bit flags

`and` and `or` are logical -- they answer 0 or 1 -- so flags are combined and tested with the
`bits` module.

```qd
use bits

const FlagRead = 1
const FlagWrite = 2
const FlagExecute = 4

fn has_read(flags:i64 -- result:i64) {
	FlagRead bits::and 0 !=
}

fn has_write(flags:i64 -- result:i64) {
	FlagWrite bits::and 0 !=
}

fn main() {
	FlagRead FlagWrite bits::or -> Permissions
	Permissions print nl            // 3

	Permissions has_read print nl   // 1
	Permissions has_write print nl  // 1
	FlagRead has_write print nl     // 0
}
```

## Computed constants

Constants must be literal values. For computed values, use functions:

```qd
const HoursPerDay = 24
const DaysPerWeek = 7

fn hours_per_week( -- h:i64) {
	HoursPerDay DaysPerWeek *
}

fn main() {
	hours_per_week print nl  // 168
}
```

## Module constants

Constants can be accessed from other modules:

```qd
// config/config.qd
pub const AppVersion = "2.0.0"
pub const MaxUsers = 1000
```

<!-- doccheck: skip imports a config module the reader creates above -->
```qd
// main.qd
use config

fn main() {
	"Version: " print config::AppVersion print nl
}
```

## Enums

Enums define a set of named integer constants under a common scope. Values auto-increment from 0, or can be set explicitly.

```qd
enum Color {
	Red        // 0
	Green      // 1
	Blue       // 2
}

enum HttpStatus {
	Ok = 200
	NotFound = 404
	ServerError = 500
}
```

### Using enums

Enum values are accessed with `EnumName::Variant` and are regular `i64` values:

```qd
enum Direction {
	Up
	Down
	Left
	Right
}

fn describe(d:i64 -- ) {
	switch {
		Direction::Up { "up" print nl }
		Direction::Down { "down" print nl }
		Direction::Left { "left" print nl }
		Direction::Right { "right" print nl }
		_ { "unknown" print nl }
	}
}

fn main() {
	Direction::Up describe        // prints: up
	Direction::Left describe      // prints: left

	// Enums are i64 — arithmetic and comparison work
	Direction::Up Direction::Down == if {
		"same" print nl
	} else {
		"different" print nl
	}
}
```

### Explicit values

Variants auto-increment from the previous value. Explicit values reset the counter:

```qd
enum Token {
	Int            // 0
	Float          // 1
	Str = 10       // 10
	Ident          // 11
	Plus = 20      // 20
	Minus          // 21
	Eof = -1       // -1
}
```

### Public enums

Use `pub enum` to export from a module:

```qd
// status.qd
pub enum Status {
	Ok
	Error = -1
	Pending = 100
}
```

## What's next?

Learn about [Error Handling](../6-error-handling/basics.md) to write robust code.
