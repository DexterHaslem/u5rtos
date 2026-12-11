#include "dmatest.h"

#include <stdint.h>

#include "blk.h"
#include "errno.h"
#include "kmalloc.h"
#include "kprintf.h"

static uint8_t pattern(unsigned i)
{
    return (uint8_t)(i * 7 + 3);
}

void dmatest_run(void)
{
    struct blk_dev_t *hda = blk_find("hda");
    uint8_t *buf;
    unsigned match = 0;
    int err;

    if (!hda) {
        kprintf("dmatest: no hda (attach tools/mkdmatest.py's image as index 0)\n");
        return;
    }
    buf = kmalloc(512);
    if (!buf)
        return;
    for (unsigned i = 0; i < 512; i++)
        buf[i] = 0xee;      /* so a dma that never happened shows */
    err = blk_read(hda, 0, 1, buf);
    if (err != E_OK) {
        kprintf("dmatest: read failed (%d)\n", err);
    } else {
        for (unsigned i = 0; i < 512; i++)
            match += buf[i] == pattern(i);
        if (match == 512)
            kprintf("dmatest: all 512 bytes match the test pattern: PASS\n");
        else
            kprintf("dmatest: %u of 512 bytes match the test pattern%s\n", match,
                    buf[0] == 0xee && buf[511] == 0xee ? " (buffer untouched: no DMA)" : "");
    }
    kfree(buf);
}
