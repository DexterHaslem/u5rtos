#include "blk.h"

#include "errno.h"
#include "kprintf.h"
#include "lib.h"

static struct blk_dev_t *devices;

void blk_register(struct blk_dev_t *dev)
{
    struct blk_dev_t **link = &devices;

    while (*link && strcmp((*link)->name, dev->name) < 0)
        link = &(*link)->next;
    dev->next = *link;
    *link = dev;
}

struct blk_dev_t *blk_find(const char *name)
{
    for (struct blk_dev_t *d = devices; d; d = d->next)
        if (strcmp(d->name, name) == 0)
            return d;
    return nullptr;
}

struct blk_dev_t *blk_next(struct blk_dev_t *from)
{
    return from ? from->next : devices;
}

static int in_range(struct blk_dev_t *dev, uint64_t lba, unsigned count)
{
    return dev && count && lba < dev->sectors && count <= dev->sectors - lba;
}

int blk_read(struct blk_dev_t *dev, uint64_t lba, unsigned count, void *buf)
{
    if (!in_range(dev, lba, count) || !buf)
        return E_INVAL;
    return dev->read(dev, lba, count, buf);
}

int blk_write(struct blk_dev_t *dev, uint64_t lba, unsigned count, const void *buf)
{
    if (!in_range(dev, lba, count) || !buf)
        return E_INVAL;
    if (!dev->write)
        return E_NOSYS;
    return dev->write(dev, lba, count, buf);
}

void blk_print(void)
{
    char detail[64];

    if (!devices) {
        kprintf("no block devices\n");
        return;
    }
    for (struct blk_dev_t *d = devices; d; d = d->next) {
        uint64_t mib = d->sectors * d->sector_size >> 20;

        detail[0] = '\0';
        if (d->describe)
            d->describe(d, detail, sizeof detail);
        kprintf("  %s  %10lu sectors %7lu MiB  %s%s%s\n", d->name, d->sectors, mib,
                d->model[0] ? d->model : "?", detail[0] ? "  " : "", detail);
    }
}
