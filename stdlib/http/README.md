# http

HTTP client and server module for the Quadrate programming language.

## Installation

`http` ships with the Quadrate toolchain, so there is nothing to install:

```quadrate
use http
```

## Dependencies

This module depends on:
- [net](../net) - TCP sockets
- [tls](../tls) - TLS/SSL encryption
- OpenSSL (libssl, libcrypto) - System libraries

## Usage

### HTTP Client

```qd
use http

fn main() {
    // Simple GET request
    "https://example.com" http::get! -> Resp
    Resp <<status print nl
    Resp <<body print nl
    Resp http::close
}
```

### HTTP Client with Custom Headers

```qd
use http

fn main() {
    "https://api.example.com/data" http::new -> Req
    Req "POST" http::method
    Req "Content-Type" "application/json" http::header
    Req "Authorization" "Bearer token123" http::header
    Req "{\"key\":\"value\"}" http::body

    Req http::send! -> Resp
    Resp <<status print nl
    Resp <<body print nl

    Req http::free_request
    Resp http::close
}
```

### HTTP Server (Gin-inspired API)

```qd
use http

fn main() {
    http::engine -> E

    // Register routes
    E "/" fn (c:http::Ctx -- ) {
        200 "Hello, World!" http::string
    } http::GET

    E "/users/:id" fn (c:http::Ctx -- ) {
        dup "id" http::param 200 swap http::string
    } http::GET

    E "/api/data" fn (c:http::Ctx -- ) {
        200 "{\"ok\":true}" http::json
    } http::POST

    // Start server
    E ":8080" http::run!

    E http::free_engine
}
```

### Route Groups and Middleware

```qd
use http

fn main() {
    http::engine -> E

    // Global middleware
    E fn (c:http::Ctx -- ) {
        "X-Server" "Quadrate" http::set_header
    } http::use

    // API group
    E "/api" http::group -> Api

    Api "/users" fn (c:http::Ctx -- ) {
        200 "[]" http::json
    } http::group_GET

    E ":8080" http::run!
    E http::free_engine
}
```

### Static File Serving

```qd
use http

fn main() {
    http::engine -> E

    // Serve files from ./public at /static/*
    E "/static/*" fn (c:http::Ctx -- ) {
        "/static" "./public" http::static
    } http::GET

    E ":8080" http::run!
    E http::free_engine
}
```

## API Reference

### Client Functions

- `http::new(url:str -- req:ptr)` - Create new request builder
- `http::method(req:ptr method:str -- )` - Set HTTP method
- `http::header(req:ptr name:str value:str -- )` - Add header
- `http::body(req:ptr body:str -- )` - Set request body
- `http::cert(req:ptr cert:str key:str -- )` - Set client certificate for mTLS
- `http::max_response(req:ptr bytes:i64 -- )` - Set the largest response to accept, headers included (default 64 MiB)
- `http::timeout(req:ptr ms:i64 -- )` - Set the most time the whole request may take, in milliseconds (default 30 seconds)
- `http::send(req:ptr -- resp:Response)!` - Execute request
- `http::get(url:str -- resp:Response)!` - Simple GET request
- `http::free_request(req:ptr -- )` - Free request object
- `http::close(resp:Response -- )` - Close response

### Server Functions

- `http::engine( -- engine:ptr)` - Create HTTP engine
- `http::GET/POST/PUT/DELETE/ANY(engine:ptr path:str handler:ptr -- )` - Register routes
- `http::use(engine:ptr middleware:ptr -- )` - Add middleware
- `http::run(engine:ptr addr:str -- )!` - Start server (blocking)
- `http::handle_one(engine:ptr addr:str -- handled:i64)!` - Handle a request if one is waiting (non-blocking); the first call starts listening
- `http::stop(engine:ptr -- )` - Stop server
- `http::free_engine(engine:ptr -- )` - Free engine

`http::run` handles up to 1024 connections at a time, or half the process's file descriptor limit
(`ulimit -n`) if that is lower, and answers a further one with `503 Service Unavailable`. An open SSE stream
counts as one. A client has 10 seconds to send a request's head and 60 more for its body, and is
disconnected about a minute after it stops taking its response.

### Context Methods

- `http::param(c:Ctx name:str -- value:str)` - Get path parameter
- `http::query_param(c:Ctx name:str -- value:str)` - Get query parameter
- `http::get_header(c:Ctx name:str -- value:str)` - Get request header
- `http::string(c:Ctx status:i64 body:str -- )` - Send text response
- `http::json(c:Ctx status:i64 body:str -- )` - Send JSON response
- `http::html(c:Ctx status:i64 body:str -- )` - Send HTML response
- `http::set_header(c:Ctx name:str value:str -- )` - Set response header
- `http::abort(c:Ctx status:i64 body:str -- )` - Abort with error

### Route Groups

- `http::group(engine:ptr prefix:str -- group:ptr)` - Create route group
- `http::group_use(group:ptr middleware:ptr -- )` - Add middleware to group
- `http::group_GET/POST/PUT/DELETE(group:ptr path:str handler:ptr -- )` - Register group routes

### Static Files

- `http::static_file(c:Ctx filepath:str -- )` - Serve single file
- `http::static(c:Ctx prefix:str fs_path:str -- )` - Serve directory

Both send `ETag`, `Last-Modified` and `Cache-Control: no-cache`, and answer `304 Not Modified` when the
client's copy is current. A handler that sets one of these with `http::set_header` first replaces it, e.g.
`c "Cache-Control" "max-age=3600" http::set_header`.

## Error Codes

- `http::ErrConnect (2)` - Connection failed
- `http::ErrTls (3)` - TLS handshake failed
- `http::ErrTimeout (4)` - Request timeout
- `http::ErrParse (5)` - Response parse error
- `http::ErrInvalidUrl (6)` - Invalid URL format
- `http::ErrRedirect (7)` - Too many redirects
- `http::ErrMemory (8)` - Memory allocation failed
- `http::ErrSend (9)` - Send failed
- `http::ErrReceive (10)` - Receive failed
- `http::ErrTooLarge (11)` - Response larger than the maximum
- `http::ErrBind (20)` - Server bind failed
- `http::ErrAccept (21)` - Accept failed

## HTTP Status Constants

All standard HTTP status codes are available as constants:
- `http::StatusOK (200)`
- `http::StatusCreated (201)`
- `http::StatusNotFound (404)`
- `http::StatusInternalServerError (500)`
- ... and many more

## License

Apache 2.0

## Contributing

Contributions welcome! Please open an issue or pull request on [GitHub](https://github.com/quadrate-language/quadrate).
