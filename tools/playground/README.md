# Quadrate Playground

A web-based REPL for trying Quadrate code in the browser. All code runs in a Docker sandbox.

## Setup

```bash
# Build Quadrate
make release

# Build sandbox Docker image
tools/playground/build-sandbox.sh

# Build and run playground
cd tools/playground
go build -o playground .
./playground
```

Open http://localhost:8080

## Tests

```bash
cd tools/playground
go test ./...
```

They use a fake `docker`, so Docker is not needed. `make tests` runs them too when Go is installed.

`make playgroundaudit` from the repository root looks the code and the Go standard library it
uses up in the Go vulnerability database. It needs `govulncheck`
(`go install golang.org/x/vuln/cmd/govulncheck@latest`), on `PATH` or where `go install` puts it.
CI runs it weekly and on pull requests that change the Go code or toolchain.

## Options

| Flag | Default | Description |
|------|---------|-------------|
| `-addr` | `:8080` | Listen address |
| `-image` | `quadrate-sandbox` | Docker sandbox image |
| `-timeout` | `5s` | Execution timeout |

## Security

All code runs in an isolated Docker container with:

- No network access
- Read-only filesystem
- 64MB memory limit
- 0.5 CPU limit
- 32 process limit
- Execution time limit, enforced both by the server and inside the container
- 256KB output limit (stdout and stderr combined); the run is stopped when it is exceeded
- No Linux capabilities
- Unprivileged user

## Features

- Syntax highlighting
- Line numbers
- Error line highlighting
- Example programs
- Ctrl+Enter to run
