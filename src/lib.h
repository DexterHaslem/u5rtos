/* Freestanding odds and ends: memory/string functions, printf formatting. */
#ifndef LIB_H
#define LIB_H

#include <stdarg.h>
#include <stddef.h>

void *memset(void *dst, int value, size_t count);
void *memcpy(void *dst, const void *src, size_t count);
void *memmove(void *dst, const void *src, size_t count);
int memcmp(const void *a, const void *b, size_t count);

size_t strlen(const char *s);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t count);

/*
 * Supports %d %u %x %p %s %c %%, the l, ll and z length modifiers, and a
 * width with optional zero padding. Returns the untruncated length.
 */
int fmt_vsnprintf(char *buf, size_t cap, const char *fmt, va_list args);
int fmt_snprintf(char *buf, size_t cap, const char *fmt, ...);

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

#endif
