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
#define mkdir_p(path) _mkdir(path)
#else
#include <unistd.h>
#define PATH_SEP '/'
#define mkdir_p(path) mkdir(path, 0700)
#endif

#define MAXPATH 1024

static char weaver_path[MAXPATH];
static char weaver_lib[MAXPATH];
static char weaver_data[MAXPATH];
static int	anonymous = 0;
static int	noclean = 0;

static void
die(const char *msg)
{
	fprintf(stderr, "initdb: %s\n", msg);
	if (!noclean && weaver_data[0] != '\0')
	{
		fprintf(stderr, "Removing %s.\n", weaver_data);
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
	snprintf(out, outlen, "%s%c%s", a, PATH_SEP, b);
}

static int
run_backend(const char *args, const char *input_path, const char *input_text)
{
	char		cmd[MAXPATH * 2];
	char		exe[MAXPATH];
	FILE	   *pipe;
	FILE	   *in;
	char		buf[8192];
	size_t		n;

	joinpath(exe, sizeof(exe), weaver_path, "weaverdb.exe");
	if (!file_exists(exe))
		joinpath(exe, sizeof(exe), weaver_path, "weaverdb");

	snprintf(cmd, sizeof(cmd), "\"%s\" %s", exe, args);

#ifdef _WIN32
	/* Binary pipe: text mode would turn BKI newlines into CR LF. */
	pipe = _popen(cmd, "wb");
#else
	pipe = popen(cmd, "w");
#endif
	if (pipe == NULL)
		return -1;

	if (input_path)
	{
		in = fopen(input_path, "rb");
		if (in == NULL)
		{
#ifdef _WIN32
			_pclose(pipe);
#else
			pclose(pipe);
#endif
			return -1;
		}
		while ((n = fread(buf, 1, sizeof(buf), in)) > 0)
			fwrite(buf, 1, n, pipe);
		fclose(in);
	}
	if (input_text)
		fputs(input_text, pipe);

#ifdef _WIN32
	return _pclose(pipe);
#else
	return pclose(pipe);
#endif
}

static int
run_tool(const char *tool, const char *arg)
{
	char		cmd[MAXPATH * 2];
	char		exe[MAXPATH];

	joinpath(exe, sizeof(exe), weaver_path, tool);
#ifdef _WIN32
	{
		char		exe_exe[MAXPATH];

		snprintf(exe_exe, sizeof(exe_exe), "%s.exe", exe);
		if (file_exists(exe_exe))
			snprintf(exe, sizeof(exe), "%s", exe_exe);
	}
	/*
	 * cmd.exe strips the first and last quote when the command starts
	 * with a quote, so wrap the whole command in an extra pair.
	 */
	snprintf(cmd, sizeof(cmd), "\"\"%s\" \"%s\"\"", exe, arg);
	return system(cmd);
#else
	snprintf(cmd, sizeof(cmd), "\"%s\" \"%s\"", exe, arg);
	return system(cmd);
#endif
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
	char		backend_args[MAXPATH];
	char		firstrun[MAXPATH];
	char		pgsql_opt[MAXPATH];
	char		self[MAXPATH];
	const char *superuser = "anonymous";
	int			superuserid = 0;

#ifdef _WIN32
	_fmode = _O_BINARY;
	_setmode(_fileno(stdin), _O_BINARY);
	_setmode(_fileno(stdout), _O_BINARY);
	_setmode(_fileno(stderr), _O_BINARY);
	if (GetModuleFileNameA(NULL, self, sizeof(self)) == 0)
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
		else if (strncmp(argv[i], "-D", 2) == 0 && argv[i][2] != '\0')
			snprintf(weaver_data, sizeof(weaver_data), "%s", argv[i] + 2);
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

	/* Find BKI templates next to the binaries: ../lib from bin/. */
	dirname_of(weaver_path, weaver_lib, sizeof(weaver_lib));
	joinpath(path, sizeof(path), weaver_lib, "lib");
	snprintf(weaver_lib, sizeof(weaver_lib), "%s", path);
	joinpath(template_bki, sizeof(template_bki), weaver_lib, "local1_template1.bki.source");
	if (!file_exists(template_bki))
	{
		/* CMake writes BKI files into weaver/lib. */
		joinpath(template_bki, sizeof(template_bki), weaver_lib, "local1_template1.bki.source");
	}
	joinpath(global_bki, sizeof(global_bki), weaver_lib, "global1.bki.source");
	joinpath(template_descr, sizeof(template_descr), weaver_lib, "local1_template1.description");
	joinpath(global_descr, sizeof(global_descr), weaver_lib, "global1.description");

	if (!file_exists(template_bki) || !file_exists(global_bki))
		die("Could not find the lib directory that contains the initdb input files.");

	joinpath(path, sizeof(path), weaver_data, "WEAVER_VERSION");
	if (file_exists(path))
		die("WEAVER_VERSION already exists; initdb has already been run.");

	printf("This database system will be initialized with username \"%s\".\n", superuser);

	mkdir_p(weaver_data);
	joinpath(path, sizeof(path), weaver_data, "base");
	mkdir_p(path);
	joinpath(path, sizeof(path), weaver_data, "weaver_xlog");
	mkdir_p(path);
	joinpath(path, sizeof(path), weaver_data, "base");
	joinpath(path, sizeof(path), path, "template1");
	mkdir_p(path);

	snprintf(firstrun, sizeof(firstrun), "-boot -x -C -F -D%s -Q template1", weaver_data);
	snprintf(backend_args, sizeof(backend_args), "-boot -C -F -D%s -Q template1", weaver_data);
	snprintf(pgsql_opt, sizeof(pgsql_opt), "-o NUL -O -F -Q -D%s template1", weaver_data);

	printf("Creating template database in %s%cbase%ctemplate1\n",
		   weaver_data, PATH_SEP, PATH_SEP);

	/* Substitute PGUID in the template BKI by streaming through a temp file. */
	{
		FILE	   *in = fopen(template_bki, "rb");
		FILE	   *tmp;
		char		tmpname[MAXPATH];
		char		line[8192];

		if (in == NULL)
			die("cannot read template BKI");
		snprintf(tmpname, sizeof(tmpname), "%s%cinitdb.template.bki", weaver_data, PATH_SEP);
		tmp = fopen(tmpname, "wb");
		if (tmp == NULL)
			die("cannot write temporary BKI");
		while (fgets(line, sizeof(line), in))
		{
			char	   *p = line;
			char	   *hit;

			while ((hit = strstr(p, "PGUID")) != NULL)
			{
				fwrite(p, 1, (size_t) (hit - p), tmp);
				fprintf(tmp, "%d", superuserid);
				p = hit + 5;
			}
			fputs(p, tmp);
		}
		fclose(in);
		fclose(tmp);
		if (run_backend(firstrun, tmpname, NULL) != 0)
			die("backend bootstrap of template1 failed");
		remove(tmpname);
	}

	joinpath(path, sizeof(path), weaver_data, "base");
	joinpath(path, sizeof(path), path, "template1");
	if (run_tool("weaver_version", path) != 0)
		die("weaver_version failed for template1");

	printf("Creating global relations in %s%cbase\n", weaver_data, PATH_SEP);
	{
		FILE	   *in = fopen(global_bki, "rb");
		FILE	   *tmp;
		char		tmpname[MAXPATH];
		char		line[8192];

		if (in == NULL)
			die("cannot read global BKI");
		snprintf(tmpname, sizeof(tmpname), "%s%cinitdb.global.bki", weaver_data, PATH_SEP);
		tmp = fopen(tmpname, "wb");
		if (tmp == NULL)
			die("cannot write temporary global BKI");
		while (fgets(line, sizeof(line), in))
		{
			char	   *p = line;
			char	   *hit;

			while ((hit = strstr(p, "WEAVERDB")) != NULL)
			{
				fwrite(p, 1, (size_t) (hit - p), tmp);
				fputs(superuser, tmp);
				p = hit + 8;
			}
			{
				char	   *rest = p;
				char		out[8192];
				char	   *dst = out;

				while ((hit = strstr(rest, "PGUID")) != NULL)
				{
					memcpy(dst, rest, (size_t) (hit - rest));
					dst += hit - rest;
					dst += sprintf(dst, "%d", superuserid);
					rest = hit + 5;
				}
				strcpy(dst, rest);
				fputs(out, tmp);
			}
		}
		fclose(in);
		fclose(tmp);
		if (run_backend(backend_args, tmpname, NULL) != 0)
			die("backend bootstrap of global relations failed");
		remove(tmpname);
	}

	if (run_tool("weaver_version", weaver_data) != 0)
		die("weaver_version failed for the data directory");

	{
		char		insert[512];

		snprintf(insert, sizeof(insert),
				 "open weaver_database\n"
				 "insert (template1 %d 0 template1)\n"
				 "close weaver_database\n",
				 superuserid);
		if (run_backend(backend_args, NULL, insert) != 0)
			die("failed to add template1 to weaver_database");
	}

	if (run_backend(pgsql_opt, NULL,
					"CREATE VIEW weaver_user AS "
					"SELECT usename, usesysid, usecreatedb, usetrace, usesuper, usecatupd, "
					"'********'::text as passwd, valuntil FROM weaver_shadow\n") != 0)
		die("failed to create weaver_user");

	if (run_backend(pgsql_opt, NULL,
					"CREATE VIEW weaver_rules AS "
					"SELECT C.relname AS tablename, R.rulename AS rulename, "
					"weaver_get_ruledef(R.rulename) AS definition "
					"FROM weaver_rewrite R, weaver_class C "
					"WHERE R.rulename !~ '^_RET' AND C.oid = R.ev_class;\n") != 0)
		die("failed to create weaver_rules");

	if (run_backend(pgsql_opt, NULL,
					"CREATE VIEW weaver_views AS "
					"SELECT C.relname AS viewname, weaver_get_userbyid(C.relowner) AS viewowner, "
					"weaver_get_viewdef(C.relname) AS definition "
					"FROM weaver_class C WHERE C.relhasrules AND EXISTS ("
					"SELECT rulename FROM weaver_rewrite R WHERE ev_class = C.oid AND ev_type = '1')\n") != 0)
		die("failed to create weaver_views");

	if (run_backend(pgsql_opt, NULL,
					"CREATE VIEW weaver_tables AS "
					"SELECT C.relname AS tablename, weaver_get_userbyid(C.relowner) AS tableowner, "
					"C.relhasindex AS hasindexes, C.relhasrules AS hasrules, "
					"(C.reltriggers > 0) AS hastriggers FROM weaver_class C "
					"WHERE C.relkind IN ('r', 's') AND NOT EXISTS ("
					"SELECT rulename FROM weaver_rewrite WHERE ev_class = C.oid AND ev_type = '1')\n") != 0)
		die("failed to create weaver_tables");

	if (run_backend(pgsql_opt, NULL,
					"CREATE VIEW weaver_indexes AS "
					"SELECT C.relname AS tablename, I.relname AS indexname, "
					"weaver_get_indexdef(X.indexrelid) AS indexdef "
					"FROM weaver_index X, weaver_class C, weaver_class I "
					"WHERE C.oid = X.indrelid AND I.oid = X.indexrelid\n") != 0)
		die("failed to create weaver_indexes");

	{
		FILE	   *tmp;
		char		tmpname[MAXPATH];
		FILE	   *in;
		char		buf[8192];
		size_t		n;

		snprintf(tmpname, sizeof(tmpname), "%s%cinitdb.descr", weaver_data, PATH_SEP);
		tmp = fopen(tmpname, "wb");
		if (tmp == NULL)
			die("cannot write description temp file");
		fputs("COPY weaver_description FROM STDIN\n", tmp);
		in = fopen(template_descr, "rb");
		if (in)
		{
			while ((n = fread(buf, 1, sizeof(buf), in)) > 0)
				fwrite(buf, 1, n, tmp);
			fclose(in);
		}
		in = fopen(global_descr, "rb");
		if (in)
		{
			while ((n = fread(buf, 1, sizeof(buf), in)) > 0)
				fwrite(buf, 1, n, tmp);
			fclose(in);
		}
		fclose(tmp);
		printf("Loading weaver_description.\n");
		if (run_backend(pgsql_opt, tmpname, NULL) != 0)
			die("failed to load weaver_description");
		remove(tmpname);
	}

	printf("\nSuccess. You can now start the database.\n");
	return 0;
}
