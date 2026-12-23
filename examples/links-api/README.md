# Links API

A bookmark store as a JSON HTTP API.

## Run

```bash
quad run links-api.qd
```

## Usage

```bash
# Service info
curl http://localhost:8080/

# List all links
curl http://localhost:8080/links

# Get a specific link
curl http://localhost:8080/links/0

# Search by title
curl http://localhost:8080/search?q=quadrate

# POST a JSON body (echoed back)
curl -X POST http://localhost:8080/echo -d '{"hello":"world"}'
```

## Features

- HTTP server with routing and path parameters (`http` module)
- JSON building with key-value pairs (`json` module)
- A JSON array from `map` and `strings::join`, and a search with `each`, the matches gathered
  on the stack
- Stack code throughout: every handler a `fn` with the request context on the stack
- Query parameter parsing
- Switch-based dispatch
- Error responses with status codes (400, 404), and an id that does not parse handled with a
  `switch` on the fallible call
