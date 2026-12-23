#define _DEFAULT_SOURCE
/**
 * @file http_server.c
 * @brief HTTP server implementation for Quadrate (Gin-inspired API)
 */

#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE // memmem, which _POSIX_C_SOURCE hides on macOS

#include "http_internal.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netinet/in.h>
#include <platform/net_platform.h>
#include <poll.h>
#include <quadrate/http/http.h>
#include <quadrate/rt/runtime.h>
#include <quadrate/rt/threads.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

// ============================================================
// Internal Structures
// ============================================================

// A file is read and sent this much at a time. The buffer is on the request thread's
// stack, which some platforms keep small.
#define HTTP_FILE_CHUNK 16384

// How long http::run waits after an accept that failed, e.g. for want of descriptors
#define HTTP_ACCEPT_RETRY_MS 10

// The modification time of a struct stat, with its nanoseconds
#ifdef __APPLE__
#define STAT_MTIM(st) ((st).st_mtimespec)
#else
#define STAT_MTIM(st) ((st).st_mtim)
#endif

/** HTTP Method enum */
typedef enum {
	HTTP_METHOD_GET,
	HTTP_METHOD_POST,
	HTTP_METHOD_PUT,
	HTTP_METHOD_DELETE,
	HTTP_METHOD_ANY
} http_method_t;

/** Route definition */
typedef struct {
	http_method_t method;
	char* path;	   // Pattern like "/users/:id"
	void* handler; // Function pointer
	int group_idx; // -1 for root, otherwise group index
} http_route_t;

/** Route group */
typedef struct {
	char* prefix;
	void* middlewares[HTTP_MAX_MIDDLEWARE];
	int middleware_count;
} http_group_t;

/** HTTP Engine */
typedef struct {
	// Who uses the engine: its owner until http::free_engine, http::run or http::handle_one
	// while it runs, and each request thread. Whoever brings it to 0 frees the engine.
	atomic_int refs;
	// The socket http::handle_one listens on, or -1. http::run keeps its own to itself.
	int server_fd;
	// The write end of the pipe that ends http::run, or -1 when it is not running. Whoever
	// takes it out closes it: http::stop, from any thread, or an http::run that fails.
	atomic_int stop_fd;

	// Routes
	http_route_t routes[HTTP_MAX_ROUTES];
	int route_count;

	// Global middleware
	void* middlewares[HTTP_MAX_MIDDLEWARE];
	int middleware_count;

	// Groups
	http_group_t groups[HTTP_MAX_GROUPS];
	int group_count;

	// Group handles (for cleanup)
	void* group_handles[HTTP_MAX_GROUPS];
	int group_handle_count;
} http_engine_t;

/** HTTP Context (matches Quadrate Ctx struct layout) */
typedef struct {
	qd_string_t* method;
	qd_string_t* path;
	qd_string_t* query;
	qd_string_t* headers;
	qd_string_t* body;
	qd_string_t* params;
	int64_t socket;
	int64_t responded;
	// Internal, not exposed to Quadrate: the headers `http::set_header` added
	qd_string_builder_t response_headers;
	// Internal: SSE mode flag (1 = SSE started, connection kept open)
	int sse_mode;
} http_ctx_t;

/** Thread arguments for request handling */
typedef struct {
	http_engine_t* engine;
	int client_fd;
} http_thread_args_t;

// Forward declaration
static void handle_request(http_engine_t* engine, int client_fd, qd_context* ctx);

// ============================================================
// Helper Functions
// ============================================================

/** Get HTTP status text */
static const char* http_status_text(int status) {
	switch (status) {
	case 200:
		return "OK";
	case 201:
		return "Created";
	case 204:
		return "No Content";
	case 301:
		return "Moved Permanently";
	case 302:
		return "Found";
	case 304:
		return "Not Modified";
	case 400:
		return "Bad Request";
	case 401:
		return "Unauthorized";
	case 403:
		return "Forbidden";
	case 404:
		return "Not Found";
	case 405:
		return "Method Not Allowed";
	case 408:
		return "Request Timeout";
	case 413:
		return "Content Too Large";
	case 431:
		return "Request Header Fields Too Large";
	case 500:
		return "Internal Server Error";
	case 501:
		return "Not Implemented";
	case 502:
		return "Bad Gateway";
	case 503:
		return "Service Unavailable";
	default:
		return "Unknown";
	}
}

/** Parse address string like ":8080" or "127.0.0.1:3000" */
static int parse_addr(const char* addr, char* host, size_t host_size, int* port) {
	const char* colon = strchr(addr, ':');
	if (!colon) {
		return -1;
	}

	if (colon == addr) {
		if (host_size < 8) {
			return -1; // "0.0.0.0" + null
		}
		memcpy(host, "0.0.0.0", 8);
	} else {
		size_t len = (size_t)(colon - addr);
		if (len >= host_size) {
			return -1;
		}
		memcpy(host, addr, len);
		host[len] = '\0';
	}

	// Validate port string contains only digits
	const char* port_str = colon + 1;
	if (*port_str == '\0') {
		return -1;
	}
	for (const char* p = port_str; *p; p++) {
		if (*p < '0' || *p > '9') {
			return -1;
		}
	}

	long port_val = strtol(port_str, NULL, 10);
	if (port_val <= 0 || port_val > 65535) {
		return -1;
	}
	*port = (int)port_val;

	return 0;
}

/** Match route pattern against path, extract params */
static bool match_route(const char* pattern, const char* path, char* params_out, size_t params_size) {
	params_out[0] = '\0';
	size_t params_len = 0;

	const char* p = pattern;
	const char* q = path;

	while (*p && *q) {
		// Wildcard: /* matches everything after
		if (*p == '/' && p[1] == '*' && p[2] == '\0') {
			// Store rest of path as "_path" param
			size_t rest_len = strlen(q);
			size_t needed = (size_t)(params_len > 0 ? 1 : 0) + 5 + 1 + rest_len + 1; // "_path=..."
			if (params_len + needed <= params_size) {
				if (params_len > 0) {
					params_out[params_len++] = '\n';
				}
				memcpy(params_out + params_len, "_path", 5);
				params_len += 5;
				params_out[params_len++] = '=';
				memcpy(params_out + params_len, q, rest_len);
				params_len += rest_len;
				params_out[params_len] = '\0';
			}
			return true; // Wildcard matches everything
		}

		if (*p == ':') {
			// Extract parameter name
			p++;
			const char* name_start = p;
			while (*p && *p != '/') {
				p++;
			}
			size_t name_len = (size_t)(p - name_start);

			// Extract value from path
			const char* val_start = q;
			while (*q && *q != '/') {
				q++;
			}
			size_t val_len = (size_t)(q - val_start);

			// Check bounds before adding to params
			size_t needed = (params_len > 0 ? 1 : 0) + name_len + 1 + val_len + 1;
			if (params_len + needed > params_size) {
				return false; // Params buffer too small
			}

			// Add to params
			if (params_len > 0) {
				params_out[params_len++] = '\n';
			}
			memcpy(params_out + params_len, name_start, name_len);
			params_len += name_len;
			params_out[params_len++] = '=';
			memcpy(params_out + params_len, val_start, val_len);
			params_len += val_len;
			params_out[params_len] = '\0';
		} else if (*p == *q) {
			p++;
			q++;
		} else {
			return false;
		}
	}

	// Check for wildcard at end of pattern (when path is exactly the prefix)
	if (*p == '/' && p[1] == '*' && p[2] == '\0') {
		return true;
	}

	// Both should be at end (or pattern could end with trailing slash)
	if (*p == '/' && !p[1]) {
		p++;
	}
	if (*q == '/' && !q[1]) {
		q++;
	}

	return (*p == '\0' && *q == '\0');
}

