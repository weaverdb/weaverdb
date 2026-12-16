/*-------------------------------------------------------------------------
 *
 * weaver_version.c
 *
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
#include <stdlib.h>
#include <stdio.h>

#include "version.h"			/* interface to SetWeaverVersion */



int
main(int argc, char **argv)
{
	int			retcode;		/* our eventual return code */
	char	   *reason;			/* Reason that SetWeaverVersion failed, NULL
								 * if it didn't. */

	if (argc < 2)
	{
		fprintf(stderr, "weaver_version: missing argument\n");
		exit(1);
	}
	SetWeaverVersion(argv[1], &reason);
	if (reason)
	{
		fprintf(stderr,
				"weaver_version is unable to create the WEAVER_VERSION file. "
				"SetWeaverVersion gave this reason: %s\n",
				reason);
		retcode = 10;
	}
	else
		retcode = 0;
	return retcode;
}
