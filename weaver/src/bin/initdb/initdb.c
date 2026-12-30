/*-------------------------------------------------------------------------
 *
 * initdb.c
 *	  Create a WeaverDB data directory. Windows build of the initdb tool.
 *
 *-------------------------------------------------------------------------
 */
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <direct.h>
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#define PATH_SEP '\\'
#define NULL_DEVICE "NUL"
#define mkdir_p(path) _mkdir(path)
#else
#include <unistd.h>
#define PATH_SEP '/'
#define NULL_DEVICE "/dev/null"
#define mkdir_p(path) mkdir(path, 0700)
#endif

#define MAXPATH 1024

static char weaver_path[MAXPATH];
static char weaver_lib[MAXPATH];
static char weaver_data[MAXPATH];
static int	anonymous = 0;
static int	noclean = 0;
static int	created_datadir = 0;

#ifdef _WIN32
static void
remove_tree_win32(const char *path)
{
	DWORD		attrs;
	char		pattern[MAXPATH * 2];
	WIN32_FIND_DATAA fd;
	HANDLE		hFind;

	attrs = GetFileAttributesA(path);
	if (attrs == INVALID_FILE_ATTRIBUTES)
		return;

	if (!(attrs & FILE_ATTRIBUTE_DIRECTORY))
	{
		if (attrs & FILE_ATTRIBUTE_READONLY)
			SetFileAttributesA(path, attrs & ~FILE_ATTRIBUTE_READONLY);
		DeleteFileA(path);
		return;
	}

	snprintf(pattern, sizeof(pattern), "%s\\*", path);
	hFind = FindFirstFileA(pattern, &fd);
	if (hFind != INVALID_HANDLE_VALUE)
	{
		do
		{
			char		child[MAXPATH * 2];

			if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0)
				continue;
			snprintf(child, sizeof(child), "%s\\%s", path, fd.cFileName);
			remove_tree_win32(child);
		} while (FindNextFileA(hFind, &fd));
		FindClose(hFind);
	}

	if (attrs & FILE_ATTRIBUTE_READONLY)
		SetFileAttributesA(path, attrs & ~FILE_ATTRIBUTE_READONLY);
	RemoveDirectoryA(path);
}
#endif

static void
die(const char *msg)
{
	fprintf(stderr, "initdb: %s\n", msg);
	if (!noclean && created_datadir && weaver_data[0] != '\0')
	{
		fprintf(stderr, "Removing %s.\n", weaver_data);
#ifdef _WIN32
		remove_tree_win32(weaver_data);
#endif
	}
	exit(1);
}

static int
file_exists(const char *path)
{
	struct stat st;

	return stat(path, &st) == 0;
}

static void
ensure_dir(const char *path)
{
	if (mkdir_p(path) != 0 && errno != EEXIST)
	{
		char		msg[MAXPATH + 128];

		snprintf(msg, sizeof(msg), "cannot create directory \"%s\": %s",
				 path, strerror(errno));
		die(msg);
	}
}

static void
dirname_of(const char *path, char *out, size_t outlen)
{
	const char *slash = strrchr(path, '/');
	const char *bslash = strrchr(path, '\\');
	const char *cut = slash;

	if (bslash && (!cut || bslash > cut))
		cut = bslash;
	if (!cut)
	{
		snprintf(out, outlen, ".");
		return;
	}
	if (cut == path)
	{
		snprintf(out, outlen, "%c", PATH_SEP);
		return;
	}
	snprintf(out, outlen, "%.*s", (int) (cut - path), path);
}

static void
joinpath(char *out, size_t outlen, const char *a, const char *b)
{
	char		tmp[MAXPATH];

	snprintf(tmp, sizeof(tmp), "%s%c%s", a, PATH_SEP, b);
	snprintf(out, outlen, "%s", tmp);
}

#ifdef _WIN32
/*
 * Append a single Windows CreateProcess command-line argument following
 * Microsoft's CommandLineToArgvW quoting rules (avoids cmd.exe completely).
 */
