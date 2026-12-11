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
[[noreturn]] void prom_exit_now(void);

uint32_t prom_finddevice(const char *path);
uint32_t prom_peer(uint32_t node);
uint32_t prom_child(uint32_t node);
uint32_t prom_parent(uint32_t node);
uint32_t prom_instance_to_package(uint32_t ihandle);

int prom_package_to_path(uint32_t node, char *buf, size_t len);

uint32_t prom_stdin_package(void);

uint32_t prom_stdout_package(void);
uint32_t prom_stdout_ihandle(void);

int prom_read(char *buf, size_t len);

int prom_getprop(uint32_t node, const char *name, void *buf, size_t len);

uint64_t prom_translate(uint64_t va);

uint32_t prom_open(const char *path);

int prom_call_method(uint32_t ihandle, const char *method, int nargs,
                     const uint64_t *in, int nrets, uint64_t *out);

size_t prom_memory_available(struct prom_region_t *regions, size_t max);

uint64_t prom_cpu_frequency(void);

#endif
