#define _DEFAULT_SOURCE
/**
 * @file http.c
 * @brief HTTP client implementation for Quadrate
 */

#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE // memmem, which _POSIX_C_SOURCE hides on macOS

#include "http_internal.h"
#include <ctype.h>
#include <errno.h>
#include <platform/net_platform.h>
#include <platform/tls_platform.h>
#include <quadrate/http/http.h>
#include <quadrate/rt/runtime.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/types.h>

/** HTTP Request structure */
typedef struct {
	char* url;
	char* method;
	qd_string_builder_t headers; // "Name: value\r\n" lines
	qd_string_t* body;			 // NULL when no body was set. May hold NUL bytes
	char* client_cert;			 // Path to client certificate for mTLS
	char* client_key;			 // Path to client private key for mTLS
	size_t max_response;		 // Most bytes to receive: status line, headers and body
	int64_t timeout_ms;			 // Most time http::send takes, from connecting to the end of the response
} http_request_t;

/** HTTP Response structure, laid out as the Quadrate struct `Response`: three 8-byte fields */
typedef struct {
	int64_t status;
	qd_string_t* headers;
	qd_string_t* body;
} http_response_t;

/** URL components */
typedef struct {
	bool is_https;
	char host[256];
	int port;
	char path[HTTP_MAX_URL];
} url_parts_t;

/** Parse URL into components */
static int parse_url(const char* url, url_parts_t* parts) {
	memset(parts, 0, sizeof(url_parts_t));
	parts->port = 80;
	parts->path[0] = '/';
	parts->path[1] = '\0';

	// A control byte or space would end the request line early and let the rest of
	// the URL be read as further headers, or as a second request
	for (const unsigned char* c = (const unsigned char*)url; *c; c++) {
		if (*c <= 0x20 || *c == 0x7f) {
			return HTTP_ERR_INVALID_URL;
		}
	}

	const char* p = url;
	// The fragment is for the client alone, and is not part of the request
	const char* url_end = url + strcspn(url, "#");

	// Check scheme
	if (strncmp(p, "https://", 8) == 0) {
		parts->is_https = true;
		parts->port = 443;
		p += 8;
	} else if (strncmp(p, "http://", 7) == 0) {
		parts->is_https = false;
		p += 7;
	} else {
		return HTTP_ERR_INVALID_URL;
	}

	// Extract host (and optional port)
	const char* host_start = p;
	const char* host_end = p;
	while (host_end < url_end && *host_end != '/' && *host_end != ':' && *host_end != '?') {
		host_end++;
	}

	size_t host_len = (size_t)(host_end - host_start);
	if (host_len == 0 || host_len >= sizeof(parts->host)) {
		return HTTP_ERR_INVALID_URL;
	}
	for (const char* c = host_start; c < host_end; c++) {
		if (!isalnum((unsigned char)*c) && *c != '-' && *c != '.' && *c != '_') {
			return HTTP_ERR_INVALID_URL;
		}
	}
	memcpy(parts->host, host_start, host_len);
	parts->host[host_len] = '\0';

	p = host_end;

	// Optional port
	if (*p == ':') {
		p++;
		char* endptr;
		long port_val = strtol(p, &endptr, 10);
		if (endptr == p || port_val <= 0 || port_val > 65535) {
			return HTTP_ERR_INVALID_URL;
		}
		parts->port = (int)port_val;
		p = endptr;
	}

	// Path (including query string)
	if (*p == '/' || *p == '?') {
		// `parts` starts out zeroed, so the path ends where the copy does
		const size_t path_len = (size_t)(url_end - p);
		if (*p == '?') {
			// Need room for '/' + path + null
			if (path_len + 1 >= sizeof(parts->path)) {
				return HTTP_ERR_INVALID_URL;
			}
			parts->path[0] = '/';
			memcpy(parts->path + 1, p, path_len);
		} else {
			if (path_len >= sizeof(parts->path)) {
				return HTTP_ERR_INVALID_URL;
			}
			memcpy(parts->path, p, path_len);
		}
	} else if (p != url_end) {
		return HTTP_ERR_INVALID_URL;
	}

	return HTTP_OK;
}

