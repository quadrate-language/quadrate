/**
 * @file test_thread.c
 * @brief Unit tests for the qdthread threading primitives library
 */

#include <quadrate/rt/context.h>
#include <quadrate/rt/qd_struct.h>
#include <quadrate/rt/runtime.h>
#include <quadrate/rt/stack.h>
#include <quadrate/rt/threads.h>
#include <quadrate/thread/thread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unit-check/uc.h>

static qd_context* create_test_context(void) {
	return qd_create_context(256);
}

static void destroy_test_context(qd_context* ctx) {
	qd_free_context(ctx);
}

static int64_t pop_int(qd_context* ctx) {
	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	return elem.value.i;
}

static void* pop_ptr(qd_context* ctx) {
	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	return elem.value.p;
}

// ============================================================================
// Mutex tests
// ============================================================================

TEST(MutexCreateAndFreeTest) {
	qd_context* ctx = create_test_context();

	// Create mutex: ( -- mutex:ptr result:i )
	usr_thread_raw_mutex_new(ctx);

	qd_stack_element_t result;
	qd_stack_pop(ctx->st, &result);
	ASSERT_EQ(QD_STACK_TYPE_INT, result.type, "mutex new result should be int");
	ASSERT_EQ(THREAD_OK, (int)result.value.i, "mutex new should succeed");

	qd_stack_element_t mutex_elem;
	qd_stack_pop(ctx->st, &mutex_elem);
	ASSERT_EQ(QD_STACK_TYPE_PTR, mutex_elem.type, "mutex should be a pointer");
	ASSERT_TRUE(mutex_elem.value.p != NULL, "mutex pointer should not be null");

	// Free the mutex: (mutex:ptr -- )
	qd_push_p(ctx, mutex_elem.value.p);
	usr_thread_raw_mutex_free(ctx);

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st), "stack should be empty after mutex free");

	destroy_test_context(ctx);
}

TEST(MutexLockUnlockTest) {
	qd_context* ctx = create_test_context();

	// Create mutex
	usr_thread_raw_mutex_new(ctx);
	qd_stack_element_t result;
	qd_stack_pop(ctx->st, &result);
	ASSERT_EQ(THREAD_OK, (int)result.value.i, "mutex new should succeed");

	qd_stack_element_t mutex_elem;
	qd_stack_pop(ctx->st, &mutex_elem);
	void* mutex_ptr = mutex_elem.value.p;

	// Lock: (mutex:ptr -- result:i)
	qd_push_p(ctx, mutex_ptr);
	int ret = usr_thread_raw_mutex_lock(ctx);
	ASSERT_EQ(0, ret, "mutex lock should return 0");

	qd_stack_pop(ctx->st, &result);
	ASSERT_EQ(THREAD_OK, (int)result.value.i, "mutex lock should push THREAD_OK");

	// Unlock: (mutex:ptr -- result:i)
	qd_push_p(ctx, mutex_ptr);
	ret = usr_thread_raw_mutex_unlock(ctx);
	ASSERT_EQ(0, ret, "mutex unlock should return 0");

	qd_stack_pop(ctx->st, &result);
	ASSERT_EQ(THREAD_OK, (int)result.value.i, "mutex unlock should push THREAD_OK");

	// Free
	qd_push_p(ctx, mutex_ptr);
	usr_thread_raw_mutex_free(ctx);

	destroy_test_context(ctx);
}

TEST(MutexTryLockTest) {
	qd_context* ctx = create_test_context();

	// Create mutex
	usr_thread_raw_mutex_new(ctx);
	qd_stack_element_t result;
	qd_stack_pop(ctx->st, &result);
	qd_stack_element_t mutex_elem;
	qd_stack_pop(ctx->st, &mutex_elem);
	void* mutex_ptr = mutex_elem.value.p;

	// try_lock on unlocked mutex should succeed
	qd_push_p(ctx, mutex_ptr);
	usr_thread_raw_mutex_try_lock(ctx);

	qd_stack_element_t success;
	qd_stack_pop(ctx->st, &success);
	ASSERT_EQ(QD_STACK_TYPE_INT, success.type, "try_lock result should be int");
	ASSERT_EQ(1, (int)success.value.i, "try_lock on unlocked mutex should return 1");

	// try_lock again on already-locked mutex should fail
	qd_push_p(ctx, mutex_ptr);
	usr_thread_raw_mutex_try_lock(ctx);

	qd_stack_pop(ctx->st, &success);
	ASSERT_EQ(0, (int)success.value.i, "try_lock on locked mutex should return 0");

	// Unlock and free
	qd_push_p(ctx, mutex_ptr);
	usr_thread_raw_mutex_unlock(ctx);
	qd_stack_pop(ctx->st, &result); // discard THREAD_OK

	qd_push_p(ctx, mutex_ptr);
	usr_thread_raw_mutex_free(ctx);

	destroy_test_context(ctx);
}

TEST(MutexDoubleLockUnlockCycleTest) {
	qd_context* ctx = create_test_context();

	// Create mutex
	usr_thread_raw_mutex_new(ctx);
	qd_stack_element_t result;
	qd_stack_pop(ctx->st, &result);
	qd_stack_element_t mutex_elem;
	qd_stack_pop(ctx->st, &mutex_elem);
	void* mutex_ptr = mutex_elem.value.p;

	// Lock/unlock cycle twice
	for (int i = 0; i < 2; i++) {
		qd_push_p(ctx, mutex_ptr);
		usr_thread_raw_mutex_lock(ctx);
		qd_stack_pop(ctx->st, &result);
		ASSERT_EQ(THREAD_OK, (int)result.value.i, "lock should succeed in cycle");

		qd_push_p(ctx, mutex_ptr);
		usr_thread_raw_mutex_unlock(ctx);
		qd_stack_pop(ctx->st, &result);
		ASSERT_EQ(THREAD_OK, (int)result.value.i, "unlock should succeed in cycle");
	}

	// Free
	qd_push_p(ctx, mutex_ptr);
	usr_thread_raw_mutex_free(ctx);

	destroy_test_context(ctx);
}

// ============================================================================
// Channel tests (buffered to avoid blocking)
// ============================================================================

TEST(ChannelBufferedCreateAndFreeTest) {
	qd_context* ctx = create_test_context();

	// Create buffered channel: (capacity:i64 -- ch:ptr result:i)
	qd_push_i(ctx, 4);
	usr_thread_raw_chan_buffered(ctx);

	qd_stack_element_t result;
	qd_stack_pop(ctx->st, &result);
	ASSERT_EQ(QD_STACK_TYPE_INT, result.type, "chan_buffered result should be int");
	ASSERT_EQ(THREAD_OK, (int)result.value.i, "chan_buffered should succeed");

	qd_stack_element_t ch_elem;
	qd_stack_pop(ctx->st, &ch_elem);
	ASSERT_EQ(QD_STACK_TYPE_PTR, ch_elem.type, "channel should be a pointer");
	ASSERT_TRUE(ch_elem.value.p != NULL, "channel pointer should not be null");

	// Free: (ch:ptr -- )
	qd_push_p(ctx, ch_elem.value.p);
	usr_thread_raw_chan_free(ctx);

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st), "stack should be empty after chan free");

	destroy_test_context(ctx);
}

