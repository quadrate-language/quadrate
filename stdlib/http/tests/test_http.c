#define _DEFAULT_SOURCE // strdup, usleep
/**
 * @file test_http.c
 * @brief Unit tests for the qdhttp HTTP module
 *
 * Tests cover creation/destruction of requests and engines, request
 * manipulation (method, headers, body, cert), and route/group
 * registration -- everything that can be exercised without a live
 * network connection -- and the guards against line breaks in what
 * goes into a request or response head.
 *
 * usr_http_send is tested against a loopback server for where it stops
 * reading a response, and for its timeout, and usr_http_handle_one, usr_http_run and usr_http_stop
 * against a loopback client.
 * Other functions that inherently require networking (usr_http_get, and most context/response methods) are not covered
 * here; they need integration tests with a real or loopback server.
 */

#include <platform/tls_platform.h>
#include <quadrate/http/http.h>
#include <quadrate/rt/context.h>
#include <quadrate/rt/runtime.h>
#include <quadrate/rt/stack.h>
#include <unit-check/uc.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <poll.h>
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

/* ------------------------------------------------------------------ */
/* Helpers                                                             */
/* ------------------------------------------------------------------ */

static qd_context* create_test_context(void) {
	return qd_create_context(256);
}

static void destroy_test_context(qd_context* ctx) {
	qd_free_context(ctx);
}

/*
 * We need to push a "handler" pointer when registering routes.  The
 * engine stores it as void* and the tests never actually invoke it,
 * so we just use an arbitrary non-NULL data pointer.  This avoids the
 * ISO C warning about converting a function pointer to void*.
 */
static int dummy_handler_storage;
static void* const dummy_handler = &dummy_handler_storage;

/* ================================================================== */
/* Client-side request tests                                          */
/* ================================================================== */

/* ------------------------------------------------------------------ */
/* Test 1: Create a new request and free it                           */
/* ------------------------------------------------------------------ */

TEST(HttpNewAndFreeRequestTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "http://example.com");
	usr_http_new(ctx);

	/* Stack should contain the request pointer. */
	ASSERT_EQ(1, (int)qd_stack_size(ctx->st), "stack should have 1 element after new");

	qd_stack_element_t req_elem;
	qd_stack_pop(ctx->st, &req_elem);
	ASSERT_EQ(QD_STACK_TYPE_PTR, req_elem.type, "new should push a pointer");
	ASSERT_TRUE(req_elem.value.p != NULL, "request pointer should be non-NULL");

	/* Free via the public API (push ptr, call free_request). */
	qd_stack_push_ptr(ctx->st, req_elem.value.p);
	usr_http_free_request(ctx);

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st), "stack should be empty after free_request");

	destroy_test_context(ctx);
}

/* ------------------------------------------------------------------ */
/* Test 2: Set the request method                                     */
/* ------------------------------------------------------------------ */

TEST(HttpSetMethodTest) {
	qd_context* ctx = create_test_context();

	/* Create request. */
	qd_push_s(ctx, "http://example.com/api");
	usr_http_new(ctx);

	qd_stack_element_t req_elem;
	qd_stack_pop(ctx->st, &req_elem);
	void* req = req_elem.value.p;

	/* Set method: stack order is ( req method -- ) */
	qd_stack_push_ptr(ctx->st, req);
	qd_push_s(ctx, "POST");
	usr_http_method(ctx);

	/* Method call consumes both args; stack should be empty. */
	ASSERT_EQ(0, (int)qd_stack_size(ctx->st), "stack should be empty after method");

	/* Clean up. */
	qd_stack_push_ptr(ctx->st, req);
	usr_http_free_request(ctx);

	destroy_test_context(ctx);
}

/* ------------------------------------------------------------------ */
/* Test 3: Add a single header                                        */
/* ------------------------------------------------------------------ */

TEST(HttpAddHeaderTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "http://example.com");
	usr_http_new(ctx);

	qd_stack_element_t req_elem;
	qd_stack_pop(ctx->st, &req_elem);
	void* req = req_elem.value.p;

	/* Stack order: ( req name value -- ) */
	qd_stack_push_ptr(ctx->st, req);
	qd_push_s(ctx, "Content-Type");
	qd_push_s(ctx, "application/json");
	usr_http_header(ctx);

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st), "stack should be empty after header");

	qd_stack_push_ptr(ctx->st, req);
	usr_http_free_request(ctx);

	destroy_test_context(ctx);
}

/* ------------------------------------------------------------------ */
/* Test 4: Add multiple headers                                       */
/* ------------------------------------------------------------------ */

TEST(HttpMultipleHeadersTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "http://example.com");
	usr_http_new(ctx);

	qd_stack_element_t req_elem;
	qd_stack_pop(ctx->st, &req_elem);
	void* req = req_elem.value.p;

	/* Add several headers in sequence. */
	qd_stack_push_ptr(ctx->st, req);
	qd_push_s(ctx, "Content-Type");
	qd_push_s(ctx, "text/plain");
	usr_http_header(ctx);

	qd_stack_push_ptr(ctx->st, req);
	qd_push_s(ctx, "Authorization");
	qd_push_s(ctx, "Bearer token123");
	usr_http_header(ctx);

	qd_stack_push_ptr(ctx->st, req);
	qd_push_s(ctx, "Accept");
	qd_push_s(ctx, "*/*");
	usr_http_header(ctx);

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st), "stack should be empty after multiple headers");

	qd_stack_push_ptr(ctx->st, req);
	usr_http_free_request(ctx);

	destroy_test_context(ctx);
}

/* ------------------------------------------------------------------ */
/* Test 5: Set the request body                                       */
/* ------------------------------------------------------------------ */

TEST(HttpSetBodyTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "http://example.com/post");
	usr_http_new(ctx);

	qd_stack_element_t req_elem;
	qd_stack_pop(ctx->st, &req_elem);
	void* req = req_elem.value.p;

	/* Stack order: ( req body -- ) */
	qd_stack_push_ptr(ctx->st, req);
	qd_push_s(ctx, "{\"key\":\"value\"}");
	usr_http_body(ctx);

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st), "stack should be empty after body");

	qd_stack_push_ptr(ctx->st, req);
	usr_http_free_request(ctx);

	destroy_test_context(ctx);
}

/* ------------------------------------------------------------------ */
/* Test 6: Set client certificate for mTLS                            */
/* ------------------------------------------------------------------ */

TEST(HttpSetCertTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "https://secure.example.com");
	usr_http_new(ctx);

	qd_stack_element_t req_elem;
	qd_stack_pop(ctx->st, &req_elem);
	void* req = req_elem.value.p;

	/* Stack order: ( req cert_path key_path -- ) */
	qd_stack_push_ptr(ctx->st, req);
	qd_push_s(ctx, "/path/to/cert.pem");
	qd_push_s(ctx, "/path/to/key.pem");
	usr_http_cert(ctx);

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st), "stack should be empty after cert");

	qd_stack_push_ptr(ctx->st, req);
	usr_http_free_request(ctx);

	destroy_test_context(ctx);
}

/* ------------------------------------------------------------------ */
/* Test 7: Full request lifecycle -- new, method, header, body, free  */
/* ------------------------------------------------------------------ */

TEST(HttpFullRequestLifecycleTest) {
	qd_context* ctx = create_test_context();

	/* Create */
	qd_push_s(ctx, "http://api.example.com/users");
	usr_http_new(ctx);

	qd_stack_element_t req_elem;
	qd_stack_pop(ctx->st, &req_elem);
	void* req = req_elem.value.p;

	/* Method */
	qd_stack_push_ptr(ctx->st, req);
	qd_push_s(ctx, "PUT");
	usr_http_method(ctx);

	/* Header */
	qd_stack_push_ptr(ctx->st, req);
	qd_push_s(ctx, "Content-Type");
	qd_push_s(ctx, "application/json");
	usr_http_header(ctx);

	/* Body */
	qd_stack_push_ptr(ctx->st, req);
	qd_push_s(ctx, "{\"name\":\"test\"}");
	usr_http_body(ctx);

	/* Free */
	qd_stack_push_ptr(ctx->st, req);
	usr_http_free_request(ctx);

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st), "stack should be empty after full lifecycle");

	destroy_test_context(ctx);
}

/* ------------------------------------------------------------------ */
/* Test 8: Overwrite method twice (no leak / crash)                   */
/* ------------------------------------------------------------------ */

TEST(HttpOverwriteMethodTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "http://example.com");
	usr_http_new(ctx);

	qd_stack_element_t req_elem;
	qd_stack_pop(ctx->st, &req_elem);
	void* req = req_elem.value.p;

	qd_stack_push_ptr(ctx->st, req);
	qd_push_s(ctx, "POST");
	usr_http_method(ctx);

	qd_stack_push_ptr(ctx->st, req);
	qd_push_s(ctx, "DELETE");
	usr_http_method(ctx);

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st), "stack empty after overwriting method");

	qd_stack_push_ptr(ctx->st, req);
	usr_http_free_request(ctx);

	destroy_test_context(ctx);
}

/* ------------------------------------------------------------------ */
/* Test 9: Overwrite body twice (no leak / crash)                     */
/* ------------------------------------------------------------------ */

TEST(HttpOverwriteBodyTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "http://example.com");
	usr_http_new(ctx);

	qd_stack_element_t req_elem;
	qd_stack_pop(ctx->st, &req_elem);
	void* req = req_elem.value.p;

	qd_stack_push_ptr(ctx->st, req);
	qd_push_s(ctx, "first body");
	usr_http_body(ctx);

	qd_stack_push_ptr(ctx->st, req);
	qd_push_s(ctx, "second body");
	usr_http_body(ctx);

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st), "stack empty after overwriting body");

	qd_stack_push_ptr(ctx->st, req);
	usr_http_free_request(ctx);

	destroy_test_context(ctx);
}

/* ------------------------------------------------------------------ */
/* Test 10: Overwrite cert paths twice (no leak / crash)              */
/* ------------------------------------------------------------------ */