static char* dup_or_raise(qd_context* ctx, const char* op, const char* s) {
	char* copy = strdup(s);
	if (!copy) {
		qd_fatal_raise(ctx, op, "Out of memory");
	}
	return copy;
}

// A line break in a method or header would end the line early and let the rest of the
// value be read as further headers, or as a second request
static void reject_line_break(qd_context* ctx, const char* op, const char* what, qd_string_t* s) {
	if (strpbrk(qd_string_data(s), "\r\n") != NULL) {
		qd_string_release(s);
		qd_fatal_raise(ctx, op, "%s contains a line break", what);
	}
}

static http_request_t* request_new(qd_context* ctx, const char* op, const char* url) {
	http_request_t* req = calloc(1, sizeof(http_request_t));
	if (!req) {
		qd_fatal_raise(ctx, op, "Out of memory");
	}
	req->url = dup_or_raise(ctx, op, url);
	req->method = dup_or_raise(ctx, op, "GET");
	req->max_response = HTTP_DEFAULT_MAX_RESPONSE;
	req->timeout_ms = HTTP_DEFAULT_TIMEOUT_MS;
	return req;
}

static void request_free(http_request_t* req) {
	if (req) {
		free(req->url);
		free(req->method);
		free(req->headers.data);
		if (req->body) {
			qd_string_release(req->body);
		}
		free(req->client_cert);
		free(req->client_key);
		free(req);
	}
}

// Stack signature: ( url:str -- req:ptr )
int usr_http_new(qd_context* ctx) {
	qd_string_t* url;
	qd_args(ctx, "http::new", "s", &url);
	http_request_t* req = request_new(ctx, "http::new", qd_string_data(url));
	qd_string_release(url);
	return qd_push_p(ctx, req);
}

// Stack signature: ( req:ptr method:str -- )
int usr_http_method(qd_context* ctx) {
	void* handle;
	qd_string_t* method;
	qd_args(ctx, "http::method", "ps", &handle, &method);
	reject_line_break(ctx, "http::method", "the method", method);
	http_request_t* req = (http_request_t*)handle;
	free(req->method);
	req->method = strdup(qd_string_data(method));
	qd_string_release(method);
	if (!req->method) {
		qd_fatal_raise(ctx, "http::method", "Out of memory");
	}
	return 0;
}

// Stack signature: ( req:ptr name:str value:str -- )
int usr_http_header(qd_context* ctx) {
	void* handle;
	qd_string_t* name;
	qd_string_t* value;
	qd_args(ctx, "http::header", "pss", &handle, &name, &value);
	if (strpbrk(qd_string_data(name), "\r\n:") != NULL || strpbrk(qd_string_data(value), "\r\n") != NULL) {
		qd_string_release(name);
		qd_string_release(value);
		qd_fatal_raise(ctx, "http::header", "a header name or value contains a line break, or the name a colon");
	}
	http_request_t* req = (http_request_t*)handle;
	const bool ok = qd_sb_appendf(&req->headers, "%s: %s\r\n", qd_string_data(name), qd_string_data(value));
	qd_string_release(name);
	qd_string_release(value);
	if (!ok) {
		qd_fatal_raise(ctx, "http::header", "Out of memory");
	}
	return 0;
}

// Stack signature: ( req:ptr body:str -- )
int usr_http_body(qd_context* ctx) {
	void* handle;
	qd_string_t* body;
	qd_args(ctx, "http::body", "ps", &handle, &body);
	http_request_t* req = (http_request_t*)handle;
	if (req->body) {
		qd_string_release(req->body);
	}
	req->body = body; // with the reference the stack held
	return 0;
}

