#ifndef WEAVER_WIN32_GRP_H
#define WEAVER_WIN32_GRP_H

#include <sys/types.h>
#ifdef _WIN32
#include "port/win32.h"
#endif

struct group
{
	char	   *gr_name;
	char	   *gr_passwd;
	gid_t		gr_gid;
	char	  **gr_mem;
};

struct group *getgrgid(gid_t gid);
struct group *getgrnam(const char *name);

#endif