static int
append_win32_arg(char *buf, size_t buflen, size_t *pos, const char *arg)
{
	int			need_quote = 0;
	const char *p;

	if (*pos > 0)
	{
		if (*pos + 1 >= buflen)
			return -1;
		buf[(*pos)++] = ' ';
	}

	if (*arg == '\0')
		need_quote = 1;
	for (p = arg; *p; p++)
	{
		if (*p == ' ' || *p == '\t' || *p == '"')
		{
			need_quote = 1;
			break;
		}
	}

	if (!need_quote)
	{
		size_t		len = strlen(arg);

		if (*pos + len >= buflen)
			return -1;
		memcpy(buf + *pos, arg, len);
		*pos += len;
		buf[*pos] = '\0';
		return 0;
	}

	if (*pos + 1 >= buflen)
		return -1;
	buf[(*pos)++] = '"';

	for (p = arg; *p;)
	{
		size_t		bs = 0;

		while (*p == '\\')
		{
			bs++;
			p++;
		}
		if (*p == '\0')
		{
			/* Escape all trailing backslashes before closing quote. */
			if (*pos + bs * 2 >= buflen)
				return -1;
			memset(buf + *pos, '\\', bs * 2);
			*pos += bs * 2;
		}
		else if (*p == '"')
		{
			if (*pos + bs * 2 + 2 >= buflen)
				return -1;
			memset(buf + *pos, '\\', bs * 2 + 1);
			*pos += bs * 2 + 1;
			buf[(*pos)++] = '"';
			p++;
		}
		else
		{
			if (*pos + bs + 1 >= buflen)
				return -1;
			memset(buf + *pos, '\\', bs);
			*pos += bs;
			buf[(*pos)++] = *p++;
		}
	}

	if (*pos + 1 >= buflen)
		return -1;
	buf[(*pos)++] = '"';
	buf[*pos] = '\0';
	return 0;
}

static int
write_all_handle(HANDLE h, const void *data, size_t len)
{
	const unsigned char *p = (const unsigned char *) data;

	while (len > 0)
	{
		DWORD		chunk = (len > 65536) ? 65536 : (DWORD) len;
		DWORD		written = 0;

		if (!WriteFile(h, p, chunk, &written, NULL) || written == 0)
			return -1;
		p += written;
		len -= written;
	}
	return 0;
}

static int
run_process_win32(const char *exe, const char *const *argv,
				  const char *input_path, const char *input_text)
{
	char		cmdline[MAXPATH * 4];
	size_t		pos = 0;
	int			i;
	SECURITY_ATTRIBUTES sa;
	HANDLE		hRead = NULL;
	HANDLE		hWrite = NULL;
	STARTUPINFOA si;
	PROCESS_INFORMATION pi;
	DWORD		exit_code = 1;
	int			write_ok = 1;

	cmdline[0] = '\0';
	if (append_win32_arg(cmdline, sizeof(cmdline), &pos, exe) != 0)
		return -1;
	for (i = 0; argv[i] != NULL; i++)
	{
		if (append_win32_arg(cmdline, sizeof(cmdline), &pos, argv[i]) != 0)
			return -1;
	}

	memset(&si, 0, sizeof(si));
	si.cb = sizeof(si);
	memset(&pi, 0, sizeof(pi));

	if (input_path != NULL || input_text != NULL)
	{
		sa.nLength = sizeof(sa);
		sa.lpSecurityDescriptor = NULL;
		sa.bInheritHandle = TRUE;

		if (!CreatePipe(&hRead, &hWrite, &sa, 0))
			return -1;
		/* Child must not inherit the write end or it will never see EOF. */
		SetHandleInformation(hWrite, HANDLE_FLAG_INHERIT, 0);

		si.dwFlags = STARTF_USESTDHANDLES;
		si.hStdInput = hRead;
		si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
		si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
	}

	if (!CreateProcessA(exe, cmdline, NULL, NULL,
						(hRead != NULL) ? TRUE : FALSE,
						0, NULL, NULL, &si, &pi))
	{
		if (hRead)
			CloseHandle(hRead);
		if (hWrite)
			CloseHandle(hWrite);
		return -1;
	}

	if (hRead)
		CloseHandle(hRead);

	if (hWrite)
	{
		if (input_path)
		{
			FILE	   *in = fopen(input_path, "rb");
			char		buf[8192];
			size_t		n;

			if (in == NULL)
				write_ok = 0;
			else
			{
				while ((n = fread(buf, 1, sizeof(buf), in)) > 0)
				{
					if (write_all_handle(hWrite, buf, n) != 0)
					{
						write_ok = 0;
						break;
					}
				}
				if (ferror(in))
					write_ok = 0;
				fclose(in);
			}
		}
		if (write_ok && input_text)
		{
			if (write_all_handle(hWrite, input_text, strlen(input_text)) != 0)
				write_ok = 0;
		}
		CloseHandle(hWrite);
	}

	WaitForSingleObject(pi.hProcess, INFINITE);
	if (!GetExitCodeProcess(pi.hProcess, &exit_code))
		exit_code = 1;
	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);

	if (!write_ok)
		return -1;
	return (int) exit_code;
}
#endif

