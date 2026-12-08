#include "lib.h"

#include <stdint.h>

void *memset(void *dst, int value, size_t count)
{
    unsigned char *d = dst;
    while (count--)
        *d++ = (unsigned char)value;
    return dst;
}

void *memcpy(void *dst, const void *src, size_t count)
{
    unsigned char *d = dst;
    const unsigned char *s = src;
    while (count--)
        *d++ = *s++;
    return dst;
}

void *memmove(void *dst, const void *src, size_t count)
{
    unsigned char *d = dst;
    const unsigned char *s = src;
    if (d < s) {
        while (count--)
            *d++ = *s++;
    } else {
        d += count;
        s += count;
        while (count--)
            *--d = *--s;
    }
    return dst;
}

int memcmp(const void *a, const void *b, size_t count)
{
    const unsigned char *x = a;
    const unsigned char *y = b;
    for (; count--; x++, y++) {
        if (*x != *y)
            return *x - *y;
    }
    return 0;
}

size_t strlen(const char *s)
{
    size_t n = 0;
    while (s[n])
        n++;
    return n;
}

int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return (unsigned char)*a - (unsigned char)*b;
}

int strncmp(const char *a, const char *b, size_t count)
{
    for (; count; count--, a++, b++) {
        if (*a != *b || !*a)
            return (unsigned char)*a - (unsigned char)*b;
    }
    return 0;
}

struct fmt_out_t {
    char *buf;
    size_t cap;
    size_t len;
};

static void put(struct fmt_out_t *out, char c)
{
    if (out->len + 1 < out->cap)
        out->buf[out->len] = c;
    out->len++;
}

static void put_uint(struct fmt_out_t *out, uint64_t value, unsigned base,
                     int width, char pad)
{
    static const char digits[] = "0123456789abcdef";
    char tmp[20];
    int n = 0;

    do {
        tmp[n++] = digits[value % base];
        value /= base;
    } while (value);

    for (; width > n; width--)
        put(out, pad);
    while (n)
        put(out, tmp[--n]);
}

int fmt_vsnprintf(char *buf, size_t cap, const char *fmt, va_list args)
{
    struct fmt_out_t out = { buf, cap, 0 };

    for (; *fmt; fmt++) {
        if (*fmt != '%') {
            put(&out, *fmt);
            continue;
        }
        fmt++;

        char pad = ' ';
        int width = 0;
        int size = 0;

        if (*fmt == '0') {
            pad = '0';
            fmt++;
        }
        while (*fmt >= '0' && *fmt <= '9')
            width = width * 10 + (*fmt++ - '0');
        while (*fmt == 'l') {
            size++;
            fmt++;
        }
        if (*fmt == 'z') {
            size = 2;
            fmt++;
        }
        if (!*fmt)
            break;

        switch (*fmt) {
        case 'd': {
            long long value = size >= 2 ? va_arg(args, long long)
                            : size == 1 ? va_arg(args, long)
                            : va_arg(args, int);
            uint64_t magnitude = (uint64_t)value;
            if (value < 0) {
                put(&out, '-');
                magnitude = 0 - magnitude;
                width--;
            }
            put_uint(&out, magnitude, 10, width, pad);
            break;
        }
        case 'u':
        case 'x': {
            uint64_t value = size >= 2 ? va_arg(args, unsigned long long)
                           : size == 1 ? va_arg(args, unsigned long)
                           : va_arg(args, unsigned);
            put_uint(&out, value, *fmt == 'x' ? 16 : 10, width, pad);
            break;
        }
        case 'p':
            put(&out, '0');
            put(&out, 'x');
            put_uint(&out, (uintptr_t)va_arg(args, void *), 16, 16, '0');
            break;
        case 's': {
            const char *s = va_arg(args, const char *);
            if (!s)
                s = "(null)";
            while (*s)
                put(&out, *s++);
            break;
        }
        case 'c':
            put(&out, (char)va_arg(args, int));
            break;
        case '%':
            put(&out, '%');
            break;
        default:
            put(&out, '%');
            put(&out, *fmt);
            break;
        }
    }

    if (cap)
        buf[out.len < cap ? out.len : cap - 1] = '\0';
    return (int)out.len;
}

int fmt_snprintf(char *buf, size_t cap, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    int n = fmt_vsnprintf(buf, cap, fmt, args);
    va_end(args);
    return n;
}
