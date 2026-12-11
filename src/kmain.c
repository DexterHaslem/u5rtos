#include "console.h"
#include "driver.h"
#include "fbcon.h"
#include "input.h"
#include "iommu.h"
#include "cpu.h"
#include "errno.h"
#include "kprintf.h"
#include "mmu.h"
#include "obp.h"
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

void drivers_init(void)
{
    for (const struct driver_t *d = __drivers_start; d < __drivers_end; d++) {
        int err = d->init();

        if (err != E_OK)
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

void kmain(void)
{
    prom_init();
    klog_init();
    kprintf("\n[kmain0]: \n");

    mmu_init();
    trap_init();
    pmm_init();
    sched_init();
    timer_init();
    irq_enable();
    work_init_system();
    input_init();
    console_init();

    queue_init(&demo_queue, demo_storage, sizeof demo_storage[0], 4);
    task_create("producer", producer, nullptr, TASK_PRIORITY_NORMAL);
    task_create("consumer", consumer, nullptr, TASK_PRIORITY_NORMAL);
    task_create("spinner", spinner, "spinner", TASK_PRIORITY_NORMAL);

    pci_init();
    iommu_init();
    drivers_init();
    fbcon_init();
    console_start();

    semaphore_wait(&demo_done, WAIT_FOREVER);
    semaphore_wait(&demo_done, WAIT_FOREVER);
    kprintf("u5: self-test done, %zu KiB free, uptime %lu ms\n",
            pmm_free_count() * PAGE_SIZE >> 10, timer_uptime_ms());
    shell_start();
    task_exit();
}
