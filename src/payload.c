#include "payload.h"

#include "kmalloc.h"
#include "kprintf.h"
#include "lib.h"
#include "mmu.h"
#include "obp.h"

#define TAR_BLOCK 512

extern char __payload_start[], __payload_end[];

/* the payload isn't in the locked tlb entries, and its pages needn't be
   physically contiguous: read it page by page through the direct map */
static uint64_t *page_pa;
static uint64_t payload_size;
static struct payload_file_t *files;
static unsigned file_count;

static void raw_read(uint64_t off, void *buf, size_t len)
{
    uint64_t base = (uint64_t)__payload_start;
    char *out = buf;

    while (len) {
        uint64_t va = base + off;
        uint64_t in_page = va & (PAGE_SIZE - 1);
        size_t chunk = PAGE_SIZE - in_page;

        if (chunk > len)
            chunk = len;
        memcpy(out, phys_to_virt(page_pa[(va - (base & ~(PAGE_SIZE - 1))) / PAGE_SIZE] +
                                 in_page), chunk);
        out += chunk;
        off += chunk;
        len -= chunk;
    }
}

static uint64_t octal(const char *field, unsigned len)
{
    uint64_t value = 0;

    for (unsigned i = 0; i < len && field[i]; i++) {
        if (field[i] == ' ')
            continue;
        if (field[i] < '0' || field[i] > '7')
            return UINT64_MAX;
        value = value * 8 + (uint64_t)(field[i] - '0');
    }
    return value;
}

static int header_ok(const uint8_t *h)
{
    uint64_t sum = 0;

    for (unsigned i = 0; i < TAR_BLOCK; i++)
        sum += (i >= 148 && i < 156) ? ' ' : h[i];
    return octal((const char *)h + 148, 8) == sum;
}

static int all_zero(const uint8_t *h)
{
    for (unsigned i = 0; i < TAR_BLOCK; i++)
        if (h[i])
            return 0;
    return 1;
}

/* 1-8 chars, optional dot and 1-3 more, no '/': what mkpayload.py writes */
static int name_ok(const char *name)
{
    unsigned base = 0, ext = 0, dot = 0;

    for (const char *c = name; *c; c++) {
        if (*c == '/' || *c == ' ' || *c < 0x20 || (*c >= 'a' && *c <= 'z'))
            return 0;
        if (*c == '.') {
            if (dot++)
                return 0;
        } else if (dot)
            ext++;
        else
            base++;
    }
    return base >= 1 && base <= 8 && ext <= 3 && (!dot || ext);
}

/* walks the archive; with out null it only counts */
static unsigned scan(struct payload_file_t *out, unsigned max)
{
    uint8_t h[TAR_BLOCK];
    uint64_t off = 0;
    unsigned n = 0;

    while (off + TAR_BLOCK <= payload_size) {
        raw_read(off, h, TAR_BLOCK);
        if (all_zero(h))
            break;
        if (!header_ok(h)) {
            kprintf("payload: bad tar header at %lu\n", off);
            break;
        }
        uint64_t size = octal((const char *)h + 124, 12);
        char type = (char)h[156];

        if (size == UINT64_MAX || off + TAR_BLOCK + size > payload_size) {
            kprintf("payload: bad size at %lu\n", off);
            break;
        }
        /* regular files only; pax headers, links and directories are skipped */
        if (type == '0' || type == '\0') {
            char name[101];
            unsigned len = 0;

            while (len < 100 && h[len])
                len++;
            memcpy(name, h, len);
            name[len] = '\0';
            if (!name_ok(name))
                kprintf("payload: skipping \"%s\": not an 8.3 name\n", name);
            else if (!out)
                n++;
            else if (n < max) {
                memcpy(out[n].name, name, len + 1);
                out[n].offset = off + TAR_BLOCK;
                out[n].size = size;
                n++;
            }
        }
        off += TAR_BLOCK + (size + TAR_BLOCK - 1) / TAR_BLOCK * TAR_BLOCK;
    }
    return n;
}

void payload_init(void)
{
    uint64_t first = (uint64_t)__payload_start & ~(PAGE_SIZE - 1);
    uint64_t pages = pages_for((uint64_t)__payload_end - first);

    payload_size = (uint64_t)(__payload_end - __payload_start);
    if (!payload_size) {
        kprintf("payload: none linked in\n");
        return;
    }
    page_pa = kmalloc(pages * sizeof *page_pa);
    if (!page_pa)
        panic("payload: no memory for %lu page addresses", pages);
    for (uint64_t i = 0; i < pages; i++) {
        page_pa[i] = prom_translate(first + i * PAGE_SIZE);
        if (page_pa[i] == UINT64_MAX)
            panic("payload: OBP has no mapping for %p", (void *)(first + i * PAGE_SIZE));
    }

    file_count = scan(nullptr, 0);
    if (file_count) {
        files = kmalloc(file_count * sizeof *files);
        if (!files)
            panic("payload: no memory for %u files", file_count);
        file_count = scan(files, file_count);
    }
    kprintf("payload: %u files, %lu KB at %p\n", file_count, payload_size >> 10,
            (void *)__payload_start);
}

unsigned payload_count(void)
{
    return file_count;
}

const struct payload_file_t *payload_file(unsigned index)
{
    return index < file_count ? &files[index] : nullptr;
}

static char upper(char c)
{
    return c >= 'a' && c <= 'z' ? (char)(c - 'a' + 'A') : c;
}

const struct payload_file_t *payload_find(const char *name)
{
    for (unsigned i = 0; i < file_count; i++) {
        const char *a = files[i].name, *b = name;

        while (*a && *a == upper(*b))
            a++, b++;
        if (!*a && !*b)
            return &files[i];
    }
    return nullptr;
}

size_t payload_read(const struct payload_file_t *file, uint64_t off,
                    void *buf, size_t len)
{
    if (!file || off >= file->size)
        return 0;
    if (len > file->size - off)
        len = (size_t)(file->size - off);
    raw_read(file->offset + off, buf, len);
    return len;
}