TEST(HttpOverwriteCertTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "https://example.com");
	usr_http_new(ctx);

	qd_stack_element_t req_elem;
	qd_stack_pop(ctx->st, &req_elem);
	void* req = req_elem.value.p;

	qd_stack_push_ptr(ctx->st, req);
	qd_push_s(ctx, "/first/cert.pem");
	qd_push_s(ctx, "/first/key.pem");
	usr_http_cert(ctx);

	qd_stack_push_ptr(ctx->st, req);
	qd_push_s(ctx, "/second/cert.pem");
	qd_push_s(ctx, "/second/key.pem");
	usr_http_cert(ctx);

	qd_stack_push_ptr(ctx->st, req);
	usr_http_free_request(ctx);

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st), "stack empty after overwriting cert");

	destroy_test_context(ctx);
}

/* ================================================================== */
/* Server-side engine tests                                           */
/* ================================================================== */

/* ------------------------------------------------------------------ */
/* Test 11: Create engine and free it                                 */
/* ------------------------------------------------------------------ */

TEST(HttpEngineCreateAndFreeTest) {
	qd_context* ctx = create_test_context();

	usr_http_engine(ctx);

	ASSERT_EQ(1, (int)qd_stack_size(ctx->st), "stack should have 1 element after engine");

	qd_stack_element_t eng_elem;
	qd_stack_pop(ctx->st, &eng_elem);
	ASSERT_EQ(QD_STACK_TYPE_PTR, eng_elem.type, "engine should push a pointer");
	ASSERT_TRUE(eng_elem.value.p != NULL, "engine pointer should be non-NULL");

	qd_stack_push_ptr(ctx->st, eng_elem.value.p);
	usr_http_free_engine(ctx);

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st), "stack should be empty after free_engine");

	destroy_test_context(ctx);
}

/* ------------------------------------------------------------------ */
/* Test 12: Register a GET route on the engine                        */
/* ------------------------------------------------------------------ */

TEST(HttpRegisterGETRouteTest) {
	qd_context* ctx = create_test_context();

	usr_http_engine(ctx);
	qd_stack_element_t eng_elem;
	qd_stack_pop(ctx->st, &eng_elem);
	void* engine = eng_elem.value.p;

	/* Stack: ( engine path handler -- ) */
	qd_stack_push_ptr(ctx->st, engine);
	qd_push_s(ctx, "/users");
	qd_stack_push_ptr(ctx->st, dummy_handler);
	usr_http_GET(ctx);

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st), "stack empty after GET route");

	qd_stack_push_ptr(ctx->st, engine);
	usr_http_free_engine(ctx);

	destroy_test_context(ctx);
}

/* ------------------------------------------------------------------ */
/* Test 13: Register POST, PUT, DELETE, ANY routes                    */
/* ------------------------------------------------------------------ */

TEST(HttpRegisterMultipleRouteMethodsTest) {
	qd_context* ctx = create_test_context();

	usr_http_engine(ctx);
	qd_stack_element_t eng_elem;
	qd_stack_pop(ctx->st, &eng_elem);
	void* engine = eng_elem.value.p;

	/* POST */
	qd_stack_push_ptr(ctx->st, engine);
	qd_push_s(ctx, "/items");
	qd_stack_push_ptr(ctx->st, dummy_handler);
	usr_http_POST(ctx);

	/* PUT */
	qd_stack_push_ptr(ctx->st, engine);
	qd_push_s(ctx, "/items/:id");
	qd_stack_push_ptr(ctx->st, dummy_handler);
	usr_http_PUT(ctx);

	/* DELETE */
	qd_stack_push_ptr(ctx->st, engine);
	qd_push_s(ctx, "/items/:id");
	qd_stack_push_ptr(ctx->st, dummy_handler);
	usr_http_DELETE(ctx);

	/* ANY */
	qd_stack_push_ptr(ctx->st, engine);
	qd_push_s(ctx, "/health");
	qd_stack_push_ptr(ctx->st, dummy_handler);
	usr_http_ANY(ctx);

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st), "stack empty after registering all methods");

	qd_stack_push_ptr(ctx->st, engine);
	usr_http_free_engine(ctx);

	destroy_test_context(ctx);
}

/* ------------------------------------------------------------------ */
/* Test 14: Add middleware to engine                                   */
/* ------------------------------------------------------------------ */

TEST(HttpUseMiddlewareTest) {
	qd_context* ctx = create_test_context();

	usr_http_engine(ctx);
	qd_stack_element_t eng_elem;
	qd_stack_pop(ctx->st, &eng_elem);
	void* engine = eng_elem.value.p;

	/* Stack: ( engine middleware -- ) */
	qd_stack_push_ptr(ctx->st, engine);
	qd_stack_push_ptr(ctx->st, dummy_handler);
	usr_http_use(ctx);

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st), "stack empty after use");

	qd_stack_push_ptr(ctx->st, engine);
	usr_http_free_engine(ctx);

	destroy_test_context(ctx);
}

/* ------------------------------------------------------------------ */
/* Test 15: Create a route group                                      */
/* ------------------------------------------------------------------ */

TEST(HttpGroupCreateTest) {
	qd_context* ctx = create_test_context();

	usr_http_engine(ctx);
	qd_stack_element_t eng_elem;
	qd_stack_pop(ctx->st, &eng_elem);
	void* engine = eng_elem.value.p;

	/* Stack: ( engine prefix -- group ) */
	qd_stack_push_ptr(ctx->st, engine);
	qd_push_s(ctx, "/api/v1");
	usr_http_group(ctx);

	ASSERT_EQ(1, (int)qd_stack_size(ctx->st), "stack should have group pointer");

	qd_stack_element_t grp_elem;
	qd_stack_pop(ctx->st, &grp_elem);
	ASSERT_EQ(QD_STACK_TYPE_PTR, grp_elem.type, "group should be a pointer");
	ASSERT_TRUE(grp_elem.value.p != NULL, "group pointer should be non-NULL");

	/* Free engine (which also frees group handles). */
	qd_stack_push_ptr(ctx->st, engine);
	usr_http_free_engine(ctx);

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st), "stack empty after free_engine with group");

	destroy_test_context(ctx);
}

/* ------------------------------------------------------------------ */
/* Test 16: Register routes on a group                                */
/* ------------------------------------------------------------------ */

TEST(HttpGroupRouteRegistrationTest) {
	qd_context* ctx = create_test_context();

	usr_http_engine(ctx);
	qd_stack_element_t eng_elem;
	qd_stack_pop(ctx->st, &eng_elem);
	void* engine = eng_elem.value.p;

	/* Create group. */
	qd_stack_push_ptr(ctx->st, engine);
	qd_push_s(ctx, "/api");
	usr_http_group(ctx);

	qd_stack_element_t grp_elem;
	qd_stack_pop(ctx->st, &grp_elem);
	void* group = grp_elem.value.p;

	/* Register GET on group: ( group path handler -- ) */
	qd_stack_push_ptr(ctx->st, group);
	qd_push_s(ctx, "/users");
	qd_stack_push_ptr(ctx->st, dummy_handler);
	usr_http_group_GET(ctx);

	/* Register POST on group. */
	qd_stack_push_ptr(ctx->st, group);
	qd_push_s(ctx, "/users");
	qd_stack_push_ptr(ctx->st, dummy_handler);
	usr_http_group_POST(ctx);

	/* Register PUT on group. */
	qd_stack_push_ptr(ctx->st, group);
	qd_push_s(ctx, "/users/:id");
	qd_stack_push_ptr(ctx->st, dummy_handler);
	usr_http_group_PUT(ctx);

	/* Register DELETE on group. */
	qd_stack_push_ptr(ctx->st, group);
	qd_push_s(ctx, "/users/:id");
	qd_stack_push_ptr(ctx->st, dummy_handler);
	usr_http_group_DELETE(ctx);

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st), "stack empty after group routes");

	qd_stack_push_ptr(ctx->st, engine);
	usr_http_free_engine(ctx);

	destroy_test_context(ctx);
}

/* ------------------------------------------------------------------ */
/* Test 17: Add middleware to a group                                  */
/* ------------------------------------------------------------------ */

TEST(HttpGroupMiddlewareTest) {
	qd_context* ctx = create_test_context();

	usr_http_engine(ctx);
	qd_stack_element_t eng_elem;
	qd_stack_pop(ctx->st, &eng_elem);
	void* engine = eng_elem.value.p;

	qd_stack_push_ptr(ctx->st, engine);
	qd_push_s(ctx, "/admin");
	usr_http_group(ctx);

	qd_stack_element_t grp_elem;
	qd_stack_pop(ctx->st, &grp_elem);
	void* group = grp_elem.value.p;

	/* Stack: ( group middleware -- ) */
	qd_stack_push_ptr(ctx->st, group);
	qd_stack_push_ptr(ctx->st, dummy_handler);
	usr_http_group_use(ctx);

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st), "stack empty after group_use");

	qd_stack_push_ptr(ctx->st, engine);
	usr_http_free_engine(ctx);

	destroy_test_context(ctx);
}

/* ------------------------------------------------------------------ */
/* Test 18: Create/free engine cycle (leak check)                     */
/* ------------------------------------------------------------------ */

TEST(HttpEngineCreateFreeCycleTest) {
	qd_context* ctx = create_test_context();

	for (int i = 0; i < 5; i++) {
		usr_http_engine(ctx);

		qd_stack_element_t eng_elem;
		qd_stack_pop(ctx->st, &eng_elem);

		qd_stack_push_ptr(ctx->st, eng_elem.value.p);
		usr_http_free_engine(ctx);
	}

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st), "stack empty after engine create/free cycles");

	destroy_test_context(ctx);
}

/* ------------------------------------------------------------------ */
/* Test 19: Create/free request cycle (leak check)                    */
/* ------------------------------------------------------------------ */

TEST(HttpRequestCreateFreeCycleTest) {
	qd_context* ctx = create_test_context();

	for (int i = 0; i < 10; i++) {
		qd_push_s(ctx, "http://example.com");
		usr_http_new(ctx);

		qd_stack_element_t req_elem;
		qd_stack_pop(ctx->st, &req_elem);

		qd_stack_push_ptr(ctx->st, req_elem.value.p);
		usr_http_free_request(ctx);
	}

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st), "stack empty after request create/free cycles");

	destroy_test_context(ctx);
}

/* ------------------------------------------------------------------ */
/* Test 20: Engine with routes and groups -- full lifecycle            */
/* ------------------------------------------------------------------ */

