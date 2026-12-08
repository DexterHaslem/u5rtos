#include "kmalloc.h"

#include <stdint.h>

#include "cpu.h"
#include "mmu.h"
#include "lib.h"
#include "pmm.h"

#define HEAP_ALIGN      16
#define HEAP_GROW_PAGES 16

struct heap_block_t {
    size_t size;
    struct heap_block_t *next;
};

static struct heap_block_t *free_list;

static struct heap_block_t *block_end(struct heap_block_t *block)
{
    return (struct heap_block_t *)((char *)block + block->size);
}

static void merge_with_next(struct heap_block_t *block)
{
    if (block->next && block_end(block) == block->next) {
        block->size += block->next->size;
        block->next = block->next->next;
    }
}

static void insert(struct heap_block_t *block)
{
    struct heap_block_t *prev = NULL;
    struct heap_block_t *at = free_list;

    while (at && at < block) {
        prev = at;
        at = at->next;
    }
    block->next = at;
    merge_with_next(block);
    if (!prev) {
        free_list = block;
        return;
    }
    prev->next = block;
    merge_with_next(prev);
}

static struct heap_block_t *take(size_t size)
{
    struct heap_block_t **link = &free_list;

    for (struct heap_block_t *block = *link; block; block = *link) {
        if (block->size < size) {
            link = &block->next;
            continue;
        }
        if (block->size - size >= 2 * sizeof *block) {
            struct heap_block_t *rest =
                (struct heap_block_t *)((char *)block + size);

            rest->size = block->size - size;
            rest->next = block->next;
            block->size = size;
            *link = rest;
        } else {
            *link = block->next;
        }
        return block;
    }
    return NULL;
}

static int grow(size_t size)
{
    size_t pages = pages_for(size);

    if (pages < HEAP_GROW_PAGES)
        pages = HEAP_GROW_PAGES;

    uint64_t phys = pmm_alloc_pages(pages);

    if (!phys)
        return 0;

    struct heap_block_t *block = phys_to_virt(phys);

    block->size = pages * PAGE_SIZE;
    insert(block);
    return 1;
}

void *kmalloc(size_t size)
{
    if (!size || size > SIZE_MAX / 2)
        return NULL;
    size = (size + sizeof(struct heap_block_t) + HEAP_ALIGN - 1) &
           ~(size_t)(HEAP_ALIGN - 1);

    uint64_t flags = irq_save();
    struct heap_block_t *block = take(size);

    if (!block && grow(size))
        block = take(size);
    irq_restore(flags);
    return block ? block + 1 : NULL;
}

void *kzalloc(size_t size)
{
    void *ptr = kmalloc(size);

    if (ptr)
        memset(ptr, 0, size);
    return ptr;
}

void kfree(void *ptr)
{
    if (!ptr)
        return;

    uint64_t flags = irq_save();

    insert((struct heap_block_t *)ptr - 1);
    irq_restore(flags);
}
