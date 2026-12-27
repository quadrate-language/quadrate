# Contributing to Quadrate

Thank you for your interest in contributing to Quadrate! We welcome contributions of all kinds, including bug reports, feature requests, documentation improvements, and code contributions.

## Building the project

### Prerequisites
- Meson 0.55 or higher
- C++20 compatible compiler (GCC 10+, Clang 10+)
- Make
- LLVM 14+ (for code generation)
- clang-format (for code formatting)
- valgrind (optional, for memory leak testing)

Note: The u8t tokenizer library is fetched automatically via meson subprojects.

### Build commands

```bash
# Debug build (with sanitizers enabled)
make debug

# Release build
make release

# Build examples
make examples

# Run tests
make tests

# Format code
make format

# Clean build artifacts
make clean
```

Build outputs are placed in the `dist/` directory:
- `dist/bin/` - Executables (quadc, quadfmt) - built from `cmd/`
- `dist/lib/` - Shared libraries (libqdrt.so, libqd.so)
- `dist/lib/quadrate/` - Static libraries (librt.a, libqd.a, etc.)
- `dist/include/quadrate/` - Public headers

Intermediate build files are in `build/debug/` or `build/release/`.

## Running tests

```bash
# Run all tests
make tests

# Run tests with valgrind (memory leak detection)
make valgrind
```

Tests are organized across multiple locations:
- Language feature tests: `tests/qd/` (.qd files with expected outputs)
- Standard library tests: `tests/qd/stdlib/` (unit tests using the `testing` module)
- C/C++ unit tests: `lib/*/tests/` and `stdlib/*/tests/` (Meson test framework)
- Formatter tests: `tests/formatter/`
- Linter tests: `tests/linter/`
- Embedding tests: `tests/embed/`
- LSP tests: `cmd/quadlsp/tests/` (Python)
- Playground tests: `tools/playground/` (Go)

Run specific tests with `make tests TEST=arrays/basic` or suites with `make tests SUITE=qd`.
Use `bash tests/run_all.sh --list` to see all available tests.

## Code style

Quadrate follows a consistent code style enforced by `.clang-format`:

- **Indentation**: Tabs (width: 4)
- **Brace style**: Attached (opening brace on same line)
- **Naming conventions** (C/C++ code):
  - Classes/Namespaces: PascalCase (`Ast`, `Compiler`)
  - Functions/Variables: camelCase (`generate`, `tokenText`)
  - Constants: UPPER_SNAKE_CASE
