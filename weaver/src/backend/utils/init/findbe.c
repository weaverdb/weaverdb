/*-------------------------------------------------------------------------
 *
 * findbe.c
 *
 * Portions Copyright (c) 2000-2024, Myron Scott  <myron@weaverdb.org>
 * Portions Copyright (c) 1996-2000, PostgreSQL, Inc
 * Portions Copyright (c) 1994, Regents of the University of California
 *
 *
 * IDENTIFICATION
 *
 *
 *-------------------------------------------------------------------------
 */



#include <grp.h>
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>

#include "weaverdb.h"
#include "miscadmin.h"

#ifndef S_IRUSR					/* XXX [TRH] should be in a header */
#define S_IRUSR		 S_IREAD
#define S_IWUSR		 S_IWRITE
#define S_IXUSR		 S_IEXEC
#define S_IRGRP		 ((S_IRUSR)>>3)
#define S_IWGRP		 ((S_IWUSR)>>3)
#define S_IXGRP		 ((S_IXUSR)>>3)
#define S_IROTH		 ((S_IRUSR)>>6)
#define S_IWOTH		 ((S_IWUSR)>>6)
#define S_IXOTH		 ((S_IXUSR)>>6)
#endif

/*
 * ValidateBinary -- validate "path" as a POSTMASTER/WEAVERDB executable file
 *
 * returns 0 if the file is found and no error is encountered.
 *		  -1 if the regular file "path" does not exist or cannot be executed.
 *		  -2 if the file is otherwise valid but cannot be read.
 */
int
ValidateBinary(char *path)
{
	struct stat buf;
	uid_t		euid;
	struct group *gp;
	struct passwd *pwp;
	int			i;
	int			is_r = 0;
	int			is_x = 0;
	int			in_grp = 0;

	/*
	 * Ensure that the file exists and is a regular file.
	 *
	 * XXX if you have a broken system where stat() looks at the symlink
	 * instead of the underlying file, you lose.
	 */
	if (strlen(path) >= MAXPGPATH)
	{
		if (DebugLvl > 1)
			fprintf(stderr, "ValidateBinary: pathname \"%s\" is too long\n",
					path);
		return -1;
	}

	if (stat(path, &buf) < 0)
	{
		if (DebugLvl > 1)
			fprintf(stderr, "ValidateBinary: can't stat \"%s\"\n",
					path);
		return -1;
	}
	if (!(buf.st_mode & S_IFREG))
	{
		if (DebugLvl > 1)
			fprintf(stderr, "ValidateBinary: \"%s\" is not a regular file\n",
					path);
		return -1;
	}

#ifdef _WIN32
	/* MinGW stat() often leaves execute bits clear on .exe files. */
	if (buf.st_mode & S_IRUSR)
		return 0;
#endif

	/*
	 * Ensure that we are using an authorized backend.
	 *
	 * XXX I'm open to suggestions here.  I would like to enforce ownership
	 * of binaries by user "weaverdb" but people seem to like to run as
	 * users other than "weaverdb"...
	 */

	/*
	 * Ensure that the file is both executable and readable (required for
	 * dynamic loading).
	 *
	 * We use the effective uid here because the backend will not have
	 * executed setuid() by the time it calls this routine.
	 */
	euid = geteuid();
	if (euid == buf.st_uid)
	{
		is_r = buf.st_mode & S_IRUSR;
		is_x = buf.st_mode & S_IXUSR;
		if (DebugLvl > 1 && !(is_r && is_x))
			fprintf(stderr, "ValidateBinary: \"%s\" is not user read/execute\n",
					path);
		return is_x ? (is_r ? 0 : -2) : -1;
	}
	pwp = getpwuid(euid);
	if (pwp)
	{
		if (pwp->pw_gid == buf.st_gid)
			++in_grp;
		else if (pwp->pw_name &&
				 (gp = getgrgid(buf.st_gid)))
		{
			for (i = 0; gp->gr_mem[i]; ++i)
			{
				if (!strcmp(gp->gr_mem[i], pwp->pw_name))
				{
					++in_grp;
					break;
				}
			}
		}
		if (in_grp)
		{
			is_r = buf.st_mode & S_IRGRP;
			is_x = buf.st_mode & S_IXGRP;
			if (DebugLvl > 1 && !(is_r && is_x))
				fprintf(stderr, "ValidateBinary: \"%s\" is not group read/execute\n",
						path);
			return is_x ? (is_r ? 0 : -2) : -1;
		}
	}
	is_r = buf.st_mode & S_IROTH;
	is_x = buf.st_mode & S_IXOTH;
	if (DebugLvl > 1 && !(is_r && is_x))
		fprintf(stderr, "ValidateBinary: \"%s\" is not other read/execute\n",
				path);
	return is_x ? (is_r ? 0 : -2) : -1;
}

/*
 * FindExec -- find an absolute path to a valid backend executable
 *
 * The reason we have to work so hard to find an absolute path is that
 * we need to feed the binary the location of its actual executable file,
 * otherwise, we can't do dynamic loading.  It needs a full pathname because
 * we change directories to the /data directory.
 */
