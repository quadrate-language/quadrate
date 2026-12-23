/* For a C library without <uchar.h>, such as that of macOS; see ../meson.build. Only the
 * types: u8t calls none of the conversion functions. */
#ifndef U8T_COMPAT_UCHAR_H
#define U8T_COMPAT_UCHAR_H

/* They are keywords in C++ */
#ifndef __cplusplus
#include <stdint.h>

typedef uint_least16_t char16_t;
typedef uint_least32_t char32_t;
#endif

#endif