/** Convert method string to enum */
static http_method_t method_from_string(const char* method) {
	if (strcmp(method, "GET") == 0) {
		return HTTP_METHOD_GET;
	}
	if (strcmp(method, "POST") == 0) {
		return HTTP_METHOD_POST;
	}
	if (strcmp(method, "PUT") == 0) {
		return HTTP_METHOD_PUT;
	}
	if (strcmp(method, "DELETE") == 0) {
		return HTTP_METHOD_DELETE;
	}
	return HTTP_METHOD_ANY;
}

/** Find parameter value */
static const char* find_param(const char* params, const char* name, char* value_out, size_t max_len) {
	size_t name_len = strlen(name);
	const char* p = params;

	while (*p) {
		// Check if this line starts with name=
		if (strncmp(p, name, name_len) == 0 && p[name_len] == '=') {
			const char* val = p + name_len + 1;
			const char* end = strchr(val, '\n');
			size_t val_len = end ? (size_t)(end - val) : strlen(val);
			if (val_len >= max_len) {
				val_len = max_len - 1;
			}
			memcpy(value_out, val, val_len);
			value_out[val_len] = '\0';
			return value_out;
		}

		// Next line
		const char* nl = strchr(p, '\n');
		if (!nl) {
			break;
		}
		p = nl + 1;
	}

	value_out[0] = '\0';
	return NULL;
}

/** Find query parameter */
static const char* find_query_param(const char* query, const char* name, char* value_out, size_t max_len) {
	size_t name_len = strlen(name);
	const char* p = query;

	while (*p) {
		// Check if this segment starts with name=
		if (strncmp(p, name, name_len) == 0 && p[name_len] == '=') {
			const char* val = p + name_len + 1;
			const char* end = strchr(val, '&');
			size_t val_len = end ? (size_t)(end - val) : strlen(val);
			if (val_len >= max_len) {
				val_len = max_len - 1;
			}
			memcpy(value_out, val, val_len);
			value_out[val_len] = '\0';
			return value_out;
		}

		// Next parameter
		const char* amp = strchr(p, '&');
		if (!amp) {
			break;
		}
		p = amp + 1;
	}

	value_out[0] = '\0';
	return NULL;
}

// A client that has hung up must fail the send, not raise SIGPIPE and end the whole
// server; net_platform_send sees to that
static bool send_all(int socket, const char* data, size_t len) {
	return net_platform_send(socket, data, len) == NET_SUCCESS;
}

// A response's head; `body_len` < 0 sends no Content-Length, for an event stream
static bool send_head(int socket, int status, const char* content_type, long long body_len, const char* extra,
		const qd_string_builder_t* headers) {
	qd_string_builder_t head = {0};
	bool ok = qd_sb_appendf(
			&head, "HTTP/1.1 %d %s\r\nContent-Type: %s\r\n", status, http_status_text(status), content_type);
	if (ok && body_len >= 0) {
		ok = qd_sb_appendf(&head, "Content-Length: %lld\r\nConnection: close\r\n", body_len);
	}
	if (ok && extra) {
		ok = qd_sb_append(&head, extra, strlen(extra));
	}
	if (ok && headers && headers->length > 0) {
		ok = qd_sb_append(&head, headers->data, headers->length);
	}
	ok = ok && qd_sb_append(&head, "\r\n", 2) && send_all(socket, head.data, head.length);
	free(head.data);
	return ok;
}

/** Send HTTP response */
static bool send_response(int socket, int status, const qd_string_builder_t* headers, const char* content_type, const char* body,
		size_t body_len) {
	return send_head(socket, status, content_type, (long long)body_len, NULL, headers) &&
		   send_all(socket, body, body_len);
}

static bool send_text(int socket, int status, const qd_string_builder_t* headers, const char* body) {
	return send_response(socket, status, headers, "text/plain", body, strlen(body));
}

// A line break in a response header would let its value write further headers
static void reject_line_break(qd_context* ctx, const char* op, qd_string_t* name, qd_string_t* value) {
	if (strpbrk(qd_string_data(name), "\r\n:") != NULL || strpbrk(qd_string_data(value), "\r\n") != NULL) {
		qd_string_release(name);
		qd_string_release(value);
		qd_fatal_raise(ctx, op, "a header name or value contains a line break, or the name a colon");
	}
}

// ============================================================
// Engine API
// ============================================================

int usr_http_engine(qd_context* ctx) {
	http_engine_t* engine = calloc(1, sizeof(http_engine_t));
	if (!engine) {
		qd_fatal_raise(ctx, "http::engine", "Out of memory");
	}
	atomic_init(&engine->refs, 1);
	engine->server_fd = -1;
	atomic_init(&engine->stop_fd, -1);
	return qd_push_p(ctx, engine);
}

static void add_route(qd_context* ctx, const char* op, http_engine_t* engine, http_method_t method, qd_string_t* path,
		void* handler, int group_idx) {
	if (engine->route_count >= HTTP_MAX_ROUTES) {
		qd_string_release(path);
		qd_fatal_raise(ctx, op, "too many routes (at most %d)", HTTP_MAX_ROUTES);
	}
	char* copy = strdup(qd_string_data(path));
	qd_string_release(path);
	if (!copy) {
		qd_fatal_raise(ctx, op, "Out of memory");
	}
	http_route_t* route = &engine->routes[engine->route_count++];
	route->method = method;
	route->path = copy;
	route->handler = handler;
	route->group_idx = group_idx;
}

// Stack signature: ( engine:ptr path:str handler:ptr -- )
static int register_route(qd_context* ctx, const char* op, http_method_t method) {
	void* engine;
	qd_string_t* path;
	void* handler;
	qd_args(ctx, op, "psp", &engine, &path, &handler);
	add_route(ctx, op, (http_engine_t*)engine, method, path, handler, -1);
	return 0;
}

int usr_http_GET(qd_context* ctx) {
	return register_route(ctx, "http::GET", HTTP_METHOD_GET);
}

int usr_http_POST(qd_context* ctx) {
	return register_route(ctx, "http::POST", HTTP_METHOD_POST);
}

int usr_http_PUT(qd_context* ctx) {
	return register_route(ctx, "http::PUT", HTTP_METHOD_PUT);
}

int usr_http_DELETE(qd_context* ctx) {
	return register_route(ctx, "http::DELETE", HTTP_METHOD_DELETE);
}

int usr_http_ANY(qd_context* ctx) {
	return register_route(ctx, "http::ANY", HTTP_METHOD_ANY);
}

// Stack signature: ( engine:ptr middleware:ptr -- )
int usr_http_use(qd_context* ctx) {
	void* handle;
	void* middleware;
	qd_args(ctx, "http::use", "pp", &handle, &middleware);
	http_engine_t* engine = (http_engine_t*)handle;
	if (engine->middleware_count >= HTTP_MAX_MIDDLEWARE) {
		qd_fatal_raise(ctx, "http::use", "too many middlewares (at most %d)", HTTP_MAX_MIDDLEWARE);
	}
	engine->middlewares[engine->middleware_count++] = middleware;
	return 0;
}

