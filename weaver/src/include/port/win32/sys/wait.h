#ifndef WEAVER_WIN32_SYS_WAIT_H
#define WEAVER_WIN32_SYS_WAIT_H

#include <sys/types.h>

#define WNOHANG 1
#define WIFEXITED(s) 1
#define WEXITSTATUS(s) (s)
#define WIFSIGNALED(s) 0
#define WTERMSIG(s) 0

pid_t waitpid(pid_t pid, int *status, int options);

#endif
