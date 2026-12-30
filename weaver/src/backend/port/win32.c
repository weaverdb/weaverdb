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
 * translate CRLF and treat 0x1A as EOF in heap/WAL files. Also raise the
 * CRT stdio descriptor limit to match _SC_OPEN_MAX (default is only 512).
 */
static void
win32_set_stream_binary(FILE *stream)
{
	int			fd;

	if (stream == NULL)
		return;
	fd = _fileno(stream);
	if (fd >= 0 && _get_osfhandle(fd) != (intptr_t) INVALID_HANDLE_VALUE)
		_setmode(fd, _O_BINARY);
}

static void
win32_set_binary_mode(void)
{
	_fmode = _O_BINARY;
	_setmaxstdio(2048);
	win32_set_stream_binary(stdin);
	win32_set_stream_binary(stdout);
	win32_set_stream_binary(stderr);
}

#ifdef __GNUC__
__attribute__((constructor))
static void
win32_binary_ctor(void)
{
	win32_set_binary_mode();
}
#endif

static INIT_ONCE win32_user_once = INIT_ONCE_STATIC_INIT;
static struct passwd win32_passwd;
static struct passwd win32_anon_passwd;
static char win32_username[256];
static char win32_homedir[MAX_PATH];

static BOOL CALLBACK
win32_fill_user_once(PINIT_ONCE once, PVOID param, PVOID *ctx)
{
	DWORD		n = sizeof(win32_username);

	(void) once;
	(void) param;
	(void) ctx;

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

	win32_anon_passwd = win32_passwd;
	win32_anon_passwd.pw_name = "anonymous";
	win32_anon_passwd.pw_gecos = "anonymous";
	win32_anon_passwd.pw_uid = 0;
	win32_anon_passwd.pw_gid = 0;

	return TRUE;
}

