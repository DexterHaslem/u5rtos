/*
 * The OpenBoot client interface. Everything goes through prom_call, which
 * puts OBP's trap table back for the duration, so these work before and
 * after trap_init. Strings and buffers are bounced through the kernel image
 * because OBP cannot see the direct map.
 */
#ifndef OBP_H
#define OBP_H

#include <stddef.h>
#include <stdint.h>

#define PROM_MAX_REGIONS 16

struct prom_region_t {
    uint64_t base;
    uint64_t size;
};

void prom_init(void);

void prom_write(const char *buf, size_t len);
[[noreturn]] void prom_exit(void);

uint32_t prom_finddevice(const char *path);
uint32_t prom_peer(uint32_t node);
uint32_t prom_child(uint32_t node);
uint32_t prom_parent(uint32_t node);
uint32_t prom_instance_to_package(uint32_t ihandle);

/* Like getprop: the path's full length, or -1; copies at most len bytes. */
int prom_package_to_path(uint32_t node, char *buf, size_t len);

/* The device-tree node of OBP's input device (/chosen stdin). */
uint32_t prom_stdin_package(void);

/* Whatever OBP's input device has buffered, without waiting; 0 if none. */
int prom_read(char *buf, size_t len);

/* Returns the property's full length, or -1; copies at most len bytes. */
int prom_getprop(uint32_t node, const char *name, void *buf, size_t len);

/* The physical address behind a virtual one OBP mapped, or UINT64_MAX. */
uint64_t prom_translate(uint64_t va);

/* /memory "available", sorted by OBP. Returns the number of regions. */
size_t prom_memory_available(struct prom_region_t *regions, size_t max);

/* The CPU node's clock-frequency, which is also the %tick rate. */
uint64_t prom_cpu_frequency(void);

#endif