TEST(ChannelBufferedSendRecvTest) {
	qd_context* ctx = create_test_context();

	// Create buffered channel with capacity 4
	qd_push_i(ctx, 4);
	usr_thread_raw_chan_buffered(ctx);

	qd_stack_element_t result;
	qd_stack_pop(ctx->st, &result);
	ASSERT_EQ(THREAD_OK, (int)result.value.i, "chan_buffered should succeed");

	qd_stack_element_t ch_elem;
	qd_stack_pop(ctx->st, &ch_elem);
	void* ch_ptr = ch_elem.value.p;

	// Send a value: (val ch:ptr -- result:i)
	qd_push_i(ctx, 42);
	qd_push_p(ctx, ch_ptr);
	int ret = usr_thread_raw_chan_send(ctx);
	ASSERT_EQ(0, ret, "chan_send should return 0");

	qd_stack_pop(ctx->st, &result);
	ASSERT_EQ(THREAD_OK, (int)result.value.i, "chan_send should push THREAD_OK");

	// Check length: (ch:ptr -- len:i64)
	qd_push_p(ctx, ch_ptr);
	usr_thread_raw_chan_len(ctx);

	qd_stack_element_t len;
	qd_stack_pop(ctx->st, &len);
	ASSERT_EQ(1, (int)len.value.i, "channel should have 1 element after send");

	// Receive: (ch:ptr -- val result:i)
	qd_push_p(ctx, ch_ptr);
	ret = usr_thread_raw_chan_recv(ctx);
	ASSERT_EQ(0, ret, "chan_recv should return 0");

	qd_stack_pop(ctx->st, &result);
	ASSERT_EQ(THREAD_OK, (int)result.value.i, "chan_recv should push THREAD_OK");

	qd_stack_element_t val;
	qd_stack_pop(ctx->st, &val);
	ASSERT_EQ(QD_STACK_TYPE_INT, val.type, "received value should be int");
	ASSERT_EQ(42, (int)val.value.i, "received value should be 42");

	// Free channel
	qd_push_p(ctx, ch_ptr);
	usr_thread_raw_chan_free(ctx);

	destroy_test_context(ctx);
}

TEST(ChannelTrySendTryRecvTest) {
	qd_context* ctx = create_test_context();

	// Create buffered channel with capacity 2
	qd_push_i(ctx, 2);
	usr_thread_raw_chan_buffered(ctx);

	qd_stack_element_t result;
	qd_stack_pop(ctx->st, &result);
	qd_stack_element_t ch_elem;
	qd_stack_pop(ctx->st, &ch_elem);
	void* ch_ptr = ch_elem.value.p;

	// try_send two values (fills buffer)
	qd_push_i(ctx, 10);
	qd_push_p(ctx, ch_ptr);
	usr_thread_raw_chan_try_send(ctx);
	qd_stack_element_t success;
	qd_stack_pop(ctx->st, &success);
	ASSERT_EQ(1, (int)success.value.i, "first try_send should succeed");

	qd_push_i(ctx, 20);
	qd_push_p(ctx, ch_ptr);
	usr_thread_raw_chan_try_send(ctx);
	qd_stack_pop(ctx->st, &success);
	ASSERT_EQ(1, (int)success.value.i, "second try_send should succeed");

	// try_send when full should fail
	qd_push_i(ctx, 30);
	qd_push_p(ctx, ch_ptr);
	usr_thread_raw_chan_try_send(ctx);
	qd_stack_pop(ctx->st, &success);
	ASSERT_EQ(0, (int)success.value.i, "try_send on full channel should return 0");

	// try_recv first value
	qd_push_p(ctx, ch_ptr);
	usr_thread_raw_chan_try_recv(ctx);
	qd_stack_pop(ctx->st, &success);
	ASSERT_EQ(1, (int)success.value.i, "first try_recv should succeed");
	qd_stack_element_t val;
	qd_stack_pop(ctx->st, &val);
	ASSERT_EQ(10, (int)val.value.i, "first recv value should be 10");

	// try_recv second value
	qd_push_p(ctx, ch_ptr);
	usr_thread_raw_chan_try_recv(ctx);
	qd_stack_pop(ctx->st, &success);
	ASSERT_EQ(1, (int)success.value.i, "second try_recv should succeed");
	qd_stack_pop(ctx->st, &val);
	ASSERT_EQ(20, (int)val.value.i, "second recv value should be 20");

	// try_recv on empty channel should fail
	qd_push_p(ctx, ch_ptr);
	usr_thread_raw_chan_try_recv(ctx);
	qd_stack_pop(ctx->st, &success);
	ASSERT_EQ(0, (int)success.value.i, "try_recv on empty channel should return 0");
	qd_stack_pop(ctx->st, &val); // dummy value

	// Free
	qd_push_p(ctx, ch_ptr);
	usr_thread_raw_chan_free(ctx);

	destroy_test_context(ctx);
}

TEST(ChannelCloseTest) {
	qd_context* ctx = create_test_context();

	// Create buffered channel
	qd_push_i(ctx, 4);
	usr_thread_raw_chan_buffered(ctx);

	qd_stack_element_t result;
	qd_stack_pop(ctx->st, &result);
	qd_stack_element_t ch_elem;
	qd_stack_pop(ctx->st, &ch_elem);
	void* ch_ptr = ch_elem.value.p;

	// Channel should not be closed initially
	qd_push_p(ctx, ch_ptr);
	usr_thread_raw_chan_is_closed(ctx);
	qd_stack_element_t closed;
	qd_stack_pop(ctx->st, &closed);
	ASSERT_EQ(0, (int)closed.value.i, "channel should not be closed initially");

	// Close channel
	qd_push_p(ctx, ch_ptr);
	usr_thread_raw_chan_close(ctx);

	// Channel should be closed now
	qd_push_p(ctx, ch_ptr);
	usr_thread_raw_chan_is_closed(ctx);
	qd_stack_pop(ctx->st, &closed);
	ASSERT_EQ(1, (int)closed.value.i, "channel should be closed after close");

	// Send on closed channel should fail
	qd_push_i(ctx, 99);
	qd_push_p(ctx, ch_ptr);
	int ret = usr_thread_raw_chan_send(ctx);
	ASSERT_EQ(THREAD_ERR_CLOSED, ret, "send on closed channel should return error");
	// The generated code reads the failure from error_code and drops the status pushed
	// for it; without either, the failure read as success or cost the caller a value
	ASSERT_EQ(THREAD_ERR_CLOSED, (int)ctx->error_code, "send on closed channel should set error_code");
	ASSERT_EQ(1, (int)qd_stack_size(ctx->st), "send on closed channel should push exactly its status");
	qd_stack_element_t status;
	qd_stack_pop(ctx->st, &status);
	ASSERT_EQ(THREAD_ERR_CLOSED, (int)status.value.i, "the pushed status should be the error code");

	// Clear error state
	qd_clear_error(ctx);

	// Free
	qd_push_p(ctx, ch_ptr);
	usr_thread_raw_chan_free(ctx);

	destroy_test_context(ctx);
}