int
FindExec(char *full_path, char *argv0, char *binary_name)
{
	char		buf[MAXPGPATH + 2];
	char	   *p;
	char	   *path,
			   *startp,
			   *endp;
	int			pathlen;

	/*
	 * for the postmaster: First try: use the binary that's located in the
	 * same directory as the postmaster, if it was invoked with an
	 * explicit path. Presumably the user used an explicit path because it
	 * wasn't in PATH, and we don't want to use incompatible executables.
	 *
	 * This has the neat property that it works for installed binaries, old
	 * source trees (obj/support/post{master,gres}) and new marc source
	 * trees (obj/post{master,gres}) because they all put the two binaries
	 * in the same place.
	 *
	 * for the binary: First try: if we're given some kind of path, use it
	 * (making sure that a relative path is made absolute before returning
	 * it).
	 */
	{
		char	   *slash = argv0 ? strrchr(argv0, '/') : NULL;
#ifdef _WIN32
		char	   *bslash = argv0 ? strrchr(argv0, '\\') : NULL;
		int			absolute;

		if (bslash && (!slash || bslash > slash))
			slash = bslash;
		absolute = (argv0 && (argv0[0] == '/' || argv0[0] == '\\' ||
							  (argv0[0] != '\0' && argv0[1] == ':' &&
							   (argv0[2] == '\\' || argv0[2] == '/'))));
#else
		int			absolute = (argv0 && argv0[0] == '/');
#endif
		if (slash && slash[1])
		{
			char		cwd[MAXPGPATH];
			size_t		dirlen = (size_t) (slash - argv0) + 1;

			if (absolute || !getcwd(cwd, sizeof(cwd)))
				snprintf(buf, sizeof(buf), "%.*s%s", (int) dirlen, argv0, binary_name);
			else
				snprintf(buf, sizeof(buf), "%s/%.*s%s", cwd, (int) dirlen, argv0, binary_name);

			if (!ValidateBinary(buf))
			{
				snprintf(full_path, MAXPGPATH, "%s", buf);
				if (DebugLvl)
					fprintf(stderr, "FindExec: found \"%s\" using argv[0]\n",
							full_path);
				return 0;
			}
#ifdef _WIN32
			{
				size_t		blen = strlen(buf);

				if (blen < 4 || strcasecmp(buf + blen - 4, ".exe") != 0)
				{
					if (blen + 4 < sizeof(buf))
					{
						strcat(buf, ".exe");
						if (!ValidateBinary(buf))
						{
							snprintf(full_path, MAXPGPATH, "%s", buf);
							return 0;
						}
					}
				}
			}
#endif
			fprintf(stderr, "FindExec: invalid binary \"%s\"\n",
					buf);
			return -1;
		}
	}

	/*
	 * Second try: since no explicit path was supplied, the user must have
	 * been relying on PATH.  We'll use the same PATH.
	 */
	if ((p = getenv("PATH")) && *p)
	{
		if (DebugLvl)
			fprintf(stderr, "FindExec: searching PATH ...\n");
		pathlen = strlen(p);
		path = os_malloc(pathlen + 1);
		strcpy(path, p);
#ifdef _WIN32
		for (startp = path, endp = strchr(path, ';');
			 startp && *startp;
			 startp = endp + 1, endp = strchr(startp, ';'))
#else
		for (startp = path, endp = strchr(path, ':');
			 startp && *startp;
			 startp = endp + 1, endp = strchr(startp, ':'))
#endif
		{
			char	   *entry = startp;
			int			vrc;

			if (startp == endp) /* it's a "::" or ";;" */
				continue;
			if (endp)
				*endp = '\0';
#ifdef _WIN32
			/* Strip surrounding quotes used in Windows PATH entries. */
			if (entry[0] == '"')
			{
				size_t		elen;

				entry++;
				elen = strlen(entry);
				if (elen > 0 && entry[elen - 1] == '"')
					entry[elen - 1] = '\0';
			}
			if (entry[0] == '\0')
			{
				if (!endp)
					break;
				continue;
			}
			{
				char		cwd[MAXPGPATH];
				int			is_abs = (entry[0] == '/' || entry[0] == '\\' ||
									  (entry[0] != '\0' && entry[1] == ':' &&
									   (entry[2] == '\\' || entry[2] == '/')));

				if (is_abs || !getcwd(cwd, sizeof(cwd)))
					snprintf(buf, sizeof(buf), "%s/%s", entry, binary_name);
				else
					snprintf(buf, sizeof(buf), "%s/%s/%s", cwd, entry, binary_name);
			}
#else
			{
				char		cwd[MAXPGPATH];

				if (*entry == '/' || !getcwd(cwd, sizeof(cwd)))
					snprintf(buf, sizeof(buf), "%s/%s", entry, binary_name);
				else
					snprintf(buf, sizeof(buf), "%s/%s/%s", cwd, entry, binary_name);
			}
#endif
			vrc = ValidateBinary(buf);
#ifdef _WIN32
			if (vrc == -1)
			{
				size_t		blen = strlen(buf);

				if ((blen < 4 || strcasecmp(buf + blen - 4, ".exe") != 0) &&
					blen + 4 < sizeof(buf))
				{
					strcat(buf, ".exe");
					vrc = ValidateBinary(buf);
				}
			}
#endif
			switch (vrc)
			{
				case 0: /* found ok */
					snprintf(full_path, MAXPGPATH, "%s", buf);
					if (DebugLvl)
						fprintf(stderr, "FindExec: found \"%s\" using PATH\n",
								full_path);
					os_free(path);
					return 0;
				case -1:		/* wasn't even a candidate, keep looking */
					break;
				case -2:		/* found but disqualified */
					fprintf(stderr, "FindExec: could not read binary \"%s\"\n",
							buf);
					os_free(path);
					return -1;
			}
			if (!endp)			/* last one */
				break;
		}
		os_free(path);
	}

	fprintf(stderr, "FindExec: could not find a %s to execute...\n", binary_name);
	return -1;
}
