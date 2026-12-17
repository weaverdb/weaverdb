/*-------------------------------------------------------------------------
 *
 * weaver_version.h
 *	  definition of the system "version" relation (weaver_version)
 *	  along with the relation's initial contents.
 *
 * NOTE: this table has nothing to do with the overall WeaverDB system
 * version or anything like that.  It is for defining individual relations
 * that have multiple concurrently-existing versions.  Yes, there used to
 * be such a feature in WeaverDB, but it's been broken for a long time
 * (see src/backend/commands/_deadcode/version.c).	The weaver_version table
 * isn't even created at present.
 *
 *
 * Portions Copyright (c) 2000-2024, Myron Scott  <myron@weaverdb.org>
 * Portions Copyright (c) 1996-2000, PostgreSQL, Inc
 * Portions Copyright (c) 1994, Regents of the University of California
 *
 *
 *
 * NOTES
 *	  the genbki.sh script reads this file and generates .bki
 *	  information from the DATA() statements.
 *
 *-------------------------------------------------------------------------
 */
#ifndef WEAVER_VERSION_H
#define WEAVER_VERSION_H

/* ----------------
 *		weaverdb.h contains the system type definintions and the
 *		CATALOG(), BOOTSTRAP and DATA() sugar words so this file
 *		can be read by both genbki.sh and the C compiler.
 * ----------------
 */

/* ----------------
 *		weaver_version definition.	cpp turns this into
 *		typedef struct FormData_weaver_version
 * ----------------
 */
CATALOG(weaver_version)
{
	Oid			verrelid;
	Oid			verbaseid;
	int4		vertime;		/* really should be some abstime */
} FormData_weaver_version;

/* ----------------
 *		Form_weaver_version corresponds to a pointer to a tuple with
 *		the format of weaver_version relation.
 * ----------------
 */
typedef FormData_weaver_version *Form_weaver_version;

/* ----------------
 *		compiler constants for weaver_version
 * ----------------
 */
#define Natts_weaver_version				3
#define Anum_weaver_version_verrelid		1
#define Anum_weaver_version_verbaseid		2
#define Anum_weaver_version_vertime			3


#endif	 /* WEAVER_VERSION_H */