TEST(ChannelCapacityAndLenTest) {
	qd_context* ctx = create_test_context();

	// Create buffered channel with capacity 8
	qd_push_i(ctx, 8);
	usr_thread_raw_chan_buffered(ctx);

	qd_stack_element_t result;
	qd_stack_pop(ctx->st, &result);
	qd_stack_element_t ch_elem;
	qd_stack_pop(ctx->st, &ch_elem);
	void* ch_ptr = ch_elem.value.p;

	// Check capacity
	qd_push_p(ctx, ch_ptr);
	usr_thread_raw_chan_cap(ctx);
	qd_stack_element_t cap;
	qd_stack_pop(ctx->st, &cap);
	ASSERT_EQ(8, (int)cap.value.i, "channel capacity should be 8");

	// Check initial length
	qd_push_p(ctx, ch_ptr);
	usr_thread_raw_chan_len(ctx);
	qd_stack_element_t len;
	qd_stack_pop(ctx->st, &len);
	ASSERT_EQ(0, (int)len.value.i, "channel should be empty initially");

	// Send 3 items
	for (int i = 0; i < 3; i++) {
		qd_push_i(ctx, i);
		qd_push_p(ctx, ch_ptr);
		usr_thread_raw_chan_send(ctx);
		qd_stack_pop(ctx->st, &result); // discard THREAD_OK
	}

	// Check length is 3
	qd_push_p(ctx, ch_ptr);
	usr_thread_raw_chan_len(ctx);
	qd_stack_pop(ctx->st, &len);
	ASSERT_EQ(3, (int)len.value.i, "channel should have 3 elements");

	// Free (remaining elements are cleaned up)
	qd_push_p(ctx, ch_ptr);
	usr_thread_raw_chan_free(ctx);

	destroy_test_context(ctx);
}

TEST(ChannelUnbufferedCreateTest) {
	qd_context* ctx = create_test_context();

	// Create unbuffered channel: ( -- ch:ptr result:i)
	usr_thread_raw_chan_new(ctx);

	qd_stack_element_t result;
	qd_stack_pop(ctx->st, &result);
	ASSERT_EQ(THREAD_OK, (int)result.value.i, "chan_new should succeed");

	qd_stack_element_t ch_elem;
	qd_stack_pop(ctx->st, &ch_elem);
	ASSERT_EQ(QD_STACK_TYPE_PTR, ch_elem.type, "channel should be a pointer");
	ASSERT_TRUE(ch_elem.value.p != NULL, "channel pointer should not be null");

	// Check capacity is 0 (unbuffered)
	qd_push_p(ctx, ch_elem.value.p);
	usr_thread_raw_chan_cap(ctx);
	qd_stack_element_t cap;
	qd_stack_pop(ctx->st, &cap);
	ASSERT_EQ(0, (int)cap.value.i, "unbuffered channel capacity should be 0");

	// Free
	qd_push_p(ctx, ch_elem.value.p);
	usr_thread_raw_chan_free(ctx);

	destroy_test_context(ctx);
}

static void* new_unbuffered_channel(qd_context* ctx) {
	usr_thread_raw_chan_new(ctx);
	qd_stack_element_t result, ch_elem;
	qd_stack_pop(ctx->st, &result);
	qd_stack_pop(ctx->st, &ch_elem);
	return ch_elem.value.p;
}

static void sleep_ms(long ms) {
	struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
	thrd_sleep(&ts, NULL);
}

