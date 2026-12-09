/* read sector 0 of cmd646 primary by bus dma, tests pci BARs and iommu */
/* QEMU: -drive file=disk.img,format=raw,if=ide,index=0 (see tools/mkdmatest.py) */
#include "dmatest.h"

#include <stdint.h>

#include "cpu.h"
#include "errno.h"
#include "iommu.h"
#include "kprintf.h"
#include "pci.h"
#include "task.h"
#include "timer.h"

#define PCI_VENDOR_CMD 0x1095
#define PCI_DEVICE_CMD646 0x0646

/* Command block (BAR0) registers. */
#define ATA_COUNT   2
#define ATA_LBA0    3
#define ATA_LBA1    4
#define ATA_LBA2    5
#define ATA_DEVICE  6
#define ATA_STATUS  7       /* read */
#define ATA_COMMAND 7       /* write */
#define ATA_FEATURE 1

#define ATA_ST_BSY  0x80
#define ATA_ST_DRDY 0x40
#define ATA_ST_DRQ  0x08
#define ATA_ST_ERR  0x01

#define ATA_CMD_READ_DMA 0xc8
#define ATA_DEV_LBA_MASTER 0xe0

/* Bus-master registers (BAR4), primary channel at +0. */
#define BM_COMMAND 0
#define BM_STATUS  2
#define BM_PRD     4

#define BM_CMD_START    0x01
#define BM_CMD_TO_MEM   0x08
#define BM_ST_ACTIVE    0x01
#define BM_ST_ERROR     0x02
#define BM_ST_INTERRUPT 0x04

/* CMD646 config registers holding the channel 0 interrupt latch (W1C). */
#define CMD646_CFR     0x50
#define CMD646_MRDMODE 0x71
#define CFR_INTR_CH0   0x04
#define MRDMODE_INTR_CH0 0x04

#define PRD_EOT 0x80000000u

static uint8_t pattern(unsigned i)
{
    return (uint8_t)(i * 7 + 3);
}

static int dma_done(uint8_t bm_status)
{
    return (bm_status & (BM_ST_INTERRUPT | BM_ST_ERROR)) || !(bm_status & BM_ST_ACTIVE);
}

static void dump(const uint8_t *p, unsigned n)
{
    for (unsigned i = 0; i < n; i += 16) {
        kprintf("  %03x:", i);
        for (unsigned j = 0; j < 16 && i + j < n; j++)
            kprintf(" %02x", p[i + j]);
        kprintf("\n");
    }
}

void dmatest_run(void)
{
    struct pci_dev_t *d = pci_find(PCI_VENDOR_CMD, PCI_DEVICE_CMD646, nullptr);
    uint64_t ata, bm;
    uint32_t *prd;
    uint8_t *buf;
    uint32_t prd_dma, buf_dma;
    uint8_t status, bm_status;
    unsigned match = 0;
    int err;

    if (!d) {
        kprintf("dmatest: no CMD646\n");
        return;
    }
    ata = d->bar_phys[0];
    bm = d->bar_phys[4];
    if (!ata || !bm) {
        kprintf("dmatest: CMD646 BARs not assigned (BAR0 %lx, BAR4 %lx)\n", ata, bm);
        return;
    }
    pci_enable(d, 1);

    phys_write8(ata + ATA_DEVICE, ATA_DEV_LBA_MASTER);
    udelay(1);              /* 400 ns for the status to be valid */
    status = phys_read8(ata + ATA_STATUS);
    if (status == 0xff || status == 0x00) {
        kprintf("dmatest: no drive on the primary channel (status %02x)\n", status);
        return;
    }
    err = POLL_UNTIL(!(phys_read8(ata + ATA_STATUS) & ATA_ST_BSY), 1000);
    if (err != E_OK) {
        kprintf("dmatest: drive stays busy (status %02x)\n", phys_read8(ata + ATA_STATUS));
        return;
    }

    prd = dma_alloc(8, &prd_dma);
    buf = dma_alloc(512, &buf_dma);
    if (!prd || !buf) {
        kprintf("dmatest: no DMA memory\n");
        if (prd)
            dma_free(prd, 8);
        return;
    }
    for (unsigned i = 0; i < 512; i++)
        buf[i] = 0xee;      /* so a DMA that never happened shows */

    /* One PRD entry, little-endian: address, then byte count | end of table. */
    prd[0] = __builtin_bswap32(buf_dma);
    prd[1] = __builtin_bswap32(PRD_EOT | 512);
    __asm__ volatile("membar #Sync" : : : "memory");

    phys_write8(bm + BM_COMMAND, 0);
    phys_write8(bm + BM_STATUS, BM_ST_ERROR | BM_ST_INTERRUPT);
    phys_write32_le(bm + BM_PRD, prd_dma);

    phys_write8(ata + ATA_FEATURE, 0);
    phys_write8(ata + ATA_COUNT, 1);
    phys_write8(ata + ATA_LBA0, 0);
    phys_write8(ata + ATA_LBA1, 0);
    phys_write8(ata + ATA_LBA2, 0);
    phys_write8(ata + ATA_DEVICE, ATA_DEV_LBA_MASTER);
    phys_write8(ata + ATA_COMMAND, ATA_CMD_READ_DMA);
    phys_write8(bm + BM_COMMAND, BM_CMD_TO_MEM);
    phys_write8(bm + BM_COMMAND, BM_CMD_TO_MEM | BM_CMD_START);

    /*
     * Done when the engine stops (ACTIVE clears) or flags an interrupt or
     * error. QEMU's CMD646 never sets INTERRUPT here: it latches the
     * interrupt only in the CFR/MRDMODE config bits.
     */
    err = POLL_UNTIL(dma_done(phys_read8(bm + BM_STATUS)), 2000);
    bm_status = phys_read8(bm + BM_STATUS);
    phys_write8(bm + BM_COMMAND, 0);
    status = phys_read8(ata + ATA_STATUS);     /* also drops the drive's INTRQ */
    phys_write8(bm + BM_STATUS, BM_ST_ERROR | BM_ST_INTERRUPT);
    pci_cfg_write8(d, CMD646_CFR, pci_cfg_read8(d, CMD646_CFR) | CFR_INTR_CH0);
    pci_cfg_write8(d, CMD646_MRDMODE, pci_cfg_read8(d, CMD646_MRDMODE) | MRDMODE_INTR_CH0);
    pci_dma_sync(d);

    kprintf("dmatest: PRD at dvma %x, buffer at dvma %x\n", prd_dma, buf_dma);
    if (err != E_OK || (bm_status & BM_ST_ERROR) || (status & ATA_ST_ERR)) {
        kprintf("dmatest: failed: %s, bus-master status %02x, drive status %02x\n",
                err != E_OK ? "timed out" : "error", bm_status, status);
    } else {
        for (unsigned i = 0; i < 512; i++)
            match += buf[i] == pattern(i);
        kprintf("dmatest: read sector 0 by DMA (bus-master status %02x, drive %02x)\n",
                bm_status, status);
        dump(buf, 64);
        if (match == 512)
            kprintf("dmatest: all 512 bytes match the test pattern: PASS\n");
        else
            kprintf("dmatest: %u of 512 bytes match the test pattern%s\n", match,
                    buf[0] == 0xee && buf[511] == 0xee ? " (buffer untouched: no DMA)" : "");
    }
    dma_free(buf, 512);
    dma_free(prd, 8);
}