TEST(HttpEngineFullLifecycleTest) {
	qd_context* ctx = create_test_context();

	/* Create engine. */
	usr_http_engine(ctx);
	qd_stack_element_t eng_elem;
	qd_stack_pop(ctx->st, &eng_elem);
	void* engine = eng_elem.value.p;

	/* Add global middleware. */
	qd_stack_push_ptr(ctx->st, engine);
	qd_stack_push_ptr(ctx->st, dummy_handler);
	usr_http_use(ctx);

	/* Register root-level routes. */
	qd_stack_push_ptr(ctx->st, engine);
	qd_push_s(ctx, "/");
	qd_stack_push_ptr(ctx->st, dummy_handler);
	usr_http_GET(ctx);

	qd_stack_push_ptr(ctx->st, engine);
	qd_push_s(ctx, "/health");
	qd_stack_push_ptr(ctx->st, dummy_handler);
	usr_http_ANY(ctx);

	/* Create a group. */
	qd_stack_push_ptr(ctx->st, engine);
	qd_push_s(ctx, "/api");
	usr_http_group(ctx);

	qd_stack_element_t grp_elem;
	qd_stack_pop(ctx->st, &grp_elem);
	void* group = grp_elem.value.p;

	/* Group middleware. */
	qd_stack_push_ptr(ctx->st, group);
	qd_stack_push_ptr(ctx->st, dummy_handler);
	usr_http_group_use(ctx);

	/* Group routes. */
	qd_stack_push_ptr(ctx->st, group);
	qd_push_s(ctx, "/users");
	qd_stack_push_ptr(ctx->st, dummy_handler);
	usr_http_group_GET(ctx);

	qd_stack_push_ptr(ctx->st, group);
	qd_push_s(ctx, "/users");
	qd_stack_push_ptr(ctx->st, dummy_handler);
	usr_http_group_POST(ctx);

	/* Free everything. */
	qd_stack_push_ptr(ctx->st, engine);
	usr_http_free_engine(ctx);

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st), "stack empty after engine full lifecycle");

	destroy_test_context(ctx);
}

/* ================================================================== */
/* Additional tests -- HTTP methods, edge cases, stress                */
/* ================================================================== */

/* ------------------------------------------------------------------ */
/* Test 21: Create request with each HTTP method                      */
/* ------------------------------------------------------------------ */

TEST(HttpAllMethodsTest) {
	qd_context* ctx = create_test_context();

	const char* methods[] = {
		"GET", "POST", "PUT", "DELETE", "PATCH", "HEAD", "OPTIONS"
	};
	int n = (int)(sizeof(methods) / sizeof(methods[0]));

	for (int i = 0; i < n; i++) {
		qd_push_s(ctx, "http://example.com/resource");
		usr_http_new(ctx);

		qd_stack_element_t req_elem;
		qd_stack_pop(ctx->st, &req_elem);
		void* req = req_elem.value.p;

		qd_stack_push_ptr(ctx->st, req);
		qd_push_s(ctx, methods[i]);
		usr_http_method(ctx);

		qd_stack_push_ptr(ctx->st, req);
		usr_http_free_request(ctx);
	}

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st),
		"stack should be empty after cycling all HTTP methods");

	destroy_test_context(ctx);
}

/* ------------------------------------------------------------------ */
/* Test 22: Add many headers (10+) to the same request                */
/* ------------------------------------------------------------------ */

TEST(HttpManyHeadersTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "http://example.com");
	usr_http_new(ctx);

	qd_stack_element_t req_elem;
	qd_stack_pop(ctx->st, &req_elem);
	void* req = req_elem.value.p;

	const char* names[] = {
		"Content-Type", "Authorization", "Accept", "Accept-Language",
		"Accept-Encoding", "Cache-Control", "Connection", "Cookie",
		"Host", "User-Agent", "X-Request-Id", "X-Custom-One"
	};
	const char* values[] = {
		"application/json", "Bearer tok", "*/*", "en-US",
		"gzip", "no-cache", "keep-alive", "session=abc",
		"example.com", "quadrate/1.0", "req-42", "custom-val"
	};
	int n = (int)(sizeof(names) / sizeof(names[0]));

	for (int i = 0; i < n; i++) {
		qd_stack_push_ptr(ctx->st, req);
		qd_push_s(ctx, names[i]);
		qd_push_s(ctx, values[i]);
		usr_http_header(ctx);
	}

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st),
		"stack should be empty after adding 12 headers");

	qd_stack_push_ptr(ctx->st, req);
	usr_http_free_request(ctx);

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st),
		"stack should be empty after freeing request with many headers");

	destroy_test_context(ctx);
}

/* ------------------------------------------------------------------ */
/* Test 23: Set body to empty string                                  */
/* ------------------------------------------------------------------ */

TEST(HttpEmptyBodyTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "http://example.com");
	usr_http_new(ctx);

	qd_stack_element_t req_elem;
	qd_stack_pop(ctx->st, &req_elem);
	void* req = req_elem.value.p;

	qd_stack_push_ptr(ctx->st, req);
	qd_push_s(ctx, "");
	usr_http_body(ctx);

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st),
		"stack should be empty after setting empty body");

	qd_stack_push_ptr(ctx->st, req);
	usr_http_free_request(ctx);

	destroy_test_context(ctx);
}

/* ------------------------------------------------------------------ */
/* Test 24: Set body to a very long string                            */
/* ------------------------------------------------------------------ */

TEST(HttpLongBodyTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "http://example.com");
	usr_http_new(ctx);

	qd_stack_element_t req_elem;
	qd_stack_pop(ctx->st, &req_elem);
	void* req = req_elem.value.p;

	/* Build a 10 000-character body. */
	char* long_body = malloc(10001);
	ASSERT_TRUE(long_body != NULL, "allocation of long body should succeed");
	memset(long_body, 'A', 10000);
	long_body[10000] = '\0';

	qd_stack_push_ptr(ctx->st, req);
	qd_push_s(ctx, long_body);
	usr_http_body(ctx);

	free(long_body);

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st),
		"stack should be empty after setting long body");

	qd_stack_push_ptr(ctx->st, req);
	usr_http_free_request(ctx);

	destroy_test_context(ctx);
}

/* ------------------------------------------------------------------ */
/* Test 25: Engine with many routes (10+)                             */
/* ------------------------------------------------------------------ */

TEST(HttpEngineManyRoutesTest) {
	qd_context* ctx = create_test_context();

	usr_http_engine(ctx);
	qd_stack_element_t eng_elem;
	qd_stack_pop(ctx->st, &eng_elem);
	void* engine = eng_elem.value.p;

	const char* paths[] = {
		"/a", "/b", "/c", "/d", "/e",
		"/f", "/g", "/h", "/i", "/j",
		"/k", "/l"
	};
	int n = (int)(sizeof(paths) / sizeof(paths[0]));

	for (int i = 0; i < n; i++) {
		qd_stack_push_ptr(ctx->st, engine);
		qd_push_s(ctx, paths[i]);
		qd_stack_push_ptr(ctx->st, dummy_handler);
		usr_http_GET(ctx);
	}

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st),
		"stack should be empty after registering 12 GET routes");

	qd_stack_push_ptr(ctx->st, engine);
	usr_http_free_engine(ctx);

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st),
		"stack should be empty after freeing engine with many routes");

	destroy_test_context(ctx);
}

/* ------------------------------------------------------------------ */
/* Test 26: Multiple groups on the same engine                        */
/* ------------------------------------------------------------------ */

TEST(HttpEngineMultipleGroupsTest) {
	qd_context* ctx = create_test_context();

	usr_http_engine(ctx);
	qd_stack_element_t eng_elem;
	qd_stack_pop(ctx->st, &eng_elem);
	void* engine = eng_elem.value.p;

	/* Group A */
	qd_stack_push_ptr(ctx->st, engine);
	qd_push_s(ctx, "/api/v1");
	usr_http_group(ctx);

	qd_stack_element_t grp_a_elem;
	qd_stack_pop(ctx->st, &grp_a_elem);
	void* group_a = grp_a_elem.value.p;
	ASSERT_TRUE(group_a != NULL, "group A pointer should be non-NULL");

	/* Group B */
	qd_stack_push_ptr(ctx->st, engine);
	qd_push_s(ctx, "/api/v2");
	usr_http_group(ctx);

	qd_stack_element_t grp_b_elem;
	qd_stack_pop(ctx->st, &grp_b_elem);
	void* group_b = grp_b_elem.value.p;
	ASSERT_TRUE(group_b != NULL, "group B pointer should be non-NULL");

	/* Group C */
	qd_stack_push_ptr(ctx->st, engine);
	qd_push_s(ctx, "/admin");
	usr_http_group(ctx);

	qd_stack_element_t grp_c_elem;
	qd_stack_pop(ctx->st, &grp_c_elem);
	void* group_c = grp_c_elem.value.p;
	ASSERT_TRUE(group_c != NULL, "group C pointer should be non-NULL");

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st),
		"stack should be empty after creating three groups");

	qd_stack_push_ptr(ctx->st, engine);
	usr_http_free_engine(ctx);

	destroy_test_context(ctx);
}

/* ------------------------------------------------------------------ */
/* Test 27: Nested-style groups (two groups each with their routes)   */
/* ------------------------------------------------------------------ */

