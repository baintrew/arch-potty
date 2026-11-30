/*
 * shm.c - anonymous shared memory for wl_shm.
 *
 * With wl_shm the client draws into memory that the compositor can read as
 * well. We create an anonymous file, mmap() it, and send its file descriptor
 * to the compositor over the Wayland socket (Unix sockets can carry file
 * descriptors). Both processes then map the same pages, so no pixels are
 * ever copied through the socket.
 */
#define _GNU_SOURCE /* for memfd_create() */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "shm.h"

/* Fallback for systems without memfd_create(): a randomly named POSIX shared
 * memory object, unlinked right away so that only our fd refers to it. */
static int create_posix_shm(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	uint64_t r = (uint64_t)ts.tv_nsec ^ ((uint64_t)getpid() << 20);
	for (int attempt = 0; attempt < 100; attempt++) {
		char name[48];
		r = r * 6364136223846793005ull + 1442695040888963407ull;
		snprintf(name, sizeof(name), "/arch-potty-%08x", (unsigned)(r >> 32));
		int fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
		if (fd >= 0) {
			shm_unlink(name);
			return fd;
		}
		if (errno != EEXIST)
			break;
	}
	return -1;
}

int shm_create_file(size_t size)
{
	int fd = -1;
#ifdef MFD_CLOEXEC
	fd = memfd_create("arch-potty", MFD_CLOEXEC);
#endif
	if (fd < 0)
		fd = create_posix_shm();
	if (fd < 0)
		return -1;

	int ret;
	do
		ret = ftruncate(fd, (off_t)size);
	while (ret < 0 && errno == EINTR);
	if (ret < 0) {
		close(fd);
		return -1;
	}
	return fd;
}
