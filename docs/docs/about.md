# About Quadrate

Quadrate is a statically typed, stack-based concatenative language that compiles to native code via LLVM. It is designed for explicit data flow and compile-time verification.

## Design philosophy

Quadrate makes data flow explicit through stack-based evaluation. Every function declares its stack effect - what values it consumes and produces. This enables the compiler to validate all operations before execution.

```qd
fn double(x:i64 -- result:i64) {
	2 *
}
```

This function takes one integer and produces one integer. The signature documents the stack
effect, and the compiler enforces it. The body works on the value the caller left on the
stack; in a `fn` the name `x` is documentation only.

A function that would rather refer to its inputs by name is declared with `def`. Each input is
then taken off the stack on entry and bound as a local:

```qd
def sum_of_squares(a:i64 b:i64 -- r:i64) {
	a a * b b * +
}
```

## What "concatenative" means

In a concatenative language, placing two pieces of code side by side composes them: the second
works on the values the first left on the stack. No arguments are written at the call.

```qd
fn double(x:i64 -- result:i64) {
	2 *
}

fn increment(x:i64 -- result:i64) {
	1 +
}

fn double_then_increment(x:i64 -- result:i64) {
	double increment
}
```

Writing `double increment` means the same as writing out their bodies, `2 * 1 +`. That makes such
code easy to factor: a run of operations can be moved into a `fn` of its own and replaced by its name.

Quadrate is not purely concatenative. A `def` takes its inputs off the stack and binds them to
names, `->` stores a value in a local variable, and control flow such as `if` and `for` uses
blocks in braces. Code that refers to local names depends on where those names are bound, so it
can't always be moved as freely. Use the stack where the flow is clear, and names where they
make the code easier to read.

## Stack language heritage

Stack-based programming has a long history:

- **Forth** (1970) - The original, still used in embedded systems
- **PostScript** (1982) - Powers PDF rendering
- **Factor** (2003) - Modern stack language with advanced features

Quadrate builds on these foundations while adding static types, LLVM compilation, and a complete development toolchain.

## Design principles

**Explicit over implicit.** Operations and their effects are visible in the code.

**Compile-time over runtime.** Errors are caught during compilation, not execution.

**Simple over clever.** Straightforward solutions are preferred.

**Complete over minimal.** The toolchain includes formatter, linter, LSP, and package manager.

## Source code

Quadrate is open source and developed in the open:

**Repository:** [github.com/quadrate-language/quadrate](https://github.com/quadrate-language/quadrate)

Contributions, bug reports, and feedback are welcome: open an
[issue](https://github.com/quadrate-language/quadrate/issues) or a
[pull request](https://github.com/quadrate-language/quadrate/pulls) on GitHub.

## Built with

Quadrate wouldn't exist without these projects:

- **LLVM** - The compiler backend that generates native code
- **Meson** - The build system
- **Tree-sitter** - Powers the syntax highlighting in editors

## License

The Quadrate compiler is free software under the [GPL-3.0 License](https://www.gnu.org/licenses/gpl-3.0.html). The standard library, runtime and embedding API (`libqd`) are under the Apache License 2.0, and the compiler parts that `libqd` contains are covered by the [Quadrate Embedding Exception](https://github.com/quadrate-language/quadrate/blob/master/LICENSE-EXCEPTION), so programs that embed Quadrate may use any license. See [LICENSE](https://github.com/quadrate-language/quadrate/blob/master/LICENSE) and [LICENSE-EXCEPTION](https://github.com/quadrate-language/quadrate/blob/master/LICENSE-EXCEPTION).

Programs compiled with `quadc` link only the Apache-2.0 runtime and standard library, so you may distribute them under any license too.