TEST(HttpNestedGroupsWithRoutesTest) {
	qd_context* ctx = create_test_context();

	usr_http_engine(ctx);
	qd_stack_element_t eng_elem;
	qd_stack_pop(ctx->st, &eng_elem);
	void* engine = eng_elem.value.p;

	/* Group A: /api -- with several routes */
	qd_stack_push_ptr(ctx->st, engine);
	qd_push_s(ctx, "/api");
	usr_http_group(ctx);

	qd_stack_element_t grp_a_elem;
	qd_stack_pop(ctx->st, &grp_a_elem);
	void* group_a = grp_a_elem.value.p;

	qd_stack_push_ptr(ctx->st, group_a);
	qd_push_s(ctx, "/users");
	qd_stack_push_ptr(ctx->st, dummy_handler);
	usr_http_group_GET(ctx);

	qd_stack_push_ptr(ctx->st, group_a);
	qd_push_s(ctx, "/users");
	qd_stack_push_ptr(ctx->st, dummy_handler);
	usr_http_group_POST(ctx);

	qd_stack_push_ptr(ctx->st, group_a);
	qd_push_s(ctx, "/users/:id");
	qd_stack_push_ptr(ctx->st, dummy_handler);
	usr_http_group_DELETE(ctx);

	/* Group B: /internal -- with middleware and routes */
	qd_stack_push_ptr(ctx->st, engine);
	qd_push_s(ctx, "/internal");
	usr_http_group(ctx);

	qd_stack_element_t grp_b_elem;
	qd_stack_pop(ctx->st, &grp_b_elem);
	void* group_b = grp_b_elem.value.p;

	qd_stack_push_ptr(ctx->st, group_b);
	qd_stack_push_ptr(ctx->st, dummy_handler);
	usr_http_group_use(ctx);

	qd_stack_push_ptr(ctx->st, group_b);
	qd_push_s(ctx, "/metrics");
	qd_stack_push_ptr(ctx->st, dummy_handler);
	usr_http_group_GET(ctx);

	qd_stack_push_ptr(ctx->st, group_b);
	qd_push_s(ctx, "/config");
	qd_stack_push_ptr(ctx->st, dummy_handler);
	usr_http_group_PUT(ctx);

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st),
		"stack should be empty after nested groups with routes");

	qd_stack_push_ptr(ctx->st, engine);
	usr_http_free_engine(ctx);

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st),
		"stack should be empty after freeing engine with nested groups");

	destroy_test_context(ctx);
}

/* ------------------------------------------------------------------ */
/* Test 28: Create and free many engines in a loop (stress/leak test) */
/* ------------------------------------------------------------------ */

TEST(HttpEngineStressTest) {
	qd_context* ctx = create_test_context();

	for (int i = 0; i < 50; i++) {
		usr_http_engine(ctx);

		qd_stack_element_t eng_elem;
		qd_stack_pop(ctx->st, &eng_elem);
		void* engine = eng_elem.value.p;

		/* Add a route and a group to each engine so it is non-trivial. */
		qd_stack_push_ptr(ctx->st, engine);
		qd_push_s(ctx, "/ping");
		qd_stack_push_ptr(ctx->st, dummy_handler);
		usr_http_GET(ctx);

		qd_stack_push_ptr(ctx->st, engine);
		qd_push_s(ctx, "/grp");
		usr_http_group(ctx);
		/* Pop group pointer -- we do not need it. */
		qd_stack_element_t grp_elem;
		qd_stack_pop(ctx->st, &grp_elem);

		qd_stack_push_ptr(ctx->st, engine);
		usr_http_free_engine(ctx);
	}

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st),
		"stack should be empty after 50 engine create/free cycles");

	destroy_test_context(ctx);
}

/* ------------------------------------------------------------------ */
/* Test 29: Request with empty URL string                             */
/* ------------------------------------------------------------------ */

TEST(HttpEmptyUrlRequestTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "");
	usr_http_new(ctx);

	ASSERT_EQ(1, (int)qd_stack_size(ctx->st),
		"stack should have 1 element after new with empty url");

	qd_stack_element_t req_elem;
	qd_stack_pop(ctx->st, &req_elem);
	ASSERT_EQ(QD_STACK_TYPE_PTR, req_elem.type,
		"new with empty url should still push a pointer");
	ASSERT_TRUE(req_elem.value.p != NULL,
		"request pointer from empty url should be non-NULL");

	/* Set method and body on it -- should not crash. */
	qd_stack_push_ptr(ctx->st, req_elem.value.p);
	qd_push_s(ctx, "POST");
	usr_http_method(ctx);

	qd_stack_push_ptr(ctx->st, req_elem.value.p);
	qd_push_s(ctx, "data");
	usr_http_body(ctx);

	qd_stack_push_ptr(ctx->st, req_elem.value.p);
	usr_http_free_request(ctx);

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st),
		"stack should be empty after freeing empty-url request");

	destroy_test_context(ctx);
}

/* ------------------------------------------------------------------ */
/* Test 30: Line breaks cannot inject headers, methods or events      */
/* ------------------------------------------------------------------ */

/*
 * The start of the server's context, laid out as http.qd's pub struct Ctx.
 * What follows it is internal to http_server.c and starts out zeroed;
 * `internal` leaves ample room for it.
 */
typedef struct {
	void* strings[6]; /* method, path, query, headers, body, params */
	int64_t socket;
	int64_t responded;
	max_align_t internal[16];
} test_server_ctx_t;

/* Call `fn` with ( handle a b -- ), or ( handle a -- ) when b is NULL, and
 * return whether it raised a fatal error whose message contains `message`. */
static bool raises(qd_context* ctx, int (*fn)(qd_context*), void* handle, const char* a, const char* b,
		const char* message) {
	qd_stack_push_ptr(ctx->st, handle);
	qd_push_s(ctx, a);
	if (b) {
		qd_push_s(ctx, b);
	}
	if (setjmp(*qd_recovery_buf(ctx)) == 0) {
		qd_recovery_arm(ctx);
		fn(ctx);
		qd_recovery_disarm(ctx);
		return false;
	}
	const char* raised = qd_error_message(ctx);
	return raised && strstr(raised, message) != NULL;
}

TEST(HttpRequestLineBreakTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "http://example.com");
	usr_http_new(ctx);
	qd_stack_element_t req_elem;
	qd_stack_pop(ctx->st, &req_elem);
	void* req = req_elem.value.p;

	const char* in_header = "a header name or value contains a line break";
	ASSERT_TRUE(raises(ctx, usr_http_header, req, "X-A", "a\r\nX-Evil: 1", in_header), "CRLF in a header value");
	ASSERT_TRUE(raises(ctx, usr_http_header, req, "X-A", "a\nX-Evil: 1", in_header), "LF in a header value");
	ASSERT_TRUE(raises(ctx, usr_http_header, req, "X-A", "a\rX-Evil: 1", in_header), "CR in a header value");
	ASSERT_TRUE(raises(ctx, usr_http_header, req, "X-Evil: 1\r\nX-A", "a", in_header), "CRLF in a header name");
	ASSERT_TRUE(raises(ctx, usr_http_header, req, "X-Evil: 1", "a", in_header), "a colon in a header name");

	const char* in_method = "the method contains a line break";
	ASSERT_TRUE(raises(ctx, usr_http_method, req, "GET / HTTP/1.1\r\nX: y", NULL, in_method), "CRLF in a method");
	ASSERT_TRUE(raises(ctx, usr_http_method, req, "GET\nX: y", NULL, in_method), "LF in a method");
	ASSERT_TRUE(raises(ctx, usr_http_method, req, "GET\rX: y", NULL, in_method), "CR in a method");

	qd_stack_push_ptr(ctx->st, req);
	usr_http_free_request(ctx);
	destroy_test_context(ctx);
}

TEST(HttpResponseLineBreakTest) {
	qd_context* ctx = create_test_context();
	int fds[2];
	ASSERT_EQ(0, socketpair(AF_UNIX, SOCK_STREAM, 0, fds), "socketpair should succeed");
	test_server_ctx_t c = {0};
	c.socket = fds[0];

	const char* in_header = "a header name or value contains a line break";
	ASSERT_TRUE(raises(ctx, usr_http_set_header, &c, "X-A", "a\r\nX-Evil: 1", in_header), "CRLF in a header value");
	ASSERT_TRUE(raises(ctx, usr_http_set_header, &c, "X-A", "a\nX-Evil: 1", in_header), "LF in a header value");
	ASSERT_TRUE(raises(ctx, usr_http_set_header, &c, "X-A", "a\rX-Evil: 1", in_header), "CR in a header value");
	ASSERT_TRUE(raises(ctx, usr_http_set_header, &c, "X-Evil: 1\r\nX-A", "a", in_header), "CRLF in a header name");
	ASSERT_TRUE(raises(ctx, usr_http_set_header, &c, "X-Evil: 1", "a", in_header), "a colon in a header name");

	ASSERT_TRUE(raises(ctx, usr_http_sse_event, &c, "tick\ndata: evil", "1", "the event name contains a line break"),
		"LF in an event name");
	ASSERT_TRUE(raises(ctx, usr_http_sse_event, &c, "tick\rdata: evil", "1", "the event name contains a line break"),
		"CR in an event name");

	/* None of the refused headers was kept: the response has only its own. */
	qd_stack_push_ptr(ctx->st, &c);
	qd_push_i(ctx, 200);
	qd_push_s(ctx, "ok");
	usr_http_string(ctx);
	close(fds[0]);

	char response[1024];
	size_t len = 0;
	ssize_t got;
	while (len < sizeof(response) - 1 && (got = read(fds[1], response + len, sizeof(response) - 1 - len)) > 0) {
		len += (size_t)got;
	}
	response[len] = '\0';
	close(fds[1]);
	ASSERT_STR_EQ("HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\n"
				  "Content-Length: 2\r\nConnection: close\r\n\r\nok",
		response, "no refused header is sent");

	destroy_test_context(ctx);
}

/* ------------------------------------------------------------------ */
/* Test 31: Where the client stops reading a response                 */
/* ------------------------------------------------------------------ */

typedef struct {
	int listener;
	const char* parts[4]; /* sent one after another, up to a NULL */
	bool close_after;	  /* close at once, rather than when the client does */
	qd_string_t* body;	  /* sent with the request, unless NULL */
	char* request;		  /* where to keep the request, 4096 zeroed bytes, unless NULL */
} canned_server_t;

/* Answer one connection. Unless close_after is set, it stays open until the client closes
 * it, so a client that reads on past the response hangs, and the test times out. */
static void* canned_server_run(void* arg) {
	const canned_server_t* server = arg;
	const int fd = accept(server->listener, NULL, NULL);
	if (fd < 0) {
		return NULL;
	}
	char buf[4096];
	const ssize_t received = read(fd, buf, sizeof(buf));
	if (received > 0) {
		if (server->request) {
			memcpy(server->request, buf, (size_t)received);
		}
		for (size_t i = 0; i < 4 && server->parts[i]; i++) {
			if (i > 0) {
				usleep(20000); /* so that the parts arrive apart */
			}
			if (send(fd, server->parts[i], strlen(server->parts[i]), 0) < 0) {
				break;
			}
		}
		while (!server->close_after && read(fd, buf, sizeof(buf)) > 0) {
		}
	}
	close(fd);
	return NULL;
}

