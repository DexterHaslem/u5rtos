#include "sunmouse.h"

#include <stdint.h>

#include "input.h"
#include "sched.h"
#include "su.h"
#include "task.h"

/*
 * A packet is a sync byte, 0x80 | the buttons (0 = pressed: 4 left,
 * 2 middle, 1 right), then two moves of signed dx, dy (up is positive).
 * A move can look like a sync byte too, so the way back into step after a
 * lost byte is the gap between packets: the bytes of one come back to back
 * (8 ms apart at 1200 baud).
 */
#define SYNC_MASK 0xf8
#define SYNC      0x80
#define GAP_MS    30

static void sunmouse_task(void *arg)
{
    struct su_t *su = arg;
    uint8_t packet[5];
    unsigned have = 0;

    for (;;) {
        int b = su_getc(su, have ? GAP_MS : WAIT_FOREVER);

        if (b < 0) {
            have = 0;
            continue;
        }
        if (have == 0 && (b & SYNC_MASK) != SYNC)
            continue;
        packet[have++] = (uint8_t)b;
        if (have < 5)
            continue;
        have = 0;

        unsigned raw = ~packet[0] & 7;

        input_report(&(struct input_event_t){
            .type = INPUT_MOUSE,
            .buttons = (uint8_t)((raw & 4 ? INPUT_BUTTON_LEFT : 0) |
                                 (raw & 2 ? INPUT_BUTTON_MIDDLE : 0) |
                                 (raw & 1 ? INPUT_BUTTON_RIGHT : 0)),
            .dx = (int16_t)((int8_t)packet[1] + (int8_t)packet[3]),
            .dy = (int16_t)((int8_t)packet[2] + (int8_t)packet[4]),
        });
    }
}

void sunmouse_attach(struct su_t *su)
{
    task_create("mouse", sunmouse_task, su, TASK_PRIORITY_SYSTEM);
}