static void release_engine(http_engine_t* engine) {
	if (atomic_fetch_sub(&engine->refs, 1) != 1) {
		return;
	}
	for (int i = 0; i < engine->route_count; i++) {
		free(engine->routes[i].path);
	}
	for (int i = 0; i < engine->group_count; i++) {
		free(engine->groups[i].prefix);
	}
	for (int i = 0; i < engine->group_handle_count; i++) {
		free(engine->group_handles[i]);
	}
	free(engine);
}

/** Thread function for handling a request */
static int request_thread_func(void* arg) {
	http_thread_args_t* args = (http_thread_args_t*)arg;
	qd_context* thread_ctx = qd_create_context(1024);
	handle_request(args->engine, args->client_fd, thread_ctx);
	qd_free_context(thread_ctx);
	release_engine(args->engine);
	free(args);
	return 0;
}

// Append what the client sends next to `req`. 0, or as read_request.
static int receive_more(int fd, qd_string_builder_t* req, int64_t deadline_ms) {
	char chunk[8192];
	const int got = net_platform_receive_deadline(fd, chunk, sizeof(chunk), deadline_ms);
	if (got <= 0) {
		// A connection opened but never used, as browsers do, is closed without an answer
		return got < 0 && errno == ETIMEDOUT && req->length > 0 ? 408 : -1;
	}
	return qd_sb_append(req, chunk, (size_t)got) ? 0 : 500;
}

// Receive a chunked body and decode it in place: `req` then ends with the decoded body, as if
// it had come with a Content-Length. HTTP_MAX_BODY applies to the decoded body. As read_request.
static int read_chunked_body(int fd, qd_string_builder_t* req, size_t head_len, int64_t deadline_ms) {
	size_t body_end = head_len; // of what is decoded
	size_t next = head_len;		// the first chunk that is not
	for (;;) {
		const size_t left = req->length - next;
		unsigned long long size = 0;
		const ssize_t line = left > 0 ? http_chunk_line(req->data + next, left, &size) : 0;
		if (line < 0) {
			return 400;
		}
		if (line > 0 && size == 0) {
			// Trailers may follow the last chunk, up to a blank line. They are dropped, but
			// read, as closing with them unread could cost the client the answer.
			if (memmem(req->data + next, left, "\r\n\r\n", 4)) {
				req->length = body_end;
				req->data[body_end] = '\0';
				return 0;
			}
			if (left > HTTP_MAX_HEADERS) {
				return 431;
			}
		} else if (line > 0) {
			if (size > HTTP_MAX_BODY - (body_end - head_len)) {
				return 413;
			}
			const size_t chunk_end = (size_t)line + (size_t)size;
			if (left >= chunk_end + 2) {
				if (memcmp(req->data + next + chunk_end, "\r\n", 2) != 0) {
					return 400;
				}
				memmove(req->data + body_end, req->data + next + line, (size_t)size);
				body_end += (size_t)size;
				next += chunk_end + 2;
				continue;
			}
		}

		// Close the gap decoding left, so that the framing of many small chunks does not add up
		memmove(req->data + body_end, req->data + next, left);
		req->length = body_end + left;
		next = body_end;
		const int failed = receive_more(fd, req, deadline_ms);
		if (failed) {
			return failed;
		}
	}
}

// Read one request into `req`: its head, up to the blank line, then as many body bytes as
// its Content-Length gives, or a chunked body, which is decoded. The body may arrive after
// the head, and a client that sent `Expect: 100-continue` sends it only once told to go on.
// 0 when the request is all there, -1 when the client went away, otherwise the status to
// refuse it with. The head and the body each have a deadline, which a client that sends a
// byte now and then cannot put off.
static int read_request(int fd, qd_string_builder_t* req, size_t* head_len) {
	int64_t deadline_ms = net_platform_now_ms() + HTTP_HEAD_TIMEOUT_MS;
	const char* end;
	while (!(end = req->length ? memmem(req->data, req->length, "\r\n\r\n", 4) : NULL)) {
		if (req->length > HTTP_MAX_HEADERS) {
			return 431;
		}
		const int failed = receive_more(fd, req, deadline_ms);
		if (failed) {
			return failed;
		}
	}
	*head_len = (size_t)(end - req->data) + 4;
	if (*head_len > HTTP_MAX_HEADERS) {
		return 431;
	}

	size_t value_len;
	size_t te_len;
	const char* head_end = req->data + *head_len;
	const char* te = http_find_header(req->data, *head_len, "Transfer-Encoding", &te_len);
	if (te) {
		// With both, a proxy in front may have gone by the other one, and what it took for the
		// body could be read here as another request
		if (http_find_header(req->data, *head_len, "Content-Length", &value_len)) {
			return 400;
		}
		const char* rest = te + te_len;
		if (te_len != 7 || strncasecmp(te, "chunked", 7) != 0 ||
				http_find_header(rest, (size_t)(head_end - rest), "Transfer-Encoding", &value_len)) {
			return 501;
		}
	}

	size_t body_len = 0;
	const char* cl = http_find_header(req->data, *head_len, "Content-Length", &value_len);
	if (cl) {
		char* digits_end;
		const unsigned long long n = strtoull(cl, &digits_end, 10);
		if (value_len == 0 || digits_end != cl + value_len) {
			return 400;
		}
		if (n > HTTP_MAX_BODY) {
			return 413;
		}
		body_len = (size_t)n;
	}

	const char* expect = http_find_header(req->data, *head_len, "Expect", &value_len);
	const bool body_missing = te ? req->length == *head_len : req->length - *head_len < body_len;
	if (body_missing && expect && value_len == 12 && strncasecmp(expect, "100-continue", 12) == 0) {
		static const char go_on[] = "HTTP/1.1 100 Continue\r\n\r\n";
		if (!send_all(fd, go_on, sizeof(go_on) - 1)) {
			return -1;
		}
	}
	deadline_ms = net_platform_now_ms() + HTTP_BODY_TIMEOUT_MS;
	if (te) {
		return read_chunked_body(fd, req, *head_len, deadline_ms);
	}
	while (req->length - *head_len < body_len) {
		const int failed = receive_more(fd, req, deadline_ms);
		if (failed) {
			return failed;
		}
	}
	req->length = *head_len + body_len;
	req->data[req->length] = '\0';
	return 0;
}

// Split the request line "METHOD target HTTP/x" into the context's method, path and query
static bool parse_request_line(const char* head, size_t head_len, http_ctx_t* c) {
	const char* line_end = memmem(head, head_len, "\r\n", 2);
	const char* method_end = memchr(head, ' ', (size_t)(line_end - head));
	if (!method_end || method_end == head) {
		return false;
	}
	const char* target = method_end + 1;
	const char* target_end = memchr(target, ' ', (size_t)(line_end - target));
	if (!target_end || target_end == target) {
		return false;
	}
	const char* query = memchr(target, '?', (size_t)(target_end - target));
	const char* path_end = query ? query : target_end;
	c->method = qd_string_create_with_length(head, (size_t)(method_end - head));
	c->path = qd_string_create_with_length(target, (size_t)(path_end - target));
	c->query = query ? qd_string_create_with_length(query + 1, (size_t)(target_end - query - 1)) : qd_string_create("");
	return c->method && c->path && c->query;
}

