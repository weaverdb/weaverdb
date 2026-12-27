#ifndef WEAVER_WIN32_PWD_H
#define WEAVER_WIN32_PWD_H

#include <sys/types.h>
#ifdef _WIN32
#include "port/win32.h"
#endif

struct passwd
{
	char	   *pw_name;
	char	   *pw_passwd;
	uid_t		pw_uid;
	gid_t		pw_gid;
	char	   *pw_gecos;
	char	   *pw_dir;
	char	   *pw_shell;
};

struct passwd *getpwuid(uid_t uid);
struct passwd *getpwnam(const char *name);

#endif
