#include "irq.h"

#include <stdint.h>

#include "cpu.h"
#include "errno.h"
#include "kprintf.h"
#include "timer.h"

/* Sabre's registers on the Ultra 5 (pci@1f,0 "reg" entry 0). */
#define SABRE_BASE         0x1fe00000000UL
#define SABRE_IMAP_A_SLOT0 0x0c00
#define SABRE_IMAP_B_SLOT0 0x0c20
#define SABRE_IMAP_OBIO    0x1000
#define SABRE_ICLR_SLOT    0x1400
#define SABRE_ICLR_OBIO    0x1800

#define IMAP_V        (1UL << 31)
#define IMAP_TID_MASK (0x1fUL << 26) /* target CPU: UPA MID 0, the only one */
#define ICLR_IDLE     0

/* ASI_INTR_RECEIVE / ASI_INTR_R */
#define INTR_BUSY  0x20
#define INTR_DATA0 0x40

#define SOFTINT_TICK 1UL

struct irq_slot_t {
    void (*handler)(void *ctx);
    void *ctx;
};

static struct irq_slot_t slots[IRQ_INO_COUNT];
static unsigned depth;
static unsigned held;

/* One IMAP per PCI slot, shared by its four INTx lines; one per onboard INO. */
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

int irq_register(unsigned ino, void (*handler)(void *ctx), void *ctx)
{
    uint64_t flags;

    if (ino >= IRQ_INO_COUNT || !handler)
        return E_INVAL;

    flags = irq_save();
    if (slots[ino].handler) {
        irq_restore(flags);
        return E_BUSY;
    }
    slots[ino] = (struct irq_slot_t){ handler, ctx };
    phys_write64(iclr_reg(ino), ICLR_IDLE);
    phys_write64(imap_reg(ino),
                 (phys_read64(imap_reg(ino)) & ~IMAP_TID_MASK) | IMAP_V);
    irq_restore(flags);
    return E_OK;
}

void irq_unregister(unsigned ino)
{
    uint64_t flags;

    if (ino >= IRQ_INO_COUNT)
        return;
    flags = irq_save();
    phys_write64(imap_reg(ino), phys_read64(imap_reg(ino)) & ~IMAP_V);
    slots[ino] = (struct irq_slot_t){ };
    irq_restore(flags);
}

static void set_valid(unsigned ino, int valid)
{
    uint64_t imap = phys_read64(imap_reg(ino));

    phys_write64(imap_reg(ino), valid ? imap | IMAP_V : imap & ~IMAP_V);
}

/*
 * Around OBP calls. Sabre keeps a held source pending in its ICLR and
 * sends it once the IMAP is valid again, so nothing is lost. A vector
 * that got to the CPU just before is handled here and now.
 */
void irq_hold(void)
{
    if (held++)
        return;
    for (unsigned ino = 0; ino < IRQ_INO_COUNT; ino++)
        if (slots[ino].handler)
            set_valid(ino, 0);
    if (ASI_READ(0, ASI_INTR_RECEIVE) & INTR_BUSY)
        irq_vector();
}

/* Before handing the machine back to OBP: every source off at Sabre. */
void irq_shutdown(void)
{
    for (unsigned ino = 0; ino < IRQ_INO_COUNT; ino++)
        if (slots[ino].handler)
            set_valid(ino, 0);
    held = 0;
}

void irq_release(void)
{
    if (--held)
        return;
    for (unsigned ino = 0; ino < IRQ_INO_COUNT; ino++)
        if (slots[ino].handler)
            set_valid(ino, 1);
}

int irq_in_handler(void)
{
    return depth != 0;
}

/*
 * Interrupt vector trap. The receive unit holds one vector until BUSY is
 * cleared; data word 0 is what Sabre sent, IGN << 6 | INO. The source
 * stays quiet until its ICLR goes back to idle, which happens only after
 * the handler, so a level-triggered device is not re-delivered mid-handler.
 */
void irq_vector(void)
{
    uint64_t data;
    unsigned ino;

    if (!(ASI_READ(0, ASI_INTR_RECEIVE) & INTR_BUSY))
        return;
    data = ASI_READ(INTR_DATA0, ASI_INTR_R);
    ASI_WRITE(0, ASI_INTR_RECEIVE, 0);

    ino = (unsigned)data & (IRQ_INO_COUNT - 1);
    depth++;
    if (slots[ino].handler) {
        slots[ino].handler(slots[ino].ctx);
        phys_write64(iclr_reg(ino), ICLR_IDLE);
    } else {
        /* Left pending in its ICLR, so it cannot come back. */
        kprintf("irq: unhandled vector %lx\n", data);
    }
    depth--;
}

/* Level 14 is the %tick_cmpr match; nothing else raises soft interrupts. */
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