static int
run_backend(const char *const *argv, const char *input_path, const char *input_text)
{
	char		exe[MAXPATH];

	joinpath(exe, sizeof(exe), weaver_path, "weaverdb.exe");
	if (!file_exists(exe))
		joinpath(exe, sizeof(exe), weaver_path, "weaverdb");

#ifdef _WIN32
	return run_process_win32(exe, argv, input_path, input_text);
#else
	{
		char		cmd[MAXPATH * 4];
		size_t		pos = 0;
		int			i;
		FILE	   *pipe;
		char		buf[8192];
		size_t		n;

		pos += (size_t) snprintf(cmd + pos, sizeof(cmd) - pos, "\"%s\"", exe);
		for (i = 0; argv[i] != NULL && pos < sizeof(cmd); i++)
			pos += (size_t) snprintf(cmd + pos, sizeof(cmd) - pos, " \"%s\"", argv[i]);

		pipe = popen(cmd, "w");
		if (pipe == NULL)
			return -1;
		if (input_path)
		{
			FILE	   *in = fopen(input_path, "rb");

			if (in == NULL)
			{
				pclose(pipe);
				return -1;
			}
			while ((n = fread(buf, 1, sizeof(buf), in)) > 0)
				fwrite(buf, 1, n, pipe);
			fclose(in);
		}
		if (input_text)
			fputs(input_text, pipe);
		return pclose(pipe);
	}
#endif
}

static int
run_tool(const char *tool, const char *arg)
{
	char		exe[MAXPATH];
	const char *argv[2];

	joinpath(exe, sizeof(exe), weaver_path, tool);
#ifdef _WIN32
	{
		char		exe_exe[MAXPATH];

		snprintf(exe_exe, sizeof(exe_exe), "%s.exe", exe);
		if (file_exists(exe_exe))
			snprintf(exe, sizeof(exe), "%s", exe_exe);
	}
	argv[0] = arg;
	argv[1] = NULL;
	return run_process_win32(exe, argv, NULL, NULL);
#else
	{
		char		cmd[MAXPATH * 2];

		(void) argv;
		snprintf(cmd, sizeof(cmd), "\"%s\" \"%s\"", exe, arg);
		return system(cmd);
	}
#endif
}

/*
 * Copy a BKI file line-by-line, replacing every occurrence of "WEAVERDB"
 * (when superuser != NULL) and "PGUID" in any order without buffer overflow.
 */
static void
substitute_bki(const char *src_path, const char *dst_path,
			   const char *superuser, int superuserid)
{
	FILE	   *in = fopen(src_path, "rb");
	FILE	   *out;
	char		line[8192];

	if (in == NULL)
		die("cannot read BKI template file");
	out = fopen(dst_path, "wb");
	if (out == NULL)
	{
		fclose(in);
		die("cannot write temporary BKI file");
	}

	while (fgets(line, sizeof(line), in))
	{
		const char *p = line;

		while (*p != '\0')
		{
			const char *hit_user = superuser ? strstr(p, "WEAVERDB") : NULL;
			const char *hit_uid = strstr(p, "PGUID");
			const char *next = NULL;
			int			is_user = 0;

			if (hit_user && (!hit_uid || hit_user < hit_uid))
			{
				next = hit_user;
				is_user = 1;
			}
			else if (hit_uid)
			{
				next = hit_uid;
				is_user = 0;
			}

			if (next == NULL)
			{
				if (fputs(p, out) == EOF)
					goto write_err;
				break;
			}

			if (next > p)
			{
				if (fwrite(p, 1, (size_t) (next - p), out) != (size_t) (next - p))
					goto write_err;
			}

			if (is_user)
			{
				if (fputs(superuser, out) == EOF)
					goto write_err;
				p = next + 8;
			}
			else
			{
				if (fprintf(out, "%d", superuserid) < 0)
					goto write_err;
				p = next + 5;
			}
		}
	}

	if (ferror(in))
	{
		fclose(in);
		fclose(out);
		remove(dst_path);
		die("error reading BKI template file");
	}
	fclose(in);
	if (fclose(out) != 0)
	{
		remove(dst_path);
		die("error flushing temporary BKI file");
	}
	return;

write_err:
	fclose(in);
	fclose(out);
	remove(dst_path);
	die("error writing temporary BKI file");
}