/* Send a request to a server that answers with `server->parts`. The body of the response,
 * for the caller to free, or "error <code>". `max` is the maximum size, 0 for the default. */
static char* fetch(canned_server_t server, const char* method, int64_t max) {
	struct sockaddr_in addr = {0};
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	socklen_t addr_len = sizeof(addr);
	server.listener = socket(AF_INET, SOCK_STREAM, 0);
	pthread_t thread;
	if (server.listener < 0 || bind(server.listener, (struct sockaddr*)&addr, sizeof(addr)) != 0 ||
			listen(server.listener, 1) != 0 ||
			getsockname(server.listener, (struct sockaddr*)&addr, &addr_len) != 0 ||
			pthread_create(&thread, NULL, canned_server_run, &server) != 0) {
		return strdup("could not start the server");
	}

	qd_context* ctx = create_test_context();
	char url[64];
	snprintf(url, sizeof(url), "http://127.0.0.1:%d/", ntohs(addr.sin_port));
	qd_push_s(ctx, url);
	usr_http_new(ctx);
	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	void* req = elem.value.p;
	qd_stack_push_ptr(ctx->st, req);
	qd_push_s(ctx, method);
	usr_http_method(ctx);
	if (max > 0) {
		qd_stack_push_ptr(ctx->st, req);
		qd_push_i(ctx, max);
		usr_http_max_response(ctx);
	}
	if (server.body) {
		qd_stack_push_ptr(ctx->st, req);
		qd_push_s_ref(ctx, server.body);
		usr_http_body(ctx);
	}

	qd_stack_push_ptr(ctx->st, req);
	usr_http_send(ctx);
	pthread_join(thread, NULL);
	close(server.listener);

	char* result;
	qd_stack_pop(ctx->st, &elem);
	if (elem.value.i == HTTP_OK) {
		qd_stack_pop(ctx->st, &elem);
		const struct {
			int64_t status;
			qd_string_t* headers;
			qd_string_t* body;
		}* resp = elem.value.p;
		result = strdup(qd_string_data(resp->body));
		qd_stack_push_ptr(ctx->st, elem.value.p);
		usr_http_close(ctx);
	} else {
		result = malloc(32);
		snprintf(result, 32, "error %d", (int)elem.value.i);
	}
	qd_stack_push_ptr(ctx->st, req);
	usr_http_free_request(ctx);
	destroy_test_context(ctx);
	return result;
}

#define EXPECT_FETCH(expected, method, max, close_after, message, ...)                                                 \
	do {                                                                                                               \
		char* got = fetch((canned_server_t){-1, {__VA_ARGS__}, close_after, NULL, NULL}, method, max);                             \
		ASSERT_STR_EQ(expected, got, message);                                                                         \
		free(got);                                                                                                     \
	} while (0)

#define CHUNKED "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"

TEST(HttpRequestBinaryBodyTest) {
	char request[4096] = {0};
	qd_string_t* body = qd_string_create_with_length("a\0b\0", 4);
	char* got = fetch(
			(canned_server_t){-1, {"HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok"}, false, body, request}, "POST", 0);
	ASSERT_STR_EQ("ok", got, "the request is answered");
	free(got);
	qd_string_release(body);
	ASSERT_TRUE(strstr(request, "Content-Length: 4\r\n") != NULL, "Content-Length counts past a NUL byte");
	const char* end = strstr(request, "\r\n\r\n");
	ASSERT_TRUE(end != NULL, "the head ends");
	ASSERT_TRUE(memcmp(end + 4, "a\0b\0", 4) == 0, "the body is sent past a NUL byte");
}

TEST(HttpResponseEndTest) {
	EXPECT_FETCH("hello", "GET", 0, false, "stops at Content-Length",
			"HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello");
	EXPECT_FETCH("hello", "GET", 0, false, "head and body split across reads",
			"HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r", "\nhe", "llo");
	EXPECT_FETCH("", "GET", 0, false, "an empty body", "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n");
	EXPECT_FETCH("hello world", "GET", 0, false, "stops at the final chunk",
			CHUNKED "5\r\nhello\r\n6;x=y\r\n world\r\n0\r\n\r\n");
	EXPECT_FETCH("hello world", "GET", 0, false, "chunks split across reads", CHUNKED "5\r\nhel", "lo\r",
			"\n6\r", "\n world\r\n0\r\n\r\n");
	EXPECT_FETCH("", "GET", 0, false, "204 has no body", "HTTP/1.1 204 No Content\r\n\r\n");
	EXPECT_FETCH("", "HEAD", 0, false, "HEAD gets no body", "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\n");
	EXPECT_FETCH("hello", "GET", 0, true, "no framing: ends at the close", "HTTP/1.1 200 OK\r\n\r\nhel", "lo");
	EXPECT_FETCH("error 10", "GET", 0, true, "closed before the final chunk", CHUNKED "5\r\nhello\r\n");
	EXPECT_FETCH("error 10", "GET", 0, true, "closed before Content-Length",
			"HTTP/1.1 200 OK\r\nContent-Length: 1000\r\n\r\nhello");
	EXPECT_FETCH("", "HEAD", 0, true, "HEAD, closed after the head", "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\n");
	EXPECT_FETCH("", "GET", 0, true, "304, closed after the head",
			"HTTP/1.1 304 Not Modified\r\nContent-Length: 5\r\n\r\n");
	EXPECT_FETCH("error 5", "GET", 0, true, "closed within the head", "HTTP/1.1 200 OK\r\nContent-");
	EXPECT_FETCH("error 5", "GET", 0, false, "a malformed chunk size", CHUNKED "zz\r\n");
	EXPECT_FETCH("error 5", "GET", 0, false, "a signed chunk size", CHUNKED "+5\r\nhello\r\n0\r\n\r\n");
	EXPECT_FETCH("error 5", "GET", 0, false, "a chunk longer than its size", CHUNKED "2\r\nhello\r\n");
	EXPECT_FETCH("error 5", "GET", 0, false, "not HTTP", "SSH-2.0-OpenSSH_9.0\r\n\r\n");
}

TEST(HttpInterimResponseTest) {
#define CONTINUE "HTTP/1.1 100 Continue\r\n\r\n" /* 25 bytes */
#define EARLY_HINTS "HTTP/1.1 103 Early Hints\r\nLink: </a.css>\r\nContent-Length: 9\r\n\r\n"
#define HELLO "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello" /* 43 bytes */
	EXPECT_FETCH("hello", "GET", 0, false, "in the same read", CONTINUE HELLO);
	EXPECT_FETCH("hello", "GET", 0, false, "in a read of its own", CONTINUE, HELLO);
	EXPECT_FETCH("hello", "GET", 0, false, "several, split across reads", "HTTP/1.1 100 Continue\r\n\r",
			"\n" EARLY_HINTS "HT", "TP/1.1 200 OK\r\nContent-Length: 5\r\n\r", "\nhello");
	EXPECT_FETCH("hello", "GET", 0, false, "before a chunked response", EARLY_HINTS CHUNKED "5\r\nhel", "lo\r\n0\r\n\r\n");
	EXPECT_FETCH("", "HEAD", 0, false, "before the answer to HEAD", CONTINUE "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\n");
	EXPECT_FETCH("raw", "GET", 0, true, "101 is final", "HTTP/1.1 101 Switching Protocols\r\n\r\nraw");
	EXPECT_FETCH("error 5", "GET", 0, true, "closed after it", CONTINUE);
	EXPECT_FETCH("hello", "GET", 68, false, "exactly the maximum, both counted", CONTINUE HELLO);
	EXPECT_FETCH("error 11", "GET", 67, false, "one byte over", CONTINUE HELLO);
	EXPECT_FETCH("error 11", "GET", 60, false, "nothing but interim responses", CONTINUE CONTINUE CONTINUE);
}

TEST(HttpMaxResponseTest) {
	/* "HTTP/1.1 200 OK\r\n\r\n" is 19 bytes */
	EXPECT_FETCH("hello", "GET", 24, true, "exactly the maximum", "HTTP/1.1 200 OK\r\n\r\nhello");
	EXPECT_FETCH("error 11", "GET", 23, false, "one byte over", "HTTP/1.1 200 OK\r\n\r\nhello");
	EXPECT_FETCH("error 11", "GET", 20, false, "a head that never ends", "HTTP/1.1 200 OK\r\nX-Endless: aaaaaaaa");
	/* These announce more than they send: they are refused without waiting for it */
	EXPECT_FETCH("error 11", "GET", 1000, false, "Content-Length over the maximum",
			"HTTP/1.1 200 OK\r\nContent-Length: 1000\r\n\r\n");
	EXPECT_FETCH("error 11", "GET", 0, false, "Content-Length over the default maximum",
			"HTTP/1.1 200 OK\r\nContent-Length: 67108864\r\n\r\n");
	EXPECT_FETCH("error 11", "GET", 1000, false, "a chunk over the maximum", CHUNKED "3e8\r\n");
	EXPECT_FETCH("error 11", "GET", 0, false, "a chunk size that overflows", CHUNKED "ffffffffffffffffffff\r\n");
}

TEST(HttpMaxResponseInvalidTest) {
	qd_context* ctx = create_test_context();
	qd_push_s(ctx, "http://example.com");
	usr_http_new(ctx);
	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);

	qd_stack_push_ptr(ctx->st, elem.value.p);
	qd_push_i(ctx, 0);
	volatile bool raised = true;
	if (setjmp(*qd_recovery_buf(ctx)) == 0) {
		qd_recovery_arm(ctx);
		usr_http_max_response(ctx);
		qd_recovery_disarm(ctx);
		raised = false;
	}
	ASSERT_TRUE(raised, "a maximum of 0 is refused");

	qd_stack_push_ptr(ctx->st, elem.value.p);
	usr_http_free_request(ctx);
	destroy_test_context(ctx);
}

/* ------------------------------------------------------------------ */
/* Test 32: The timeout of a request                                  */
/* ------------------------------------------------------------------ */

typedef enum {
	STALL_ACCEPT,	 /* never accept: the system completes the connection, and nothing reads */
	STALL_HANDSHAKE, /* read the client's part of the TLS handshake, and send nothing */
	STALL_REQUEST,	 /* complete the TLS handshake, and read nothing after it */
	STALL_REPLY,	 /* read the request, and send nothing */
	STALL_BODY,		 /* send part of the response, and no more */
	STALL_TRICKLE,	 /* send a byte at a time, each well within the timeout */
	STALL_FLOOD,	 /* send without a pause, so that a read need not wait; https only */
} stall_t;

