/*
 * shm.h - shared memory files for wl_shm buffers.
 */
#ifndef ARCH_POTTY_SHM_H
#define ARCH_POTTY_SHM_H

#include <stddef.h>

/* Creates an anonymous file of `size` bytes. It can be mmap()ed by us and
 * its file descriptor sent to the compositor. Returns -1 on failure. */
int shm_create_file(size_t size);

#endif
