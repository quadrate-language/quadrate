// macOS implementation of exe_path_platform using _NSGetExecutablePath
#include "../exe_path_platform.h"
#include <limits.h>
#include <mach-o/dyld.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int exe_path_platform_get(char* buffer, size_t buffer_size) {
	if (!buffer || buffer_size == 0) {
		return -1;
	}

	// The path as the program was started, so it may be relative or a symlink, and may be
	// longer than PATH_MAX. Resolved, as /proc/self/exe is on Linux.
	uint32_t size = 0;
	_NSGetExecutablePath(NULL, &size);
	char* started = malloc(size);
	if (!started) {
		return -1;
	}
	char resolved[PATH_MAX];
	const int ok = _NSGetExecutablePath(started, &size) == 0 && realpath(started, resolved) != NULL;
	free(started);
	if (!ok) {
		return -1;
	}

	// Cut short to fill the buffer when it does not fit, as readlink does
	size_t len = strlen(resolved);
	if (len > buffer_size) {
		len = buffer_size;
	}
	memcpy(buffer, resolved, len);
	if (len < buffer_size) {
		buffer[len] = '\0';
	}
	return (int)len;
}