// Stack signature: ( req:ptr cert_path:str key_path:str -- )
int usr_http_cert(qd_context* ctx) {
	void* handle;
	qd_string_t* cert;
	qd_string_t* key;
	qd_args(ctx, "http::cert", "pss", &handle, &cert, &key);
	http_request_t* req = (http_request_t*)handle;
	free(req->client_cert);
	free(req->client_key);
	req->client_cert = strdup(qd_string_data(cert));
	req->client_key = strdup(qd_string_data(key));
	qd_string_release(cert);
	qd_string_release(key);
	if (!req->client_cert || !req->client_key) {
		qd_fatal_raise(ctx, "http::cert", "Out of memory");
	}
	return 0;
}

// Stack signature: ( req:ptr bytes:i64 -- )
int usr_http_max_response(qd_context* ctx) {
	void* handle;
	int64_t bytes;
	qd_args(ctx, "http::max_response", "pi", &handle, &bytes);
	if (bytes <= 0) {
		qd_fatal_raise(ctx, "http::max_response", "the maximum must be positive");
	}
	((http_request_t*)handle)->max_response = (size_t)bytes;
	return 0;
}

// Stack signature: ( req:ptr ms:i64 -- )
int usr_http_timeout(qd_context* ctx) {
	void* handle;
	int64_t ms;
	qd_args(ctx, "http::timeout", "pi", &handle, &ms);
	if (ms <= 0) {
		qd_fatal_raise(ctx, "http::timeout", "the timeout must be positive");
	}
	((http_request_t*)handle)->timeout_ms = ms;
	return 0;
}

// Stack signature: ( req:ptr -- )
int usr_http_free_request(qd_context* ctx) {
	void* handle;
	qd_args(ctx, "http::free_request", "p", &handle);
	request_free((http_request_t*)handle);
	return 0;
}

/** An open connection: a non-blocking socket, and the TLS session over it for https */
typedef struct {
	int fd;
	tls_conn_t tls;
	int64_t deadline_ms; // when to give up on the request, on the net_platform_now_ms clock
	bool timed_out;		 // whether a read or write failed for the deadline
} conn_t;

// Plain http goes through the net platform layer, so a server that hangs up mid-request
// fails the send rather than raising SIGPIPE and ending the process
static bool conn_write_all(conn_t* c, const char* data, size_t len) {
	if (c->tls == TLS_CONN_INVALID) {
		const bool ok = net_platform_send_deadline(c->fd, data, len, c->deadline_ms) == NET_SUCCESS;
		c->timed_out = !ok && errno == ETIMEDOUT;
		return ok;
	}
	size_t off = 0;
	while (off < len) {
		int sent = 0;
		const tls_error_t err = tls_platform_send(c->tls, data + off, len - off, &sent);
		if (err != TLS_OK || sent <= 0) {
			c->timed_out = err == TLS_ERR_TIMEOUT;
			return false;
		}
		off += (size_t)sent;
	}
	return true;
}

// Bytes read, 0 when the peer closed the connection, -1 on an error
static ssize_t conn_read(conn_t* c, char* buf, size_t cap) {
	if (c->tls != TLS_CONN_INVALID) {
		// A read that need not wait does not look at the deadline
		if (net_platform_now_ms() >= c->deadline_ms) {
			c->timed_out = true;
			return -1;
		}
		int got = 0;
		const tls_error_t err = tls_platform_receive(c->tls, buf, cap, &got);
		if (err == TLS_OK) {
			return got;
		}
		c->timed_out = err == TLS_ERR_TIMEOUT;
		return err == TLS_ERR_CLOSED ? 0 : -1;
	}
	const int got = net_platform_receive_deadline(c->fd, buf, cap, c->deadline_ms);
	c->timed_out = got < 0 && errno == ETIMEDOUT;
	return got;
}