static void release_ctx_strings(http_ctx_t* c) {
	qd_string_t* strings[] = {c->method, c->path, c->query, c->headers, c->body, c->params};
	for (size_t i = 0; i < sizeof(strings) / sizeof(strings[0]); i++) {
		if (strings[i]) {
			qd_string_release(strings[i]);
		}
	}
}

static void run_callback(qd_context* ctx, http_ctx_t* c, void* fn) {
	qd_push_p(ctx, c);
	qd_call_value(ctx, fn);
}

/** Internal: Handle a single client request */
static void handle_request(http_engine_t* engine, int client_fd, qd_context* ctx) {
	// For the sends: a client that stops reading its response fails the next one
	net_platform_set_timeout(client_fd, HTTP_SEND_TIMEOUT_MS);
	qd_string_builder_t req = {0};
	size_t head_len = 0;
	const int refused = read_request(client_fd, &req, &head_len);
	http_ctx_t c = {0};
	c.socket = client_fd;
	if (refused > 0) {
		send_text(client_fd, refused, NULL, http_status_text(refused));
	} else if (refused == 0 && !parse_request_line(req.data, head_len, &c)) {
		send_text(client_fd, 400, NULL, "Bad Request");
	} else if (refused == 0) {
		// The header lines, without the request line or the blank line that ends them.
		// A request with no headers ends its request line with that blank line.
		const char* headers = (const char*)memmem(req.data, head_len, "\r\n", 2) + 2;
		const char* headers_end = req.data + head_len - 4;
		c.headers = qd_string_create_with_length(headers, headers < headers_end ? (size_t)(headers_end - headers) : 0);
		c.body = qd_string_create_with_length(req.data + head_len, req.length - head_len);

		// Find matching route
		http_route_t* matched_route = NULL;
		char params[HTTP_MAX_HEADERS * 2] = "";
		const char* path = qd_string_data(c.path);
		const http_method_t req_method = method_from_string(qd_string_data(c.method));
		for (int i = 0; i < engine->route_count && !matched_route; i++) {
			http_route_t* route = &engine->routes[i];
			if (route->method != HTTP_METHOD_ANY && route->method != req_method) {
				continue;
			}
			char full_pattern[HTTP_MAX_URL];
			snprintf(full_pattern, sizeof(full_pattern), "%s%s",
					route->group_idx >= 0 ? engine->groups[route->group_idx].prefix : "", route->path);
			if (match_route(full_pattern, path, params, sizeof(params))) {
				matched_route = route;
			}
		}
		c.params = qd_string_create(params);

		if (!matched_route) {
			send_text(client_fd, 404, NULL, "Not Found");
		} else {
			for (int i = 0; i < engine->middleware_count && !c.responded; i++) {
				run_callback(ctx, &c, engine->middlewares[i]);
			}
			if (matched_route->group_idx >= 0) {
				const http_group_t* group = &engine->groups[matched_route->group_idx];
				for (int i = 0; i < group->middleware_count && !c.responded; i++) {
					run_callback(ctx, &c, group->middlewares[i]);
				}
			}
			if (!c.responded) {
				run_callback(ctx, &c, matched_route->handler);
			}
			if (!c.responded && !c.sse_mode) {
				send_text(client_fd, 500, NULL, "No response sent");
			}
		}
	}

	release_ctx_strings(&c);
	free(c.response_headers.data);
	free(req.data);
	close(client_fd);
}

// The most connections to handle at a time: at most half the descriptors the process may
// open, as handlers and the rest of the program need some too
static int connection_limit(void) {
	struct rlimit files;
	if (getrlimit(RLIMIT_NOFILE, &files) == 0 && files.rlim_cur != RLIM_INFINITY &&
			files.rlim_cur / 2 < HTTP_MAX_CONNECTIONS) {
		return files.rlim_cur < 2 ? 1 : (int)(files.rlim_cur / 2);
	}
	return HTTP_MAX_CONNECTIONS;
}

static bool set_nonblocking(int fd, bool on) {
	const int flags = fcntl(fd, F_GETFL);
	return flags >= 0 && fcntl(fd, F_SETFL, on ? flags | O_NONBLOCK : flags & ~O_NONBLOCK) == 0;
}

// Answer 503 without waiting for the client, as this runs on the thread that accepts. The
// answer fits the empty send buffer of a new connection.
static void refuse_connection(int client_fd) {
	if (set_nonblocking(client_fd, true)) {
		send_text(client_fd, 503, NULL, http_status_text(503));
		// Closing with the request unread would reset the connection, and may cost the
		// client the answer. This takes what has arrived, up to a full head.
		shutdown(client_fd, SHUT_WR);
		char unread[HTTP_MAX_HEADERS];
		(void)!recv(client_fd, unread, sizeof(unread), 0);
	}
	close(client_fd);
}

// Handle a connection in a thread of its own, with its own context. False when there is no
// room for it.
static bool start_request(http_engine_t* engine, int client_fd, int limit) {
	// Two of the references are the owner's and http::run's, the rest are connections. Only
	// this thread adds those, so they cannot pass the limit after this check. (By one, if a
	// handler has freed the engine and its owner's reference is gone.)
	if (atomic_load(&engine->refs) - 2 >= limit) {
		return false;
	}
	http_thread_args_t* args = malloc(sizeof(http_thread_args_t));
	if (!args) {
		return false;
	}
	args->engine = engine;
	args->client_fd = client_fd;
	atomic_fetch_add(&engine->refs, 1);
	thrd_t thread;
	if (thrd_create(&thread, request_thread_func, args) != thrd_success) {
		release_engine(engine); // not the last: http::run has one
		free(args);
		return false;
	}
	thrd_detach(thread);
	return true;
}

// Take a connection from a socket listen_on opened. NET_SOCKET_INVALID with errno set when
// there is none.
static int accept_client(int server_fd) {
	const int client_fd = net_platform_accept(server_fd);
	if (client_fd != NET_SOCKET_INVALID) {
		// Some systems have the connection inherit O_NONBLOCK, and the sends need it off
		set_nonblocking(client_fd, false);
	}
	return client_fd;
}

// Listen on `addr`, which is released, into `fd`, a non-blocking socket: a client may leave
// between the poll and the accept, which must not wait for another. 0, or the error raised as `op`.
static int listen_on(qd_context* ctx, const char* op, qd_string_t* addr, int* fd) {
	char host[256];
	int port;
	const int parsed = parse_addr(qd_string_data(addr), host, sizeof(host), &port);
	qd_string_release(addr);
	if (parsed < 0) {
		return qd_fail(ctx, HTTP_ERR_BIND, "%s: could not parse the listen address", op);
	}

	struct sockaddr_in server_addr = {0};
	server_addr.sin_family = AF_INET;
	server_addr.sin_port = htons((uint16_t)port);
	if (strcmp(host, "0.0.0.0") == 0) {
		server_addr.sin_addr.s_addr = INADDR_ANY;
	} else if (inet_pton(AF_INET, host, &server_addr.sin_addr) <= 0) {
		return qd_fail(ctx, HTTP_ERR_BIND, "%s: %s is not a valid IPv4 address", op, host);
	}

	const int server_fd = socket(AF_INET, SOCK_STREAM, 0);
	if (server_fd < 0) {
		return qd_fail(ctx, HTTP_ERR_BIND, "%s: could not create the server socket: %s", op, strerror(errno));
	}
	// A program a handler starts would keep the port open after http::stop
	fcntl(server_fd, F_SETFD, FD_CLOEXEC);
	int opt = 1;
	setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
	if (bind(server_fd, (struct sockaddr*)&server_addr, sizeof(server_addr)) < 0 || !set_nonblocking(server_fd, true) ||
			listen(server_fd, 128) < 0) {
		const int err = errno;
		close(server_fd);
		return qd_fail(ctx, HTTP_ERR_BIND, "%s: could not listen on %s:%d: %s", op, host, port, strerror(err));
	}
	*fd = server_fd;
	return 0;
}

