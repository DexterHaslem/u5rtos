#include "ide.h"

#include <stdint.h>

#include "blk.h"
#include "cpu.h"
#include "driver.h"
#include "errno.h"
#include "iommu.h"
#include "irq.h"
#include "kmalloc.h"
#include "kprintf.h"
#include "lib.h"
#include "obp.h"
#include "pci.h"
#include "sync.h"
#include "task.h"
#include "timer.h"

#define PCI_VENDOR_CMD    0x1095
#define PCI_DEVICE_CMD646 0x0646

/* command block registers (bar0 primary, bar2 secondary). */
#define ATA_DATA    0       /* 16-bit */
#define ATA_ERROR   1       /* read */
#define ATA_FEATURE 1       /* write */
#define ATA_COUNT   2
#define ATA_LBA0    3
#define ATA_LBA1    4
#define ATA_LBA2    5
#define ATA_DEVICE  6
#define ATA_STATUS  7       /* read; reading it drops the drive's intrq */
#define ATA_COMMAND 7       /* write */

/* control block (bar1 primary, bar3 secondary): 4 bytes, the register at +2. */
#define ATA_ALTSTATUS 2     /* read; does not touch intrq */
#define ATA_DEVCTL    2     /* write */

#define ST_BSY  0x80
#define ST_DRDY 0x40
#define ST_DF   0x20
#define ST_DRQ  0x08
#define ST_ERR  0x01

#define DEVCTL_NIEN 0x02    /* drive's intrq off */
#define DEVCTL_SRST 0x04

#define DEV_LBA 0xe0        /* lba mode, plus the two obsolete always-one bits */

#define CMD_READ_DMA        0xc8
#define CMD_READ_DMA_EXT    0x25
#define CMD_WRITE_DMA       0xca
#define CMD_WRITE_DMA_EXT   0x35
#define CMD_IDENTIFY        0xec
#define CMD_IDENTIFY_PACKET 0xa1

/* atapi devices leave this in lba1/lba2 when identify aborts. */
#define ATAPI_SIG_LBA1 0x14
#define ATAPI_SIG_LBA2 0xeb

/* bus-master registers (bar4): primary at +0, secondary at +8. */
#define BM_COMMAND 0
#define BM_STATUS  2
#define BM_PRD     4        /* 32-bit, little-endian */
#define BM_MRDMODE 1        /* cmd646: the mrdmode config register, mirrored */

#define BM_CMD_START  0x01
#define BM_CMD_TO_MEM 0x08  /* device to memory (a read) */

#define BM_ST_ACTIVE    0x01
#define BM_ST_ERROR     0x02    /* write 1 to clear */
#define BM_ST_INTERRUPT 0x04    /* write 1 to clear; qemu never sets it */
#define BM_ST_DMA_CAP   0x60    /* drive 0/1 dma capable, read/write */

#define CMD646_CFR       0x50
#define CMD646_CNTRL     0x51
#define CMD646_ARTTIM23  0x57
#define CFR_INTR_CH0     0x04
#define CNTRL_EN_CH1     0x08   /* the primary channel is always on */
#define ARTTIM23_INTR_CH1 0x10
#define MRDMODE_BLK_CH0  0x10   /* interrupt blocked, per channel */
#define MRDMODE_BLK_CH1  0x20

#define PRD_EOT 0x80000000u
#define PRD_MAX 4

#define SECTOR 512
#define BOUNCE_BYTES (64 * 1024)
#define MAX_SECTORS (BOUNCE_BYTES / SECTOR)     /* per ata command */
#define LBA28_LIMIT (1UL << 28)

#define TIMEOUT_IO_MS       15000   /* a drive may have to spin up */
#define TIMEOUT_IDENTIFY_MS 3000
#define TIMEOUT_READY_MS    2000
#define TIMEOUT_RESET_MS    5000

struct ide_channel_t;

struct ide_drive_t {
    struct blk_dev_t blk;
    struct ide_channel_t *ch;
    unsigned unit;              /* 0 master, 1 slave */
    int lba48;
    int present;
    uint16_t idw[11];           /* identify words in id_words[], for ideregs */
};

struct ide_ctrl_t;

