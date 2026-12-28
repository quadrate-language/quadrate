# Quadrate

Quadrate is a statically typed, stack-based concatenative language that compiles to native code via LLVM.

> For users: see **https://quad.r8.rs** for documentation, tutorials, and the online playground.

## Building

Requires: Meson, Ninja, C++20 compiler (Clang recommended), LLVM 14+

```bash
make debug          # Debug build
make release        # Optimized build
make tests          # Run test suite (1838 tests)
make format         # Format C/C++ source
```

### Platform dependencies

**Arch Linux**: `pacman -S meson clang ninja llvm readline openssl`

**Debian/Ubuntu**: `apt install clang llvm-dev meson ninja-build libreadline-dev libssl-dev pkg-config`

**Alpine**: `apk add bash clang clang-dev compiler-rt llvm-dev meson musl-dev readline-dev openssl-dev pkgconf`

### Build outputs

```
dist/bin/           Binaries (quad, quadc, quadfmt, quadlint, quadlsp, quadpm, quadrepl, quaddoc)
dist/lib/           Shared libraries (libqdrt.so, libqd.so)
dist/lib/quadrate/  Static libraries for embedding
dist/include/       C/C++ headers for embedding
dist/share/         Standard library modules, completions, API docs
```

## Project structure

```
cmd/                Command-line tools (quad, quadc, quadfmt, quadlint, quadlsp, quadpm, quadrepl, quaddoc)
lib/qc/             Compiler frontend (parser, semantic validator)
lib/llvmgen/        LLVM code generator
lib/interp/         AST interpreter (no LLVM)
lib/rt/             Runtime library (stack, strings, context)
lib/qd/             Build/execution driver
stdlib/*/           Standard library modules (40 modules)
tests/              Test suite
examples/           Example programs
docs/               Documentation site (ProperDocs)
tools/              Playground, scripts
```

## Testing

```bash
make tests                          # Full suite
make tests TEST=regex               # Single test
make tests SUITE=stdlib             # Single suite
make valgrind                       # Memory leak checks
make fuzz                           # Fuzz testing (requires clang)
```

## Releasing

```bash
make tag BUMP=patch                 # Create an annotated tag for the next version (0.2.0 -> 0.2.1)
git push && git push origin 0.2.1  # CI builds tarballs on tagged commits
```

See [CONTRIBUTING.md](./CONTRIBUTING.md) for the full release workflow.

## Links

- **Documentation**: https://quad.r8.rs
- **Playground**: https://quad.r8.rs/play/
- **Issues**: https://github.com/quadrate-language/quadrate/issues
- **Pull requests**: https://github.com/quadrate-language/quadrate/pulls

## License

Compiler: GNU General Public License v3.0 or later. The front end (`lib/qc`) and code generator (`lib/llvmgen`) carry the Quadrate Embedding Exception.

Standard library, runtime and embedding API (`libqd`): Apache License 2.0

`libqd` also contains `lib/qc`, `lib/llvmgen` and the u8t tokenizer, which are covered by the [Quadrate Embedding Exception](./LICENSE-EXCEPTION), so programs that embed Quadrate through `qd.h` may be distributed under any license. See [LICENSE](./LICENSE) and [LICENSE-EXCEPTION](./LICENSE-EXCEPTION).

The runtime, and so a compiled program, contains mpdecimal (BSD-2-Clause): include its notice from [THIRD-PARTY-NOTICES](./THIRD-PARTY-NOTICES) when you distribute one.
