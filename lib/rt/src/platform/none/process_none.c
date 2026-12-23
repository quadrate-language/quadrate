// process_platform for a target with no processes, such as a microcontroller:
// every request to start one fails
#include "../process_platform.h"

int process_platform_exec_wait_signal(const char* path, char* const argv[], int* term_signal) {
	(void)path;
	(void)argv;
	if (term_signal) {
		*term_signal = 0;
	}
	return -1;
}

long process_platform_spawn_capture(char* const argv[], int* output_fd) {
	(void)argv;
	(void)output_fd;
	return -1;
}

void process_platform_end(long pid) {
	(void)pid;
}

unsigned long process_platform_getpid(void) {
	return 1;
}