static void conn_close(conn_t* c) {
	if (c->tls != TLS_CONN_INVALID) {
		tls_platform_close(c->tls);
	}
	net_platform_close(c->fd);
}

static bool build_request(qd_string_builder_t* out, const http_request_t* req, const url_parts_t* url) {
	const int default_port = url->is_https ? 443 : 80;
	bool ok = qd_sb_appendf(out, "%s %s HTTP/1.1\r\nHost: %s", req->method, url->path, url->host);
	if (ok && url->port != default_port) {
		ok = qd_sb_appendf(out, ":%d", url->port);
	}
	ok = ok && qd_sb_appendf(out, "\r\nConnection: close\r\n");
	if (ok && req->headers.length > 0) {
		ok = qd_sb_append(out, req->headers.data, req->headers.length);
	}
	if (ok && req->body) {
		ok = qd_sb_appendf(out, "Content-Length: %zu\r\n\r\n", qd_string_length(req->body)) &&
			 qd_sb_append(out, qd_string_data(req->body), qd_string_length(req->body));
	} else if (ok) {
		ok = qd_sb_append(out, "\r\n", 2);
	}
	return ok;
}

const char* http_find_header(const char* headers, size_t len, const char* name, size_t* value_len) {
	const size_t name_len = strlen(name);
	const char* end = headers + len;
	for (const char* line = headers; line < end;) {
		const char* line_end = memmem(line, (size_t)(end - line), "\r\n", 2);
		if (!line_end) {
			line_end = end;
		}
		if ((size_t)(line_end - line) > name_len && strncasecmp(line, name, name_len) == 0 && line[name_len] == ':') {
			const char* v = line + name_len + 1;
			const char* v_end = line_end;
			while (v < v_end && (*v == ' ' || *v == '\t')) {
				v++;
			}
			while (v_end > v && (v_end[-1] == ' ' || v_end[-1] == '\t')) {
				v_end--;
			}
			*value_len = (size_t)(v_end - v);
			return v;
		}
		line = line_end + 2;
	}
	return NULL;
}

/** How the end of a response's body is marked */
typedef enum {
	BODY_NONE,		  // there is no body, whatever the headers say
	BODY_CHUNKED,	  // a chunk of size 0
	BODY_LENGTH,	  // Content-Length
	BODY_UNTIL_CLOSE, // the server closes the connection
} body_framing_t;

/** Where the parts of a received response are, as offsets into the buffer */
typedef struct {
	long status;
	size_t headers; // The header lines, without the status line or the blank line that ends them
	size_t headers_len;
	size_t body;
	body_framing_t framing;
	unsigned long long content_length; // for BODY_LENGTH
	size_t next_chunk;				   // for BODY_CHUNKED: the first chunk not yet checked
} response_head_t;

// Parse the status line and headers from `start` to `head_end` in `buf`, the blank line included.
// `is_head` says the request was a HEAD, whose response has the headers of a body only.
static bool parse_head(const char* buf, size_t start, size_t head_end, bool is_head, response_head_t* out) {
	const char* data = buf + start;
	const size_t head_len = head_end - start;
	if (head_len < 12 || strncmp(data, "HTTP/1.", 7) != 0) {
		return false;
	}
	char* endptr;
	out->status = strtol(data + 9, &endptr, 10);
	if (endptr == data + 9 || out->status < 100 || out->status > 599) {
		return false;
	}

	const char* header_end = data + head_len - 4;
	const char* first_header = memchr(data, '\n', (size_t)(header_end - data));
	first_header = first_header ? first_header + 1 : header_end;
	out->headers = (size_t)(first_header - buf);
	out->headers_len = (size_t)(header_end - first_header);
	out->body = head_end;
	out->next_chunk = head_end;
	out->content_length = 0;

	size_t te_len;
	size_t cl_len;
	const char* te = http_find_header(first_header, out->headers_len, "Transfer-Encoding", &te_len);
	const char* cl = http_find_header(first_header, out->headers_len, "Content-Length", &cl_len);
	if (is_head || out->status == 204 || out->status == 304) {
		out->framing = BODY_NONE;
	} else if (te && te_len >= 7 && strncasecmp(te + te_len - 7, "chunked", 7) == 0) {
		out->framing = BODY_CHUNKED;
	} else if (cl) {
		out->framing = BODY_LENGTH;
		out->content_length = strtoull(cl, NULL, 10);
	} else {
		out->framing = BODY_UNTIL_CLOSE;
	}
	return true;
}