struct ide_channel_t {
    struct ide_ctrl_t *ctrl;
    unsigned index;             /* 0 primary, 1 secondary */
    int enabled;
    uint64_t cmd, ctl, bm;      /* physical bases */
    struct mutex_t lock;        /* one command at a time per channel */
    struct semaphore_t done;    /* signalled by the handler */
    struct ide_drive_t drive[2];
    unsigned disks;             /* registered as block devices */
    uint32_t *prd;
    uint32_t prd_dma;
    uint8_t *buf;               /* bounce buffer, bounce_bytes */
    uint32_t buf_dma;
    volatile int busy;
    int dma;
    uint8_t status, bm_status;
    uint64_t commands, irqs, lost, errors, timeouts;
};

struct ide_ctrl_t {
    struct pci_dev_t *pci;
    uint64_t bm_base;
    unsigned ino;
    int use_irq;
    uint64_t spurious;
    struct ide_channel_t ch[2];
};

static struct ide_ctrl_t *ctrl;

static uint8_t altstatus(struct ide_channel_t *ch)
{
    return phys_read8(ch->ctl + ATA_ALTSTATUS);
}

static void clear_latch(struct ide_channel_t *ch)
{
    struct pci_dev_t *d = ch->ctrl->pci;

    if (ch->index == 0)
        pci_cfg_write8(d, CMD646_CFR, pci_cfg_read8(d, CMD646_CFR) | CFR_INTR_CH0);
    else
        pci_cfg_write8(d, CMD646_ARTTIM23,
                       pci_cfg_read8(d, CMD646_ARTTIM23) | ARTTIM23_INTR_CH1);
}

static void finish(struct ide_channel_t *ch)
{
    assert_irqs_off();
    ch->bm_status = phys_read8(ch->bm + BM_STATUS);
    if (ch->dma)
        phys_write8(ch->bm + BM_COMMAND, 0);
    ch->status = phys_read8(ch->cmd + ATA_STATUS);
    phys_write8(ch->bm + BM_STATUS,
                (ch->bm_status & BM_ST_DMA_CAP) | BM_ST_ERROR | BM_ST_INTERRUPT);
    clear_latch(ch);
    ch->busy = 0;
}

static void ide_interrupt(void *ctx)
{
    struct ide_ctrl_t *c = ctx;
    int handled = 0;

    pci_dma_sync(c->pci);
    for (unsigned i = 0; i < 2; i++) {
        struct ide_channel_t *ch = &c->ch[i];

        if (!ch->enabled)
            continue;
        if (ch->busy) {
            if (altstatus(ch) & ST_BSY)
                continue;
            ch->irqs++;
            finish(ch);
            semaphore_signal(&ch->done);
            handled = 1;
        } else {
            (void)phys_read8(ch->cmd + ATA_STATUS);
            clear_latch(ch);
        }
    }
    if (!handled)
        c->spurious++;
}

static int hw_done(struct ide_channel_t *ch)
{
    uint8_t s = altstatus(ch);
    uint8_t bm;

    if (s & ST_BSY)
        return 0;
    if (!ch->dma || (s & (ST_ERR | ST_DF)))
        return 1;
    bm = phys_read8(ch->bm + BM_STATUS);
    return !(bm & BM_ST_ACTIVE) || (bm & (BM_ST_ERROR | BM_ST_INTERRUPT));
}

static int wait_clear(struct ide_channel_t *ch, uint8_t mask, uint64_t timeout_ms)
{
    if (POLL_UNTIL_SPIN(!(altstatus(ch) & mask), 100) == E_OK)
        return E_OK;
    return POLL_UNTIL(!(altstatus(ch) & mask), timeout_ms);
}

static void set_devctl(struct ide_channel_t *ch)
{
    phys_write8(ch->ctl + ATA_DEVCTL, ch->ctrl->use_irq ? 0 : DEVCTL_NIEN);
}

