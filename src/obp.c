#include "obp.h"

#include "cpu.h"
#include "iommu.h"
#include "irq.h"
#include "kprintf.h"
#include "timer.h"
#include "lib.h"

int prom_call(uint64_t *args);

#define BOUNCE_SIZE 512

static uint64_t args[16];
static char bounce[BOUNCE_SIZE];
static uint32_t stdin_ih;
static uint32_t stdout_ih;
static uint32_t mmu_ih;

static uint64_t call(const char *service, int nargs, int nrets,
                     const uint64_t *in, uint64_t *out)
{
    args[0] = (uint64_t)service;
    args[1] = (uint64_t)nargs;
    args[2] = (uint64_t)nrets;
    for (int i = 0; i < nargs; i++)
        args[3 + i] = in[i];
    irq_hold();
    prom_call(args);
    irq_release();
    for (int i = 0; i < nrets; i++)
        out[i] = args[3 + nargs + i];
    return nrets ? out[0] : 0;
}

static uint32_t chosen_ihandle(const char *name)
{
    uint32_t chosen = prom_finddevice("/chosen");
    uint32_t ih = 0;

    prom_getprop(chosen, name, &ih, sizeof ih);
    return ih;
}

void prom_init(void)
{
    stdin_ih = chosen_ihandle("stdin");
    stdout_ih = chosen_ihandle("stdout");
    mmu_ih = chosen_ihandle("mmu");
}

/* obp's serial console wants \r\n. */
void prom_write(const char *buf, size_t len)
{
    uint64_t flags = irq_save();

    while (len) {
        size_t n = 0;

        while (len && n < BOUNCE_SIZE - 1) {
            if (*buf == '\n')
                bounce[n++] = '\r';
            bounce[n++] = *buf++;
            len--;
        }
        uint64_t in[3] = { stdout_ih, (uint64_t)bounce, n };
        uint64_t out[1];
        call("write", 3, 1, in, out);
    }
    irq_restore(flags);
}

void prom_exit(void)
{
    irq_disable();
    irq_shutdown();
    timer_stop();
    iommu_restore();
    call("exit", 0, 0, nullptr, nullptr);
    for (;;)
        ;
}

/* no device cleanup: for when that cleanup is what faulted */
void prom_exit_now(void)
{
    irq_disable();
    call("exit", 0, 0, nullptr, nullptr);
    for (;;)
        ;
}

uint32_t prom_finddevice(const char *path)
{
    uint64_t flags = irq_save();
    size_t n = strlen(path);
    uint64_t in[1] = { (uint64_t)bounce };
    uint64_t out[1];

    if (n >= BOUNCE_SIZE)
        n = BOUNCE_SIZE - 1;
    memcpy(bounce, path, n);
    bounce[n] = '\0';
    call("finddevice", 1, 1, in, out);
    irq_restore(flags);
    return (uint32_t)out[0];
}

static uint32_t walk(const char *service, uint32_t node)
{
    uint64_t flags = irq_save();
    uint64_t in[1] = { node };
    uint64_t out[1];

    call(service, 1, 1, in, out);
    irq_restore(flags);
    return (uint32_t)out[0];
}

uint32_t prom_peer(uint32_t node)
{
    return walk("peer", node);
}

uint32_t prom_child(uint32_t node)
{
    return walk("child", node);
}

uint32_t prom_parent(uint32_t node)
{
    return walk("parent", node);
}

uint32_t prom_instance_to_package(uint32_t ihandle)
{
    return walk("instance-to-package", ihandle);
}

uint32_t prom_stdin_package(void)
{
    return stdin_ih ? prom_instance_to_package(stdin_ih) : 0;
}

uint32_t prom_stdout_package(void)
{
    return stdout_ih ? prom_instance_to_package(stdout_ih) : 0;
}

uint32_t prom_stdout_ihandle(void)
{
    return stdout_ih;
}

int prom_package_to_path(uint32_t node, char *buf, size_t len)
{
    uint64_t flags = irq_save();
    uint64_t out[1];
    int64_t got;

    if (len > BOUNCE_SIZE)
        len = BOUNCE_SIZE;
    uint64_t in[3] = { node, (uint64_t)bounce, len };
    call("package-to-path", 3, 1, in, out);
    got = (int64_t)out[0];
    if (got > 0)
        memcpy(buf, bounce, (size_t)got < len ? (size_t)got : len);
    irq_restore(flags);
    return (int)got;
}