/** Longest line that gives a chunk's size, extensions included */
#define MAX_CHUNK_LINE 4096

ssize_t http_chunk_line(const char* p, size_t len, unsigned long long* size) {
	const char* line_end = memmem(p, len < MAX_CHUNK_LINE ? len : MAX_CHUNK_LINE, "\r\n", 2);
	if (!line_end) {
		return len < MAX_CHUNK_LINE ? 0 : -1;
	}
	// Only plain hex digits: strtoull also takes a sign, spaces and 0x, and a proxy in front
	// that reads such a size differently would see other requests in the same bytes
	const char* digits_end = p;
	while (isxdigit((unsigned char)*digits_end)) {
		digits_end++;
	}
	if (digits_end == p || (digits_end != line_end && *digits_end != ';' && *digits_end != ' ' && *digits_end != '\t')) {
		return -1;
	}
	*size = strtoull(p, NULL, 16); // ULLONG_MAX when it overflows
	return line_end - p + 2;
}

// Whether the whole response is in `data`: HTTP_OK when it is, 0 when more must be read, or
// an error when it is malformed or is going to be larger than `max`
static int check_body(const char* data, size_t len, size_t max, response_head_t* head) {
	switch (head->framing) {
	case BODY_NONE:
		return HTTP_OK;
	case BODY_LENGTH:
		if (head->body > max || head->content_length > max - head->body) {
			return HTTP_ERR_TOO_LARGE;
		}
		return len - head->body >= head->content_length ? HTTP_OK : 0;
	case BODY_CHUNKED:
		while (head->next_chunk < len) {
			unsigned long long size;
			const ssize_t line = http_chunk_line(data + head->next_chunk, len - head->next_chunk, &size);
			if (line <= 0) {
				return line == 0 ? 0 : HTTP_ERR_PARSE;
			}
			if (size == 0) {
				return HTTP_OK;
			}
			const size_t start = head->next_chunk + (size_t)line;
			if (start > max || size > max - start) {
				return HTTP_ERR_TOO_LARGE;
			}
			const size_t end = start + (size_t)size;
			if (len < end + 2) {
				return 0;
			}
			if (memcmp(data + end, "\r\n", 2) != 0) {
				return HTTP_ERR_PARSE;
			}
			head->next_chunk = end + 2;
		}
		return 0;
	default:
		return 0;
	}
}

// Decode in place a chunked body check_body found complete. Its length.
static size_t dechunk(char* body, size_t len) {
	size_t in = 0;
	size_t out = 0;
	for (;;) {
		unsigned long long size;
		const ssize_t line = http_chunk_line(body + in, len - in, &size);
		if (line <= 0 || size == 0) {
			return out;
		}
		in += (size_t)line;
		memmove(body + out, body + in, (size_t)size);
		out += (size_t)size;
		in += (size_t)size + 2;
	}
}