static int reset_channel(struct ide_channel_t *ch)
{
    uint64_t flags = irq_save();
    int err;

    phys_write8(ch->bm + BM_COMMAND, 0);
    ch->busy = 0;
    irq_restore(flags);

    phys_write8(ch->ctl + ATA_DEVCTL, DEVCTL_NIEN | DEVCTL_SRST);
    udelay(10);
    phys_write8(ch->ctl + ATA_DEVCTL, DEVCTL_NIEN);
    task_sleep_ms(10);
    err = POLL_UNTIL(!(altstatus(ch) & ST_BSY), TIMEOUT_RESET_MS);

    flags = irq_save();
    (void)phys_read8(ch->cmd + ATA_STATUS);
    phys_write8(ch->bm + BM_STATUS, BM_ST_ERROR | BM_ST_INTERRUPT |
                (phys_read8(ch->bm + BM_STATUS) & BM_ST_DMA_CAP));
    clear_latch(ch);
    irq_restore(flags);
    while (semaphore_wait(&ch->done, 0) == E_OK)
        ;
    set_devctl(ch);
    return err;
}

static int wait_done(struct ide_channel_t *ch, uint64_t timeout_ms)
{
    struct ide_ctrl_t *c = ch->ctrl;
    uint64_t flags;
    int err;

    if (c->use_irq) {
        if (semaphore_wait(&ch->done, timeout_ms) == E_OK)
            return E_OK;
    } else {
        udelay(1);      /* bsy is valid 400 ns after the command */
        if (POLL_UNTIL_SPIN(hw_done(ch), 1000) != E_OK)
            POLL_UNTIL(hw_done(ch), timeout_ms);
    }

    flags = irq_save();
    err = E_OK;
    if (ch->busy) {
        if (hw_done(ch)) {
            finish(ch);
            if (c->use_irq)
                ch->lost++;
        } else {
            err = E_TIMEOUT;
        }
    }
    irq_restore(flags);
    if (c->use_irq)
        while (semaphore_wait(&ch->done, 0) == E_OK)
            ;
    return err;
}

struct ata_cmd_t {
    uint8_t command;
    uint64_t lba;
    unsigned count;             /* sectors */
    int ext;                    /* 48-bit register layout */
    int dma;
    int to_mem;                 /* dma direction: a read */
};

static void build_prd(struct ide_channel_t *ch, unsigned bytes)
{
    uint32_t addr = ch->buf_dma;
    unsigned n = 0;

    while (bytes && n < PRD_MAX) {
        uint32_t room = 0x10000 - (addr & 0xffff);
        uint32_t len = bytes < room ? bytes : room;

        ch->prd[2 * n] = __builtin_bswap32(addr);
        ch->prd[2 * n + 1] = __builtin_bswap32(len & 0xffff);  /* 0 is 64 kib */
        addr += len;
        bytes -= len;
        n++;
    }
    ch->prd[2 * n - 1] |= __builtin_bswap32(PRD_EOT);
    __asm__ volatile("membar #Sync" : : : "memory");
}

