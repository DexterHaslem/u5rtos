#include "irq.h"

#include <stdint.h>

#include "cpu.h"
#include "errno.h"
#include "kprintf.h"
#include "timer.h"

/* sabre's registers on the ultra 5 (pci@1f,0 "reg" entry 0). */
#define SABRE_BASE         0x1fe00000000UL
#define SABRE_IMAP_A_SLOT0 0x0c00
#define SABRE_IMAP_B_SLOT0 0x0c20
#define SABRE_IMAP_OBIO    0x1000
#define SABRE_ICLR_SLOT    0x1400
#define SABRE_ICLR_OBIO    0x1800

#define IMAP_V        (1UL << 31)
#define IMAP_TID_MASK (0x1fUL << 26) /* target cpu: upa mid 0, the only one */
#define ICLR_IDLE     0

#define INTR_BUSY  0x20
#define INTR_DATA0 0x40

#define SOFTINT_TICK 1UL

#define IRQ_ACTIONS 32

struct irq_action_t {
    void (*handler)(void *ctx);
    void *ctx;
    struct irq_action_t *next;
};

static struct irq_action_t actions[IRQ_ACTIONS];
static struct irq_action_t *chain[IRQ_INO_COUNT];
static unsigned masked[IRQ_INO_COUNT];
static uint64_t counts[IRQ_INO_COUNT];
static unsigned depth;
static unsigned held;

static uint64_t imap_reg(unsigned ino)
{
    if (ino < 0x20) {
        uint64_t base = ino & 0x10 ? SABRE_IMAP_B_SLOT0 : SABRE_IMAP_A_SLOT0;

        return SABRE_BASE + base + ((ino & 0x0c) >> 2) * 8;
    }
    return SABRE_BASE + SABRE_IMAP_OBIO + (ino & 0x1f) * 8;
}

static uint64_t iclr_reg(unsigned ino)
{
    uint64_t base = ino & 0x20 ? SABRE_ICLR_OBIO : SABRE_ICLR_SLOT;

    return SABRE_BASE + base + (ino & 0x1f) * 8;
}

static void update_imap(unsigned ino)
{
    uint64_t reg = imap_reg(ino);
    uint64_t imap = phys_read64(reg);
    int used = 0, off = held != 0;

    for (unsigned i = 0; i < IRQ_INO_COUNT; i++) {
        if (imap_reg(i) != reg)
            continue;
        used |= chain[i] != nullptr;
        off |= chain[i] && masked[i];
    }
    if (used && !off)
        imap = (imap & ~IMAP_TID_MASK) | IMAP_V;
    else
        imap &= ~IMAP_V;
    phys_write64(reg, imap);
}

int irq_register(unsigned ino, void (*handler)(void *ctx), void *ctx)
{
    struct irq_action_t *a = nullptr, **link;
    uint64_t flags;

    if (ino >= IRQ_INO_COUNT || !handler)
        return E_INVAL;

    flags = irq_save();
    for (link = &chain[ino]; *link; link = &(*link)->next) {
        if ((*link)->handler == handler && (*link)->ctx == ctx) {
            irq_restore(flags);
            return E_BUSY;
        }
    }
    for (unsigned i = 0; i < IRQ_ACTIONS && !a; i++)
        if (!actions[i].handler)
            a = &actions[i];
    if (!a) {
        irq_restore(flags);
        return E_NOMEM;
    }
    *a = (struct irq_action_t){ handler, ctx, nullptr };
    if (!chain[ino])
        phys_write64(iclr_reg(ino), ICLR_IDLE);
    *link = a;
    update_imap(ino);
    irq_restore(flags);
    return E_OK;
}

void irq_unregister(unsigned ino, void (*handler)(void *ctx), void *ctx)
{
    uint64_t flags;

    if (ino >= IRQ_INO_COUNT)
        return;
    flags = irq_save();
    for (struct irq_action_t **link = &chain[ino]; *link; link = &(*link)->next) {
        struct irq_action_t *a = *link;

        if (a->handler != handler || a->ctx != ctx)
            continue;
        *link = a->next;
        *a = (struct irq_action_t){ };
        break;
    }
    if (!chain[ino])
        masked[ino] = 0;
    update_imap(ino);
    irq_restore(flags);
}

void irq_mask(unsigned ino)
{
    uint64_t flags;

    if (ino >= IRQ_INO_COUNT)
        return;
    flags = irq_save();
    masked[ino]++;
    update_imap(ino);
    irq_restore(flags);
}

void irq_unmask(unsigned ino)
{
    uint64_t flags;

    if (ino >= IRQ_INO_COUNT)
        return;
    flags = irq_save();
    if (masked[ino] && --masked[ino] == 0 && chain[ino])
        phys_write64(iclr_reg(ino), ICLR_IDLE);
    update_imap(ino);
    irq_restore(flags);
}

void irq_hold(void)
{
    if (held++)
        return;
    for (unsigned ino = 0; ino < IRQ_INO_COUNT; ino++)
        if (chain[ino])
            update_imap(ino);
    if (ASI_READ(0, ASI_INTR_RECEIVE) & INTR_BUSY)
        irq_vector();
}

void irq_shutdown(void)
{
    held = 1;
    for (unsigned ino = 0; ino < IRQ_INO_COUNT; ino++)
        if (chain[ino])
            update_imap(ino);
    held = 0;
}

void irq_release(void)
{
    if (--held)
        return;
    for (unsigned ino = 0; ino < IRQ_INO_COUNT; ino++)
        if (chain[ino])
            update_imap(ino);
}

int irq_in_handler(void)
{
    return depth != 0;
}

void irq_vector(void)
{
    uint64_t data;
    unsigned ino;

    if (!(ASI_READ(0, ASI_INTR_RECEIVE) & INTR_BUSY))
        return;
    data = ASI_READ(INTR_DATA0, ASI_INTR_R);
    ASI_WRITE(0, ASI_INTR_RECEIVE, 0);

    ino = (unsigned)data & (IRQ_INO_COUNT - 1);
    counts[ino]++;
    depth++;
    if (chain[ino] && !masked[ino]) {
        for (struct irq_action_t *a = chain[ino]; a; a = a->next)
            a->handler(a->ctx);
        phys_write64(iclr_reg(ino), ICLR_IDLE);
    } else if (!chain[ino]) {
        kprintf("irq: unhandled vector %lx\n", data);
    }
    depth--;
}

void irq_softint(unsigned level)
{
    uint64_t softint;

    __asm__ volatile("rd %%softint, %0" : "=r"(softint));
    __asm__ volatile("wr %0, 0, %%clear_softint" : : "r"(softint));

    depth++;
    if (softint & SOFTINT_TICK)
        timer_interrupt();
    else
        kprintf("irq: softint level %u (%lx)\n", level, softint);
    depth--;
}

uint64_t irq_count(unsigned ino)
{
    return ino < IRQ_INO_COUNT ? counts[ino] : 0;
}

void irq_print(void)
{
    for (unsigned ino = 0; ino < IRQ_INO_COUNT; ino++) {
        unsigned n = 0;

        if (!chain[ino] && !counts[ino])
            continue;
        for (struct irq_action_t *a = chain[ino]; a; a = a->next)
            n++;
        kprintf("  INO %02x  %10lu  %u handler%s%s  imap %lx\n", ino, counts[ino], n,
                n == 1 ? "" : "s", masked[ino] ? ", masked" : "",
                phys_read64(imap_reg(ino)));
    }
}
