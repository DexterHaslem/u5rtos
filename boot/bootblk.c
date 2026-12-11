// disk boot block: obp loads it from sectors 1-15 to 0x4000 and calls it
// like a client program. it reads the kernel's raw sectors to their link
// address and enters the kernel the same way obp would.
#include <stdint.h>

typedef uint64_t cell;
typedef int (*cif_t)(cell *);

// filled in by tools/mkdisk.py
struct bootinfo {
    uint32_t magic, sector;
    uint64_t vaddr, filesz, memsz, entry;
};
struct bootinfo bootinfo = { .magic = 0x75356231 };     // "u5b1"

static cif_t cif;
static cell out;
static char path[256];

static cell call(const char *svc, int nin, cell a0, cell a1, cell a2, cell a3)
{
    cell a[] = { (cell)svc, nin, 1, a0, a1, a2, a3, -1 };
    if (svc[0] == 'c' && svc[1] == 'l' && svc[2] == 'o')
        a[2] = 0;
    if (cif(a) != 0)
        return -1;
    return a[3 + nin];
}

static int len(const char *s)
{
    int n = 0;
    while (s[n])
        n++;
    return n;
}

static void puts(const char *s)
{
    if (out)
        call("write", 3, out, (cell)s, len(s), 0);
}

static void fail(const char *why)
{
    puts(why);
    puts("\r\n");
    for (;;) {
        cell a[] = { (cell)"exit", 0, 0 };
        cif(a);
    }
}

__attribute__((section(".text.start")))
void _start(cell o0, cell o1, cell o2, cell o3, cif_t o4)
{
    struct bootinfo *bi = &bootinfo;
    cif = o4;

    cell chosen = call("finddevice", 1, (cell)"/chosen", 0, 0, 0);
    uint32_t h = 0;
    call("getprop", 4, chosen, (cell)"stdout", (cell)&h, sizeof h);
    out = h;
    call("getprop", 4, chosen, (cell)"bootpath", (cell)path, sizeof path - 1);
    puts("\r\nbootblk: ");
    puts(path);
    puts("\r\n");

    if (bi->sector == 0)
        fail("bootblk: no kernel (not written by mkdisk.py)");
    cell dev = call("open", 1, (cell)path, 0, 0, 0);
    if (dev == 0 || dev == (cell)-1)
        fail("bootblk: can't open boot device");

    cell base = bi->vaddr & ~(cell)8191;
    cell size = (bi->vaddr + bi->memsz - base + 8191) & ~(cell)8191;
    // claim ( virt size align -- base ): 3 in, 1 out
    if (call("claim", 3, base, size, 0, 0) != base)
        fail("bootblk: can't claim kernel memory");

    cell off = (cell)bi->sector * 512;
    if (call("seek", 3, dev, off >> 32, off & 0xffffffff, 0) == (cell)-1)
        fail("bootblk: seek failed");
    char *p = (char *)bi->vaddr;
    for (cell done = 0; done < bi->filesz; ) {
        cell n = bi->filesz - done;
        if (n > 65536)
            n = 65536;
        n = (n + 511) & ~(cell)511;
        if (call("read", 3, dev, (cell)(p + done), n, 0) != n)
            fail("bootblk: read failed");
        done += n;
    }
    cell cl[] = { (cell)"close", 1, 0, dev };
    cif(cl);

    for (cell i = bi->filesz; i < bi->memsz; i++)
        ((volatile char *)p)[i] = 0;
    for (cell i = 0; i < bi->memsz; i += 32)
        __asm__ volatile("flush %0" :: "r"(p + i) : "memory");

    ((void (*)(cell, cell, cell, cell, cif_t))bi->entry)(0, 0, 0, 0, cif);
    fail("bootblk: kernel returned");
}