static double now_ms(void) {
	struct timespec ts;
	timespec_get(&ts, TIME_UTC);
	return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

typedef struct {
	void* ch;
	long delay_ms;
	int ret;
	int64_t value;
} channel_peer;

// Receives one value on its own context, after a delay
static int delayed_receiver(void* arg) {
	channel_peer* peer = arg;
	qd_context* ctx = create_test_context();
	sleep_ms(peer->delay_ms);
	qd_push_p(ctx, peer->ch);
	peer->ret = usr_thread_raw_chan_recv(ctx);
	qd_stack_element_t result, val;
	qd_stack_pop(ctx->st, &result);
	qd_stack_pop(ctx->st, &val);
	peer->value = val.value.i;
	destroy_test_context(ctx);
	return 0;
}

static int delayed_closer(void* arg) {
	channel_peer* peer = arg;
	qd_context* ctx = create_test_context();
	sleep_ms(peer->delay_ms);
	qd_push_p(ctx, peer->ch);
	usr_thread_raw_chan_close(ctx);
	destroy_test_context(ctx);
	return 0;
}

TEST(ChannelUnbufferedSendWaitsForReceiverTest) {
	qd_context* ctx = create_test_context();
	void* ch = new_unbuffered_channel(ctx);

	channel_peer peer = {ch, 100, -1, 0};
	thrd_t receiver;
	thrd_create(&receiver, delayed_receiver, &peer);

	// The send used to return at once, leaving the value in a one-slot buffer
	const double start = now_ms();
	qd_push_i(ctx, 42);
	qd_push_p(ctx, ch);
	int ret = usr_thread_raw_chan_send(ctx);
	const double waited = now_ms() - start;
	thrd_join(receiver, NULL);

	ASSERT_EQ(0, ret, "unbuffered send should succeed");
	qd_stack_element_t result;
	qd_stack_pop(ctx->st, &result);
	ASSERT_EQ(THREAD_OK, (int)result.value.i, "unbuffered send should push THREAD_OK");
	ASSERT_TRUE(waited >= 90.0, "unbuffered send should wait for the receiver");
	ASSERT_EQ(42, (int)peer.value, "receiver should get the sent value");

	qd_push_p(ctx, ch);
	usr_thread_raw_chan_free(ctx);
	destroy_test_context(ctx);
}

TEST(ChannelUnbufferedTrySendNeedsReceiverTest) {
	qd_context* ctx = create_test_context();
	void* ch = new_unbuffered_channel(ctx);

	qd_stack_element_t success;
	qd_push_i(ctx, 7);
	qd_push_p(ctx, ch);
	usr_thread_raw_chan_try_send(ctx);
	qd_stack_pop(ctx->st, &success);
	ASSERT_EQ(0, (int)success.value.i, "try_send with no receiver waiting should fail");

	channel_peer peer = {ch, 0, -1, 0};
	thrd_t receiver;
	thrd_create(&receiver, delayed_receiver, &peer);

	// Retry until the receiver is waiting
	int sent = 0;
	for (int i = 0; i < 2000 && !sent; i++) {
		qd_push_i(ctx, 7);
		qd_push_p(ctx, ch);
		usr_thread_raw_chan_try_send(ctx);
		qd_stack_pop(ctx->st, &success);
		sent = (int)success.value.i;
		if (!sent) {
			sleep_ms(1);
		}
	}
	thrd_join(receiver, NULL);

	ASSERT_EQ(1, sent, "try_send should succeed once a receiver is waiting");
	ASSERT_EQ(7, (int)peer.value, "receiver should get the try_sent value");

	qd_push_p(ctx, ch);
	usr_thread_raw_chan_free(ctx);
	destroy_test_context(ctx);
}

TEST(ChannelUnbufferedSendFailsOnCloseTest) {
	qd_context* ctx = create_test_context();
	void* ch = new_unbuffered_channel(ctx);

	channel_peer peer = {ch, 50, -1, 0};
	thrd_t closer;
	thrd_create(&closer, delayed_closer, &peer);

	qd_push_i(ctx, 42);
	qd_push_p(ctx, ch);
	int ret = usr_thread_raw_chan_send(ctx);
	thrd_join(closer, NULL);
	ASSERT_EQ(THREAD_ERR_CLOSED, ret, "send should fail when closed before the value is received");
	ASSERT_EQ(THREAD_ERR_CLOSED, (int)ctx->error_code, "the failed send should set error_code");
	ASSERT_EQ(1, (int)qd_stack_size(ctx->st), "the failed send should push exactly its status");
	qd_stack_element_t status;
	qd_stack_pop(ctx->st, &status);
	qd_clear_error(ctx);

	// A send that failed must not have delivered
	qd_push_p(ctx, ch);
	usr_thread_raw_chan_try_recv(ctx);
	qd_stack_element_t success, val;
	qd_stack_pop(ctx->st, &success);
	qd_stack_pop(ctx->st, &val);
	ASSERT_EQ(0, (int)success.value.i, "the failed send's value should not be receivable");

	qd_push_p(ctx, ch);
	usr_thread_raw_chan_free(ctx);
	destroy_test_context(ctx);
}

// ============================================================================
// WaitGroup tests
// ============================================================================

TEST(WaitGroupCreateAndFreeTest) {
	qd_context* ctx = create_test_context();

	// Create waitgroup: ( -- wg:ptr result:i)
	usr_thread_raw_wg_new(ctx);

	qd_stack_element_t result;
	qd_stack_pop(ctx->st, &result);
	ASSERT_EQ(THREAD_OK, (int)result.value.i, "wg_new should succeed");

	qd_stack_element_t wg_elem;
	qd_stack_pop(ctx->st, &wg_elem);
	ASSERT_EQ(QD_STACK_TYPE_PTR, wg_elem.type, "waitgroup should be a pointer");
	ASSERT_TRUE(wg_elem.value.p != NULL, "waitgroup pointer should not be null");

	// Free
	qd_push_p(ctx, wg_elem.value.p);
	usr_thread_raw_wg_free(ctx);

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st), "stack should be empty after wg free");

	destroy_test_context(ctx);
}

TEST(WaitGroupAddDoneWaitTest) {
	qd_context* ctx = create_test_context();

	// Create waitgroup
	usr_thread_raw_wg_new(ctx);
	qd_stack_element_t result;
	qd_stack_pop(ctx->st, &result);
	qd_stack_element_t wg_elem;
	qd_stack_pop(ctx->st, &wg_elem);
	void* wg_ptr = wg_elem.value.p;

	// Add 1: (n:i64 wg:ptr -- )
	qd_push_i(ctx, 1);
	qd_push_p(ctx, wg_ptr);
	usr_thread_raw_wg_add(ctx);

	// Done: (wg:ptr -- )
	qd_push_p(ctx, wg_ptr);
	usr_thread_raw_wg_done(ctx);

	// Wait should return immediately since count == 0: (wg:ptr -- result:i)
	qd_push_p(ctx, wg_ptr);
	int ret = usr_thread_raw_wg_wait(ctx);
	ASSERT_EQ(0, ret, "wg_wait should return 0 when count is 0");

	qd_stack_pop(ctx->st, &result);
	ASSERT_EQ(THREAD_OK, (int)result.value.i, "wg_wait should push THREAD_OK");

	// Free
	qd_push_p(ctx, wg_ptr);
	usr_thread_raw_wg_free(ctx);

	destroy_test_context(ctx);
}

typedef struct {
	void* wg;
	long delay_ms;
} waitgroup_peer;

static int delayed_done(void* arg) {
	waitgroup_peer* peer = arg;
	qd_context* ctx = create_test_context();
	sleep_ms(peer->delay_ms);
	qd_push_p(ctx, peer->wg);
	usr_thread_raw_wg_done(ctx);
	destroy_test_context(ctx);
	return 0;
}

TEST(WaitGroupWaitBlocksUntilDone) {
	qd_context* ctx = create_test_context();
	usr_thread_raw_wg_new(ctx);
	pop_int(ctx); // discard THREAD_OK
	void* wg = pop_ptr(ctx);

	qd_push_i(ctx, 1);
	qd_push_p(ctx, wg);
	usr_thread_raw_wg_add(ctx);

	const double start = now_ms();
	waitgroup_peer peer = {wg, 50};
	thrd_t worker;
	ASSERT_EQ(thrd_success, thrd_create(&worker, delayed_done, &peer), "worker should start");

	qd_push_p(ctx, wg);
	usr_thread_raw_wg_wait(ctx);
	const double waited = now_ms() - start;
	thrd_join(worker, NULL);

	ASSERT_EQ(THREAD_OK, (int)pop_int(ctx), "wg_wait should push THREAD_OK");
	ASSERT_TRUE(waited >= 40.0, "wg_wait should block until done is called");

	qd_push_p(ctx, wg);
	usr_thread_raw_wg_free(ctx);
	destroy_test_context(ctx);
}

