#ifndef WORK_H
#define WORK_H

#include <stdint.h>

#include "list.h"

struct work_t {
    void (*fn)(struct work_t *work);
    struct list_node_t node;
    uint64_t due;               /* tick, while delayed */
    unsigned state;
};

void work_init_system(void);

void work_init(struct work_t *work, void (*fn)(struct work_t *work));

int work_queue(struct work_t *work);

int work_queue_delayed(struct work_t *work, uint64_t ms);

int work_cancel(struct work_t *work);

#endif