// Read a response into `buf`, at most `max` bytes of it, and no further than its own framing
// says it goes: the server may keep the connection open after it. Interim responses, such as
// 100 Continue, may come first: they are skipped, but stay in `buf` and count towards `max`.
static int receive_response(conn_t* conn, size_t max, bool is_head, qd_string_builder_t* buf, response_head_t* head) {
	bool have_head = false;
	size_t start = 0;	   // of the head to parse next
	size_t unsearched = 0; // where the blank line that ends it may begin
	for (;;) {
		char chunk[8192];
		// One byte past the maximum tells a response of just that size from a larger one
		const size_t room = max - buf->length;
		const ssize_t got = conn_read(conn, chunk, room < sizeof(chunk) ? room + 1 : sizeof(chunk));
		if (got < 0) {
			return conn->timed_out ? HTTP_ERR_TIMEOUT : HTTP_ERR_RECEIVE;
		}
		if (got == 0) {
			// The server closed the connection. That ends a body without framing; any other
			// would have been found complete before this, so it was cut short.
			if (!have_head) {
				return HTTP_ERR_PARSE;
			}
			return head->framing == BODY_UNTIL_CLOSE ? HTTP_OK : HTTP_ERR_RECEIVE;
		}

		if (!qd_sb_append(buf, chunk, (size_t)got)) {
			return HTTP_ERR_MEMORY;
		}
		while (!have_head) {
			const char* end = memmem(buf->data + unsearched, buf->length - unsearched, "\r\n\r\n", 4);
			if (!end) {
				// It may have begun in what was read so far
				if (buf->length > unsearched + 3) {
					unsearched = buf->length - 3;
				}
				break;
			}
			const size_t head_end = (size_t)(end - buf->data) + 4;
			if (!parse_head(buf->data, start, head_end, is_head, head)) {
				return HTTP_ERR_PARSE;
			}
			// 101 is final: what follows it is no longer HTTP
			if (head->status < 200 && head->status != 101) {
				start = head_end;
				unsearched = head_end;
			} else {
				have_head = true;
			}
		}
		if (have_head) {
			const int status = check_body(buf->data, buf->length, max, head);
			if (status != 0) {
				return status;
			}
		}
		if (buf->length > max) {
			return HTTP_ERR_TOO_LARGE;
		}
	}
}

// The Response for what receive_response read, or NULL when out of memory
static http_response_t* make_response(qd_string_builder_t* buf, const response_head_t* head) {
	char* body = buf->data + head->body;
	size_t body_len = buf->length - head->body;
	if (head->framing == BODY_NONE) {
		body_len = 0;
	} else if (head->framing == BODY_CHUNKED) {
		body_len = dechunk(body, body_len);
	} else if (head->framing == BODY_LENGTH && body_len > head->content_length) {
		body_len = (size_t)head->content_length;
	}

	http_response_t* resp = malloc(sizeof(http_response_t));
	if (!resp) {
		return NULL;
	}
	resp->status = head->status;
	resp->headers = qd_string_create_with_length(buf->data + head->headers, head->headers_len);
	resp->body = qd_string_create_with_length(body, body_len);
	if (!resp->headers || !resp->body) {
		if (resp->headers) {
			qd_string_release(resp->headers);
		}
		if (resp->body) {
			qd_string_release(resp->body);
		}
		free(resp);
		return NULL;
	}
	return resp;
}

static int fail_timeout(qd_context* ctx, const char* op, const http_request_t* req, const url_parts_t* url) {
	return qd_fail(ctx, HTTP_ERR_TIMEOUT, "%s: the request to %s:%d timed out, its timeout is %lld ms", op, url->host,
			url->port, (long long)req->timeout_ms);
}

