#ifndef ERRNO_H
#define ERRNO_H

enum {
    E_OK = 0,
    E_NODEV = -1,
    E_NOMEM = -2,
    E_IO = -3,
    E_INVAL = -4,
    E_BUSY = -5,
    E_NOSYS = -6,
    E_TIMEOUT = -7
};

#endif
