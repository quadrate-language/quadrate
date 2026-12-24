# `use` regex

<!-- doccheck: page-context use regex -->

Regular expression matching using Thompson NFA.
Supports . * + ? | () [] [^] [a-z] ^ $ \d \w \s and escapes.
A group holds any pattern, other groups included. Groups do not capture.

## Constants

| Name | Value | Description |
|------|-------|-------------|
| `ErrSyntax` | `2` | Error: the pattern is malformed. |

## Functions

### `fn` is_match

Compile and test if pattern matches string.

**Signature:** `(pattern:str s:str -- result:i64)!`

| Parameter | Type | Description |
|-----------|------|-------------|
| `pattern` | `str` | Regex pattern |
| `s` | `str` | String to match |

| Output | Type | Description |
|--------|------|-------------|
| `result` | `i64` | 1 if matches, 0 otherwise |

| Error | Description |
|-------|-------------|
| `regex::ErrSyntax` | The pattern is malformed. The message says where |

**Example:**

```qd
"hello.*" "hello world" regex::is_match!  // Result
```
## Regex

Compiled regular expression.

### Struct

| Field | Type | Description |
|-------|------|-------------|
| `re` | `Nfa` | Internal NFA state |

### Constructors

#### `fn` compile

Compile a regex pattern.

**Signature:** `(pattern:str -- re:Regex)!`

| Parameter | Type | Description |
|-----------|------|-------------|
| `pattern` | `str` | Regular expression pattern |

| Output | Type | Description |
|--------|------|-------------|
| `re` | `Regex` | Compiled regex |

| Error | Description |
|-------|-------------|
| `regex::ErrSyntax` | The pattern is malformed. The message says where |

**Example:**

```qd
"[0-9]+" regex::compile!  // Re
```

### Methods

#### `fn` find

Find first match in string. Returns start and end (exclusive) indices. Returns -1 -1 if no match found.

**Signature:** `(self:Regex) find(s:str -- start:i64 end:i64)`

| Parameter | Type | Description |
|-----------|------|-------------|
| `s` | `str` | String to search |

| Output | Type | Description |
|--------|------|-------------|
| `start` | `i64` | Start index of match (-1 if none) |
| `end` | `i64` | End index of match, exclusive (-1 if none) |

**Example:**

```qd
"[0-9]+" regex::compile! "abc123def" regex::find  // Start End
```

---

#### `fn` find_all

Find all non-overlapping matches. Returns array of start/end pairs and count. Caller must free the returned array with mem::free.

**Signature:** `(self:Regex) find_all(s:str max:i64 -- results:ptr count:i64)`

| Parameter | Type | Description |
|-----------|------|-------------|
| `s` | `str` | String to search |
| `max` | `i64` | Maximum matches to find (-1 for unlimited) |

| Output | Type | Description |
|--------|------|-------------|
| `results` | `ptr` | Array of i64 pairs [start0, end0, start1, end1, ...] |
| `count` | `i64` | Number of matches found |

**Example:**

```qd
"[0-9]+" regex::compile! "a1b22c333" -1 regex::find_all  // Results Count
```

---

#### `fn` matches

Test if a string matches a compiled regex (full match).

**Signature:** `(self:Regex) matches(s:str -- result:i64)`

| Parameter | Type | Description |
|-----------|------|-------------|
| `s` | `str` | String to match |

| Output | Type | Description |
|--------|------|-------------|
| `result` | `i64` | 1 if matches, 0 otherwise |

---

#### `fn` match_count

Count non-overlapping matches in string.

**Signature:** `(self:Regex) match_count(s:str -- count:i64)`

| Parameter | Type | Description |
|-----------|------|-------------|
| `s` | `str` | String to search |

| Output | Type | Description |
|--------|------|-------------|
| `count` | `i64` | Number of matches |

**Example:**

```qd
"[0-9]+" regex::compile! "a1b22c333" regex::match_count  // N
```

---

#### `fn` release

Free a compiled regex.

**Signature:** `(self:Regex) release()`

**Example:**

```qd
"a+" regex::compile! regex::release
```

---

#### `fn` replace

Replace all matches with replacement string.

**Signature:** `(self:Regex) replace(s:str repl:str -- result:str)`

| Parameter | Type | Description |
|-----------|------|-------------|
| `s` | `str` | Input string |
| `repl` | `str` | Replacement string |

| Output | Type | Description |
|--------|------|-------------|
| `result` | `str` | String with all matches replaced |

**Example:**

```qd
"[0-9]+" regex::compile! "abc123def456" "#" regex::replace  // Result
```

