/**
 * @file http_internal.h
 * @brief Helpers the HTTP client and server share
 */

#ifndef QD_HTTP_INTERNAL_H
#define QD_HTTP_INTERNAL_H

#include <quadrate/rt/qd_string.h>
#include <stdbool.h>
#include <stddef.h>

// Growable buffers are zero-initialised qd_string_builder_t (quadrate/rt/qd_string.h),
// filled with qd_sb_append/qd_sb_appendf and released with free(buf.data).

/** The value of header `name` among "Name: value\r\n" lines, trimmed, or NULL */
const char* http_find_header(const char* headers, size_t len, const char* name, size_t* value_len);

#endif
