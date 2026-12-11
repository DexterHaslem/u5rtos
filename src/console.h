#ifndef CONSOLE_H
#define CONSOLE_H

#include <stddef.h>
#include <stdint.h>

struct su_t;

void console_init(void);

void console_start(void);

void console_write(const char *buf, size_t len);
void console_puts(const char *s);

void console_input(char c);

int console_getc(uint64_t timeout_ms);

void console_attach_tty(struct su_t *su);
void console_note_input_node(uint32_t node);

#endif