static int delayed_negative_add(void* arg) {
	waitgroup_peer* peer = arg;
	qd_context* ctx = create_test_context();
	sleep_ms(peer->delay_ms);
	qd_push_i(ctx, -2);
	qd_push_p(ctx, peer->wg);
	usr_thread_raw_wg_add(ctx);
	destroy_test_context(ctx);
	return 0;
}

// Hangs until the test times out if the add does not wake the waiter
TEST(WaitGroupNegativeAddWakesWaiter) {
	qd_context* ctx = create_test_context();
	usr_thread_raw_wg_new(ctx);
	pop_int(ctx); // discard THREAD_OK
	void* wg = pop_ptr(ctx);

	qd_push_i(ctx, 2);
	qd_push_p(ctx, wg);
	usr_thread_raw_wg_add(ctx);

	waitgroup_peer peer = {wg, 50};
	thrd_t worker;
	ASSERT_EQ(thrd_success, thrd_create(&worker, delayed_negative_add, &peer), "worker should start");

	qd_push_p(ctx, wg);
	usr_thread_raw_wg_wait(ctx);
	thrd_join(worker, NULL);
	ASSERT_EQ(THREAD_OK, (int)pop_int(ctx), "wg_wait should push THREAD_OK");

	qd_push_p(ctx, wg);
	usr_thread_raw_wg_free(ctx);
	destroy_test_context(ctx);
}

// ============================================================================
// Once tests
// ============================================================================

static int once_test_counter = 0;

static int once_increment_func(qd_context* ctx) {
	(void)ctx;
	once_test_counter++;
	return 0;
}

TEST(OnceCreateAndFreeTest) {
	qd_context* ctx = create_test_context();

	// Create once: ( -- once:ptr result:i)
	usr_thread_raw_once_new(ctx);

	qd_stack_element_t result;
	qd_stack_pop(ctx->st, &result);
	ASSERT_EQ(THREAD_OK, (int)result.value.i, "once_new should succeed");

	qd_stack_element_t once_elem;
	qd_stack_pop(ctx->st, &once_elem);
	ASSERT_EQ(QD_STACK_TYPE_PTR, once_elem.type, "once should be a pointer");

	// Check done status (should be false initially)
	qd_push_p(ctx, once_elem.value.p);
	usr_thread_raw_once_done(ctx);
	qd_stack_element_t done;
	qd_stack_pop(ctx->st, &done);
	ASSERT_EQ(0, (int)done.value.i, "once should not be done initially");

	// Free
	qd_push_p(ctx, once_elem.value.p);
	usr_thread_raw_once_free(ctx);

	destroy_test_context(ctx);
}

TEST(OnceDoRunsOnceTest) {
	qd_context* ctx = create_test_context();
	once_test_counter = 0;

	// Create once
	usr_thread_raw_once_new(ctx);
	qd_stack_element_t result;
	qd_stack_pop(ctx->st, &result);
	qd_stack_element_t once_elem;
	qd_stack_pop(ctx->st, &once_elem);
	void* once_ptr = once_elem.value.p;

	// A function value: the function with no environment
	void* raw_fn;
	int (*func)(qd_context*) = once_increment_func;
	memcpy(&raw_fn, &func, sizeof(raw_fn));
	void* func_value = qd_closure_new(raw_fn, NULL, 0);

	// Call once_do three times - function should only execute once. Each call takes the
	// reference it is handed.
	for (int i = 0; i < 3; i++) {
		qd_struct_retain(func_value);
		qd_push_struct(ctx, func_value);
		qd_push_p(ctx, once_ptr);
		usr_thread_raw_once_do(ctx);
	}

	ASSERT_EQ(1, once_test_counter, "once_do should have run the function exactly once");
	qd_struct_release(func_value);

	// Check done status
	qd_push_p(ctx, once_ptr);
	usr_thread_raw_once_done(ctx);
	qd_stack_element_t done;
	qd_stack_pop(ctx->st, &done);
	ASSERT_EQ(1, (int)done.value.i, "once should be done after do");

	// Free
	qd_push_p(ctx, once_ptr);
	usr_thread_raw_once_free(ctx);

	destroy_test_context(ctx);
}

static void* function_value(int (*func)(qd_context*)) {
	void* raw_fn;
	memcpy(&raw_fn, &func, sizeof(raw_fn));
	return qd_closure_new(raw_fn, NULL, 0);
}

static atomic_int spawned_ran;

static int spawned_func(qd_context* ctx) {
	(void)ctx;
	atomic_store(&spawned_ran, 1);
	return 0;
}

TEST(SpawnReleasesTheFunctionWhenItCannotRun) {
	qd_context* ctx = create_test_context();
	atomic_store(&spawned_ran, 0);
	void* func = function_value(spawned_func);
	qd_struct_retain(func); // one for spawn, one to look at the count with afterwards
	qd_push_struct(ctx, func);

	// The thread's stack takes its capacity from this one: more than can be allocated, so the
	// thread starts but gets no context
	size_t capacity = ctx->st->capacity;
	ctx->st->capacity = (size_t)1 << 56;
	usr_thread_raw_spawn(ctx);
	ctx->st->capacity = capacity;

	ASSERT_EQ(THREAD_OK, (int)pop_int(ctx), "spawn should start the thread");
	usr_thread_raw_join(ctx);
	ASSERT_EQ(THREAD_OK, (int)pop_int(ctx), "join should succeed");
	ASSERT_EQ(0, atomic_load(&spawned_ran), "the function should not have run");
	ASSERT_EQ(1, (int)atomic_load(&qd_struct_get_header(func)->refcount),
			"the reference spawn was handed should have been released");

	qd_struct_release(func);
	destroy_test_context(ctx);
}

static void* new_once(qd_context* ctx) {
	usr_thread_raw_once_new(ctx);
	pop_int(ctx); // discard THREAD_OK
	return pop_ptr(ctx);
}

static int once_is_done(qd_context* ctx, void* once) {
	qd_push_p(ctx, once);
	usr_thread_raw_once_done(ctx);
	return (int)pop_int(ctx);
}

// Takes the reference to the function value
static void once_do(qd_context* ctx, int (*func)(qd_context*), void* once) {
	qd_push_struct(ctx, function_value(func));
	qd_push_p(ctx, once);
	usr_thread_raw_once_do(ctx);
}

static atomic_int slow_init_started;
static atomic_int slow_init_finished;

static int slow_init(qd_context* ctx) {
	(void)ctx;
	atomic_store(&slow_init_started, 1);
	sleep_ms(100);
	atomic_store(&slow_init_finished, 1);
	return 0;
}

static int once_runner(void* once) {
	qd_context* ctx = create_test_context();
	once_do(ctx, slow_init, once);
	destroy_test_context(ctx);
	return 0;
}

