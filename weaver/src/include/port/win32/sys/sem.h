#ifndef WEAVER_WIN32_SYS_SEM_H
#define WEAVER_WIN32_SYS_SEM_H

#include <sys/ipc.h>

struct semid_ds
{
	struct ipc_perm sem_perm;
	unsigned short sem_nsems;
};

#define GETVAL 12
#define SETVAL 16
#define GETPID 11
#define GETNCNT 14
#define GETZCNT 15

int semget(key_t key, int nsems, int semflg);
int semctl(int semid, int semnum, int cmd, ...);
int semop(int semid, void *sops, unsigned nsops);

#endif
