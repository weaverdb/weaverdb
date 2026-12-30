/*-------------------------------------------------------------------------
 *
 * win32.h
 *	  Win32/MinGW compatibility declarations for WeaverDB.
 *
 *-------------------------------------------------------------------------
 */
#ifndef WEAVER_PORT_WIN32_H
#define WEAVER_PORT_WIN32_H

#include <stdint.h>
#include <stddef.h>
#include <sys/types.h>
#include <pthread.h>
#include <setjmp.h>

#ifndef __MINGW32__
/* MSVC does not ship a POSIX pthread; MinGW posix builds do. */
#error "Windows builds currently require MinGW-w64 with posix threads (winpthreads)."
#endif

#ifndef _UID_T_
#define _UID_T_
typedef unsigned int uid_t;
#endif
#ifndef _GID_T_
#define _GID_T_
typedef unsigned int gid_t;
#endif
#ifndef ssize_t
typedef intptr_t ssize_t;
#endif
#ifndef u_int
typedef unsigned int u_int;
#endif
#ifndef u_short
typedef unsigned short u_short;
#endif
#ifndef u_char
typedef unsigned char u_char;
#endif
#ifndef u_long
typedef unsigned long u_long;
#endif

/* windows.h macros that collide with WeaverDB identifiers */
#ifdef GetCurrentTime
#undef GetCurrentTime
#endif
#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif
#ifdef DELETE
#undef DELETE
#endif
#ifdef CONST
#undef CONST
#endif
#ifdef ABSOLUTE
#undef ABSOLUTE
#endif
#ifdef RELATIVE
#undef RELATIVE
#endif
#ifdef CHAR
#undef CHAR
#endif
#ifdef FLOAT
#undef FLOAT
#endif
#ifdef GROUP
#undef GROUP
#endif
#ifdef CONSTP
#undef CONSTP
#endif
#ifdef IN
#undef IN
#endif
#ifdef OUT
#undef OUT
#endif

#ifndef caddr_t
typedef char *caddr_t;
#endif

#ifndef R_OK
#define R_OK 4
#endif
#ifndef W_OK
#define W_OK 2
#endif
#ifndef X_OK
#define X_OK 0
#endif
#ifndef F_OK
#define F_OK 0
#endif

#ifndef STDIN_FILENO
#define STDIN_FILENO 0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2
#endif

#ifndef SIGPIPE
#define SIGPIPE 35
#endif
#ifndef SIGQUIT
#define SIGQUIT 34
#endif
#ifndef SIGHUP
#define SIGHUP 33
#endif
#ifndef SIGUSR1
#define SIGUSR1 37
#endif
#ifndef SIGUSR2
#define SIGUSR2 38
#endif
#ifndef SIGCHLD
#define SIGCHLD 39
#endif
#ifndef SIGALRM
#define SIGALRM 36
#endif
#ifndef SIGSTOP
#define SIGSTOP 41
#endif
#ifndef SIGTTIN
#define SIGTTIN 42
#endif
#ifndef SIGTTOU
#define SIGTTOU 43
#endif
#ifndef SIGWINCH
#define SIGWINCH 44
#endif
#ifndef SIGCONT
#define SIGCONT 40
#endif
#ifndef O_LARGEFILE
#define O_LARGEFILE 0
#endif

#ifndef sigset_t
typedef unsigned long long sigset_t;
#endif
#ifndef SIG_SETMASK
#define SIG_BLOCK 1
#define SIG_UNBLOCK 2
#define SIG_SETMASK 3
#endif
#ifndef SA_RESTART
#define SA_RESTART 0x10000000
#endif
struct sigaction
{
	void		(*sa_handler) (int);
	sigset_t	sa_mask;
	int			sa_flags;
};
int sigemptyset(sigset_t *set);
int sigfillset(sigset_t *set);
int sigdelset(sigset_t *set, int signo);
int sigprocmask(int how, const sigset_t *set, sigset_t *oldset);
int sigaction(int signum, const struct sigaction *act, struct sigaction *oldact);

char	   *strsep(char **stringp, const char *delim);
char	   *strndup(const char *s, size_t n);
char	   *stpcpy(char *dst, const char *src);
struct tm  *localtime_r(const time_t *timep, struct tm *result);
struct tm  *gmtime_r(const time_t *timep, struct tm *result);
long		lrand48(void);
void		srand48(long seed);
double		drand48(void);
long		random(void);
#ifndef fork
pid_t		fork(void);
#endif
pid_t		setsid(void);

int			weaver_win32_fsync(int fd);
int			weaver_win32_fdatasync(int fd);
int			weaver_win32_kill(pid_t pid, int sig);
pid_t		weaver_win32_getpgid(pid_t pid);
uid_t		weaver_win32_getuid(void);
uid_t		weaver_win32_geteuid(void);
int			weaver_win32_setuid(uid_t uid);
int			weaver_win32_mlock(const void *addr, size_t len);
int			weaver_win32_munlock(const void *addr, size_t len);
long		weaver_win32_sysconf(int name);
int			weaver_win32_rename(const char *oldpath, const char *newpath);
void		weaver_win32_usleep(unsigned int usec);
int			weaver_win32_get_created_java_vms(void **vmBuf, int bufLen, int *nVMs);
int			weaver_win32_copy_dir_files(const char *src_dir, const char *dst_dir);
int			weaver_win32_remove_tree(const char *path);

#ifndef _SC_OPEN_MAX
#define _SC_OPEN_MAX 4
#endif
#ifndef _SC_NPROCESSORS_ONLN
#define _SC_NPROCESSORS_ONLN 84
#endif
#ifndef sysconf
#define sysconf(name) weaver_win32_sysconf(name)
#endif

#include <direct.h>
#include <io.h>
/* MinGW mkdir() takes only a path; POSIX callers pass a mode. */
#define mkdir(path, ...) _mkdir(path)

#ifndef rename
#define rename(oldpath, newpath) weaver_win32_rename((oldpath), (newpath))
#endif

#ifndef fsync
#define fsync(fd) weaver_win32_fsync(fd)
#endif
#ifndef fdatasync
#define fdatasync(fd) weaver_win32_fdatasync(fd)
#endif

#define kill(pid, sig) weaver_win32_kill((pid), (sig))
#define getpgid(pid) weaver_win32_getpgid(pid)
#define getuid() weaver_win32_getuid()
#define geteuid() weaver_win32_geteuid()
#define setuid(uid) weaver_win32_setuid(uid)
#define mlock(addr, len) weaver_win32_mlock((addr), (len))
#define munlock(addr, len) weaver_win32_munlock((addr), (len))

#ifndef HAVE_SIGSETJMP
#ifndef sigsetjmp
#define sigjmp_buf jmp_buf
#define sigsetjmp(env, savesigs) setjmp(env)
#define siglongjmp longjmp
#endif
#endif

#endif							/* WEAVER_PORT_WIN32_H */
