# Tests

Quadrate test suite.

## Structure

```
tests/
├── qd/           # Quadrate language tests (.qd files with .out expected output)
│   └── args/     # CLI argument passing tests
├── build_cache/  # quadc build cache tests
├── embed/        # Embedding API tests
├── formatter/    # Code formatter tests, and test_errors.sh for its failures
├── linter/       # Linter tests
├── fuzz/         # Fuzzing tests with libFuzzer
├── quad/         # quad command tests
├── quadc/        # quadc command-line tests
├── quadpm/       # Package manager tests
├── run_all.sh    # Unified test runner (main entry point)
├── run_cli_surface_test.sh  # Every tool's --help, completions and shared options
├── run_examples_test.sh     # Behaviour of the command-line programs in examples/
├── run_http_test.sh         # HTTP client and server tests
├── run_memory_test.sh       # Peak-memory regression checks
├── run_mtls_test.sh         # mTLS tests
├── run_tls_server_test.sh   # tls::accept, tls::send and tls::receive tests
├── run_tools_test.sh        # Tool behaviour tests
├── timeout.sh               # Sourced by the scripts: `timeout` where coreutils is missing
└── external_modules.txt     # External modules for testing
```

## Running tests

### All tests

```bash
make tests
```

### Specific test suites

```bash
# Run specific suite
make tests SUITE=qd
make tests SUITE=formatter
make tests SUITE=linter
make tests SUITE=embed
make tests SUITE=args

# Available suites: cpp, lsp, qd, formatter, linter, embed, quadpm, tools, examples, args, stdlib, mtls, playground, fuzz
```

### Individual tests

```bash
# Run specific test by name
make tests TEST=arrays/basic

# Run only previously failed tests
make tests-failed

# Clear failed test cache
make tests-clear
```

The summary at the end of a run repeats the last lines of the first few failures. The full log of a
failed C++ or LSP test is kept in `build/debug/failed-test-logs/<test>.txt` until that test fails again.

### Memory testing

```bash
# Run with valgrind
make valgrind

# Run specific suite with valgrind
make valgrind SUITE=qd
```

### Fuzzing

```bash
# Run fuzzer (60 seconds by default)
make fuzz

# Custom duration and max input length
make fuzz TIME=60 LEN=5000
```

## Test suites

### C++ unit tests (`cpp`)

Tests for C++ components (parser, semantic validator, etc.). Located in `lib/*/tests/`.

```bash
bash tests/run_all.sh --suite cpp
```

### LSP tests (`lsp`)

Language Server Protocol tests. Python-based tests in `cmd/quadlsp/tests/`.

```bash
bash tests/run_all.sh --suite lsp
```

### Quadrate language tests (`qd`)

Tests for Quadrate language features. Each test is a `.qd` file with corresponding `.out` file containing expected output.

```bash
bash tests/run_all.sh --suite qd
```

A `.qd` file with no `.out`/`.expected`/`.err`/`.runtime_err` is skipped here, and is either a
helper module imported by a sibling test or a file another suite drives. Which one is stated in
the skip line, and `tools/check_test_expectations.py` (the `reference` suite) fails if a file is
neither — so a forgotten `.out` is an error rather than a silent skip.

### Formatter tests (`formatter`)

Tests that code formatter produces expected output and is idempotent.

```bash
bash tests/run_all.sh --suite formatter
```

### Linter tests (`linter`)

Tests for quadlint static analysis tool.

```bash
bash tests/run_all.sh --suite linter
```

### Embedding tests (`embed`)

Tests for embedding Quadrate in C/C++ applications via the JIT API.

```bash
bash tests/run_all.sh --suite embed
```

### Package manager tests (`quadpm`)

Tests for quadpm package manager.

```bash
bash tests/run_all.sh --suite quadpm
```

### CLI argument tests (`args`)

Tests for command-line argument passing via `--` separator.

```bash
bash tests/run_all.sh --suite args
```

### Tool tests (`tools`)

Two scripts. `run_tools_test.sh` covers the behaviour of `quadfmt --uses`, `quaddoc`,
`quadrepl`, `quadfmt`'s stdin mode and `quadc`'s output naming, and runs `check_docs_test.py`,
the tests of `tools/check_docs.py` (`make docscheck`), and `check_wrap_vulns_test.py`, those of
`tools/check_wrap_vulns.py`, which need no network.
`run_cli_surface_test.sh` covers what all eight tools share: the shape of `--help`
(title line, `Usage:`, an `Options:` block opening with `-h`/`-v`/`--no-color`
worded identically, `Examples:`), the one-line `--version` format, that an
unrecognised option is two lines on stderr and exit 1, and that every option in
a tool's `--help` is completable from all three of `completions/quad.bash`,
`completions/_quad` and `completions/quad.fish` (and that the Makefile installs
each under a name the shell will actually look for).

```bash
bash tests/run_all.sh --suite tools
```

Add a tool and it must pass the surface checks: append its name to `TOOLS` in
`run_cli_surface_test.sh`, build its help with `qdcli::Help` (`lib/cli/src/help.cc`)
so the layout comes out right by construction, and add it to all three completion
files — `completions/quad.bash` (a `complete -F` line), `completions/_quad` (the
`#compdef` line and a `$service` branch) and `completions/quad.fish` (the
`__quad_tools` list). The Makefile's `COMPLETION_LINKS` gives it the bash and
fish links.

### Example program tests (`examples`)

`run_examples_test.sh` runs `sha256sum`, `wc`, `csvcut`, `dc` and `donut` from `examples/`
and checks their output and exit status. `links-api` is a server, and is checked by
`run_http_test.sh` in the `http` suite.

```bash
bash tests/run_all.sh --suite examples
```

### Standard library tests (`stdlib`)

Tests that use external stdlib modules (requires network access to clone).

```bash
bash tests/run_all.sh --suite stdlib
```

### TLS tests (`mtls`)

Tests for mutual TLS functionality (requires openssl). A client with a trusted
certificate must get an answer from the server; one with no certificate, or with one from
another CA, must be refused.

The suite also runs `run_tls_server_test.sh`: a Quadrate server using `tls::accept`,
`tls::send` and `tls::receive` on the loopback, with `openssl s_client` as its client.

```bash
bash tests/run_all.sh --suite mtls
```

### Playground tests (`playground`)

The Go tests of the playground server in `tools/playground`: the sandbox's time and output
limits, and container removal. They use a fake `docker`, so they need Go but not Docker, and
are skipped when `go` is missing. In CI, `.github/workflows/playground.yml` runs them.

```bash
bash tests/run_all.sh --suite playground
```

### Fuzz tests (`fuzz`)

Fuzzing tests using libFuzzer (requires clang). Runs for 10 seconds by default.

```bash
bash tests/run_all.sh --suite fuzz

# Custom duration
bash tests/run_all.sh --suite fuzz --fuzz-time 60
```

## Adding tests

### Quadrate language tests

1. Create `tests/qd/category/test_name.qd`
2. Run manually: `quadc -r tests/qd/category/test_name.qd`
3. Save expected output: `tests/qd/category/test_name.out`

The test runner will automatically discover and run new tests.

### Formatter tests

1. Create input file: `tests/formatter/test_name.qd`
2. Create expected output: `tests/formatter/expected/test_name.qd`

The formatter will be run on the input and compared to expected output, then run again to verify idempotency.

### Other test suites

See the respective directories and their README files for specific instructions.

## External modules

Tests can depend on external Quadrate modules listed in `external_modules.txt`. These are automatically cloned or built during test setup.

To skip external module tests locally, they will be skipped if modules fail to clone.
