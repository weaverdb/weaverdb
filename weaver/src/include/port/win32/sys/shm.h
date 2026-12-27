#ifndef WEAVER_WIN32_SYS_SHM_H
#define WEAVER_WIN32_SYS_SHM_H

#include <sys/ipc.h>
#include <stddef.h>

struct shmid_ds
{
	struct ipc_perm shm_perm;
	size_t		shm_segsz;
};

int shmget(key_t key, size_t size, int shmflg);
void *shmat(int shmid, const void *shmaddr, int shmflg);
int shmdt(const void *shmaddr);
int shmctl(int shmid, int cmd, struct shmid_ds *buf);

#endif
