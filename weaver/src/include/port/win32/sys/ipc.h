#ifndef WEAVER_WIN32_SYS_IPC_H
#define WEAVER_WIN32_SYS_IPC_H

#include <sys/types.h>
#ifdef _WIN32
#include "port/win32.h"
#endif

typedef int key_t;

#define IPC_PRIVATE 0
#define IPC_CREAT  00001000
#define IPC_EXCL   00002000
#define IPC_RMID   0
#define IPC_STAT   2

struct ipc_perm
{
	key_t		key;
	uid_t		uid;
	gid_t		gid;
	unsigned short mode;
};

#endif
