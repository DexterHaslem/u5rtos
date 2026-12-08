/*
 * The Sun Type 5/6 keyboard protocol, on an su port at 1200 baud. The
 * keyboard sends one byte per key change (the key number, plus 0x80 on
 * release) and answers a few commands; this turns that into input events
 * and, through a US keymap, characters for the console.
 */
#ifndef SUNKBD_H
#define SUNKBD_H

struct su_t;

/* Starts the task that resets the keyboard and reads its port. */
void sunkbd_attach(struct su_t *su);

#endif
