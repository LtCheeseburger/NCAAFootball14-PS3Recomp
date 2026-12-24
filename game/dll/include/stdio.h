/* Small stand-ins for the C headers, so game.dll can be compiled with clang
 * alone. The functions come from ucrtbase.dll, which is part of Windows. */
#pragma once
#include <stddef.h>
#include <stdarg.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct ncaa_file FILE;
FILE* __acrt_iob_func(unsigned);
int __stdio_common_vfprintf(unsigned long long, FILE*, const char*, void*, va_list);
int __stdio_common_vsprintf(unsigned long long, char*, size_t, const char*, void*, va_list);
int fflush(FILE*);
int fputc(int, FILE*);
int fputs(const char*, FILE*);
size_t fwrite(const void*, size_t, size_t, FILE*);
#define stdout (__acrt_iob_func(1))
#define stderr (__acrt_iob_func(2))
__attribute__((format(printf, 2, 3)))
static inline int fprintf(FILE* f, const char* fmt, ...)
{
    va_list ap; va_start(ap, fmt);
    int n = __stdio_common_vfprintf(0, f, fmt, 0, ap);
    va_end(ap);
    return n;
}
__attribute__((format(printf, 3, 4)))
static inline int snprintf(char* s, size_t cap, const char* fmt, ...)
{
    va_list ap; va_start(ap, fmt);
    int n = __stdio_common_vsprintf(2 /* the C99 return value */, s, cap, fmt, 0, ap);
    va_end(ap);
    return n;
}
#ifdef __cplusplus
}
#endif