TEST(OnceOtherCallersWaitForTheFunction) {
	qd_context* ctx = create_test_context();
	void* once = new_once(ctx);
	atomic_store(&slow_init_started, 0);
	atomic_store(&slow_init_finished, 0);

	thrd_t runner;
	ASSERT_EQ(thrd_success, thrd_create(&runner, once_runner, once), "runner should start");
	while (!atomic_load(&slow_init_started)) {
		sleep_ms(1);
	}
	ASSERT_EQ(0, once_is_done(ctx, once), "once should not be done while the function runs");

	once_do(ctx, slow_init, once);
	ASSERT_EQ(1, atomic_load(&slow_init_finished), "do should return only once the function has finished");
	ASSERT_EQ(1, once_is_done(ctx, once), "once should be done after the function has finished");
	thrd_join(runner, NULL);

	qd_push_p(ctx, once);
	usr_thread_raw_once_free(ctx);
	destroy_test_context(ctx);
}

static void* reentrant_once;

static int reentrant_init(qd_context* ctx) {
	once_test_counter++;
	once_do(ctx, reentrant_init, reentrant_once);
	return 0;
}

TEST(OnceReentrantCallDoesNotDeadlock) {
	qd_context* ctx = create_test_context();
	reentrant_once = new_once(ctx);
	once_test_counter = 0;

	once_do(ctx, reentrant_init, reentrant_once);
	ASSERT_EQ(1, once_test_counter, "a call from inside the function should do nothing");
	ASSERT_EQ(1, once_is_done(ctx, reentrant_once), "once should be done");

	qd_push_p(ctx, reentrant_once);
	usr_thread_raw_once_free(ctx);
	destroy_test_context(ctx);
}

// ============================================================================
// RwLock tests
// ============================================================================

TEST(RwLockCreateAndFreeTest) {
	qd_context* ctx = create_test_context();

	// Create rwlock: ( -- rwlock:ptr result:i)
	usr_thread_raw_rwlock_new(ctx);

	qd_stack_element_t result;
	qd_stack_pop(ctx->st, &result);
	ASSERT_EQ(THREAD_OK, (int)result.value.i, "rwlock_new should succeed");

	qd_stack_element_t rw_elem;
	qd_stack_pop(ctx->st, &rw_elem);
	ASSERT_EQ(QD_STACK_TYPE_PTR, rw_elem.type, "rwlock should be a pointer");
	ASSERT_TRUE(rw_elem.value.p != NULL, "rwlock pointer should not be null");

	// Free
	qd_push_p(ctx, rw_elem.value.p);
	usr_thread_raw_rwlock_free(ctx);

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st), "stack should be empty after rwlock free");

	destroy_test_context(ctx);
}

TEST(RwLockReadLockUnlockTest) {
	qd_context* ctx = create_test_context();

	// Create rwlock
	usr_thread_raw_rwlock_new(ctx);
	qd_stack_element_t result;
	qd_stack_pop(ctx->st, &result);
	qd_stack_element_t rw_elem;
	qd_stack_pop(ctx->st, &rw_elem);
	void* rw_ptr = rw_elem.value.p;

	// Read lock: (rwlock:ptr -- result:i)
	qd_push_p(ctx, rw_ptr);
	int ret = usr_thread_raw_rwlock_read_lock(ctx);
	ASSERT_EQ(0, ret, "read_lock should return 0");
	qd_stack_pop(ctx->st, &result);
	ASSERT_EQ(THREAD_OK, (int)result.value.i, "read_lock should push THREAD_OK");

	// Read unlock: (rwlock:ptr -- result:i)
	qd_push_p(ctx, rw_ptr);
	ret = usr_thread_raw_rwlock_read_unlock(ctx);
	ASSERT_EQ(0, ret, "read_unlock should return 0");
	qd_stack_pop(ctx->st, &result);
	ASSERT_EQ(THREAD_OK, (int)result.value.i, "read_unlock should push THREAD_OK");

	// Free
	qd_push_p(ctx, rw_ptr);
	usr_thread_raw_rwlock_free(ctx);

	destroy_test_context(ctx);
}

TEST(RwLockWriteLockUnlockTest) {
	qd_context* ctx = create_test_context();

	// Create rwlock
	usr_thread_raw_rwlock_new(ctx);
	qd_stack_element_t result;
	qd_stack_pop(ctx->st, &result);
	qd_stack_element_t rw_elem;
	qd_stack_pop(ctx->st, &rw_elem);
	void* rw_ptr = rw_elem.value.p;

	// Write lock: (rwlock:ptr -- result:i)
	qd_push_p(ctx, rw_ptr);
	int ret = usr_thread_raw_rwlock_write_lock(ctx);
	ASSERT_EQ(0, ret, "write_lock should return 0");
	qd_stack_pop(ctx->st, &result);
	ASSERT_EQ(THREAD_OK, (int)result.value.i, "write_lock should push THREAD_OK");

	// Write unlock: (rwlock:ptr -- result:i)
	qd_push_p(ctx, rw_ptr);
	ret = usr_thread_raw_rwlock_write_unlock(ctx);
	ASSERT_EQ(0, ret, "write_unlock should return 0");
	qd_stack_pop(ctx->st, &result);
	ASSERT_EQ(THREAD_OK, (int)result.value.i, "write_unlock should push THREAD_OK");

	// Free
	qd_push_p(ctx, rw_ptr);
	usr_thread_raw_rwlock_free(ctx);

	destroy_test_context(ctx);
}

TEST(RwLockTryReadTest) {
	qd_context* ctx = create_test_context();

	// Create rwlock
	usr_thread_raw_rwlock_new(ctx);
	qd_stack_element_t result;
	qd_stack_pop(ctx->st, &result);
	qd_stack_element_t rw_elem;
	qd_stack_pop(ctx->st, &rw_elem);
	void* rw_ptr = rw_elem.value.p;

	// try_read on unlocked rwlock should succeed
	qd_push_p(ctx, rw_ptr);
	usr_thread_raw_rwlock_try_read(ctx);
	qd_stack_element_t success;
	qd_stack_pop(ctx->st, &success);
	ASSERT_EQ(1, (int)success.value.i, "try_read on unlocked rwlock should succeed");

	// Unlock
	qd_push_p(ctx, rw_ptr);
	usr_thread_raw_rwlock_read_unlock(ctx);
	qd_stack_pop(ctx->st, &result);

	// Free
	qd_push_p(ctx, rw_ptr);
	usr_thread_raw_rwlock_free(ctx);

	destroy_test_context(ctx);
}

typedef struct {
	void* rw;
	atomic_int* clock; // shared by the peers of one test, orders their acquisitions
	atomic_int started;
	atomic_int acquired; // 0 until the lock is held, then the clock's next tick
} rwlock_peer;

