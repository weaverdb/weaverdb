#ifndef WEAVER_WIN32_SYS_MMAN_H
#define WEAVER_WIN32_SYS_MMAN_H

#include <stddef.h>
#include <stdint.h>

#define PROT_READ  0x1
#define PROT_WRITE 0x2
#define MAP_SHARED 0x01
#define MAP_PRIVATE 0x02
#define MAP_FAILED ((void *) -1)

void	   *mmap(void *addr, size_t len, int prot, int flags, int fd, int64_t off);
int			munmap(void *addr, size_t len);

#ifndef mlock
int			mlock(const void *addr, size_t len);
int			munlock(const void *addr, size_t len);
#endif

#endif
