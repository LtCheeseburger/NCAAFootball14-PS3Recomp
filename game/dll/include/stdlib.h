#pragma once
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
char* getenv(const char*);
unsigned long strtoul(const char*, char**, int);
unsigned long long strtoull(const char*, char**, int);
long strtol(const char*, char**, int);
long atol(const char*);
int atoi(const char*);
void* malloc(size_t);
void* calloc(size_t, size_t);
void* realloc(void*, size_t);
void free(void*);
__declspec(noreturn) void abort(void);
#ifdef __cplusplus
}
#endif