// Close the socket http::handle_one listens on, if there is one
static void close_polled(http_engine_t* engine) {
	if (engine->server_fd >= 0) {
		close(engine->server_fd);
		engine->server_fd = -1;
	}
}

// Open the pipe http::stop ends http::run with. The end to read, or -1 with errno set.
static int open_stop_pipe(http_engine_t* engine) {
	int fds[2];
	if (pipe(fds) != 0) {
		return -1;
	}
	fcntl(fds[0], F_SETFD, FD_CLOEXEC);
	fcntl(fds[1], F_SETFD, FD_CLOEXEC);
	atomic_store(&engine->stop_fd, fds[1]);
	return fds[0];
}

static void close_stop_pipe(http_engine_t* engine, int read_fd) {
	const int write_fd = atomic_exchange(&engine->stop_fd, -1);
	if (write_fd >= 0) {
		close(write_fd);
	} else {
		// http::stop has it. Closing this end before it has written would raise SIGPIPE.
		char byte;
		while (read(read_fd, &byte, 1) < 0 && errno == EINTR) {
		}
	}
	close(read_fd);
}

// Stack signature: ( engine:ptr addr:str -- )!
int usr_http_run(qd_context* ctx) {
	void* handle;
	qd_string_t* addr;
	qd_args(ctx, "http::run", "ps", &handle, &addr);
	http_engine_t* engine = (http_engine_t*)handle;

	close_polled(engine);
	const int limit = connection_limit();

	// Before listening, so that http::stop works from when the first client can connect
	const int stop_fd = open_stop_pipe(engine);
	if (stop_fd < 0) {
		const int err = errno;
		qd_string_release(addr);
		return qd_fail(ctx, HTTP_ERR_BIND, "http::run: could not create a pipe: %s", strerror(err));
	}
	int server_fd;
	const int failed = listen_on(ctx, "http::run", addr, &server_fd);
	if (failed) {
		close_stop_pipe(engine, stop_fd);
		return failed;
	}
	atomic_fetch_add(&engine->refs, 1); // a handler may free the engine

	struct pollfd fds[] = {{.fd = server_fd, .events = POLLIN}, {.fd = stop_fd, .events = POLLIN}};
	for (;;) {
		if (poll(fds, 2, -1) < 0) {
			if (errno != EINTR) {
				thrd_sleep(&(struct timespec){.tv_nsec = HTTP_ACCEPT_RETRY_MS * 1000000L}, NULL);
			}
			continue;
		}
		if (fds[1].revents) {
			break;
		}
		const int client_fd = accept_client(server_fd);
		if (client_fd == NET_SOCKET_INVALID) {
			// Out of descriptors, it would fail again at once, for as long as that lasts.
			// The others are only a client that left before its turn.
			if (errno != ECONNABORTED && errno != EAGAIN && errno != EWOULDBLOCK) {
				thrd_sleep(&(struct timespec){.tv_nsec = HTTP_ACCEPT_RETRY_MS * 1000000L}, NULL);
			}
			continue;
		}
		if (!start_request(engine, client_fd, limit)) {
			refuse_connection(client_fd);
		}
	}

	close(server_fd);
	close_stop_pipe(engine, stop_fd);
	release_engine(engine);
	return qd_push_i(ctx, HTTP_OK);
}

// Stack signature: ( engine:ptr addr:str -- handled:i64 )!
int usr_http_handle_one(qd_context* ctx) {
	void* handle;
	qd_string_t* addr;
	qd_args(ctx, "http::handle_one", "ps", &handle, &addr);
	http_engine_t* engine = (http_engine_t*)handle;
	if (engine->server_fd >= 0) {
		qd_string_release(addr);
	} else {
		const int failed = listen_on(ctx, "http::handle_one", addr, &engine->server_fd);
		if (failed) {
			return failed;
		}
	}

	int64_t handled = 0;
	struct pollfd pfd = {.fd = engine->server_fd, .events = POLLIN};
	if (poll(&pfd, 1, 0) > 0) {
		const int client_fd = accept_client(engine->server_fd);
		if (client_fd != NET_SOCKET_INVALID) {
			atomic_fetch_add(&engine->refs, 1); // a handler may free the engine
			handle_request(engine, client_fd, ctx);
			release_engine(engine);
			handled = 1;
		}
	}
	qd_push_i(ctx, handled);
	return qd_push_i(ctx, HTTP_OK);
}

// Stack signature: ( engine:ptr -- )
int usr_http_stop(qd_context* ctx) {
	void* handle;
	qd_args(ctx, "http::stop", "p", &handle);
	http_engine_t* engine = (http_engine_t*)handle;
	close_polled(engine);
	const int stop_fd = atomic_exchange(&engine->stop_fd, -1);
	if (stop_fd >= 0) {
		// http::run may return from here on, and the engine be freed: it must not be used
		(void)!write(stop_fd, "", 1);
		close(stop_fd);
	}
	return 0;
}

// Stack signature: ( engine:ptr -- )
int usr_http_free_engine(qd_context* ctx) {
	void* handle;
	qd_args(ctx, "http::free_engine", "p", &handle);
	http_engine_t* engine = (http_engine_t*)handle;
	close_polled(engine);
	// Request threads may outlive http::run: the last one frees the engine then
	release_engine(engine);
	return 0;
}

// ============================================================
// Context Methods
// ============================================================

static void push_found(qd_context* ctx, const char* value, size_t len) {
	qd_push_s_len(ctx, value, value ? len : 0);
}

// Stack signature: ( c:Ctx name:str -- value:str )
int usr_http_param(qd_context* ctx) {
	void* handle;
	qd_string_t* name;
	qd_args(ctx, "http::param", "ps", &handle, &name);
	char value[HTTP_MAX_HEADERS];
	find_param(qd_string_data(((http_ctx_t*)handle)->params), qd_string_data(name), value, sizeof(value));
	qd_string_release(name);
	return qd_push_s(ctx, value);
}

// Stack signature: ( c:Ctx name:str -- value:str )
int usr_http_query_param(qd_context* ctx) {
	void* handle;
	qd_string_t* name;
	qd_args(ctx, "http::query_param", "ps", &handle, &name);
	char value[HTTP_MAX_HEADERS];
	find_query_param(qd_string_data(((http_ctx_t*)handle)->query), qd_string_data(name), value, sizeof(value));
	qd_string_release(name);
	return qd_push_s(ctx, value);
}

// Stack signature: ( c:Ctx -- body:str )
int usr_http_request_body(qd_context* ctx) {
	void* handle;
	qd_args(ctx, "http::request_body", "p", &handle);
	return qd_push_s_ref(ctx, ((http_ctx_t*)handle)->body);
}

