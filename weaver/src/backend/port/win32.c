/*-------------------------------------------------------------------------
 *
 * win32.c
 *	  Win32 implementations of POSIX APIs used by WeaverDB.
 *
 *-------------------------------------------------------------------------
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <windows.h>

#include "c.h"
#include "port/win32.h"
#include <pwd.h>
#include <grp.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/shm.h>
#include <sys/sem.h>
#include <sys/times.h>
#include <sys/wait.h>
#include <signal.h>
#include <winsock2.h>
#include <ws2tcpip.h>

#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <process.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/*
 * CRT open()/fopen() default to text mode on Windows, which would
 * translate CRLF and treat 0x1A as EOF in heap/WAL files.
 */
static void
win32_set_binary_mode(void)
{
	_fmode = _O_BINARY;
	_setmode(_fileno(stdin), _O_BINARY);
	_setmode(_fileno(stdout), _O_BINARY);
	_setmode(_fileno(stderr), _O_BINARY);
}

#ifdef __GNUC__
__attribute__((constructor))
static void
win32_binary_ctor(void)
{
	win32_set_binary_mode();
}
#endif

static struct passwd win32_passwd;
static char win32_username[256];
static char win32_homedir[MAX_PATH];

static void
win32_fill_user(void)
{
	DWORD		n = sizeof(win32_username);

	if (win32_username[0] != '\0')
		return;

	if (!GetUserNameA(win32_username, &n) || win32_username[0] == '\0')
	{
		strncpy(win32_username, "weaver", sizeof(win32_username) - 1);
		win32_username[sizeof(win32_username) - 1] = '\0';
	}

	n = GetEnvironmentVariableA("USERPROFILE", win32_homedir, sizeof(win32_homedir));
	if (n == 0 || n >= sizeof(win32_homedir))
	{
		strncpy(win32_homedir, ".", sizeof(win32_homedir) - 1);
		win32_homedir[sizeof(win32_homedir) - 1] = '\0';
	}

	win32_passwd.pw_name = win32_username;
	win32_passwd.pw_passwd = "";
	win32_passwd.pw_uid = 1000;
	win32_passwd.pw_gid = 1000;
	win32_passwd.pw_gecos = win32_username;
	win32_passwd.pw_dir = win32_homedir;
	win32_passwd.pw_shell = "";
}

int
weaver_win32_fsync(int fd)
{
	HANDLE		handle = (HANDLE) _get_osfhandle(fd);

	if (handle == INVALID_HANDLE_VALUE)
	{
		errno = EBADF;
		return -1;
	}
	if (!FlushFileBuffers(handle))
	{
		errno = EIO;
		return -1;
	}
	return 0;
}

int
weaver_win32_fdatasync(int fd)
{
	return weaver_win32_fsync(fd);
}

int
weaver_win32_kill(pid_t pid, int sig)
{
	HANDLE		process;

	if (pid <= 0)
	{
		errno = ESRCH;
		return -1;
	}

	process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE,
						  FALSE, (DWORD) pid);
	if (process == NULL)
	{
		errno = (GetLastError() == ERROR_ACCESS_DENIED) ? EPERM : ESRCH;
		return -1;
	}

	if (sig == 0)
	{
		DWORD		code = 0;

		if (!GetExitCodeProcess(process, &code) || code != STILL_ACTIVE)
		{
			CloseHandle(process);
			errno = ESRCH;
			return -1;
		}
		CloseHandle(process);
		return 0;
	}

	if (!TerminateProcess(process, 1))
	{
		CloseHandle(process);
		errno = EPERM;
		return -1;
	}
	CloseHandle(process);
	return 0;
}

pid_t
weaver_win32_getpgid(pid_t pid)
{
	if (weaver_win32_kill(pid, 0) < 0)
		return -1;
	return pid;
}

uid_t
weaver_win32_getuid(void)
{
	return 1000;
}

uid_t
weaver_win32_geteuid(void)
{
	return 1000;
}

int
weaver_win32_setuid(uid_t uid)
{
	(void) uid;
	return 0;
}

int
weaver_win32_mlock(const void *addr, size_t len)
{
	if (addr == NULL || len == 0)
		return 0;
	if (!VirtualLock((LPVOID) addr, len))
	{
		/* Locking is best-effort; working-set limits make this fail often. */
		return 0;
	}
	return 0;
}

int
weaver_win32_munlock(const void *addr, size_t len)
{
	if (addr == NULL || len == 0)
		return 0;
	VirtualUnlock((LPVOID) addr, len);
	return 0;
}

int
weaver_win32_gettimeofday(struct timeval *tv, void *tz)
{
	FILETIME	ft;
	ULARGE_INTEGER uli;

	(void) tz;
	if (tv == NULL)
	{
		errno = EFAULT;
		return -1;
	}
	GetSystemTimeAsFileTime(&ft);
	uli.LowPart = ft.dwLowDateTime;
	uli.HighPart = ft.dwHighDateTime;
	/* FILETIME is 100ns ticks since 1601-01-01. */
	uli.QuadPart -= 116444736000000000ULL;
	tv->tv_sec = (long) (uli.QuadPart / 10000000ULL);
	tv->tv_usec = (long) ((uli.QuadPart / 10ULL) % 1000000ULL);
	return 0;
}

struct passwd *
getpwuid(uid_t uid)
{
	(void) uid;
	win32_fill_user();
	return &win32_passwd;
}

struct passwd *
getpwnam(const char *name)
{
	win32_fill_user();
	if (name != NULL && strcmp(name, win32_username) != 0 &&
		strcmp(name, "anonymous") != 0)
		return NULL;
	return &win32_passwd;
}

struct group *
getgrgid(gid_t gid)
{
	(void) gid;
	return NULL;
}