static int rwlock_call(qd_context* ctx, int (*fn)(qd_context*), void* rw) {
	qd_push_p(ctx, rw);
	fn(ctx);
	return (int)pop_int(ctx);
}

static int locking_writer(void* arg) {
	rwlock_peer* peer = arg;
	qd_context* ctx = create_test_context();
	atomic_store(&peer->started, 1);
	rwlock_call(ctx, usr_thread_raw_rwlock_write_lock, peer->rw);
	atomic_store(&peer->acquired, atomic_fetch_add(peer->clock, 1) + 1);
	rwlock_call(ctx, usr_thread_raw_rwlock_write_unlock, peer->rw);
	destroy_test_context(ctx);
	return 0;
}

static int locking_reader(void* arg) {
	rwlock_peer* peer = arg;
	qd_context* ctx = create_test_context();
	atomic_store(&peer->started, 1);
	rwlock_call(ctx, usr_thread_raw_rwlock_read_lock, peer->rw);
	atomic_store(&peer->acquired, atomic_fetch_add(peer->clock, 1) + 1);
	rwlock_call(ctx, usr_thread_raw_rwlock_read_unlock, peer->rw);
	destroy_test_context(ctx);
	return 0;
}

// Starts the peer and gives it 50 ms to reach the lock
static void start_rwlock_peer(thrd_t* thread, thrd_start_t fn, rwlock_peer* peer) {
	ASSERT_EQ(thrd_success, thrd_create(thread, fn, peer), "peer should start");
	while (!atomic_load(&peer->started)) {
		sleep_ms(1);
	}
	sleep_ms(50);
}

static void* new_rwlock(qd_context* ctx) {
	usr_thread_raw_rwlock_new(ctx);
	pop_int(ctx); // discard THREAD_OK
	return pop_ptr(ctx);
}

TEST(RwLockWriterWaitsForReader) {
	qd_context* ctx = create_test_context();
	void* rw = new_rwlock(ctx);
	rwlock_call(ctx, usr_thread_raw_rwlock_read_lock, rw);

	atomic_int clock = 0;
	rwlock_peer writer = {.rw = rw, .clock = &clock};
	thrd_t writer_thread;
	start_rwlock_peer(&writer_thread, locking_writer, &writer);
	ASSERT_EQ(0, atomic_load(&writer.acquired), "writer should wait while a read lock is held");

	rwlock_call(ctx, usr_thread_raw_rwlock_read_unlock, rw);
	thrd_join(writer_thread, NULL);
	ASSERT_EQ(1, atomic_load(&writer.acquired), "read_unlock should wake the writer");

	qd_push_p(ctx, rw);
	usr_thread_raw_rwlock_free(ctx);
	destroy_test_context(ctx);
}

TEST(RwLockReaderWaitsForWriter) {
	qd_context* ctx = create_test_context();
	void* rw = new_rwlock(ctx);
	rwlock_call(ctx, usr_thread_raw_rwlock_write_lock, rw);
	ASSERT_EQ(0, rwlock_call(ctx, usr_thread_raw_rwlock_try_read, rw), "try_read should fail under a write lock");

	atomic_int clock = 0;
	rwlock_peer readers[2] = {{.rw = rw, .clock = &clock}, {.rw = rw, .clock = &clock}};
	thrd_t reader_threads[2];
	for (int i = 0; i < 2; i++) {
		start_rwlock_peer(&reader_threads[i], locking_reader, &readers[i]);
	}
	ASSERT_EQ(0, atomic_load(&clock), "readers should wait while the write lock is held");

	// Both must wake: signalling just one would leave the other join hanging
	rwlock_call(ctx, usr_thread_raw_rwlock_write_unlock, rw);
	for (int i = 0; i < 2; i++) {
		thrd_join(reader_threads[i], NULL);
	}
	ASSERT_EQ(2, atomic_load(&clock), "write_unlock should wake every reader");

	qd_push_p(ctx, rw);
	usr_thread_raw_rwlock_free(ctx);
	destroy_test_context(ctx);
}

TEST(RwLockWaitingWriterGoesBeforeNewReader) {
	qd_context* ctx = create_test_context();
	void* rw = new_rwlock(ctx);
	rwlock_call(ctx, usr_thread_raw_rwlock_read_lock, rw);

	atomic_int clock = 0;
	rwlock_peer writer = {.rw = rw, .clock = &clock};
	rwlock_peer reader = {.rw = rw, .clock = &clock};
	thrd_t writer_thread, reader_thread;
	start_rwlock_peer(&writer_thread, locking_writer, &writer);
	start_rwlock_peer(&reader_thread, locking_reader, &reader);
	ASSERT_EQ(0, atomic_load(&reader.acquired), "a new reader should wait behind a waiting writer");

	rwlock_call(ctx, usr_thread_raw_rwlock_read_unlock, rw);
	thrd_join(writer_thread, NULL);
	thrd_join(reader_thread, NULL);
	ASSERT_EQ(1, atomic_load(&writer.acquired), "the waiting writer should get the lock first");
	ASSERT_EQ(2, atomic_load(&reader.acquired), "the reader should get the lock after the writer");

	qd_push_p(ctx, rw);
	usr_thread_raw_rwlock_free(ctx);
	destroy_test_context(ctx);
}

// ============================================================================
// Thread handle tests
// ============================================================================

static atomic_int worker_may_finish;
static atomic_int worker_finished;

static int gated_worker(qd_context* ctx) {
	(void)ctx;
	while (!atomic_load(&worker_may_finish)) {
		sleep_ms(1);
	}
	atomic_store(&worker_finished, 1);
	return 0;
}

static void* spawn_gated_worker(qd_context* ctx) {
	atomic_store(&worker_may_finish, 0);
	atomic_store(&worker_finished, 0);
	qd_push_struct(ctx, function_value(gated_worker));
	usr_thread_raw_spawn(ctx);
	ASSERT_EQ(THREAD_OK, (int)pop_int(ctx), "spawn should succeed");
	return pop_ptr(ctx);
}

static int is_alive(qd_context* ctx, void* thread) {
	qd_push_p(ctx, thread);
	usr_thread_raw_is_alive(ctx);
	return (int)pop_int(ctx);
}

TEST(ThreadIsAliveUntilItFinishes) {
	qd_context* ctx = create_test_context();
	void* thread = spawn_gated_worker(ctx);
	ASSERT_EQ(1, is_alive(ctx, thread), "a running thread should be alive");

	atomic_store(&worker_may_finish, 1);
	int alive = 1;
	for (int i = 0; i < 5000 && alive; i++) {
		sleep_ms(1);
		alive = is_alive(ctx, thread);
	}
	ASSERT_EQ(0, alive, "a finished thread should not be alive before it is joined");

	qd_push_p(ctx, thread);
	usr_thread_raw_join(ctx);
	ASSERT_EQ(THREAD_OK, (int)pop_int(ctx), "a finished thread should still be joinable");
	destroy_test_context(ctx);
}