// Stack signature: ( c:Ctx name:str -- value:str )
int usr_http_get_header(qd_context* ctx) {
	void* handle;
	qd_string_t* name;
	qd_args(ctx, "http::get_header", "ps", &handle, &name);
	const qd_string_t* headers = ((http_ctx_t*)handle)->headers;
	size_t len = 0;
	const char* value =
			http_find_header(qd_string_data(headers), qd_string_length(headers), qd_string_data(name), &len);
	qd_string_release(name);
	push_found(ctx, value, len);
	return 0;
}

// Stack signature: ( c:Ctx status:i64 body:str -- )
static int respond(qd_context* ctx, const char* op, const char* content_type) {
	void* handle;
	int64_t status;
	qd_string_t* body;
	qd_args(ctx, op, "pis", &handle, &status, &body);
	http_ctx_t* c = (http_ctx_t*)handle;
	if (!c->responded) {
		send_response((int)c->socket, (int)status, &c->response_headers, content_type, qd_string_data(body),
				qd_string_length(body));
		c->responded = 1;
	}
	qd_string_release(body);
	return 0;
}

int usr_http_string(qd_context* ctx) {
	return respond(ctx, "http::string", "text/plain; charset=utf-8");
}

int usr_http_json(qd_context* ctx) {
	return respond(ctx, "http::json", "application/json; charset=utf-8");
}

int usr_http_html(qd_context* ctx) {
	return respond(ctx, "http::html", "text/html; charset=utf-8");
}

int usr_http_abort(qd_context* ctx) {
	return respond(ctx, "http::abort", "text/plain; charset=utf-8");
}

// Stack signature: ( c:Ctx name:str value:str -- )
int usr_http_set_header(qd_context* ctx) {
	void* handle;
	qd_string_t* name;
	qd_string_t* value;
	qd_args(ctx, "http::set_header", "pss", &handle, &name, &value);
	reject_line_break(ctx, "http::set_header", name, value);
	http_ctx_t* c = (http_ctx_t*)handle;
	const bool ok = qd_sb_appendf(&c->response_headers, "%s: %s\r\n", qd_string_data(name), qd_string_data(value));
	qd_string_release(name);
	qd_string_release(value);
	if (!ok) {
		qd_fatal_raise(ctx, "http::set_header", "Out of memory");
	}
	return 0;
}

// Stack signature: ( c:Ctx -- sent:i64 )
int usr_http_is_responded(qd_context* ctx) {
	void* handle;
	qd_args(ctx, "http::is_responded", "p", &handle);
	return qd_push_i(ctx, ((http_ctx_t*)handle)->responded);
}

// ============================================================
// Route Groups
// ============================================================

// A group is handed out as an (engine, group index) pair
typedef struct {
	http_engine_t* engine;
	int index;
} http_group_handle_t;

// Stack signature: ( engine:ptr prefix:str -- group:ptr )
int usr_http_group(qd_context* ctx) {
	void* handle;
	qd_string_t* prefix;
	qd_args(ctx, "http::group", "ps", &handle, &prefix);
	http_engine_t* engine = (http_engine_t*)handle;
	if (engine->group_count >= HTTP_MAX_GROUPS) {
		qd_string_release(prefix);
		qd_fatal_raise(ctx, "http::group", "too many route groups (at most %d)", HTTP_MAX_GROUPS);
	}
	char* copy = strdup(qd_string_data(prefix));
	qd_string_release(prefix);
	http_group_handle_t* group_handle = malloc(sizeof(http_group_handle_t));
	if (!copy || !group_handle) {
		free(copy);
		free(group_handle);
		qd_fatal_raise(ctx, "http::group", "Out of memory");
	}
	http_group_t* group = &engine->groups[engine->group_count];
	group->prefix = copy;
	group->middleware_count = 0;
	group_handle->engine = engine;
	group_handle->index = engine->group_count++;
	engine->group_handles[engine->group_handle_count++] = group_handle;
	return qd_push_p(ctx, group_handle);
}

// Stack signature: ( group:ptr middleware:ptr -- )
int usr_http_group_use(qd_context* ctx) {
	void* handle;
	void* middleware;
	qd_args(ctx, "http::group_use", "pp", &handle, &middleware);
	const http_group_handle_t* g = (const http_group_handle_t*)handle;
	http_group_t* group = &g->engine->groups[g->index];
	if (group->middleware_count >= HTTP_MAX_MIDDLEWARE) {
		qd_fatal_raise(ctx, "http::group_use", "too many middlewares in group (at most %d)", HTTP_MAX_MIDDLEWARE);
	}
	group->middlewares[group->middleware_count++] = middleware;
	return 0;
}

// Stack signature: ( group:ptr path:str handler:ptr -- )
static int register_group_route(qd_context* ctx, const char* op, http_method_t method) {
	void* handle;
	qd_string_t* path;
	void* handler;
	qd_args(ctx, op, "psp", &handle, &path, &handler);
	const http_group_handle_t* g = (const http_group_handle_t*)handle;
	add_route(ctx, op, g->engine, method, path, handler, g->index);
	return 0;
}

int usr_http_group_GET(qd_context* ctx) {
	return register_group_route(ctx, "http::group_GET", HTTP_METHOD_GET);
}

int usr_http_group_POST(qd_context* ctx) {
	return register_group_route(ctx, "http::group_POST", HTTP_METHOD_POST);
}

int usr_http_group_PUT(qd_context* ctx) {
	return register_group_route(ctx, "http::group_PUT", HTTP_METHOD_PUT);
}

int usr_http_group_DELETE(qd_context* ctx) {
	return register_group_route(ctx, "http::group_DELETE", HTTP_METHOD_DELETE);
}

// ============================================================
// Static File Serving
// ============================================================

/** Get MIME type from file extension */
static const char* get_mime_type(const char* path) {
	const char* ext = strrchr(path, '.');
	if (!ext) {
		return "application/octet-stream";
	}
	ext++; // Skip the dot

	// Common web types
	if (strcasecmp(ext, "html") == 0 || strcasecmp(ext, "htm") == 0) {
		return "text/html; charset=utf-8";
	}
	if (strcasecmp(ext, "css") == 0) {
		return "text/css; charset=utf-8";
	}
	if (strcasecmp(ext, "js") == 0) {
		return "application/javascript; charset=utf-8";
	}
	if (strcasecmp(ext, "json") == 0) {
		return "application/json; charset=utf-8";
	}
	if (strcasecmp(ext, "xml") == 0) {
		return "application/xml; charset=utf-8";
	}
	if (strcasecmp(ext, "txt") == 0) {
		return "text/plain; charset=utf-8";
	}
	if (strcasecmp(ext, "csv") == 0) {
		return "text/csv; charset=utf-8";
	}

	// Images
	if (strcasecmp(ext, "png") == 0) {
		return "image/png";
	}
	if (strcasecmp(ext, "jpg") == 0 || strcasecmp(ext, "jpeg") == 0) {
		return "image/jpeg";
	}
	if (strcasecmp(ext, "gif") == 0) {
		return "image/gif";
	}
	if (strcasecmp(ext, "svg") == 0) {
		return "image/svg+xml";
	}
	if (strcasecmp(ext, "ico") == 0) {
		return "image/x-icon";
	}
	if (strcasecmp(ext, "webp") == 0) {
		return "image/webp";
	}

	// Fonts
	if (strcasecmp(ext, "woff") == 0) {
		return "font/woff";
	}
	if (strcasecmp(ext, "woff2") == 0) {
		return "font/woff2";
	}
	if (strcasecmp(ext, "ttf") == 0) {
		return "font/ttf";
	}
	if (strcasecmp(ext, "otf") == 0) {
		return "font/otf";
	}
	if (strcasecmp(ext, "eot") == 0) {
		return "application/vnd.ms-fontobject";
	}

	// Audio/Video
	if (strcasecmp(ext, "mp3") == 0) {
		return "audio/mpeg";
	}
	if (strcasecmp(ext, "wav") == 0) {
		return "audio/wav";
	}
	if (strcasecmp(ext, "mp4") == 0) {
		return "video/mp4";
	}
	if (strcasecmp(ext, "webm") == 0) {
		return "video/webm";
	}
	if (strcasecmp(ext, "ogg") == 0) {
		return "audio/ogg";
	}

	// Documents
	if (strcasecmp(ext, "pdf") == 0) {
		return "application/pdf";
	}
	if (strcasecmp(ext, "zip") == 0) {
		return "application/zip";
	}
	if (strcasecmp(ext, "gz") == 0) {
		return "application/gzip";
	}
	if (strcasecmp(ext, "tar") == 0) {
		return "application/x-tar";
	}

	// WebAssembly
	if (strcasecmp(ext, "wasm") == 0) {
		return "application/wasm";
	}

	return "application/octet-stream";
}