typedef struct {
	int listener;
	stall_t stall;
	const char* identity; /* a PEM file with the certificate and its key, NULL for a server without TLS */
	int done;			  /* readable once the client has given up */
	bool stalled;		  /* set when the server got as far as `stall` says */
} stalling_server_t;

static bool stalling_server_send(int fd, tls_conn_t tls, const char* data) {
	if (tls != TLS_CONN_INVALID) {
		int sent = 0;
		return tls_platform_send(tls, data, strlen(data), &sent) == TLS_OK;
	}
#ifdef SO_NOSIGPIPE
	const int on = 1;
	setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
	const int flags = 0;
#else
	const int flags = MSG_NOSIGNAL;
#endif
	return send(fd, data, strlen(data), flags) > 0;
}

static bool stalling_server_read(int fd, tls_conn_t tls) {
	char buf[4096];
	int got = 0;
	return tls != TLS_CONN_INVALID ? tls_platform_receive(tls, buf, sizeof(buf), &got) == TLS_OK
								   : read(fd, buf, sizeof(buf)) > 0;
}

/* Every wait is bounded, so that a client without a timeout fails the test rather than hanging it */
static void stalling_server_talk(stalling_server_t* server, int fd, tls_conn_t tls) {
	struct pollfd done = {.fd = server->done, .events = POLLIN};
	if (server->stall == STALL_REQUEST) {
		server->stalled = true;
		poll(&done, 1, 5000);
		return;
	}
	if (!stalling_server_read(fd, tls)) {
		return;
	}
	if ((server->stall == STALL_BODY || server->stall == STALL_TRICKLE) &&
			!stalling_server_send(fd, tls, "HTTP/1.1 200 OK\r\nContent-Length: 1000\r\n\r\nhel")) {
		return;
	}
	server->stalled = true;
	for (int i = 0; server->stall == STALL_TRICKLE && i < 200; i++) {
		usleep(20000);
		if (!stalling_server_send(fd, tls, "x")) {
			break;
		}
	}
	while (stalling_server_read(fd, tls)) {
	}
}

/* Pour out a response in TLS records of one byte. The client needs longer to read them than
 * this takes to write them, many to a system call, so it always has one to read. That is why
 * this uses OpenSSL directly: tls_platform_send makes a system call for each. */
static void stalling_server_flood(stalling_server_t* server, int fd) {
	/* OpenSSL writes with write(); the signal stays with this thread, and ends with it */
	sigset_t pipe_only;
	sigemptyset(&pipe_only);
	sigaddset(&pipe_only, SIGPIPE);
	pthread_sigmask(SIG_BLOCK, &pipe_only, NULL);
#ifdef SO_NOSIGPIPE
	const int on = 1;
	setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
	SSL_CTX* ctx = SSL_CTX_new(TLS_server_method());
	SSL_CTX_use_certificate_file(ctx, server->identity, SSL_FILETYPE_PEM);
	SSL_CTX_use_PrivateKey_file(ctx, server->identity, SSL_FILETYPE_PEM);
	SSL* ssl = SSL_new(ctx);
	SSL_set_fd(ssl, fd);
	char buf[4096];
	if (SSL_accept(ssl) == 1 && SSL_read(ssl, buf, sizeof(buf)) > 0) {
		BIO* socket_bio = SSL_get_wbio(ssl);
		BIO_up_ref(socket_bio);
		SSL_set0_wbio(ssl, BIO_push(BIO_new(BIO_f_buffer()), socket_bio));
		const char* head = "HTTP/1.1 200 OK\r\nContent-Length: 50000000\r\n\r\n";
		server->stalled = SSL_write(ssl, head, (int)strlen(head)) > 0;
		const time_t end = time(NULL) + 5;
		while (time(NULL) < end && SSL_write(ssl, "x", 1) > 0) {
		}
	}
	SSL_free(ssl);
	SSL_CTX_free(ctx);
}

static void* stalling_server_run(void* arg) {
	stalling_server_t* server = arg;
	const int fd = accept(server->listener, NULL, NULL);
	if (fd < 0) {
		return NULL;
	}
	const struct timeval limit = {5, 0};
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof(limit));
	tls_conn_t tls = TLS_CONN_INVALID;
	if (server->stall == STALL_FLOOD) {
		stalling_server_flood(server, fd);
	} else if (server->identity == NULL ||
			   tls_platform_accept(fd, server->identity, server->identity, &tls) == TLS_OK) {
		stalling_server_talk(server, fd, tls);
	}
	tls_platform_close(tls);
	close(fd);
	return NULL;
}

/* The request did not fail between 3/4 of its timeout and 3 s after it was sent */
#define STALLED_WRONG_TIME (-1)
/* The server did not get as far as it was to, so the request failed for something else */
#define STALLED_EARLY (-2)

/* The error of a request with a timeout of `timeout_ms` to a server that stalls, or one of
 * the above. The server has TLS when `identity` is not NULL. */
static int stalled_request(const char* scheme, const char* identity, stall_t stall, size_t body_len, int timeout_ms) {
	struct sockaddr_in addr = {0};
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	socklen_t addr_len = sizeof(addr);
	int done[2];
	if (pipe(done) != 0) {
		return STALLED_EARLY;
	}
	stalling_server_t server = {socket(AF_INET, SOCK_STREAM, 0), stall, identity, done[0], stall == STALL_ACCEPT};
	pthread_t thread;
	if (server.listener < 0 || bind(server.listener, (struct sockaddr*)&addr, sizeof(addr)) != 0 ||
			listen(server.listener, 1) != 0 || getsockname(server.listener, (struct sockaddr*)&addr, &addr_len) != 0 ||
			(stall != STALL_ACCEPT && pthread_create(&thread, NULL, stalling_server_run, &server) != 0)) {
		return STALLED_EARLY;
	}

	qd_context* ctx = create_test_context();
	char url[64];
	snprintf(url, sizeof(url), "%s://127.0.0.1:%d/", scheme, ntohs(addr.sin_port));
	qd_push_s(ctx, url);
	usr_http_new(ctx);
	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	void* req = elem.value.p;
	qd_stack_push_ptr(ctx->st, req);
	qd_push_i(ctx, timeout_ms);
	usr_http_timeout(ctx);
	if (body_len > 0) {
		char* body = malloc(body_len + 1);
		memset(body, 'a', body_len);
		body[body_len] = '\0';
		qd_stack_push_ptr(ctx->st, req);
		qd_push_s(ctx, body);
		usr_http_body(ctx);
		free(body);
	}

	struct timespec from;
	struct timespec to;
	clock_gettime(CLOCK_MONOTONIC, &from);
	qd_stack_push_ptr(ctx->st, req);
	usr_http_send(ctx);
	clock_gettime(CLOCK_MONOTONIC, &to);
	const long ms = (long)(to.tv_sec - from.tv_sec) * 1000 + (to.tv_nsec - from.tv_nsec) / 1000000;

	close(done[1]);
	if (stall != STALL_ACCEPT) {
		pthread_join(thread, NULL);
	}
	close(done[0]);
	close(server.listener);
	qd_stack_pop(ctx->st, &elem);
	int result = ms >= timeout_ms * 3 / 4 && ms < 3000 ? (int)elem.value.i : STALLED_WRONG_TIME;
	if (!server.stalled) {
		result = STALLED_EARLY;
	} else if (result == STALLED_WRONG_TIME) {
		fprintf(stderr, "a request with a timeout of %d ms took %ld ms and returned %d\n", timeout_ms, ms,
				(int)elem.value.i);
	}
	if (elem.value.i == HTTP_OK) {
		usr_http_close(ctx);
	}
	qd_stack_push_ptr(ctx->st, req);
	usr_http_free_request(ctx);
	destroy_test_context(ctx);
	return result;
}

/* Over https the timeout must run out after the handshake. On a slow machine, or under
 * valgrind, the handshake alone may take 200 ms; then try again with longer. */
static int stalled_tls_request(const char* identity, stall_t stall, size_t body_len) {
	int result = STALLED_EARLY;
	for (int timeout_ms = 200; result == STALLED_EARLY && timeout_ms <= 1600; timeout_ms *= 2) {
		result = stalled_request("https", identity, stall, body_len, timeout_ms);
	}
	return result;
}

/* Write a new key and a certificate it signs itself, for 127.0.0.1, to `file` */
static bool write_identity(FILE* file) {
	EVP_PKEY* key = NULL;
	EVP_PKEY_CTX* key_ctx = EVP_PKEY_CTX_new_id(EVP_PKEY_EC, NULL);
	X509* cert = X509_new();
	X509_NAME* name = X509_NAME_new();
	X509_EXTENSION* san = X509V3_EXT_conf_nid(NULL, NULL, NID_subject_alt_name, "IP:127.0.0.1");
	const bool ok = key_ctx && cert && name && san && EVP_PKEY_keygen_init(key_ctx) == 1 &&
					EVP_PKEY_CTX_set_ec_paramgen_curve_nid(key_ctx, NID_X9_62_prime256v1) == 1 &&
					EVP_PKEY_keygen(key_ctx, &key) == 1 && X509_set_version(cert, 2) == 1 &&
					ASN1_INTEGER_set(X509_get_serialNumber(cert), 1) == 1 &&
					X509_NAME_add_entry_by_txt(
							name, "CN", MBSTRING_ASC, (const unsigned char*)"quadrate test", -1, -1, 0) == 1 &&
					X509_set_subject_name(cert, name) == 1 && X509_set_issuer_name(cert, name) == 1 &&
					X509_gmtime_adj(X509_getm_notBefore(cert), -3600) &&
					X509_gmtime_adj(X509_getm_notAfter(cert), 86400) && X509_set_pubkey(cert, key) == 1 &&
					X509_add_ext(cert, san, -1) == 1 && X509_sign(cert, key, EVP_sha256()) > 0 &&
					PEM_write_X509(file, cert) == 1 && PEM_write_PrivateKey(file, key, NULL, NULL, 0, NULL, NULL) == 1;
	X509_EXTENSION_free(san);
	X509_NAME_free(name);
	X509_free(cert);
	EVP_PKEY_free(key);
	EVP_PKEY_CTX_free(key_ctx);
	return ok;
}

