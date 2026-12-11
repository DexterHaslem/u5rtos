#ifndef BLK_H
#define BLK_H

#include <stdint.h>

#define BLK_NAME_MAX  8
#define BLK_MODEL_MAX 41

struct blk_dev_t {
    char name[BLK_NAME_MAX];
    char model[BLK_MODEL_MAX];
    unsigned sector_size;           /* bytes, 512 for ide disks */
    uint64_t sectors;
    int (*read)(struct blk_dev_t *dev, uint64_t lba, unsigned count, void *buf);
    int (*write)(struct blk_dev_t *dev, uint64_t lba, unsigned count, const void *buf);
    void (*describe)(struct blk_dev_t *dev, char *buf, unsigned len);
    void *priv;
    struct blk_dev_t *next;
};

void blk_register(struct blk_dev_t *dev);

struct blk_dev_t *blk_find(const char *name);

struct blk_dev_t *blk_next(struct blk_dev_t *from);

int blk_read(struct blk_dev_t *dev, uint64_t lba, unsigned count, void *buf);
int blk_write(struct blk_dev_t *dev, uint64_t lba, unsigned count, const void *buf);

void blk_print(void);

#endif