int prom_read(char *buf, size_t len)
{
    uint64_t flags = irq_save();
    uint64_t out[1];
    int64_t got;

    if (len > BOUNCE_SIZE)
        len = BOUNCE_SIZE;
    uint64_t in[3] = { stdin_ih, (uint64_t)bounce, len };
    call("read", 3, 1, in, out);
    got = (int64_t)out[0];
    if (got > 0)
        memcpy(buf, bounce, (size_t)got);
    irq_restore(flags);
    return got > 0 ? (int)got : 0;
}

int prom_getprop(uint32_t node, const char *name, void *buf, size_t len)
{
    uint64_t flags = irq_save();
    size_t n = strlen(name);
    char *value = bounce + 64;
    uint64_t out[1];
    int64_t got;

    if (n > 63)
        n = 63;
    memcpy(bounce, name, n);
    bounce[n] = '\0';
    if (len > BOUNCE_SIZE - 64)
        len = BOUNCE_SIZE - 64;

    uint64_t in[4] = { node, (uint64_t)bounce, (uint64_t)value, len };
    call("getprop", 4, 1, in, out);
    got = (int64_t)out[0];
    if (got > 0)
        memcpy(buf, value, (size_t)got < len ? (size_t)got : len);
    irq_restore(flags);
    return (int)got;
}

/*
 * call-method translate ( virt -- false | phys.lo phys.hi mode true ). the
 * results come back top of stack first, after the catch result.
 */
uint64_t prom_translate(uint64_t va)
{
    uint64_t flags = irq_save();
    uint64_t in[3] = { (uint64_t)"translate", mmu_ih, va };
    uint64_t out[5] = { 0 };

    call("call-method", 3, 5, in, out);
    irq_restore(flags);
    kdebug("prom: translate %lx: %lx %lx %lx %lx %lx\n", va, out[0], out[1], out[2],
           out[3], out[4]);
    if (out[0] != 0 || out[1] == 0)
        return UINT64_MAX;
    return (out[3] << 32) | (out[4] & 0xffffffffu);
}

uint32_t prom_open(const char *path)
{
    uint64_t flags = irq_save();
    size_t n = strlen(path);
    uint64_t in[1] = { (uint64_t)bounce };
    uint64_t out[1];

    if (n >= BOUNCE_SIZE)
        n = BOUNCE_SIZE - 1;
    memcpy(bounce, path, n);
    bounce[n] = '\0';
    call("open", 1, 1, in, out);
    irq_restore(flags);
    return (uint32_t)out[0];
}

int prom_call_method(uint32_t ihandle, const char *method, int nargs,
                     const uint64_t *in, int nrets, uint64_t *out)
{
    uint64_t flags = irq_save();
    uint64_t cin[8], cout[8];

    if (nargs > 6 || nrets > 7) {
        irq_restore(flags);
        return -1;
    }
    cin[0] = (uint64_t)method;
    cin[1] = ihandle;
    for (int i = 0; i < nargs; i++)
        cin[2 + i] = in[i];
    call("call-method", 2 + nargs, 1 + nrets, cin, cout);
    for (int i = 0; i < nrets; i++)
        out[i] = cout[1 + i];
    irq_restore(flags);
    return (int)cout[0];
}

static uint64_t cells64(const uint32_t *c)
{
    return (uint64_t)c[0] << 32 | c[1];
}

/* #address-cells and #size-cells are both 2 on sun4u. */
size_t prom_memory_available(struct prom_region_t *regions, size_t max)
{
    static uint32_t cells[PROM_MAX_REGIONS * 4];
    uint32_t mem = prom_finddevice("/memory");
    int len = prom_getprop(mem, "available", cells, sizeof cells);
    size_t count = 0;

    if (len <= 0)
        return 0;
    if ((size_t)len > sizeof cells)
        len = sizeof cells;
    for (int i = 0; i + 4 <= len / 4 && count < max; i += 4) {
        regions[count].base = cells64(&cells[i]);
        regions[count].size = cells64(&cells[i + 2]);
        count++;
    }
    return count;
}

static uint32_t find_cpu(uint32_t node)
{
    for (; node && node != UINT32_MAX; node = prom_peer(node)) {
        char type[16] = { 0 };
        uint32_t found;

        prom_getprop(node, "device_type", type, sizeof type - 1);
        if (strcmp(type, "cpu") == 0)
            return node;
        found = find_cpu(prom_child(node));
        if (found)
            return found;
    }
    return 0;
}

uint64_t prom_cpu_frequency(void)
{
    uint32_t cpu = find_cpu(prom_child(prom_peer(0)));
    uint32_t hz = 0;

    if (cpu)
        prom_getprop(cpu, "clock-frequency", &hz, sizeof hz);
    return hz;
}
