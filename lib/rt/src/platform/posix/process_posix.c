// POSIX implementation of process_platform using fork/exec
#define _POSIX_C_SOURCE 200809L
#include "../process_platform.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

int process_platform_exec_wait_signal(const char* path, char* const argv[], int* term_signal) {
	if (term_signal) {
		*term_signal = 0;
	}
	if (!path || !argv) {
		return -1;
	}

	pid_t pid = fork();
	if (pid == -1) {
		return -1;
	}

	if (pid == 0) {
		// Child process
		execv(path, argv);
		// If execv returns, it failed
		_exit(127);
	}

	// Parent process - wait for child
	int status;
	while (waitpid(pid, &status, 0) == -1) {
		if (errno != EINTR) {
			return -1;
		}
	}

	if (WIFEXITED(status)) {
		return WEXITSTATUS(status);
	}

	if (WIFSIGNALED(status) && term_signal) {
		*term_signal = WTERMSIG(status);
	}
	return -1;
}

long process_platform_spawn_capture(char* const argv[], int* output_fd) {
	if (!argv || !argv[0] || !output_fd) {
		return -1;
	}

	int fds[2];
	if (pipe(fds) == -1) {
		return -1;
	}
	fcntl(fds[0], F_SETFD, FD_CLOEXEC);

	pid_t pid = fork();
	if (pid == -1) {
		close(fds[0]);
		close(fds[1]);
		return -1;
	}

	if (pid == 0) {
		setpgid(0, 0);
		int null_fd = open("/dev/null", O_RDONLY);
		if (null_fd == -1 || dup2(null_fd, STDIN_FILENO) == -1 || dup2(fds[1], STDOUT_FILENO) == -1 ||
				dup2(fds[1], STDERR_FILENO) == -1) {
			_exit(127);
		}
		if (null_fd > STDERR_FILENO) {
			close(null_fd);
		}
		if (fds[1] > STDERR_FILENO) {
			close(fds[1]);
		}
		execvp(argv[0], argv);
		_exit(127);
	}

	// Set by both processes, so the group exists whichever runs first
	setpgid(pid, pid);
	close(fds[1]);
	*output_fd = fds[0];
	return (long)pid;
}

void process_platform_end(long pid) {
	if (pid <= 0) {
		return;
	}
	// Not waited for yet, so the ID cannot have been given to another process
	kill(-(pid_t)pid, SIGKILL);
	while (waitpid((pid_t)pid, NULL, 0) == -1 && errno == EINTR) {
	}
}

unsigned long process_platform_getpid(void) {
	return (unsigned long)getpid();
}