static void
win32_fill_user(void)
{
	InitOnceExecuteOnce(&win32_user_once, win32_fill_user_once, NULL, NULL);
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
	DWORD		access;

	if (pid <= 0)
	{
		errno = ESRCH;
		return -1;
	}

	if (sig == 0)
	{
		DWORD		wait_res;

		access = PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE;
		process = OpenProcess(access, FALSE, (DWORD) pid);
		if (process == NULL)
		{
			errno = (GetLastError() == ERROR_ACCESS_DENIED) ? EPERM : ESRCH;
			return -1;
		}
		wait_res = WaitForSingleObject(process, 0);
		CloseHandle(process);
		if (wait_res == WAIT_TIMEOUT)
			return 0;
		errno = ESRCH;
		return -1;
	}

	/*
	 * Non-terminating POSIX signals (SIGHUP, SIGUSR1, SIGUSR2, etc.) cannot
	 * be delivered via TerminateProcess. Only hard-terminate for fatal signals.
	 */
	if (sig != SIGTERM && sig != SIGINT && sig != SIGQUIT && sig != 9)
	{
		errno = ENOSYS;
		return -1;
	}

	process = OpenProcess(PROCESS_TERMINATE, FALSE, (DWORD) pid);
	if (process == NULL)
	{
		errno = (GetLastError() == ERROR_ACCESS_DENIED) ? EPERM : ESRCH;
		return -1;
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
weaver_win32_rename(const char *oldpath, const char *newpath)
{
	if (MoveFileExA(oldpath, newpath,
					MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED))
		return 0;

	switch (GetLastError())
	{
		case ERROR_FILE_NOT_FOUND:
		case ERROR_PATH_NOT_FOUND:
			errno = ENOENT;
			break;
		case ERROR_ALREADY_EXISTS:
		case ERROR_FILE_EXISTS:
			errno = EEXIST;
			break;
		case ERROR_ACCESS_DENIED:
		case ERROR_SHARING_VIOLATION:
		case ERROR_LOCK_VIOLATION:
			errno = EACCES;
			break;
		default:
			errno = EIO;
			break;
	}
	return -1;
}

void
weaver_win32_usleep(unsigned int usec)
{
	if (usec == 0)
		SwitchToThread();
	else
		Sleep((DWORD) ((usec + 999U) / 1000U));
}

int
weaver_win32_get_created_java_vms(void **vmBuf, int bufLen, int *nVMs)
{
	typedef int (__stdcall *GetCreatedJavaVMsFn) (void **, int, int *);
	HMODULE		hJvm;
	GetCreatedJavaVMsFn fn;

	hJvm = GetModuleHandleA("jvm.dll");
	if (hJvm == NULL)
		return -1;
	fn = (GetCreatedJavaVMsFn) (uintptr_t) GetProcAddress(hJvm, "JNI_GetCreatedJavaVMs");
	if (fn == NULL)
		return -1;
	return fn(vmBuf, bufLen, nVMs);
}

int
weaver_win32_copy_dir_files(const char *src_dir, const char *dst_dir)
{
	char		pattern[MAX_PATH * 2];
	WIN32_FIND_DATAA fd;
	HANDLE		hFind;

	snprintf(pattern, sizeof(pattern), "%s\\*", src_dir);
	hFind = FindFirstFileA(pattern, &fd);
	if (hFind == INVALID_HANDLE_VALUE)
	{
		errno = ENOENT;
		return -1;
	}

	do
	{
		char		src_path[MAX_PATH * 2];
		char		dst_path[MAX_PATH * 2];

		if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0)
			continue;

		snprintf(src_path, sizeof(src_path), "%s\\%s", src_dir, fd.cFileName);
		snprintf(dst_path, sizeof(dst_path), "%s\\%s", dst_dir, fd.cFileName);

		if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
		{
			if (!CreateDirectoryA(dst_path, NULL) &&
				GetLastError() != ERROR_ALREADY_EXISTS)
			{
				FindClose(hFind);
				errno = EIO;
				return -1;
			}
			if (weaver_win32_copy_dir_files(src_path, dst_path) != 0)
			{
				FindClose(hFind);
				return -1;
			}
		}
		else
		{
			if (!CopyFileA(src_path, dst_path, FALSE))
			{
				FindClose(hFind);
				errno = EIO;
				return -1;
			}
		}
	} while (FindNextFileA(hFind, &fd));

	FindClose(hFind);
	return 0;
}

int
weaver_win32_remove_tree(const char *path)
{
	DWORD		attrs;
	char		pattern[MAX_PATH * 2];
	WIN32_FIND_DATAA fd;
	HANDLE		hFind;

	attrs = GetFileAttributesA(path);
	if (attrs == INVALID_FILE_ATTRIBUTES)
		return 0;

	if (!(attrs & FILE_ATTRIBUTE_DIRECTORY))
	{
		if (attrs & FILE_ATTRIBUTE_READONLY)
			SetFileAttributesA(path, attrs & ~FILE_ATTRIBUTE_READONLY);
		return DeleteFileA(path) ? 0 : -1;
	}

	snprintf(pattern, sizeof(pattern), "%s\\*", path);
	hFind = FindFirstFileA(pattern, &fd);
	if (hFind != INVALID_HANDLE_VALUE)
	{
		do
		{
			char		child[MAX_PATH * 2];

			if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0)
				continue;

			snprintf(child, sizeof(child), "%s\\%s", path, fd.cFileName);
			if (weaver_win32_remove_tree(child) != 0)
			{
				FindClose(hFind);
				return -1;
			}
		} while (FindNextFileA(hFind, &fd));
		FindClose(hFind);
	}

	if (attrs & FILE_ATTRIBUTE_READONLY)
		SetFileAttributesA(path, attrs & ~FILE_ATTRIBUTE_READONLY);
	return RemoveDirectoryA(path) ? 0 : -1;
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
	if (name == NULL)
		return NULL;
	if (strcmp(name, "anonymous") == 0)
		return &win32_anon_passwd;
	if (strcmp(name, win32_username) == 0)
		return &win32_passwd;
	return NULL;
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
	void	   *ptr;

	(void) addr;
	(void) prot;
	(void) flags;
	(void) fd;
	(void) off;
	ptr = VirtualAlloc(NULL, len, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
	if (ptr == NULL)
	{
		errno = ENOMEM;
		return MAP_FAILED;
	}
	return ptr;
}

int
munmap(void *addr, size_t len)
{
	(void) len;
	if (!VirtualFree(addr, 0, MEM_RELEASE))
	{
		errno = EINVAL;
		return -1;
	}
	return 0;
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
	int			max_fd = _getmaxstdio();

	(void) resource;
	if (rlp)
	{
		rlp->rlim_cur = (unsigned long) (max_fd > 0 ? max_fd : 512);
		rlp->rlim_max = (unsigned long) (max_fd > 0 ? max_fd : 512);
	}
	return 0;
}

long
weaver_win32_sysconf(int name)
{
	SYSTEM_INFO info;

	if (name == _SC_OPEN_MAX)
	{
		int			max_fd = _getmaxstdio();

		return max_fd > 0 ? (long) max_fd : 512;
	}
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
	/* CLK_TCK is 100 (10ms per tick); GetTickCount64() is milliseconds. */
	return (clock_t) (GetTickCount64() / 10ULL);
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
		*set = ~(sigset_t) 0;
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

static int
win32_is_crt_signal(int signum)
{
	switch (signum)
	{
		case SIGINT:
		case SIGILL:
		case SIGFPE:
		case SIGSEGV:
		case SIGTERM:
		case SIGBREAK:
		case SIGABRT:
			return 1;
		default:
			return 0;
	}
}

static void (*win32_sig_handlers[64]) (int);

int
sigaction(int signum, const struct sigaction *act, struct sigaction *oldact)
{
	void		(*prev) (int) = SIG_DFL;

	if (signum < 0 || signum >= 64)
	{
		errno = EINVAL;
		return -1;
	}

	if (win32_is_crt_signal(signum))
	{
		if (act != NULL)
		{
			prev = signal(signum, act->sa_handler);
			if (prev == SIG_ERR)
				return -1;
			win32_sig_handlers[signum] = act->sa_handler;
		}
		else
		{
			prev = win32_sig_handlers[signum] ? win32_sig_handlers[signum] : SIG_DFL;
		}
	}
	else
	{
		prev = win32_sig_handlers[signum] ? win32_sig_handlers[signum] : SIG_DFL;
		if (act != NULL)
			win32_sig_handlers[signum] = act->sa_handler;
	}

	if (oldact)
	{
		oldact->sa_handler = prev;
		oldact->sa_mask = 0;
		oldact->sa_flags = 0;
	}
	return 0;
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
	if (timep == NULL || result == NULL)
		return NULL;
	return localtime_s(result, timep) == 0 ? result : NULL;
}

struct tm *
gmtime_r(const time_t *timep, struct tm *result)
{
	if (timep == NULL || result == NULL)
		return NULL;
	return gmtime_s(result, timep) == 0 ? result : NULL;
}

/*
 * POSIX 48-bit LCG (X_{n+1} = (0x5DEECE66D * X_n + 0xB) mod 2^48).
 * Windows CRT rand() only has 15-bit RAND_MAX (32767), whereas callers
 * (pgvector HNSW/IVFFlat, ANALYZE, GEQO, nbtree) scale by MAX_RANDOM_VALUE
 * (0x7fffffff).
 */
static pthread_mutex_t win32_rand_lock = PTHREAD_MUTEX_INITIALIZER;
static uint64_t win32_rand_state = 0x1234ABCD330EULL;

static uint64_t
win32_rand48_next(void)
{
	uint64_t	next;

	pthread_mutex_lock(&win32_rand_lock);
	win32_rand_state = (win32_rand_state * 0x5DEECE66DULL + 0xBULL) & ((1ULL << 48) - 1ULL);
	next = win32_rand_state;
	pthread_mutex_unlock(&win32_rand_lock);
	return next;
}

void
srand48(long seed)
{
	pthread_mutex_lock(&win32_rand_lock);
	win32_rand_state = (((uint64_t) (uint32_t) seed) << 16) | 0x330EULL;
	pthread_mutex_unlock(&win32_rand_lock);
}

long
lrand48(void)
{
	return (long) ((win32_rand48_next() >> 17) & 0x7FFFFFFFULL);
}

double
drand48(void)
{
	return (double) win32_rand48_next() / (double) (1ULL << 48);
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
