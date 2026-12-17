/*-------------------------------------------------------------------------
 *
 * weaver_inheritproc.h
 *	  definition of the system "inheritproc" relation (weaver_inheritproc)
 *	  along with the relation's initial contents.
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
#ifndef WEAVER_INHERITPROC_H
#define WEAVER_INHERITPROC_H

/* ----------------
 *		weaverdb.h contains the system type definintions and the
 *		CATALOG(), BOOTSTRAP and DATA() sugar words so this file
 *		can be read by both genbki.sh and the C compiler.
 * ----------------
 */

/* ----------------
 *		weaver_inheritproc definition.	cpp turns this into
 *		typedef struct FormData_weaver_inheritproc
 * ----------------
 */
CATALOG(weaver_inheritproc)
{
	NameData	inhproname;
	Oid			inhargrelid;
	Oid			inhdefrelid;
	Oid			inhproc;
} FormData_weaver_inheritproc;

/* ----------------
 *		Form_weaver_inheritproc corresponds to a pointer to a tuple with
 *		the format of weaver_inheritproc relation.
 * ----------------
 */
typedef FormData_weaver_inheritproc *Form_weaver_inheritproc;

/* ----------------
 *		compiler constants for weaver_inheritproc
 * ----------------
 */
#define Natts_weaver_inheritproc			4
#define Anum_weaver_inheritproc_inhproname	1
#define Anum_weaver_inheritproc_inhargrelid 2
#define Anum_weaver_inheritproc_inhdefrelid 3
#define Anum_weaver_inheritproc_inhproc		4


#endif	 /* WEAVER_INHERITPROC_H */
