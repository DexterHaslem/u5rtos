#include "queue.h"

#include "errno.h"
#include "lib.h"

void queue_init(struct queue_t *queue, void *storage, size_t item_size,
                size_t capacity)
{
    *queue = (struct queue_t){
        .storage = storage,
        .item_size = item_size,
        .capacity = capacity,
    };
}

static unsigned char *slot(const struct queue_t *queue, size_t index)
{
    return queue->storage + index % queue->capacity * queue->item_size;
}

/*
 * A woken task checks again before it proceeds: by the time it runs, some
 * other task may already have taken the slot or the item it was woken for.
 */
int queue_send(struct queue_t *queue, const void *item, uint64_t timeout_ms)
{
    uint64_t flags = sched_lock();
    uint64_t deadline = sched_deadline(timeout_ms);
    int err = E_OK;

    while (err == E_OK && queue->count == queue->capacity)
        err = sched_wait(&queue->senders, deadline);
    if (err == E_OK) {
        memcpy(slot(queue, queue->head + queue->count), item,
               queue->item_size);
        queue->count++;
        sched_wake_one(&queue->receivers);
    }
    sched_unlock(flags);
    return err;
}

int queue_receive(struct queue_t *queue, void *item, uint64_t timeout_ms)
{
    uint64_t flags = sched_lock();
    uint64_t deadline = sched_deadline(timeout_ms);
    int err = E_OK;

    while (err == E_OK && queue->count == 0)
        err = sched_wait(&queue->receivers, deadline);
    if (err == E_OK) {
        memcpy(item, slot(queue, queue->head), queue->item_size);
        queue->head = (queue->head + 1) % queue->capacity;
        queue->count--;
        sched_wake_one(&queue->senders);
    }
    sched_unlock(flags);
    return err;
}