static void
usage(void)
{
	fprintf(stderr,
			"initdb initializes a WeaverDB database cluster.\n\n"
			"Usage:\n"
			"  initdb [options] -D datadir\n\n"
			"Options:\n"
			"  -D, --weaverdata <datadir>  location for this database\n"
			"  -L, --weaverlib <libdir>    location of initdb template files\n"
			"  -a, --anonymous             set up an anonymous database\n"
			"  -n, --noclean               do not clean up after errors\n");
}

int
main(int argc, char **argv)
{
	int			i;
	char		path[MAXPATH];
	char		template_bki[MAXPATH];
	char		global_bki[MAXPATH];
	char		template_descr[MAXPATH];
	char		global_descr[MAXPATH];
	char		data_opt[MAXPATH + 4];
	char		self[MAXPATH];
	const char *superuser = "anonymous";
	int			superuserid = 0;

#ifdef _WIN32
	DWORD		self_len;

	_fmode = _O_BINARY;
	if (_fileno(stdin) >= 0)
		_setmode(_fileno(stdin), _O_BINARY);
	if (_fileno(stdout) >= 0)
		_setmode(_fileno(stdout), _O_BINARY);
	if (_fileno(stderr) >= 0)
		_setmode(_fileno(stderr), _O_BINARY);
	self_len = GetModuleFileNameA(NULL, self, sizeof(self));
	if (self_len == 0 || self_len >= sizeof(self))
		die("cannot determine initdb path");
#else
	snprintf(self, sizeof(self), "%s", argv[0]);
#endif
	dirname_of(self, weaver_path, sizeof(weaver_path));

	for (i = 1; i < argc; i++)
	{
		if (strcmp(argv[i], "-D") == 0 || strcmp(argv[i], "--weaverdata") == 0)
		{
			if (i + 1 >= argc)
				die("missing data directory");
			snprintf(weaver_data, sizeof(weaver_data), "%s", argv[++i]);
		}
		else if (strncmp(argv[i], "--weaverdata=", 13) == 0)
			snprintf(weaver_data, sizeof(weaver_data), "%s", argv[i] + 13);
		else if (strncmp(argv[i], "-D", 2) == 0 && argv[i][2] != '\0')
			snprintf(weaver_data, sizeof(weaver_data), "%s", argv[i] + 2);
		else if (strcmp(argv[i], "-L") == 0 || strcmp(argv[i], "--weaverlib") == 0)
		{
			if (i + 1 >= argc)
				die("missing library directory");
			snprintf(weaver_lib, sizeof(weaver_lib), "%s", argv[++i]);
		}
		else if (strncmp(argv[i], "--weaverlib=", 12) == 0)
			snprintf(weaver_lib, sizeof(weaver_lib), "%s", argv[i] + 12);
		else if (strcmp(argv[i], "-a") == 0 || strcmp(argv[i], "--anonymous") == 0)
			anonymous = 1;
		else if (strcmp(argv[i], "-n") == 0 || strcmp(argv[i], "--noclean") == 0)
			noclean = 1;
		else if (strcmp(argv[i], "-?") == 0 || strcmp(argv[i], "--help") == 0)
		{
			usage();
			return 0;
		}
		else if (argv[i][0] != '-')
			snprintf(weaver_data, sizeof(weaver_data), "%s", argv[i]);
		else
		{
			usage();
			return 1;
		}
	}

	if (weaver_data[0] == '\0')
	{
		const char *env = getenv("WEAVERDATA");

		if (env)
			snprintf(weaver_data, sizeof(weaver_data), "%s", env);
	}
	if (weaver_data[0] == '\0')
		die("You must identify where the data for this database system will reside.");

	if (!anonymous)
	{
		anonymous = 1;
		fprintf(stderr, "Setting up anonymous database\n");
	}

	/* Find BKI templates next to the binaries: ../lib or ../lib/weaver. */
	if (weaver_lib[0] == '\0')
	{
		char		parent[MAXPATH];

		dirname_of(weaver_path, parent, sizeof(parent));
		joinpath(weaver_lib, sizeof(weaver_lib), parent, "lib");
		joinpath(template_bki, sizeof(template_bki), weaver_lib, "local1_template1.bki.source");
		if (!file_exists(template_bki))
		{
			char		alt[MAXPATH];

			joinpath(alt, sizeof(alt), weaver_lib, "weaver");
			joinpath(template_bki, sizeof(template_bki), alt, "local1_template1.bki.source");
			if (file_exists(template_bki))
				snprintf(weaver_lib, sizeof(weaver_lib), "%s", alt);
		}
	}
	joinpath(template_bki, sizeof(template_bki), weaver_lib, "local1_template1.bki.source");
	joinpath(global_bki, sizeof(global_bki), weaver_lib, "global1.bki.source");
	joinpath(template_descr, sizeof(template_descr), weaver_lib, "local1_template1.description");
	joinpath(global_descr, sizeof(global_descr), weaver_lib, "global1.description");

	if (!file_exists(template_bki) || !file_exists(global_bki))
		die("Could not find the lib directory that contains the initdb input files.");

	joinpath(path, sizeof(path), weaver_data, "WEAVER_VERSION");
	if (file_exists(path))
		die("WEAVER_VERSION already exists; initdb has already been run.");

	printf("This database system will be initialized with username \"%s\".\n", superuser);

	if (!file_exists(weaver_data))
		created_datadir = 1;
	ensure_dir(weaver_data);
	joinpath(path, sizeof(path), weaver_data, "base");
	ensure_dir(path);
	joinpath(path, sizeof(path), weaver_data, "weaver_xlog");
	ensure_dir(path);
	joinpath(path, sizeof(path), weaver_data, "base");
	joinpath(path, sizeof(path), path, "template1");
	ensure_dir(path);

	snprintf(data_opt, sizeof(data_opt), "-D%s", weaver_data);

	{
		const char *firstrun_argv[] = {"-boot", "-x", "-C", "-F", data_opt, "-Q", "template1", NULL};
		const char *backend_argv[] = {"-boot", "-C", "-F", data_opt, "-Q", "template1", NULL};
		const char *pgsql_argv[] = {"-o", NULL_DEVICE, "-O", "-F", "-Q", data_opt, "template1", NULL};
		char		tmpname[MAXPATH];

		printf("Creating template database in %s%cbase%ctemplate1\n",
			   weaver_data, PATH_SEP, PATH_SEP);

		snprintf(tmpname, sizeof(tmpname), "%s%cinitdb.template.bki", weaver_data, PATH_SEP);
		substitute_bki(template_bki, tmpname, NULL, superuserid);
		if (run_backend(firstrun_argv, tmpname, NULL) != 0)
		{
			remove(tmpname);
			die("backend bootstrap of template1 failed");
		}
		remove(tmpname);

		joinpath(path, sizeof(path), weaver_data, "base");
		joinpath(path, sizeof(path), path, "template1");
		if (run_tool("weaver_version", path) != 0)
			die("weaver_version failed for template1");

		printf("Creating global relations in %s%cbase\n", weaver_data, PATH_SEP);
		snprintf(tmpname, sizeof(tmpname), "%s%cinitdb.global.bki", weaver_data, PATH_SEP);
		substitute_bki(global_bki, tmpname, superuser, superuserid);
		if (run_backend(backend_argv, tmpname, NULL) != 0)
		{
			remove(tmpname);
			die("backend bootstrap of global relations failed");
		}
		remove(tmpname);

		if (run_tool("weaver_version", weaver_data) != 0)
			die("weaver_version failed for the data directory");

		{
			char		insert[512];

			snprintf(insert, sizeof(insert),
					 "open weaver_database\n"
					 "insert (template1 %d 0 template1)\n"
					 "close weaver_database\n",
					 superuserid);
			if (run_backend(backend_argv, NULL, insert) != 0)
				die("failed to add template1 to weaver_database");
		}

		if (run_backend(pgsql_argv, NULL,
						"CREATE VIEW weaver_user AS "
						"SELECT usename, usesysid, usecreatedb, usetrace, usesuper, usecatupd, "
						"'********'::text as passwd, valuntil FROM weaver_shadow\n") != 0)
			die("failed to create weaver_user");

		if (run_backend(pgsql_argv, NULL,
						"CREATE VIEW weaver_rules AS "
						"SELECT C.relname AS tablename, R.rulename AS rulename, "
						"weaver_get_ruledef(R.rulename) AS definition "
						"FROM weaver_rewrite R, weaver_class C "
						"WHERE R.rulename !~ '^_RET' AND C.oid = R.ev_class;\n") != 0)
			die("failed to create weaver_rules");

		if (run_backend(pgsql_argv, NULL,
						"CREATE VIEW weaver_views AS "
						"SELECT C.relname AS viewname, weaver_get_userbyid(C.relowner) AS viewowner, "
						"weaver_get_viewdef(C.relname) AS definition "
						"FROM weaver_class C WHERE C.relhasrules AND EXISTS ("
						"SELECT rulename FROM weaver_rewrite R WHERE ev_class = C.oid AND ev_type = '1')\n") != 0)
			die("failed to create weaver_views");

		if (run_backend(pgsql_argv, NULL,
						"CREATE VIEW weaver_tables AS "
						"SELECT C.relname AS tablename, weaver_get_userbyid(C.relowner) AS tableowner, "
						"C.relhasindex AS hasindexes, C.relhasrules AS hasrules, "
						"(C.reltriggers > 0) AS hastriggers FROM weaver_class C "
						"WHERE C.relkind IN ('r', 's') AND NOT EXISTS ("
						"SELECT rulename FROM weaver_rewrite WHERE ev_class = C.oid AND ev_type = '1')\n") != 0)
			die("failed to create weaver_tables");

		if (run_backend(pgsql_argv, NULL,
						"CREATE VIEW weaver_indexes AS "
						"SELECT C.relname AS tablename, I.relname AS indexname, "
						"weaver_get_indexdef(X.indexrelid) AS indexdef "
						"FROM weaver_index X, weaver_class C, weaver_class I "
						"WHERE C.oid = X.indrelid AND I.oid = X.indexrelid\n") != 0)
			die("failed to create weaver_indexes");

		{
			FILE	   *tmp;
			FILE	   *in;
			char		buf[8192];
			size_t		n;

			snprintf(tmpname, sizeof(tmpname), "%s%cinitdb.descr", weaver_data, PATH_SEP);
			tmp = fopen(tmpname, "wb");
			if (tmp == NULL)
				die("cannot write description temp file");
			if (fputs("COPY weaver_description FROM STDIN\n", tmp) == EOF)
			{
				fclose(tmp);
				remove(tmpname);
				die("error writing description temp file");
			}
			in = fopen(template_descr, "rb");
			if (in)
			{
				while ((n = fread(buf, 1, sizeof(buf), in)) > 0)
				{
					if (fwrite(buf, 1, n, tmp) != n)
					{
						fclose(in);
						fclose(tmp);
						remove(tmpname);
						die("error writing description temp file");
					}
				}
				fclose(in);
			}
			in = fopen(global_descr, "rb");
			if (in)
			{
				while ((n = fread(buf, 1, sizeof(buf), in)) > 0)
				{
					if (fwrite(buf, 1, n, tmp) != n)
					{
						fclose(in);
						fclose(tmp);
						remove(tmpname);
						die("error writing description temp file");
					}
				}
				fclose(in);
			}
			if (fclose(tmp) != 0)
			{
				remove(tmpname);
				die("error flushing description temp file");
			}
			printf("Loading weaver_description.\n");
			if (run_backend(pgsql_argv, tmpname, NULL) != 0)
			{
				remove(tmpname);
				die("failed to load weaver_description");
			}
			remove(tmpname);
		}
	}

	printf("\nSuccess. You can now start the database.\n");
	return 0;
}
