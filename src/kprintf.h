#ifndef KPRINTF_H
#define KPRINTF_H

#include <stdarg.h>
#include <stddef.h>

void kprintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void kvprintf(const char *fmt, va_list args);

void kwrite(const char *buf, size_t len);

void kprintf_attach_console(void (*write)(const char *buf, size_t len), int mute_prom);

void kdebug(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void klog_init(void);
void klog_dump(void);

[[noreturn]] void panic(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#endif
