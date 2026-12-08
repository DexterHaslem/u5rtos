/*
 * The Sun mouse: Mouse Systems protocol, 5-byte packets at 1200 baud, on
 * an su port. Movement and buttons become input events.
 */
#ifndef SUNMOUSE_H
#define SUNMOUSE_H

struct su_t;

void sunmouse_attach(struct su_t *su);

#endif