// "Sun, 06 Nov 1994 08:49:37 GMT". strftime would use the locale's names. Empty for a
// time that has no such form.
static void format_http_date(time_t t, char* out, size_t out_size) {
	static const char* const days[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
	static const char* const months[] = {
			"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
	struct tm tm;
	out[0] = '\0';
	if (gmtime_r(&t, &tm) && tm.tm_year >= 0 && tm.tm_year <= 9999 - 1900) {
		snprintf(out, out_size, "%s, %02d %s %04d %02d:%02d:%02d GMT", days[tm.tm_wday], tm.tm_mday,
				months[tm.tm_mon], tm.tm_year + 1900, tm.tm_hour, tm.tm_min, tm.tm_sec);
	}
}

// Whether an If-None-Match value, "*" or a list of quoted tags, names `etag`. The
// comparison is the weak one: a W/ prefix on either side does not count.
static bool etag_listed(const char* list, size_t list_len, const char* etag, size_t etag_len) {
	if (list_len == 1 && *list == '*') {
		return true;
	}
	if (etag_len > 2 && memcmp(etag, "W/", 2) == 0) {
		etag += 2;
		etag_len -= 2;
	}
	const char* end = list + list_len;
	for (const char* p = list; p < end;) {
		if (*p == ' ' || *p == '\t' || *p == ',') {
			p++;
			continue;
		}
		if (end - p > 2 && memcmp(p, "W/", 2) == 0) {
			p += 2;
		}
		const char* close = *p == '"' ? memchr(p + 1, '"', (size_t)(end - p - 1)) : NULL;
		if (!close) {
			return false;
		}
		const size_t len = (size_t)(close + 1 - p);
		if (len == etag_len && memcmp(p, etag, len) == 0) {
			return true;
		}
		p = close + 1;
	}
	return false;
}

// Whether the client's copy is still good. If-Modified-Since counts only without an
// If-None-Match, and must repeat the Last-Modified it was sent, as browsers do: a file
// replaced by an older one has changed too.
static bool not_modified(
		const http_ctx_t* c, const char* etag, size_t etag_len, const char* modified, size_t modified_len) {
	const char* method = qd_string_data(c->method);
	if (strcmp(method, "GET") != 0 && strcmp(method, "HEAD") != 0) {
		return false;
	}
	const char* headers = qd_string_data(c->headers);
	const size_t headers_len = qd_string_length(c->headers);
	size_t len = 0;
	const char* value = http_find_header(headers, headers_len, "If-None-Match", &len);
	if (value) {
		return etag_listed(value, len, etag, etag_len);
	}
	value = http_find_header(headers, headers_len, "If-Modified-Since", &len);
	return value && len > 0 && len == modified_len && memcmp(value, modified, len) == 0;
}

// The value the handler gave header `name` with http::set_header, or NULL
static const char* handler_header(const http_ctx_t* c, const char* name, size_t* len) {
	const qd_string_builder_t* set = &c->response_headers;
	return set->length > 0 ? http_find_header(set->data, set->length, name, len) : NULL;
}

/** Send a file as the response, or 304 when the client has it; false when it cannot be read */
static bool send_file_response(const http_ctx_t* c, const char* filepath) {
	// O_NONBLOCK: opening a FIFO would wait for a writer. It means nothing to a regular file.
	const int fd = open(filepath, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) {
		return false;
	}
	struct stat st;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
		close(fd);
		return false;
	}

	// The headers a client revalidates its copy with. One the handler set itself is sent,
	// and compared with, instead. no-cache lets a client keep the file but has it ask
	// each time; with only a Last-Modified it would guess how long the file stays good.
	char own_etag[64];
	char own_modified[64];
	snprintf(own_etag, sizeof(own_etag), "\"%llx-%lx-%llx\"", (unsigned long long)st.st_mtime,
			(unsigned long)STAT_MTIM(st).tv_nsec, (unsigned long long)st.st_size);
	format_http_date(st.st_mtime, own_modified, sizeof(own_modified));
	char extra[256] = "";
	size_t used = 0;
	size_t etag_len = 0;
	const char* etag = handler_header(c, "ETag", &etag_len);
	if (!etag) {
		etag = own_etag;
		etag_len = strlen(own_etag);
		used += (size_t)snprintf(extra + used, sizeof(extra) - used, "ETag: %s\r\n", own_etag);
	}
	size_t modified_len = 0;
	const char* modified = handler_header(c, "Last-Modified", &modified_len);
	if (!modified) {
		modified = own_modified;
		modified_len = strlen(own_modified);
		if (modified_len > 0) {
			used += (size_t)snprintf(extra + used, sizeof(extra) - used, "Last-Modified: %s\r\n", own_modified);
		}
	}
	size_t cache_len;
	if (!handler_header(c, "Cache-Control", &cache_len)) {
		used += (size_t)snprintf(extra + used, sizeof(extra) - used, "Cache-Control: no-cache\r\n");
	}

	const int socket = (int)c->socket;
	const char* type = get_mime_type(filepath);
	if (not_modified(c, etag, etag_len, modified, modified_len)) {
		snprintf(extra + used, sizeof(extra) - used, "Connection: close\r\n");
		send_head(socket, 304, type, -1, extra, &c->response_headers);
		close(fd);
		return true;
	}

	// From here on the response has begun, so a failure can only end it short of its
	// Content-Length. A file that grows meanwhile is sent up to the length announced.
	off_t left = st.st_size;
	bool ok = send_head(socket, 200, type, (long long)left, extra, &c->response_headers);
	char chunk[HTTP_FILE_CHUNK];
	while (ok && left > 0) {
		const size_t want = left < (off_t)sizeof(chunk) ? (size_t)left : sizeof(chunk);
		const ssize_t got = read(fd, chunk, want);
		if (got < 0 && errno == EINTR) {
			continue;
		}
		ok = got > 0 && send_all(socket, chunk, (size_t)got);
		left -= got;
	}
	close(fd);
	return true;
}

// Stack signature: ( c:Ctx filepath:str -- )
int usr_http_static_file(qd_context* ctx) {
	void* handle;
	qd_string_t* path;
	qd_args(ctx, "http::static_file", "ps", &handle, &path);
	http_ctx_t* c = (http_ctx_t*)handle;
	const char* filepath = qd_string_data(path);
	if (!c->responded) {
		if (strstr(filepath, "..") != NULL) {
			send_text((int)c->socket, 403, &c->response_headers, "Forbidden");
		} else if (!send_file_response(c, filepath)) {
			send_text((int)c->socket, 404, &c->response_headers, "Not Found");
		}
		c->responded = 1;
	}
	qd_string_release(path);
	return 0;
}

// Confine a candidate filesystem path to a root directory. Both are
// canonicalized with realpath (which resolves "..", ".", and symlinks), then
// the canonical candidate must lie within the canonical root. Returns 1 if the
// path is safe to serve, 0 if it does not resolve or escapes the root. On
// success the canonical path is written to resolved_out (size PATH_MAX).
// Percent-encoded traversal (e.g. %2e%2e) is handled implicitly: it resolves to
// a literal, non-existent filename and realpath fails.
static int resolve_within_root(const char* root, const char* candidate, char* resolved_out) {
	char root_real[PATH_MAX];
	if (realpath(root, root_real) == NULL) {
		return 0;
	}
	if (realpath(candidate, resolved_out) == NULL) {
		return 0; // missing file or unresolved traversal
	}
	size_t rlen = strlen(root_real);
	if (strncmp(resolved_out, root_real, rlen) != 0) {
		return 0;
	}
	// Must be the root itself or a path strictly under it.
	return resolved_out[rlen] == '\0' || resolved_out[rlen] == '/';
}

// The file under `fs_path` that the request path names past `prefix`, or the status to
// refuse it with
static int static_target(const char* fs_path, const char* prefix, const char* request_path, char* resolved) {
	const size_t prefix_len = strlen(prefix);
	if (strncmp(request_path, prefix, prefix_len) != 0) {
		return 404;
	}
	const char* rel_path = request_path + prefix_len;
	if (*rel_path == '/') {
		rel_path++;
	}
	// A second slash would make it absolute, ignoring fs_path
	if (*rel_path == '/') {
		return 403;
	}

	char filepath[4096];
	const size_t fs_path_len = strlen(fs_path);
	snprintf(filepath, sizeof(filepath), "%s%s%s", fs_path,
			(fs_path_len > 0 && fs_path[fs_path_len - 1] == '/') ? "" : "/", rel_path);
	const size_t filepath_len = strlen(filepath);
	if (filepath_len == 0 || filepath[filepath_len - 1] == '/') {
		strncat(filepath, "index.html", sizeof(filepath) - filepath_len - 1);
	}

	// Confine the resolved path to fs_path. This canonicalizes away "..", ".", and
	// symlinks and rejects anything that escapes the configured root. A file that
	// does not exist fails realpath with ENOENT: 404 rather than 403.
	if (!resolve_within_root(fs_path, filepath, resolved)) {
		return (errno == ENOENT || errno == ENOTDIR) ? 404 : 403;
	}
	return 0;
}

// Stack signature: ( c:Ctx prefix:str fs_path:str -- )
int usr_http_static(qd_context* ctx) {
	void* handle;
	qd_string_t* prefix;
	qd_string_t* fs_path;
	qd_args(ctx, "http::static", "pss", &handle, &prefix, &fs_path);
	http_ctx_t* c = (http_ctx_t*)handle;
	if (!c->responded) {
		char resolved[PATH_MAX];
		int status = static_target(qd_string_data(fs_path), qd_string_data(prefix), qd_string_data(c->path), resolved);
		if (status == 0 && !send_file_response(c, resolved)) {
			status = 404;
		}
		if (status != 0) {
			send_text((int)c->socket, status, &c->response_headers, status == 404 ? "Not Found" : "Forbidden");
		}
		c->responded = 1;
	}
	qd_string_release(prefix);
	qd_string_release(fs_path);
	return 0;
}

// ============================================================
// Server-Sent Events (SSE)
// ============================================================

// Stack signature: ( c:Ctx -- )
int usr_http_sse_start(qd_context* ctx) {
	void* handle;
	qd_args(ctx, "http::sse_start", "p", &handle);
	http_ctx_t* c = (http_ctx_t*)handle;
	if (c->responded || c->sse_mode) {
		return 0;
	}
	if (send_head((int)c->socket, 200, "text/event-stream", -1, "Cache-Control: no-cache\r\nConnection: keep-alive\r\n",
				&c->response_headers)) {
		c->sse_mode = 1;
	} else {
		c->responded = 1;
	}
	return 0;
}

// Send one event, or end the stream when the client has gone. A line break ends an SSE
// field, so each line of data goes in its own data: field (the spec's multi-line form)
// and cannot start a new field or event
static void send_event(qd_context* ctx, const char* op, http_ctx_t* c, const char* name, const char* data) {
	qd_string_builder_t event = {0};
	bool built = !name || qd_sb_appendf(&event, "event: %s\n", name);
	const char* line = data;
	while (built) {
		const size_t len = strcspn(line, "\r\n");
		built = qd_sb_appendf(&event, "data: %.*s\n", (int)len, line);
		if (line[len] == '\0') {
			break;
		}
		line += len + (line[len] == '\r' && line[len + 1] == '\n' ? 2 : 1);
	}
	built = built && qd_sb_appendf(&event, "\n");
	if (!built) {
		free(event.data);
		qd_fatal_raise(ctx, op, "Out of memory");
	}
	if (!send_all((int)c->socket, event.data, event.length)) {
		c->sse_mode = 0;
		c->responded = 1;
	}
	free(event.data);
}

// Stack signature: ( c:Ctx data:str -- )
int usr_http_sse_send(qd_context* ctx) {
	void* handle;
	qd_string_t* data;
	qd_args(ctx, "http::sse_send", "ps", &handle, &data);
	http_ctx_t* c = (http_ctx_t*)handle;
	if (c->sse_mode) {
		send_event(ctx, "http::sse_send", c, NULL, qd_string_data(data));
	}
	qd_string_release(data);
	return 0;
}

// Stack signature: ( c:Ctx name:str data:str -- )
int usr_http_sse_event(qd_context* ctx) {
	void* handle;
	qd_string_t* name;
	qd_string_t* data;
	qd_args(ctx, "http::sse_event", "pss", &handle, &name, &data);
	if (strpbrk(qd_string_data(name), "\r\n") != NULL) {
		qd_string_release(name);
		qd_string_release(data);
		qd_fatal_raise(ctx, "http::sse_event", "the event name contains a line break");
	}
	http_ctx_t* c = (http_ctx_t*)handle;
	if (c->sse_mode) {
		send_event(ctx, "http::sse_event", c, qd_string_data(name), qd_string_data(data));
	}
	qd_string_release(name);
	qd_string_release(data);
	return 0;
}

// Stack signature: ( c:Ctx -- )
int usr_http_sse_end(qd_context* ctx) {
	void* handle;
	qd_args(ctx, "http::sse_end", "p", &handle);
	http_ctx_t* c = (http_ctx_t*)handle;
	if (c->sse_mode) {
		c->sse_mode = 0;
		c->responded = 1;
	}
	return 0;
}
