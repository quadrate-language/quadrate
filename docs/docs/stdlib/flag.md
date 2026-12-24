# `use` flag

<!-- doccheck: page-context use flag -->

<!-- doccheck: page-context use os -->

<!-- doccheck: page-setup os::args flag::parse -> F -->

Command-line flag parsing.
Error codes: Ok=0 (success); error codes start at 2

## Constants

| Name | Value | Description |
|------|-------|-------------|
| `ErrInvalidValue` | `4` | Error: Invalid value format. |
| `ErrNotFound` | `2` | Error: Flag not found. |
| `ErrNoValue` | `3` | Error: Value not found (flag exists but has no value). |

## Flag

Parsed command-line arguments.

### Struct

| Field | Type | Description |
|-------|------|-------------|
| `argc` | `i64` | Argument count |
| `argv` | `str` | Arguments string |

### Constructors

#### `fn` parse

Parse command-line arguments.

**Signature:** `(args:[]str -- f:Flag)`

| Parameter | Type | Description |
|-----------|------|-------------|
| `args` | `[]str` | Argument array, as os::args returns |

| Output | Type | Description |
|--------|------|-------------|
| `f` | `Flag` | Parsed flags |

**Example:**

```qd
os::args flag::parse  // F
```

### Methods

#### `fn` boolean

Check if a boolean flag exists.

**Signature:** `(f:Flag) boolean(name:str -- present:i64)`

| Parameter | Type | Description |
|-----------|------|-------------|
| `name` | `str` | Flag name (e.g., "--verbose") |

| Output | Type | Description |
|--------|------|-------------|
| `present` | `i64` | 1 if found, 0 otherwise |

**Example:**

```qd
F "--verbose" flag::boolean if { "verbose" print nl }
```

---

#### `fn` destroy

Free a Flag struct and its argv string.

**Signature:** `(f:Flag) destroy()`

**Example:**

```qd
F flag::destroy
```

---

#### `fn` either

Check if a boolean flag is given in either of its spellings.

**Signature:** `(f:Flag) either(short:str long:str -- present:i64)`

| Parameter | Type | Description |
|-----------|------|-------------|
| `short` | `str` | Short spelling (e.g., "-v") |
| `long` | `str` | Long spelling (e.g., "--verbose") |

| Output | Type | Description |
|--------|------|-------------|
| `present` | `i64` | 1 if either is found, 0 otherwise |

**Example:**

```qd
F "-v" "--verbose" flag::either if { "verbose" print nl }
```

---

#### `fn` float

Get float value of a flag. The whole value must be the number: "1.5x" is an error, not 1.5.

**Signature:** `(f:Flag) float(name:str -- value:f64)!`

| Parameter | Type | Description |
|-----------|------|-------------|
| `name` | `str` | Flag name |

| Output | Type | Description |
|--------|------|-------------|
| `value` | `f64` | Flag value as float |

| Error | Description |
|-------|-------------|
| `flag::ErrNotFound` | Flag not found |
| `flag::ErrNoValue` | Flag exists but has no value |
| `flag::ErrInvalidValue` | Value is not a number, or is too large for an f64 |

**Example:**

```qd
F "--rate" flag::float!  // Rate
```

---

#### `fn` int

Get integer value of a flag. The whole value must be the number: "12x" is an error, not 12.

**Signature:** `(f:Flag) int(name:str -- value:i64)!`

| Parameter | Type | Description |
|-----------|------|-------------|
| `name` | `str` | Flag name |

| Output | Type | Description |
|--------|------|-------------|
| `value` | `i64` | Flag value as integer |

| Error | Description |
|-------|-------------|
| `flag::ErrNotFound` | Flag not found |
| `flag::ErrNoValue` | Flag exists but has no value |
| `flag::ErrInvalidValue` | Value is not a decimal integer, or does not fit an i64 |

**Example:**

```qd
F "--count" flag::int!  // Count
```

---

#### `fn` positional

Get positional argument at index.

**Signature:** `(f:Flag) positional(index:i64 -- value:str)!`

| Parameter | Type | Description |
|-----------|------|-------------|
| `index` | `i64` | Position (0-based, skips flags starting with -) |

| Output | Type | Description |
|--------|------|-------------|
| `value` | `str` | Positional argument |

| Error | Description |
|-------|-------------|
| `flag::ErrNotFound` | Index out of bounds |

---

#### `fn` string

Get string value of a flag.

**Signature:** `(f:Flag) string(name:str -- value:str)!`

| Parameter | Type | Description |
|-----------|------|-------------|
| `name` | `str` | Flag name |

| Output | Type | Description |
|--------|------|-------------|
| `value` | `str` | Flag value |

| Error | Description |
|-------|-------------|
| `flag::ErrNotFound` | Flag not found |
| `flag::ErrNoValue` | Flag exists but has no value |

**Example:**

```qd
F "--name" flag::string!  // Name
```

