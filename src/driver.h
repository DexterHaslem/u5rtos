#ifndef DRIVER_H
#define DRIVER_H

struct driver_t {
    const char *name;
    int (*init)(void);
};

#define DRIVER(ident, init_fn)                                        \
    static const struct driver_t driver_##ident                       \
        __attribute__((used, section(".drivers"), aligned(8))) =     \
        { #ident, init_fn }

void drivers_init(void);

#endif
