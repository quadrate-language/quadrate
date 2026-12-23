# dc

Desk calculator clone - a reverse-polish notation calculator.

## Run

```bash
quad run dc.qd
quad run dc.qd -- FILE...
quad run dc.qd -- -e "2 3+ p"
quad run dc.qd -- --expression="2 3+ p" --file=FILE
```

`-e` and `-f` may be repeated and run in the order given, then the other files.

## Usage

```
5 3 + p    # prints 8
10 2 / p   # prints 5
q          # quit
```

Tokens need no spaces between them: `5 3+p` is the same as `5 3 + p`. A negative number is
written `_2`; `-2` is one too where a word starts, and `5 3-` subtracts. Numbers are `f64`,
where the original `dc` has unlimited precision.

## Features

- Interactive REPL
- Standard library usage (`io::`, `os::`, `strings::`, etc.)
- Stack code throughout: the calculator's stack in globals, and a word of a line for each
  operator
- Command-line argument parsing as a `fold`
- File I/O
