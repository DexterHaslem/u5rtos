#ifndef KPRINTF_H
#define KPRINTF_H

#include <stdarg.h>

/*
 * Formats into a stack buffer and writes it to the OBP console. Safe
 * anywhere, interrupt handlers included; one call is never mixed with
 * another. OBP's write is slow (it polls the UART), and interrupts are off
 * while it runs.
 */
void kprintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void kvprintf(const char *fmt, va_list args);

/*
 * Every line printed also goes into the kernel log, a 16K ring with
 * timestamps ("dmesg" in the shell). kdebug lines go only there, unless
 * the boot arguments contain "debug". klog_init reads that, after prom_init.
 */
void kdebug(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void klog_init(void);
void klog_dump(void);

[[noreturn]] void panic(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#endif
