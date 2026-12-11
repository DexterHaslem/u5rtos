#ifndef DEV_H
#define DEV_H

#include <stddef.h>
#include <stdint.h>

#define DEV_NAME_MAX 32

void dev_for_each(const char *name, int (*fn)(uint32_t node, void *ctx), void *ctx);

void dev_name(uint32_t node, char *buf, size_t len);

int dev_has_prop(uint32_t node, const char *prop);

uint32_t dev_prop_u32(uint32_t node, const char *prop, uint32_t fallback);

void dev_path(uint32_t node, char *buf, size_t len);

int dev_reg(uint32_t node, unsigned index, uint64_t *phys, uint64_t *size);

int dev_ino(uint32_t node, unsigned *ino);
int dev_ino_index(uint32_t node, unsigned index, unsigned *ino);

void dev_print_tree(void);

#endif