TEST(HttpTimeoutTest) {
	ASSERT_EQ(HTTP_ERR_TIMEOUT, stalled_request("http", NULL, STALL_REPLY, 0, 200), "no response");
	ASSERT_EQ(HTTP_ERR_TIMEOUT, stalled_request("http", NULL, STALL_BODY, 0, 200), "half a response");
	ASSERT_EQ(HTTP_ERR_TIMEOUT, stalled_request("http", NULL, STALL_TRICKLE, 0, 200),
			"a response that keeps trickling in");
	ASSERT_EQ(HTTP_ERR_TIMEOUT, stalled_request("http", NULL, STALL_ACCEPT, 32 * 1024 * 1024, 200),
			"a request nobody reads");
	ASSERT_EQ(HTTP_ERR_TIMEOUT, stalled_request("https", NULL, STALL_HANDSHAKE, 0, 200),
			"no answer to the TLS handshake");
}

/* The same once the TLS handshake is done, with a server whose certificate the client trusts */
TEST(HttpTlsTimeoutTest) {
	char path[] = "/tmp/test_http_XXXXXX";
	const int fd = mkstemp(path);
	ASSERT_TRUE(fd >= 0, "a file for the certificate");
	FILE* file = fdopen(fd, "w");
	const bool written = write_identity(file);
	fclose(file);
	setenv("SSL_CERT_FILE", path, 1);

	const int reply = stalled_tls_request(path, STALL_REPLY, 0);
	const int body = stalled_tls_request(path, STALL_BODY, 0);
	const int trickle = stalled_tls_request(path, STALL_TRICKLE, 0);
	const int flood = stalled_tls_request(path, STALL_FLOOD, 0);
	const int request = stalled_tls_request(path, STALL_REQUEST, 32 * 1024 * 1024);
	unsetenv("SSL_CERT_FILE");
	unlink(path);

	ASSERT_TRUE(written, "a certificate for the server");
	ASSERT_EQ(HTTP_ERR_TIMEOUT, reply, "no response");
	ASSERT_EQ(HTTP_ERR_TIMEOUT, body, "half a response");
	ASSERT_EQ(HTTP_ERR_TIMEOUT, trickle, "a response that keeps trickling in");
	ASSERT_EQ(HTTP_ERR_TIMEOUT, flood, "a response that keeps pouring in");
	ASSERT_EQ(HTTP_ERR_TIMEOUT, request, "a request nobody reads");
}

TEST(HttpTimeoutInvalidTest) {
	qd_context* ctx = create_test_context();
	qd_push_s(ctx, "http://example.com");
	usr_http_new(ctx);
	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);

	qd_stack_push_ptr(ctx->st, elem.value.p);
	qd_push_i(ctx, 0);
	volatile bool raised = true;
	if (setjmp(*qd_recovery_buf(ctx)) == 0) {
		qd_recovery_arm(ctx);
		usr_http_timeout(ctx);
		qd_recovery_disarm(ctx);
		raised = false;
	}
	ASSERT_TRUE(raised, "a timeout of 0 is refused");

	qd_stack_push_ptr(ctx->st, elem.value.p);
	usr_http_free_request(ctx);
	destroy_test_context(ctx);
}

/* ------------------------------------------------------------------ */
/* Test 33: http::handle_one                                          */
/* ------------------------------------------------------------------ */

/* A route handler that answers with the request's body */
static int echo_body(qd_context* ctx) {
	qd_stack_element_t c;
	qd_stack_pop(ctx->st, &c);
	qd_stack_push_ptr(ctx->st, c.value.p);
	qd_push_i(ctx, 200);
	qd_stack_push_ptr(ctx->st, c.value.p);
	usr_http_request_body(ctx);
	return usr_http_string(ctx);
}

/* A function value, laid out as the runtime's: the function, and no captures */
static const struct {
	int (*fn)(qd_context*);
	void* env;
} echo_handler = {echo_body, NULL};

/* The number http::handle_one leaves, or minus its error code */
static int handle_one(qd_context* ctx, void* engine, const char* addr) {
	qd_stack_push_ptr(ctx->st, engine);
	qd_push_s(ctx, addr);
	usr_http_handle_one(ctx);
	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	if (elem.value.i != HTTP_OK) {
		return -(int)elem.value.i;
	}
	qd_stack_pop(ctx->st, &elem);
	return (int)elem.value.i;
}

/* A connection to `addr`, or -1 */
static int connect_to(const struct sockaddr_in* addr) {
	const int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd >= 0 && connect(fd, (const struct sockaddr*)addr, sizeof(*addr)) != 0) {
		close(fd);
		return -1;
	}
	return fd;
}

typedef struct {
	int fd;
	const char* parts[4];
} parts_t;

static void* send_parts(void* arg) {
	const parts_t* p = arg;
	for (size_t i = 0; i < 4 && p->parts[i]; i++) {
		usleep(20000); /* so that the parts arrive apart */
		if (send(p->fd, p->parts[i], strlen(p->parts[i]), 0) < 0) {
			break;
		}
	}
	return NULL;
}

/* Send a request in parts while polling http::handle_one. The status and body of the answer,
 * as "<status> <body>", for the caller to free. */
static char* polled_request(qd_context* ctx, void* engine, const char* addr_str, const struct sockaddr_in* addr,
		parts_t parts) {
	parts.fd = connect_to(addr);
	pthread_t thread;
	if (parts.fd < 0 || pthread_create(&thread, NULL, send_parts, &parts) != 0) {
		return strdup("could not connect");
	}
	/* The connection may take a moment to reach the server's queue */
	int handled = 0;
	for (int i = 0; i < 200 && handled == 0; i++) {
		handled = handle_one(ctx, engine, addr_str);
		if (handled == 0) {
			usleep(5000);
		}
	}
	pthread_join(thread, NULL);
	char response[1024];
	size_t len = 0;
	ssize_t got;
	while (handled == 1 && len < sizeof(response) - 1 &&
			(got = read(parts.fd, response + len, sizeof(response) - 1 - len)) > 0) {
		len += (size_t)got;
	}
	response[len] = '\0';
	close(parts.fd);
	const char* body = strstr(response, "\r\n\r\n");
	char* result = malloc(sizeof(response));
	snprintf(result, sizeof(response), "%.3s %s", len > 12 ? response + 9 : "---", body ? body + 4 : "");
	return result;
}

#define EXPECT_ANSWER(expected, message, ...)                                                                          \
	do {                                                                                                               \
		char* got = polled_request(ctx, engine, addr_str, &addr, (parts_t){-1, {__VA_ARGS__}});                         \
		ASSERT_STR_EQ(expected, got, message);                                                                         \
		free(got);                                                                                                     \
	} while (0)

#define POST_CHUNKED "POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n"

TEST(HttpHandleOneTest) {
	qd_context* ctx = create_test_context();
	usr_http_engine(ctx);
	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	void* engine = elem.value.p;
	qd_stack_push_ptr(ctx->st, engine);
	qd_push_s(ctx, "/");
	qd_stack_push_ptr(ctx->st, (void*)(uintptr_t)&echo_handler);
	usr_http_ANY(ctx);

	/* A port that is in use, and then free */
	struct sockaddr_in addr = {0};
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	socklen_t addr_len = sizeof(addr);
	const int other = socket(AF_INET, SOCK_STREAM, 0);
	ASSERT_TRUE(bind(other, (struct sockaddr*)&addr, sizeof(addr)) == 0 && listen(other, 1) == 0 &&
					getsockname(other, (struct sockaddr*)&addr, &addr_len) == 0,
			"should find a port");
	char addr_str[32];
	snprintf(addr_str, sizeof(addr_str), "127.0.0.1:%d", ntohs(addr.sin_port));
	ASSERT_EQ(-HTTP_ERR_BIND, handle_one(ctx, engine, addr_str), "the port is in use");
	close(other);
	ASSERT_EQ(-HTTP_ERR_BIND, handle_one(ctx, engine, "no-port"), "a malformed address");

	ASSERT_EQ(0, handle_one(ctx, engine, addr_str), "listens, and does not wait for a client");
	EXPECT_ANSWER("200 ", "no body", "GET / HTTP/1.1\r\n\r\n");
	EXPECT_ANSWER("200 hello", "Content-Length", "POST / HTTP/1.1\r\nContent-Length: 5\r\n\r\n", "hello");
	EXPECT_ANSWER("200 hello world", "chunked, at once",
			POST_CHUNKED "\r\n5\r\nhello\r\n6;x=y\r\n world\r\n0\r\n\r\n");
	EXPECT_ANSWER("200 hello world", "chunked, split across reads", POST_CHUNKED "\r\n5\r\nhel", "lo\r\n6",
			"\r\n world\r\n0\r\nX-Trailer: 1\r", "\n\r\n");
	EXPECT_ANSWER("200 ", "chunked, empty", POST_CHUNKED "\r\n0\r\n\r\n");
	EXPECT_ANSWER("400 Bad Request", "a malformed chunk size", POST_CHUNKED "\r\nzz\r\n");
	EXPECT_ANSWER("400 Bad Request", "a chunk longer than its size", POST_CHUNKED "\r\n2\r\nhello\r\n");
	EXPECT_ANSWER("413 Content Too Large", "a chunk over the maximum", POST_CHUNKED "\r\n100001\r\n");
	EXPECT_ANSWER("413 Content Too Large", "a chunk size that overflows", POST_CHUNKED "\r\nffffffffffffffffffff\r\n");
	EXPECT_ANSWER("400 Bad Request", "Content-Length as well", POST_CHUNKED "Content-Length: 5\r\n\r\n");
	EXPECT_ANSWER("501 Not Implemented", "a second encoding", POST_CHUNKED "Transfer-Encoding: gzip\r\n\r\n");
	EXPECT_ANSWER("501 Not Implemented", "another encoding", "POST / HTTP/1.1\r\nTransfer-Encoding: gzip\r\n\r\n");
	ASSERT_EQ(0, handle_one(ctx, engine, addr_str), "no request waiting");

	qd_stack_push_ptr(ctx->st, engine);
	usr_http_stop(ctx);
	ASSERT_EQ(-1, connect_to(&addr), "http::stop closes the port");
	ASSERT_EQ(0, handle_one(ctx, engine, addr_str), "listens again after http::stop");
	EXPECT_ANSWER("200 ", "and answers", "GET / HTTP/1.1\r\n\r\n");

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st), "the stack should be empty");
	qd_stack_push_ptr(ctx->st, engine);
	usr_http_free_engine(ctx);
	destroy_test_context(ctx);
}

