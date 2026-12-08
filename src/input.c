#include "input.h"

#include "errno.h"
#include "queue.h"
#include "timer.h"

#define INPUT_QUEUE_LEN 64

static struct queue_t events;
static struct input_event_t storage[INPUT_QUEUE_LEN];

void input_init(void)
{
    queue_init(&events, storage, sizeof storage[0], INPUT_QUEUE_LEN);
}

void input_report(const struct input_event_t *event)
{
    struct input_event_t e = *event;

    e.time_ms = (uint32_t)timer_uptime_ms();
    queue_send(&events, &e, 0);
}

int input_read(struct input_event_t *event, uint64_t timeout_ms)
{
    return queue_receive(&events, event, timeout_ms);
}

void input_flush(void)
{
    struct input_event_t e;

    while (queue_receive(&events, &e, 0) == E_OK)
        ;
}