static int run_command(struct ide_drive_t *dr, const struct ata_cmd_t *a,
                       uint64_t timeout_ms)
{
    struct ide_channel_t *ch = dr->ch;
    uint8_t dev = DEV_LBA | dr->unit << 4;
    uint64_t flags;
    int err;

    phys_write8(ch->cmd + ATA_DEVICE, dev);
    udelay(1);
    if (wait_clear(ch, ST_BSY | ST_DRQ, TIMEOUT_READY_MS) != E_OK) {
        ch->timeouts++;
        reset_channel(ch);
        if (wait_clear(ch, ST_BSY | ST_DRQ, TIMEOUT_READY_MS) != E_OK)
            return E_TIMEOUT;
        phys_write8(ch->cmd + ATA_DEVICE, dev);
        udelay(1);
    }

    if (a->dma) {
        build_prd(ch, a->count * SECTOR);
        phys_write8(ch->bm + BM_COMMAND, 0);
        phys_write8(ch->bm + BM_STATUS, (phys_read8(ch->bm + BM_STATUS) & BM_ST_DMA_CAP) |
                    BM_ST_ERROR | BM_ST_INTERRUPT);
        phys_write32_le(ch->bm + BM_PRD, ch->prd_dma);
    }

    if (a->ext) {
        /* high bytes first: each register is a two-deep fifo. */
        phys_write8(ch->cmd + ATA_FEATURE, 0);
        phys_write8(ch->cmd + ATA_COUNT, (uint8_t)(a->count >> 8));
        phys_write8(ch->cmd + ATA_LBA0, (uint8_t)(a->lba >> 24));
        phys_write8(ch->cmd + ATA_LBA1, (uint8_t)(a->lba >> 32));
        phys_write8(ch->cmd + ATA_LBA2, (uint8_t)(a->lba >> 40));
    } else {
        dev |= (a->lba >> 24) & 0x0f;
    }
    phys_write8(ch->cmd + ATA_FEATURE, 0);
    phys_write8(ch->cmd + ATA_COUNT, (uint8_t)a->count);     /* 0 is 256 (65536) */
    phys_write8(ch->cmd + ATA_LBA0, (uint8_t)a->lba);
    phys_write8(ch->cmd + ATA_LBA1, (uint8_t)(a->lba >> 8));
    phys_write8(ch->cmd + ATA_LBA2, (uint8_t)(a->lba >> 16));
    phys_write8(ch->cmd + ATA_DEVICE, dev);

    while (semaphore_wait(&ch->done, 0) == E_OK)
        ;
    flags = irq_save();
    ch->busy = 1;
    ch->dma = a->dma;
    ch->commands++;
    phys_write8(ch->cmd + ATA_COMMAND, a->command);
    if (a->dma) {
        uint8_t dir = a->to_mem ? BM_CMD_TO_MEM : 0;

        phys_write8(ch->bm + BM_COMMAND, dir);
        phys_write8(ch->bm + BM_COMMAND, dir | BM_CMD_START);
    }
    irq_restore(flags);

    err = wait_done(ch, timeout_ms);
    if (err != E_OK) {
        ch->timeouts++;
        reset_channel(ch);
        return err;
    }
    if ((ch->status & (ST_ERR | ST_DF)) || (a->dma && (ch->bm_status & BM_ST_ERROR)) ||
        (a->dma && (ch->status & ST_DRQ))) {
        ch->errors++;
        return E_IO;
    }
    return E_OK;
}

static int ide_rw(struct blk_dev_t *blk, uint64_t lba, unsigned count, uint8_t *buf,
                  int write)
{
    struct ide_drive_t *dr = blk->priv;
    struct ide_channel_t *ch = dr->ch;
    int err = E_OK;

    mutex_lock(&ch->lock);
    while (count) {
        unsigned n = count < MAX_SECTORS ? count : MAX_SECTORS;
        struct ata_cmd_t a = {
            .lba = lba, .count = n, .dma = 1, .to_mem = !write,
            .ext = lba + n > LBA28_LIMIT,
        };

        a.command = write ? (a.ext ? CMD_WRITE_DMA_EXT : CMD_WRITE_DMA)
                          : (a.ext ? CMD_READ_DMA_EXT : CMD_READ_DMA);
        if (write)
            memcpy(ch->buf, buf, n * SECTOR);
        err = run_command(dr, &a, TIMEOUT_IO_MS);
        if (err != E_OK) {
            kprintf("%s: %s of %u at %lu failed: %s, status %02x, error %02x, "
                    "bus-master %02x\n", blk->name, write ? "write" : "read", n, lba,
                    err == E_TIMEOUT ? "timed out" : "I/O error", ch->status,
                    phys_read8(ch->cmd + ATA_ERROR), ch->bm_status);
            break;
        }
        if (!write)
            memcpy(buf, ch->buf, n * SECTOR);
        lba += n;
        count -= n;
        buf += n * SECTOR;
    }
    mutex_unlock(&ch->lock);
    return err;
}

static int ide_read(struct blk_dev_t *blk, uint64_t lba, unsigned count, void *buf)
{
    return ide_rw(blk, lba, count, buf, 0);
}

static int ide_write(struct blk_dev_t *blk, uint64_t lba, unsigned count, const void *buf)
{
    return ide_rw(blk, lba, count, (uint8_t *)buf, 1);
}

static void ide_describe(struct blk_dev_t *blk, char *buf, unsigned len)
{
    struct ide_drive_t *dr = blk->priv;
    struct ide_ctrl_t *c = dr->ch->ctrl;

    if (c->use_irq)
        fmt_snprintf(buf, len, "%s %s, DMA, INO %x%s", dr->ch->index ? "secondary" : "primary",
                     dr->unit ? "slave" : "master", c->ino, dr->lba48 ? ", LBA48" : "");
    else
        fmt_snprintf(buf, len, "%s %s, DMA, polled%s", dr->ch->index ? "secondary" : "primary",
                     dr->unit ? "slave" : "master", dr->lba48 ? ", LBA48" : "");
}

