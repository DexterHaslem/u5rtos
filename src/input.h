/*
 * Input events from every input driver, in one queue. Keys are reported
 * by the keyboard's own key numbers; mice report relative moves. When
 * nobody reads, the queue fills and new events are dropped; the console
 * gets its characters separately, through console_input.
 */
#ifndef INPUT_H
#define INPUT_H

#include <stdint.h>

enum {
    INPUT_KEY,
    INPUT_MOUSE
};

#define INPUT_BUTTON_LEFT   1
#define INPUT_BUTTON_MIDDLE 2
#define INPUT_BUTTON_RIGHT  4

struct input_event_t {
    uint8_t type;
    uint8_t code;       /* INPUT_KEY: key number */
    uint8_t down;       /* INPUT_KEY: pressed (1) or released (0) */
    uint8_t buttons;    /* INPUT_MOUSE: INPUT_BUTTON_* held */
    int16_t dx, dy;     /* INPUT_MOUSE: right and up are positive */
    uint32_t time_ms;
};

void input_init(void);

/* From drivers; never blocks. */
void input_report(const struct input_event_t *event);

/* E_OK, or E_TIMEOUT. */
int input_read(struct input_event_t *event, uint64_t timeout_ms);

/* Drops whatever is queued. */
void input_flush(void);

#endif
