#include "console.h"
#include "driver.h"
#include "fbcon.h"
#include "input.h"
#include "iommu.h"
#include "cpu.h"
#include "dev.h"
#include "errno.h"
#include "kprintf.h"
#include "mmu.h"
#include "obp.h"
#include "payload.h"
#include "pci.h"
#include "pmm.h"
#include "queue.h"
#include "sched.h"
#include "shell.h"
#include "sync.h"
#include "task.h"
#include "timer.h"
#include "trap.h"
#include "work.h"

void kmain(void);

extern const struct driver_t __drivers_start[], __drivers_end[];

/* printed before each step, so a hang names the step it's in */
static void stage(const char *what)
{
    kprintf("boot: %s\n", what);
}

void drivers_init(void)
{
    for (const struct driver_t *d = __drivers_start; d < __drivers_end; d++) {
        kprintf("boot: driver %s\n", d->name);
        int err = d->init();

        if (err == E_NODEV)
            kprintf("%s: not present\n", d->name);
        else if (err != E_OK)
            kprintf("%s: init failed (%d)\n", d->name, err);
    }
}

static struct queue_t demo_queue;
static uint64_t demo_storage[4];
static struct semaphore_t demo_done;

static void producer(void *arg)
{
    for (uint64_t i = 1; i <= 5; i++) {
        queue_send(&demo_queue, &i, WAIT_FOREVER);
        task_sleep_ms(100);
    }
    semaphore_signal(&demo_done);
}

static void consumer(void *arg)
{
    uint64_t item;

    while (queue_receive(&demo_queue, &item, 1000) == E_OK)
        kprintf("consumer: got %lu at %lu ms\n", item, timer_uptime_ms());
    kprintf("consumer: queue idle for a second, exiting\n");
    semaphore_signal(&demo_done);
}

static void spinner(void *arg)
{
    uint64_t next = timer_ticks();

    for (int i = 0; i < 3; i++) {
        next += TIMER_HZ / 2;
        task_sleep_until(next);
        kprintf("%s: tick %lu\n", (const char *)arg, timer_ticks());
    }
}

static void boot_banner(void)
{
    extern char _kernel_start[], _kernel_end[], _image_end[];
    char model[80] = { 0 }, ver[64] = { 0 }, out[96], in[96];

    if (prom_getprop(prom_finddevice("/"), "banner-name", model, sizeof model - 1) <= 0)
        prom_getprop(prom_finddevice("/"), "name", model, sizeof model - 1);
    prom_getprop(prom_finddevice("/openprom"), "version", ver, sizeof ver - 1);
    dev_path(prom_stdout_package(), out, sizeof out);
    dev_path(prom_stdin_package(), in, sizeof in);
    kprintf("\nu5: %s, %s\n", model, ver);
    kprintf("u5: image %p-%p (payload to %p), args \"%s\"%s\n",
            (void *)_kernel_start, (void *)_kernel_end, (void *)_image_end,
            kbootargs(), kverbose() ? ", verbose" : "");
    kprintf("u5: out %s\nu5: in  %s\n", out, in);
}

void kmain(void)
{
    prom_init();
    klog_init();
    boot_banner();

    stage("mmu");
    mmu_init();
    stage("trap");
    trap_init();
    stage("pmm");
    pmm_init();
    stage("payload");
    payload_init();
    stage("sched");
    sched_init();
    stage("timer");
    timer_init();
    stage("irq");
    irq_enable();
    work_init_system();
    input_init();
    console_init();

    queue_init(&demo_queue, demo_storage, sizeof demo_storage[0], 4);
    task_create("producer", producer, nullptr, TASK_PRIORITY_NORMAL);
    task_create("consumer", consumer, nullptr, TASK_PRIORITY_NORMAL);
    task_create("spinner", spinner, "spinner", TASK_PRIORITY_NORMAL);

    stage("pci");
    pci_init();
    stage("iommu");
    iommu_init();
    drivers_init();
    stage("fbcon");
    fbcon_init();
    console_start();

    semaphore_wait(&demo_done, WAIT_FOREVER);
    semaphore_wait(&demo_done, WAIT_FOREVER);
    kprintf("u5: self-test done, %zu KiB free, uptime %lu ms\n",
            pmm_free_count() * PAGE_SIZE >> 10, timer_uptime_ms());
    stage("shell");
    shell_start();
    task_exit();
}