static int identify(struct ide_drive_t *dr, uint8_t command, uint16_t *id)
{
    struct ide_channel_t *ch = dr->ch;
    struct ata_cmd_t a = { .command = command };
    int err = run_command(dr, &a, TIMEOUT_IDENTIFY_MS);

    if (err != E_OK)
        return err;
    if (!(ch->status & ST_DRQ))
        return E_IO;
    for (unsigned i = 0; i < 256; i++)
        id[i] = phys_read16_le(ch->cmd + ATA_DATA);
    return E_OK;
}

static const uint8_t id_words[11] = { 49, 53, 62, 63, 64, 65, 66, 67, 68, 88, 93 };
static uint8_t cfg_at_boot[0x30];   /* config 0x50..0x7f as obp left it */

/* an identify string: two characters per word, first one in the high byte. */
static void id_string(const uint16_t *id, unsigned first, unsigned words, char *out)
{
    unsigned n = 0;

    for (unsigned i = 0; i < words; i++) {
        out[n++] = (char)(id[first + i] >> 8);
        out[n++] = (char)(id[first + i] & 0xff);
    }
    while (n && (out[n - 1] == ' ' || out[n - 1] == '\0'))
        n--;
    out[n] = '\0';
}

static int atapi_signature(struct ide_channel_t *ch)
{
    return phys_read8(ch->cmd + ATA_LBA1) == ATAPI_SIG_LBA1 &&
           phys_read8(ch->cmd + ATA_LBA2) == ATAPI_SIG_LBA2;
}

static int unit_answers(struct ide_channel_t *ch, unsigned unit)
{
    uint8_t s;

    phys_write8(ch->cmd + ATA_DEVICE, DEV_LBA | unit << 4);
    udelay(1);
    s = altstatus(ch);
    return (s != 0x00 && s != 0xff) || atapi_signature(ch);
}

static void probe_drive(struct ide_channel_t *ch, unsigned unit)
{
    static const char names[4][4] = { "hda", "hdb", "hdc", "hdd" };
    struct ide_drive_t *dr = &ch->drive[unit];
    uint16_t *id;
    int atapi, err;

    dr->ch = ch;
    dr->unit = unit;
    if (!unit_answers(ch, unit))
        return;
    atapi = atapi_signature(ch);

    id = kmalloc(512);
    if (!id)
        return;
    memcpy(dr->blk.name, names[ch->index * 2 + unit], 4);
    err = atapi ? E_IO : identify(dr, CMD_IDENTIFY, id);
    if (err == E_IO && (atapi || atapi_signature(ch))) {
        if (identify(dr, CMD_IDENTIFY_PACKET, id) == E_OK)
            id_string(id, 27, 20, dr->blk.model);
        kprintf("ide: %s: ATAPI device \"%s\" (CD-ROM?), not supported yet\n",
                dr->blk.name, dr->blk.model);
        goto out;
    }
    if (err != E_OK) {
        kdebug("ide: %s: no answer to IDENTIFY (%d, status %02x)\n", dr->blk.name, err,
               ch->status);
        goto out;
    }

    id_string(id, 27, 20, dr->blk.model);
    dr->present = 1;
    for (unsigned i = 0; i < sizeof id_words; i++)
        dr->idw[i] = id[id_words[i]];
    if (!(id[49] & (1 << 9)) || !(id[49] & (1 << 8))) {
        kprintf("ide: %s: \"%s\" lacks LBA or DMA, skipped\n", dr->blk.name, dr->blk.model);
        goto out;
    }
    dr->lba48 = (id[83] & (1 << 10)) != 0;
    if (dr->lba48)
        dr->blk.sectors = (uint64_t)id[100] | (uint64_t)id[101] << 16 |
                          (uint64_t)id[102] << 32 | (uint64_t)id[103] << 48;
    if (!dr->lba48 || !dr->blk.sectors)
        dr->blk.sectors = (uint64_t)id[60] | (uint64_t)id[61] << 16;
    if (!dr->lba48 && dr->blk.sectors > LBA28_LIMIT)
        dr->blk.sectors = LBA28_LIMIT;
    if (!dr->blk.sectors) {
        kprintf("ide: %s: \"%s\" reports no sectors, skipped\n", dr->blk.name, dr->blk.model);
        goto out;
    }
    dr->blk.sector_size = SECTOR;
    dr->blk.read = ide_read;
    dr->blk.write = ide_write;
    dr->blk.describe = ide_describe;
    dr->blk.priv = dr;
    ch->disks++;
    kprintf("ide: %s: \"%s\", %lu sectors (%lu MiB)%s\n", dr->blk.name, dr->blk.model,
            dr->blk.sectors, dr->blk.sectors >> 11, dr->lba48 ? ", LBA48" : "");
out:
    kfree(id);
}

