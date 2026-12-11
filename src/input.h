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
    uint8_t code;       /* input_key: key number */
    uint8_t down;       /* input_key: pressed (1) or released (0) */
    uint8_t buttons;    /* input_mouse: input_button_* held */
    int16_t dx, dy;     /* input_mouse: right and up are positive */
    uint32_t time_ms;
};

void input_init(void);

void input_report(const struct input_event_t *event);

int input_read(struct input_event_t *event, uint64_t timeout_ms);

void input_flush(void);

#endif