static int send_request(qd_context* ctx, const char* op, const http_request_t* req) {
	url_parts_t url;
	if (parse_url(req->url, &url) != HTTP_OK) {
		return qd_fail(ctx, HTTP_ERR_INVALID_URL, "%s: invalid URL: %s", op, req->url);
	}

	qd_string_builder_t request = {0};
	if (!build_request(&request, req, &url)) {
		free(request.data);
		return qd_fail(ctx, HTTP_ERR_MEMORY, "%s: out of memory", op);
	}

	const int64_t now = net_platform_now_ms();
	const int64_t deadline = req->timeout_ms > INT64_MAX - now ? INT64_MAX : now + req->timeout_ms;
	conn_t conn = {net_platform_connect_deadline(url.host, url.port, deadline), TLS_CONN_INVALID, deadline, false};
	if (conn.fd == NET_SOCKET_INVALID) {
		const int err = errno;
		free(request.data);
		if (err == ETIMEDOUT) {
			return fail_timeout(ctx, op, req, &url);
		}
		return qd_fail(
				ctx, HTTP_ERR_CONNECT, "%s: could not connect to %s:%d: %s", op, url.host, url.port, strerror(err));
	}
	if (url.is_https) {
		const tls_error_t err = tls_platform_connect_wait(
				conn.fd, url.host, req->client_cert, req->client_key, net_platform_wait, deadline, &conn.tls);
		if (err != TLS_OK) {
			free(request.data);
			net_platform_close(conn.fd);
			if (err == TLS_ERR_TIMEOUT) {
				return fail_timeout(ctx, op, req, &url);
			}
			return qd_fail(ctx, HTTP_ERR_TLS, "%s: TLS with %s failed: %s: %s", op, url.host,
					tls_platform_error_string(err), tls_platform_error_detail());
		}
	}

	const bool sent = conn_write_all(&conn, request.data, request.length);
	free(request.data);
	if (!sent) {
		conn_close(&conn);
		if (conn.timed_out) {
			return fail_timeout(ctx, op, req, &url);
		}
		return qd_fail(ctx, HTTP_ERR_SEND, "%s: could not send the request to %s", op, url.host);
	}

	qd_string_builder_t response = {0};
	response_head_t head = {0};
	int status = receive_response(&conn, req->max_response, strcmp(req->method, "HEAD") == 0, &response, &head);
	conn_close(&conn);
	http_response_t* resp = NULL;
	if (status == HTTP_OK) {
		resp = make_response(&response, &head);
		if (!resp) {
			status = HTTP_ERR_MEMORY;
		}
	}
	free(response.data);
	switch (status) {
	case HTTP_OK:
		qd_push_p(ctx, resp);
		qd_push_i(ctx, HTTP_OK);
		return 0;
	case HTTP_ERR_TIMEOUT:
		return fail_timeout(ctx, op, req, &url);
	case HTTP_ERR_RECEIVE:
		return qd_fail(ctx, status, "%s: the connection to %s failed before the response was complete", op, url.host);
	case HTTP_ERR_PARSE:
		return qd_fail(ctx, status, "%s: %s did not send a valid HTTP response", op, url.host);
	case HTTP_ERR_TOO_LARGE:
		return qd_fail(ctx, status, "%s: the response from %s is larger than the maximum of %zu bytes", op, url.host,
				req->max_response);
	default:
		return qd_fail(ctx, status, "%s: out of memory", op);
	}
}

// Stack signature: ( req:ptr -- resp:Response )!
int usr_http_send(qd_context* ctx) {
	void* handle;
	qd_args(ctx, "http::send", "p", &handle);
	return send_request(ctx, "http::send", (http_request_t*)handle);
}

// Stack signature: ( url:str -- resp:Response )!
int usr_http_get(qd_context* ctx) {
	qd_string_t* url;
	qd_args(ctx, "http::get", "s", &url);
	http_request_t* req = request_new(ctx, "http::get", qd_string_data(url));
	qd_string_release(url);
	const int result = send_request(ctx, "http::get", req);
	request_free(req);
	return result;
}

// Stack signature: ( resp:Response -- )
int usr_http_close(qd_context* ctx) {
	void* handle;
	qd_args(ctx, "http::close", "p", &handle);
	http_response_t* resp = (http_response_t*)handle;
	if (resp) {
		if (resp->headers) {
			qd_string_release(resp->headers);
		}
		if (resp->body) {
			qd_string_release(resp->body);
		}
		free(resp);
	}
	return 0;
}