// The thread outlives its handle, and must not write to it once freed (seen under ASAN)
TEST(ThreadFinishesAfterDetach) {
	qd_context* ctx = create_test_context();
	void* thread = spawn_gated_worker(ctx);
	qd_push_p(ctx, thread);
	usr_thread_raw_detach(ctx);
	ASSERT_EQ(THREAD_OK, (int)pop_int(ctx), "detach should succeed");

	atomic_store(&worker_may_finish, 1);
	for (int i = 0; i < 5000 && !atomic_load(&worker_finished); i++) {
		sleep_ms(1);
	}
	ASSERT_EQ(1, atomic_load(&worker_finished), "a detached thread should run to its end");
	sleep_ms(20); // lets the thread's own cleanup run
	destroy_test_context(ctx);
}

// ============================================================================
// Thread utility tests
// ============================================================================

TEST(ThreadSelfTest) {
	qd_context* ctx = create_test_context();

	// Get current thread ID: ( -- id:i64)
	usr_thread_raw_self(ctx);

	qd_stack_element_t id;
	qd_stack_pop(ctx->st, &id);
	ASSERT_EQ(QD_STACK_TYPE_INT, id.type, "thread self should return int");
	// Thread ID should be some non-zero value
	ASSERT_TRUE(id.value.i != 0, "thread id should be non-zero");

	destroy_test_context(ctx);
}

TEST(ThreadYieldTest) {
	qd_context* ctx = create_test_context();

	// Yield should not crash and should leave stack unchanged
	usr_thread_raw_yield(ctx);

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st), "stack should be empty after yield");

	destroy_test_context(ctx);
}

TEST(ThreadCpuCountTest) {
	qd_context* ctx = create_test_context();

	// Get CPU count: ( -- count:i64)
	usr_thread_raw_cpu_count(ctx);

	qd_stack_element_t count;
	qd_stack_pop(ctx->st, &count);
	ASSERT_EQ(QD_STACK_TYPE_INT, count.type, "cpu_count should return int");
	ASSERT_TRUE(count.value.i >= 1, "cpu count should be at least 1");

	destroy_test_context(ctx);
}

TEST(ThreadSleepShortTest) {
	qd_context* ctx = create_test_context();

	// Sleep for 1 ms (should not block for long)
	qd_push_i(ctx, 1);
	usr_thread_raw_sleep(ctx);

	ASSERT_EQ(0, (int)qd_stack_size(ctx->st), "stack should be empty after sleep");

	destroy_test_context(ctx);
}

// ============================================================================
// Barrier tests
// ============================================================================

TEST(BarrierSingleThreadTest) {
	qd_context* ctx = create_test_context();

	// Create barrier with threshold 1: (n:i64 -- barrier:ptr result:i)
	qd_push_i(ctx, 1);
	usr_thread_raw_barrier_new(ctx);

	qd_stack_element_t result;
	qd_stack_pop(ctx->st, &result);
	ASSERT_EQ(THREAD_OK, (int)result.value.i, "barrier_new should succeed");

	qd_stack_element_t barrier_elem;
	qd_stack_pop(ctx->st, &barrier_elem);
	void* barrier_ptr = barrier_elem.value.p;
	ASSERT_TRUE(barrier_ptr != NULL, "barrier pointer should not be null");

	// Wait on barrier with threshold 1 - should return immediately
	// and this thread should be the serial thread
	qd_push_p(ctx, barrier_ptr);
	usr_thread_raw_barrier_wait(ctx);

	qd_stack_element_t is_serial;
	qd_stack_pop(ctx->st, &is_serial);
	ASSERT_EQ(1, (int)is_serial.value.i, "single thread at barrier should be serial");

	// Free
	qd_push_p(ctx, barrier_ptr);
	usr_thread_raw_barrier_free(ctx);

	destroy_test_context(ctx);
}

#define BARRIER_THREADS 3
#define BARRIER_ROUNDS 2

typedef struct {
	void* barrier;
	long delay_ms;
	atomic_int* arrived; // one counter per round
	int64_t serial[BARRIER_ROUNDS];
	int arrived_at_release[BARRIER_ROUNDS];
} barrier_peer;

static int barrier_worker(void* arg) {
	barrier_peer* peer = arg;
	qd_context* ctx = create_test_context();
	for (int round = 0; round < BARRIER_ROUNDS; round++) {
		sleep_ms(peer->delay_ms);
		atomic_fetch_add(&peer->arrived[round], 1);
		qd_push_p(ctx, peer->barrier);
		usr_thread_raw_barrier_wait(ctx);
		peer->arrived_at_release[round] = atomic_load(&peer->arrived[round]);
		peer->serial[round] = pop_int(ctx);
	}
	destroy_test_context(ctx);
	return 0;
}

TEST(BarrierReleasesAllThreads) {
	qd_context* ctx = create_test_context();
	qd_push_i(ctx, BARRIER_THREADS);
	usr_thread_raw_barrier_new(ctx);
	pop_int(ctx); // discard THREAD_OK
	void* barrier = pop_ptr(ctx);

	atomic_int arrived[BARRIER_ROUNDS] = {0};
	barrier_peer peers[BARRIER_THREADS];
	thrd_t threads[BARRIER_THREADS];
	for (int i = 0; i < BARRIER_THREADS; i++) {
		// Staggered, so the early threads really wait for the last one
		peers[i] = (barrier_peer){.barrier = barrier, .delay_ms = i * 25L, .arrived = arrived};
		ASSERT_EQ(thrd_success, thrd_create(&threads[i], barrier_worker, &peers[i]), "worker should start");
	}
	for (int i = 0; i < BARRIER_THREADS; i++) {
		thrd_join(threads[i], NULL);
	}

	for (int round = 0; round < BARRIER_ROUNDS; round++) {
		int serial = 0, other = 0;
		for (int i = 0; i < BARRIER_THREADS; i++) {
			serial += peers[i].serial[round] == 1;
			other += peers[i].serial[round] == 0;
			ASSERT_EQ(BARRIER_THREADS, peers[i].arrived_at_release[round],
					"no thread should pass the barrier before all have arrived");
		}
		ASSERT_EQ(1, serial, "exactly one thread per round should be serial");
		ASSERT_EQ(BARRIER_THREADS - 1, other, "the other threads should get 0");
	}

	qd_push_p(ctx, barrier);
	usr_thread_raw_barrier_free(ctx);
	destroy_test_context(ctx);
}

int main(void) {
	return UC_PrintResults();
}