/* ------------------------------------------------------------------ */
/* http::run and http::stop                                           */
/* ------------------------------------------------------------------ */

typedef struct {
	void* engine;
	struct sockaddr_in addr;
	bool answered;
} stopper_t;

/* Wait for http::run to listen, send it a request, and stop it while another client connects */
static void* stop_when_running(void* arg) {
	stopper_t* s = arg;
	int fd = -1;
	for (int i = 0; i < 2000 && (fd = connect_to(&s->addr)) < 0; i++) {
		usleep(1000);
	}
	static const char request[] = "POST / HTTP/1.1\r\nContent-Length: 2\r\n\r\nok";
	char response[1024] = "";
	size_t len = 0;
	ssize_t got;
	if (fd >= 0 && send(fd, request, sizeof(request) - 1, 0) > 0) {
		while (len < sizeof(response) - 1 && (got = read(fd, response + len, sizeof(response) - 1 - len)) > 0) {
			len += (size_t)got;
		}
	}
	close(fd);
	s->answered = strstr(response, "\r\n\r\nok") != NULL;

	const int other = connect_to(&s->addr);
	qd_context* ctx = create_test_context();
	qd_stack_push_ptr(ctx->st, s->engine);
	usr_http_stop(ctx);
	destroy_test_context(ctx);
	close(other);
	return NULL;
}

static int64_t run_engine(qd_context* ctx, void* engine, const char* addr) {
	qd_stack_push_ptr(ctx->st, engine);
	qd_push_s(ctx, addr);
	usr_http_run(ctx);
	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	return elem.value.i;
}

TEST(HttpRunStopTest) {
	qd_context* ctx = create_test_context();
	struct sockaddr_in addr = {0};
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	socklen_t addr_len = sizeof(addr);
	const int other = socket(AF_INET, SOCK_STREAM, 0);
	ASSERT_TRUE(bind(other, (struct sockaddr*)&addr, sizeof(addr)) == 0 && listen(other, 1) == 0 &&
					getsockname(other, (struct sockaddr*)&addr, &addr_len) == 0,
			"should find a port");
	char addr_str[32];
	snprintf(addr_str, sizeof(addr_str), "127.0.0.1:%d", ntohs(addr.sin_port));

	/* The engine is freed as soon as http::run returns, while http::stop may still be at work */
	for (int i = 0; i < 20; i++) {
		usr_http_engine(ctx);
		qd_stack_element_t elem;
		qd_stack_pop(ctx->st, &elem);
		void* engine = elem.value.p;
		qd_stack_push_ptr(ctx->st, engine);
		qd_push_s(ctx, "/");
		qd_stack_push_ptr(ctx->st, (void*)(uintptr_t)&echo_handler);
		usr_http_ANY(ctx);
		if (i == 0) {
			ASSERT_EQ(HTTP_ERR_BIND, (int)run_engine(ctx, engine, addr_str), "the port is in use");
			close(other);
			qd_stack_push_ptr(ctx->st, engine);
			usr_http_stop(ctx); /* nothing to stop, and no effect on a later http::run */
		}

		stopper_t stopper = {engine, addr, false};
		pthread_t thread;
		ASSERT_EQ(0, pthread_create(&thread, NULL, stop_when_running, &stopper), "should start a thread");
		const int64_t status = run_engine(ctx, engine, addr_str);
		qd_stack_push_ptr(ctx->st, engine);
		usr_http_free_engine(ctx);
		pthread_join(thread, NULL);
		ASSERT_EQ(HTTP_OK, (int)status, "http::run returns once stopped");
		ASSERT_TRUE(stopper.answered, "it answered a request before that");
	}
	ASSERT_EQ(0, (int)qd_stack_size(ctx->st), "the stack should be empty");
	destroy_test_context(ctx);
}

typedef struct {
	void* engine;
	struct sockaddr_in addr;
	int fd; /* a connection whose request is only half sent, or -1 */
} half_sender_t;

/* Have a request thread wait for the rest of a request, and stop http::run meanwhile */
static void* stop_with_half_request(void* arg) {
	half_sender_t* h = arg;
	for (int i = 0; i < 2000 && (h->fd = connect_to(&h->addr)) < 0; i++) {
		usleep(1000);
	}
	/* The answer to the Expect header tells that the request thread is at work */
	static const char head[] = "POST /api/echo HTTP/1.1\r\nExpect: 100-continue\r\nContent-Length: 2\r\n\r\n";
	char go_on[25];
	if (h->fd >= 0 && (send(h->fd, head, sizeof(head) - 1, 0) < 0 ||
							  recv(h->fd, go_on, sizeof(go_on), MSG_WAITALL) != (ssize_t)sizeof(go_on))) {
		close(h->fd);
		h->fd = -1;
	}
	qd_context* ctx = create_test_context();
	qd_stack_push_ptr(ctx->st, h->engine);
	usr_http_stop(ctx);
	destroy_test_context(ctx);
	return NULL;
}

TEST(HttpFreeEngineDuringRequestTest) {
	qd_context* ctx = create_test_context();
	struct sockaddr_in addr = {0};
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	socklen_t addr_len = sizeof(addr);
	const int other = socket(AF_INET, SOCK_STREAM, 0);
	ASSERT_TRUE(bind(other, (struct sockaddr*)&addr, sizeof(addr)) == 0 &&
					getsockname(other, (struct sockaddr*)&addr, &addr_len) == 0,
			"should find a port");
	close(other);
	char addr_str[32];
	snprintf(addr_str, sizeof(addr_str), "127.0.0.1:%d", ntohs(addr.sin_port));

	usr_http_engine(ctx);
	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	void* engine = elem.value.p;
	qd_stack_push_ptr(ctx->st, engine);
	qd_push_s(ctx, "/api");
	usr_http_group(ctx);
	qd_push_s(ctx, "/echo");
	qd_stack_push_ptr(ctx->st, (void*)(uintptr_t)&echo_handler);
	usr_http_group_POST(ctx);

	half_sender_t half = {engine, addr, -1};
	pthread_t thread;
	ASSERT_EQ(0, pthread_create(&thread, NULL, stop_with_half_request, &half), "should start a thread");
	const int64_t status = run_engine(ctx, engine, addr_str);
	pthread_join(thread, NULL);
	qd_stack_push_ptr(ctx->st, engine);
	usr_http_free_engine(ctx);
	ASSERT_EQ(HTTP_OK, (int)status, "http::run returns with a request under way");
	ASSERT_TRUE(half.fd >= 0, "the request was under way");

	/* The request thread finds its route only now, after the engine was freed */
	ASSERT_EQ(2, (int)send(half.fd, "ok", 2, 0), "should send the body");
	char response[1024];
	size_t len = 0;
	ssize_t got;
	while (len < sizeof(response) - 1 && (got = read(half.fd, response + len, sizeof(response) - 1 - len)) > 0) {
		len += (size_t)got;
	}
	response[len] = '\0';
	close(half.fd);
	ASSERT_TRUE(strstr(response, "\r\n\r\nok") != NULL, "the request is still answered");
	ASSERT_EQ(0, (int)qd_stack_size(ctx->st), "the stack should be empty");
	destroy_test_context(ctx);
}

/* ------------------------------------------------------------------ */
/* Test 34: The request target the client sends                       */
/* ------------------------------------------------------------------ */

/* The request line for "http://127.0.0.1:<port>" with `rest` after it, for the caller to free.
 * The system takes the connection and the request; nobody answers, so the client times out. */
static char* request_line(const char* rest) {
	struct sockaddr_in addr = {0};
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	socklen_t addr_len = sizeof(addr);
	const int listener = socket(AF_INET, SOCK_STREAM, 0);
	if (listener < 0 || bind(listener, (struct sockaddr*)&addr, sizeof(addr)) != 0 || listen(listener, 1) != 0 ||
			getsockname(listener, (struct sockaddr*)&addr, &addr_len) != 0) {
		return strdup("could not listen");
	}
	qd_context* ctx = create_test_context();
	char url[128];
	snprintf(url, sizeof(url), "http://127.0.0.1:%d%s", ntohs(addr.sin_port), rest);
	qd_push_s(ctx, url);
	usr_http_new(ctx);
	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	void* req = elem.value.p;
	qd_stack_push_ptr(ctx->st, req);
	qd_push_i(ctx, 200);
	usr_http_timeout(ctx);
	qd_stack_push_ptr(ctx->st, req);
	usr_http_send(ctx);
	qd_stack_pop(ctx->st, &elem);
	const int64_t code = elem.value.i;
	qd_stack_push_ptr(ctx->st, req);
	usr_http_free_request(ctx);
	destroy_test_context(ctx);

	char* line = calloc(1, 1024);
	if (code == HTTP_ERR_TIMEOUT) {
		const int fd = accept(listener, NULL, NULL);
		if (read(fd, line, 1023) > 0) {
			line[strcspn(line, "\r")] = '\0';
		}
		close(fd);
	} else {
		snprintf(line, 1024, "error %d", (int)code);
	}
	close(listener);
	return line;
}

#define EXPECT_REQUEST_LINE(expected, rest)                                                                            \
	do {                                                                                                               \
		char* got = request_line(rest);                                                                                \
		ASSERT_STR_EQ(expected, got, "the request line for \"" rest "\"");                                             \
		free(got);                                                                                                     \
	} while (0)

TEST(HttpFragmentTest) {
	EXPECT_REQUEST_LINE("GET /page HTTP/1.1", "/page#top");
	EXPECT_REQUEST_LINE("GET / HTTP/1.1", "#top");
	EXPECT_REQUEST_LINE("GET /?q=1 HTTP/1.1", "?q=1#a?b/c#d");
	EXPECT_REQUEST_LINE("GET /a?q=1 HTTP/1.1", "/a?q=1#");
	EXPECT_REQUEST_LINE("GET /page HTTP/1.1", "/page");
}

int main(void) {
	return UC_PrintResults();
}
