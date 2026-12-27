#ifndef WEAVER_WIN32_SYS_RESOURCE_H
#define WEAVER_WIN32_SYS_RESOURCE_H

#include <sys/time.h>

#define RUSAGE_SELF 0
#define RLIMIT_NOFILE 7

struct rusage
{
	struct timeval ru_utime;
	struct timeval ru_stime;
};

struct rlimit
{
	unsigned long rlim_cur;
	unsigned long rlim_max;
};

int getrusage(int who, struct rusage *usage);
int getrlimit(int resource, struct rlimit *rlp);

#endif
