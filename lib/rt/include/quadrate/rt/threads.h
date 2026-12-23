/**
 * @file threads.h
 * @brief C11 threads, also where the C library has no <threads.h>
 *
 * macOS ships none. There this is the part of it Quadrate uses, over pthreads: plain mutexes
 * only, no timed waits, no thrd_exit, and no once_flag or thread-specific storage.
 */

#ifndef QD_QDRT_THREADS_H
#define QD_QDRT_THREADS_H

#if defined(__has_include)
#if !__has_include(<threads.h>)
#define QD_THREADS_OVER_PTHREADS
#endif
#endif

#ifndef QD_THREADS_OVER_PTHREADS
#include <threads.h>
#else

#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef pthread_t thrd_t;
typedef pthread_mutex_t mtx_t;
typedef pthread_cond_t cnd_t;
typedef int (*thrd_start_t)(void*);

enum {
	thrd_success,
	thrd_busy,
	thrd_error,
	thrd_nomem,
	thrd_timedout
};

enum {
	mtx_plain
};

// A C11 thread returns an int where a pthread returns a pointer
typedef struct {
	thrd_start_t func;
	void* arg;
} qd_thrd_start;

static inline void* qd_thrd_entry(void* data) {
	const qd_thrd_start start = *(qd_thrd_start*)data;
	free(data);
	return (void*)(intptr_t)start.func(start.arg);
}

static inline int thrd_create(thrd_t* thread, thrd_start_t func, void* arg) {
	qd_thrd_start* start = (qd_thrd_start*)malloc(sizeof(qd_thrd_start));
	if (!start) {
		return thrd_nomem;
	}
	start->func = func;
	start->arg = arg;
	if (pthread_create(thread, NULL, qd_thrd_entry, start) != 0) {
		free(start);
		return thrd_error;
	}
	return thrd_success;
}

static inline int thrd_join(thrd_t thread, int* result) {
	void* value;
	if (pthread_join(thread, &value) != 0) {
		return thrd_error;
	}
	if (result) {
		*result = (int)(intptr_t)value;
	}
	return thrd_success;
}

static inline int thrd_detach(thrd_t thread) {
	return pthread_detach(thread) == 0 ? thrd_success : thrd_error;
}

static inline thrd_t thrd_current(void) {
	return pthread_self();
}

static inline int thrd_equal(thrd_t a, thrd_t b) {
	return pthread_equal(a, b);
}

static inline void thrd_yield(void) {
	sched_yield();
}

// 0 when it slept it all, -1 when a signal ended it, another negative value for an error
static inline int thrd_sleep(const struct timespec* duration, struct timespec* remaining) {
	if (nanosleep(duration, remaining) == 0) {
		return 0;
	}
	return errno == EINTR ? -1 : -2;
}

static inline int mtx_init(mtx_t* mutex, int type) {
	return type == mtx_plain && pthread_mutex_init(mutex, NULL) == 0 ? thrd_success : thrd_error;
}

static inline int mtx_lock(mtx_t* mutex) {
	return pthread_mutex_lock(mutex) == 0 ? thrd_success : thrd_error;
}

static inline int mtx_trylock(mtx_t* mutex) {
	const int result = pthread_mutex_trylock(mutex);
	return result == 0 ? thrd_success : result == EBUSY ? thrd_busy : thrd_error;
}

static inline int mtx_unlock(mtx_t* mutex) {
	return pthread_mutex_unlock(mutex) == 0 ? thrd_success : thrd_error;
}

static inline void mtx_destroy(mtx_t* mutex) {
	pthread_mutex_destroy(mutex);
}

static inline int cnd_init(cnd_t* cond) {
	return pthread_cond_init(cond, NULL) == 0 ? thrd_success : thrd_error;
}

static inline int cnd_wait(cnd_t* cond, mtx_t* mutex) {
	return pthread_cond_wait(cond, mutex) == 0 ? thrd_success : thrd_error;
}

static inline int cnd_signal(cnd_t* cond) {
	return pthread_cond_signal(cond) == 0 ? thrd_success : thrd_error;
}

static inline int cnd_broadcast(cnd_t* cond) {
	return pthread_cond_broadcast(cond) == 0 ? thrd_success : thrd_error;
}

static inline void cnd_destroy(cnd_t* cond) {
	pthread_cond_destroy(cond);
}

#ifdef __cplusplus
}
#endif

#endif // QD_THREADS_OVER_PTHREADS

#endif // QD_QDRT_THREADS_H
