#ifndef PAYLOAD_H
#define PAYLOAD_H

#include <stddef.h>
#include <stdint.h>

/* the install payload linked into the kernel image: a flat set of files
   with 8.3 upper-case names, read through the direct map. */

struct payload_file_t {
    char name[13];
    uint64_t offset;            /* of the data, in the archive */
    uint64_t size;
};

void payload_init(void);

unsigned payload_count(void);
const struct payload_file_t *payload_file(unsigned index);
const struct payload_file_t *payload_find(const char *name);

/* copies up to len bytes from off; returns the count, 0 at the end */
size_t payload_read(const struct payload_file_t *file, uint64_t off,
                    void *buf, size_t len);

#endif