- **Naming conventions** (Quadrate code, see [the specification](docs/docs/specification.md#233-identifiers)):
  - Structs, constants and variables (locals and `var` globals): PascalCase (`HttpRequest`, `MaxSize`, `FilePath`)
  - Functions, function parameters and struct fields: snake_case (`read_file`, `max_retries`)
  - Type parameters: single uppercase letters (`T`)
- **Line length**: 120 characters maximum
- **Pointer/Reference alignment**: Left (`int* ptr`, not `int *ptr`)

### Formatting your code

Format your code before submitting:

```bash
# Format all C++ files
make format
```

## Project structure

```
quadrate/
├── cmd/          # Command-line tools
│   ├── quadc/    # Compiler
│   ├── quadfmt/  # Formatter
│   ├── quadlsp/  # Language server
│   └── ...
├── lib/          # Toolchain libraries (the language itself)
│   ├── qc/       # Compiler frontend (parser, AST, semantic analysis)
│   ├── qd/       # Embedding API (libqd)
│   ├── rt/       # Runtime (librt)
│   ├── llvmgen/  # LLVM code generator
│   ├── interp/   # AST interpreter (no LLVM)
│   └── ...       # cli, version
├── stdlib/       # Standard library modules (fmt, io, json, math, ...)
├── examples/     # Example programs
├── tests/        # Test suite
└── docs/         # Documentation source
```

Editor integrations are in separate repositories:
- **Neovim**: https://github.com/quadrate-language/quadrate.nvim
- **VS Code**: https://github.com/quadrate-language/quadrate-vscode

Toolchain libraries under `lib/` follow the structure:
```
lib/name/
├── meson.build
├── include/quadrate/name/  # Public headers
├── src/                    # Implementation
└── tests/                  # Unit tests
```

Standard library modules under `stdlib/` come in two shapes. C-backed ones add a
Quadrate surface on top of a C implementation:
```
stdlib/name/
├── meson.build             # plus a subdir() line in stdlib/meson.build
├── include/quadrate/name/  # Public headers
├── src/                    # C implementation
├── qd/name/name.qd         # Quadrate surface
└── tests/                  # Unit tests
```

Pure-Quadrate ones are just the source, with no build wiring:
```
stdlib/name/
└── qd/name/name.qd
```

## Compiler warnings

All warnings are treated as errors (`-Werror`). The build uses comprehensive warning flags including:
- `-Wall -Wextra -Wpedantic`
- `-Wconversion -Wsign-conversion`
- `-Wshadow -Wnull-dereference`

Ensure your code compiles without warnings.

## Submitting contributions

Quadrate is hosted on [GitHub](https://github.com/quadrate-language/quadrate). We use pull requests:

### Opening a pull request

1. Fork the repository and make your changes in a branch
2. Commit with clear, descriptive messages
3. Push the branch and open a pull request:

```bash
gh pr create --fill
```

CI runs the Alpine, Debian and Arch Linux checks on every pull request.

### Commit messages

Write clear commit messages:

```
Short summary (50 chars or less)

More detailed explanation if needed. Wrap at 72 characters.
Explain what changed and why, not how (the diff shows how).

- Use bullet points for multiple changes
- Reference issues if applicable
```

### Before submitting

- [ ] Code compiles without warnings (`make debug` or `make release`)
- [ ] Tests pass (`make tests`)
- [ ] Code is formatted (`make format`)
- [ ] New features include tests
- [ ] Public API changes are documented
- [ ] Examples in the docs do what their comments say (`make docscheck`; [how to write a result](./docs/README.md#examples-are-checked))
- [ ] If a wrap in `subprojects/` changed: `make wrapaudit` finds nothing

## Releasing

1. Run `make wrapaudit`, which looks up the C dependencies pinned in
   `subprojects/*.wrap` in OSV and NVD. CI also runs it weekly.
2. Update `CHANGELOG.md`
3. Bump version and tag:
   ```bash
   make tag BUMP=patch   # 0.2.0 -> 0.2.1
   make tag BUMP=minor   # 0.2.0 -> 0.3.0
   make tag BUMP=major   # 0.2.0 -> 1.0.0
   ```
4. Push code and tag:
   ```bash
   git push && git push origin <tag>
   ```
5. CI builds on Alpine, Debian, and Arch Linux. Pushing the tag also runs
   the release workflow, which builds the glibc and musl tarballs and
   attaches them to the GitHub Release automatically.
6. The same tag triggers the AUR publish workflow, which stamps
   `pkg/aur/quadrate/PKGBUILD` with the new version and pushes it.

To build a release tarball locally (e.g. for testing): `make dist`

## Reporting issues

Report bugs and request features via the [issue tracker](https://github.com/quadrate-language/quadrate/issues).

Include:
- Quadrate version
- Operating system and compiler version
- Minimal reproduction case
- Expected vs. actual behavior

## Questions?

- Issues: https://github.com/quadrate-language/quadrate/issues
- Documentation: https://quad.r8.rs
- Maintainer: [@klahr](https://github.com/klahr)

## License

By contributing, you agree that your contributions will be licensed under the license of the part of the project they touch (see [LICENSE](./LICENSE)).

Contributions to `lib/qc` and `lib/llvmgen` are accepted under GPL-3.0-or-later WITH the [Quadrate Embedding Exception](./LICENSE-EXCEPTION) (`GPL-3.0-or-later WITH AdditionRef-Quadrate-Embedding-Exception`), so the exception keeps covering all of that code.