static int probe_channel(struct ide_channel_t *ch)
{
    int any = 0;

    for (unsigned unit = 0; unit < 2; unit++)
        any |= unit_answers(ch, unit);
    if (!any)
        return 0;

    ch->prd = dma_alloc(PRD_MAX * 8, &ch->prd_dma);
    ch->buf = dma_alloc(BOUNCE_BYTES, &ch->buf_dma);
    if (!ch->prd || !ch->buf) {
        if (ch->buf)
            dma_free(ch->buf, BOUNCE_BYTES);
        if (ch->prd)
            dma_free(ch->prd, PRD_MAX * 8);
        ch->buf = nullptr;
        ch->prd = nullptr;
        kprintf("ide: %s channel: no DMA memory\n", ch->index ? "secondary" : "primary");
        return 0;
    }

    mutex_lock(&ch->lock);
    if (reset_channel(ch) != E_OK)
        kprintf("ide: %s channel stays busy after reset (status %02x)\n",
                ch->index ? "secondary" : "primary", altstatus(ch));
    probe_drive(ch, 0);
    probe_drive(ch, 1);
    mutex_unlock(&ch->lock);

    for (unsigned unit = 0; unit < 2; unit++)
        if (ch->drive[unit].blk.read)
            blk_register(&ch->drive[unit].blk);

    if (!ch->disks) {
        dma_free(ch->buf, BOUNCE_BYTES);
        dma_free(ch->prd, PRD_MAX * 8);
        ch->buf = nullptr;
        ch->prd = nullptr;
    }
    return (int)ch->disks;
}

static int want_poll(void)
{
    char args[128] = { 0 };
    uint32_t chosen = prom_finddevice("/chosen");

    prom_getprop(chosen, "bootargs", args, sizeof args - 1);
    for (const char *p = args; *p; p++)
        if (strncmp(p, "ide=poll", 8) == 0)
            return 1;
    return 0;
}

static int ide_init(void)
{
    struct pci_dev_t *d = pci_find(PCI_VENDOR_CMD, PCI_DEVICE_CMD646, nullptr);
    struct ide_ctrl_t *c;
    int disks = 0;

    if (!d)
        return E_NODEV;
    if (!d->bar_phys[0] || !d->bar_phys[1] || !d->bar_phys[4]) {
        kprintf("ide: CMD646 BARs not assigned (BAR0 %lx, BAR1 %lx, BAR4 %lx)\n",
                d->bar_phys[0], d->bar_phys[1], d->bar_phys[4]);
        return E_NODEV;
    }
    for (unsigned i = 0; i < sizeof cfg_at_boot; i++)
        cfg_at_boot[i] = pci_cfg_read8(d, 0x50 + i);
    c = kzalloc(sizeof *c);
    if (!c)
        return E_NOMEM;
    c->pci = d;
    c->bm_base = d->bar_phys[4];
    c->ino = d->ino;
    c->use_irq = d->has_ino && !want_poll();
    pci_enable(d, 1);

    for (unsigned i = 0; i < 2; i++) {
        struct ide_channel_t *ch = &c->ch[i];

        ch->ctrl = c;
        ch->index = i;
        ch->cmd = d->bar_phys[i * 2];
        ch->ctl = d->bar_phys[i * 2 + 1];
        ch->bm = c->bm_base + i * 8;
        semaphore_init(&ch->done, 0, 1);
        ch->enabled = ch->cmd && ch->ctl &&
                      (i == 0 || (pci_cfg_read8(d, CMD646_CNTRL) & CNTRL_EN_CH1));
        if (!ch->enabled)
            continue;
        phys_write8(ch->ctl + ATA_DEVCTL, DEVCTL_NIEN);
        phys_write8(ch->bm + BM_COMMAND, 0);
    }
    phys_write8(c->bm_base + BM_MRDMODE,
                phys_read8(c->bm_base + BM_MRDMODE) & ~(MRDMODE_BLK_CH0 | MRDMODE_BLK_CH1));

    if (c->use_irq) {
        int err = irq_register(c->ino, ide_interrupt, c);

        if (err != E_OK) {
            kprintf("ide: INO %x is taken (%d), polling instead\n", c->ino, err);
            c->use_irq = 0;
        }
    }
    ctrl = c;
    kprintf("ide: CMD646 at %02x:%02x.%u, %s\n", d->bus, d->dev, d->fn,
            c->use_irq ? "interrupts" : "polled");
    if (c->use_irq)
        kprintf("ide: INO %x\n", c->ino);

    for (unsigned i = 0; i < 2; i++)
        if (c->ch[i].enabled)
            disks += probe_channel(&c->ch[i]);
    if (!disks)
        kprintf("ide: no disks\n");
    return E_OK;
}