struct group *
getgrnam(const char *name)
{
	(void) name;
	return NULL;
}

void *
mmap(void *addr, size_t len, int prot, int flags, int fd, int64_t off)
{
	(void) addr;
	(void) prot;
	(void) flags;
	(void) fd;
	(void) off;
	return VirtualAlloc(NULL, len, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
}

int
munmap(void *addr, size_t len)
{
	(void) len;
	return VirtualFree(addr, 0, MEM_RELEASE) ? 0 : -1;
}

pid_t
waitpid(pid_t pid, int *status, int options)
{
	(void) pid;
	(void) options;
	if (status)
		*status = 0;
	errno = ECHILD;
	return -1;
}

int
getrusage(int who, struct rusage *usage)
{
	(void) who;
	if (usage)
		memset(usage, 0, sizeof(*usage));
	return 0;
}

int
getrlimit(int resource, struct rlimit *rlp)
{
	(void) resource;
	if (rlp)
	{
		rlp->rlim_cur = 2048;
		rlp->rlim_max = 2048;
	}
	return 0;
}

long
weaver_win32_sysconf(int name)
{
	SYSTEM_INFO info;

	if (name == _SC_OPEN_MAX)
		return 2048;
	if (name == _SC_NPROCESSORS_ONLN)
	{
		GetSystemInfo(&info);
		return info.dwNumberOfProcessors > 0 ? (long) info.dwNumberOfProcessors : 1;
	}
	errno = EINVAL;
	return -1;
}

clock_t
times(struct tms *buf)
{
	if (buf)
		memset(buf, 0, sizeof(*buf));
	return (clock_t) GetTickCount();
}

int
sigemptyset(sigset_t *set)
{
	if (set)
		*set = 0;
	return 0;
}

int
sigfillset(sigset_t *set)
{
	if (set)
		*set = ~0u;
	return 0;
}

int
sigdelset(sigset_t *set, int signo)
{
	if (set && signo >= 0 && signo < (int) (sizeof(sigset_t) * 8))
		*set &= ~((sigset_t) 1 << signo);
	return 0;
}

int
sigprocmask(int how, const sigset_t *set, sigset_t *oldset)
{
	(void) how;
	(void) set;
	if (oldset)
		*oldset = 0;
	return 0;
}

int
sigaction(int signum, const struct sigaction *act, struct sigaction *oldact)
{
	void		(*prev) (int);

	if (act == NULL)
		return 0;
	prev = signal(signum, act->sa_handler);
	if (oldact)
	{
		oldact->sa_handler = prev;
		oldact->sa_mask = 0;
		oldact->sa_flags = 0;
	}
	return prev == SIG_ERR ? -1 : 0;
}

char *
strsep(char **stringp, const char *delim)
{
	char	   *start;
	char	   *p;

	if (stringp == NULL || *stringp == NULL)
		return NULL;
	start = *stringp;
	p = start + strcspn(start, delim);
	if (*p)
	{
		*p = '\0';
		*stringp = p + 1;
	}
	else
		*stringp = NULL;
	return start;
}

char *
strndup(const char *s, size_t n)
{
	size_t		len = strnlen(s, n);
	char	   *copy = (char *) malloc(len + 1);

	if (copy == NULL)
		return NULL;
	memcpy(copy, s, len);
	copy[len] = '\0';
	return copy;
}

char *
stpcpy(char *dst, const char *src)
{
	while ((*dst = *src) != '\0')
	{
		dst++;
		src++;
	}
	return dst;
}

struct tm *
localtime_r(const time_t *timep, struct tm *result)
{
	struct tm  *tmp = localtime(timep);

	if (tmp == NULL || result == NULL)
		return NULL;
	*result = *tmp;
	return result;
}

struct tm *
gmtime_r(const time_t *timep, struct tm *result)
{
	struct tm  *tmp = gmtime(timep);

	if (tmp == NULL || result == NULL)
		return NULL;
	*result = *tmp;
	return result;
}

void
srand48(long seed)
{
	srand((unsigned int) seed);
}

long
lrand48(void)
{
	return (long) (rand() & 0x7fffffff);
}

double
drand48(void)
{
	return (double) rand() / ((double) RAND_MAX + 1.0);
}

long
random(void)
{
	return lrand48();
}

pid_t
fork(void)
{
	errno = ENOSYS;
	return -1;
}

pid_t
setsid(void)
{
	return (pid_t) GetCurrentProcessId();
}

int
inet_aton(const char *cp, struct in_addr *addr)
{
	return inet_pton(AF_INET, cp, addr) == 1 ? 1 : 0;
}

int
shmget(key_t key, size_t size, int shmflg)
{
	(void) key;
	(void) size;
	(void) shmflg;
	errno = ENOSYS;
	return -1;
}

void *
shmat(int shmid, const void *shmaddr, int shmflg)
{
	(void) shmid;
	(void) shmaddr;
	(void) shmflg;
	errno = ENOSYS;
	return (void *) -1;
}

int
shmdt(const void *shmaddr)
{
	(void) shmaddr;
	errno = ENOSYS;
	return -1;
}

int
shmctl(int shmid, int cmd, struct shmid_ds *buf)
{
	(void) shmid;
	(void) cmd;
	(void) buf;
	errno = ENOSYS;
	return -1;
}

int
semget(key_t key, int nsems, int semflg)
{
	(void) key;
	(void) nsems;
	(void) semflg;
	errno = ENOSYS;
	return -1;
}

int
semctl(int semid, int semnum, int cmd, ...)
{
	(void) semid;
	(void) semnum;
	(void) cmd;
	errno = ENOSYS;
	return -1;
}

int
semop(int semid, void *sops, unsigned nsops)
{
	(void) semid;
	(void) sops;
	(void) nsops;
	errno = ENOSYS;
	return -1;
}
