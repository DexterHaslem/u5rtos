/*
 * Finding hardware in the OBP device tree. A driver looks for its nodes
 * by name, then asks for the physical address of a "reg" entry and for
 * its interrupt's INO; both are worked out by walking up through the
 * parent buses ("ranges" and "interrupt-map"), so the same driver works
 * wherever OBP puts the device (QEMU's tree differs from the real one).
 *
 * The tree is read through OBP, which is slow: do it once, at init.
 */
#ifndef DEV_H
#define DEV_H

#include <stddef.h>
#include <stdint.h>

#define DEV_NAME_MAX 32

/* Calls fn for every node named name (e.g. "su"); stops if fn returns nonzero. */
void dev_for_each(const char *name, int (*fn)(uint32_t node, void *ctx), void *ctx);

/* The node's "name" into buf (always terminated). */
void dev_name(uint32_t node, char *buf, size_t len);

/* True if the node has the property, even an empty one. */
int dev_has_prop(uint32_t node, const char *prop);

/* A 32-bit property, or fallback when it is missing. */
uint32_t dev_prop_u32(uint32_t node, const char *prop, uint32_t fallback);

/* The node's full path (as OBP would print it) into buf, for messages. */
void dev_path(uint32_t node, char *buf, size_t len);

/*
 * The physical address and size of "reg" entry index, translated up to the
 * CPU. Returns E_OK, or E_NODEV if the entry is missing or does not map.
 */
int dev_reg(uint32_t node, unsigned index, uint64_t *phys, uint64_t *size);

/*
 * The Sabre INO that the node's first "interrupts" entry arrives on, for
 * irq_register. Returns E_NODEV if it has none or it cannot be resolved.
 */
int dev_ino(uint32_t node, unsigned *ino);

/*
 * Prints every node with its first register's physical address and its INO
 * where they resolve ("lsdev" in the shell). The steps of each lookup go to
 * the kernel log, as do those of every driver's own lookups.
 */
void dev_print_tree(void);

#endif
