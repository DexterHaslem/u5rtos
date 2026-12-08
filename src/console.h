/*
 * The console: where the shell reads and writes. Output goes to OBP's
 * output device (the screen or ttya, whichever OBP is using) until there
 * is a framebuffer driver. Input is whatever the drivers feed in with
 * console_input: the Sun keyboard, an su port used as a terminal, or, if
 * none of our drivers owns OBP's input device, OBP's own read, polled.
 */
#ifndef CONSOLE_H
#define CONSOLE_H

#include <stddef.h>
#include <stdint.h>

struct su_t;

void console_init(void);

/* After the drivers: starts polling OBP if its input device is not ours. */
void console_start(void);

void console_write(const char *buf, size_t len);
void console_puts(const char *s);

/* From input drivers. Never blocks; drops the character when full. */
void console_input(char c);

/* The next character typed, or E_TIMEOUT. */
int console_getc(uint64_t timeout_ms);

/* For su.c: a port used as a plain terminal, and the nodes drivers own. */
void console_attach_tty(struct su_t *su);
void console_note_input_node(uint32_t node);

#endif