DRIVER(ide, ide_init);

void ide_print(void)
{
    struct ide_ctrl_t *c = ctrl;

    if (!c) {
        kprintf("ide: no controller\n");
        return;
    }
    if (c->use_irq)
        kprintf("ide: CMD646, INO %x, spurious interrupts %lu\n", c->ino, c->spurious);
    else
        kprintf("ide: CMD646, polled\n");
    for (unsigned i = 0; i < 2; i++) {
        struct ide_channel_t *ch = &c->ch[i];

        if (!ch->enabled) {
            kprintf("  %s: off\n", i ? "secondary" : "primary");
            continue;
        }
        kprintf("  %s: cmd %lx ctl %lx bm %lx, %u disk%s, status %02x\n",
                i ? "secondary" : "primary", ch->cmd, ch->ctl, ch->bm, ch->disks,
                ch->disks == 1 ? "" : "s", altstatus(ch));
        kprintf("    commands %lu, interrupts %lu, lost %lu, errors %lu, timeouts %lu\n",
                ch->commands, ch->irqs, ch->lost, ch->errors, ch->timeouts);
    }
}

void ide_regs(void)
{
    struct ide_ctrl_t *c = ctrl;

    if (!c) {
        kprintf("ide: no controller\n");
        return;
    }
    kprintf("CMD646 rev %02x, config 50..7f at boot / now:\n", c->pci->class_rev & 0xff);
    for (unsigned row = 0; row < sizeof cfg_at_boot; row += 8) {
        kprintf("  %02x:", 0x50 + row);
        for (unsigned i = 0; i < 8; i++)
            kprintf(" %02x", cfg_at_boot[row + i]);
        kprintf("  /");
        for (unsigned i = 0; i < 8; i++)
            kprintf(" %02x", pci_cfg_read8(c->pci, 0x50 + row + i));
        kprintf("\n");
    }
    kprintf("  bm: cmd0 %02x mrdmode %02x st0 %02x udidetcr0 %02x cmd1 %02x st1 %02x udidetcr1 %02x\n",
            phys_read8(c->bm_base + 0), phys_read8(c->bm_base + 1), phys_read8(c->bm_base + 2),
            phys_read8(c->bm_base + 3), phys_read8(c->bm_base + 8), phys_read8(c->bm_base + 10),
            phys_read8(c->bm_base + 11));
    for (unsigned i = 0; i < 2; i++)
        for (unsigned u = 0; u < 2; u++) {
            struct ide_drive_t *dr = &c->ch[i].drive[u];

            if (!dr->present)
                continue;
            kprintf("%s \"%s\" identify:", dr->blk.name, dr->blk.model);
            for (unsigned w = 0; w < sizeof id_words; w++)
                kprintf(" %u=%04x", id_words[w], dr->idw[w]);
            kprintf("\n");
        }
}
