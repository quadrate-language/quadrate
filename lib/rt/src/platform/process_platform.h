#ifndef QD_QDRT_PROCESS_PLATFORM_H
#define QD_QDRT_PROCESS_PLATFORM_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Execute a program and wait for it to complete, reporting a terminating signal.
 *
 * @param path Path to the executable
 * @param argv Null-terminated array of arguments (argv[0] should be program name)
 * @param term_signal If non-NULL, set to the signal that killed the program, or 0
 * @return Exit code of the program, or -1 if it did not exit normally or failed to execute
 */
int process_platform_exec_wait_signal(const char* path, char* const argv[], int* term_signal);

/**
 * Start a program without waiting for it. It reads from /dev/null and leads a process group of
 * its own, so that process_platform_end also reaches the processes it starts.
 *
 * @param argv Null-terminated array of arguments; argv[0] is looked up on PATH if it has no '/'
 * @param output_fd Set to a descriptor the program's stdout and stderr can be read from; the
 *        caller closes it
 * @return Process ID, or -1 on failure
 */
long process_platform_spawn_capture(char* const argv[], int* output_fd);

/**
 * Kill a program started by process_platform_spawn_capture, if it still runs, and release it.
 * Call this exactly once for every program started.
 */
void process_platform_end(long pid);

/**
 * Get current process ID.
 *
 * @return Process ID as unsigned integer
 */
unsigned long process_platform_getpid(void);

#ifdef __cplusplus
}
#endif

#endif // QD_QDRT_PROCESS_PLATFORM_H
