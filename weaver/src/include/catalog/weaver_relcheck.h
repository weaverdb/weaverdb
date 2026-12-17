/*-------------------------------------------------------------------------
 *
 * weaver_relcheck.h
 *
 *
 * Portions Copyright (c) 2000-2024, Myron Scott  <myron@weaverdb.org>
 * Portions Copyright (c) 1996-2000, PostgreSQL, Inc
 * Portions Copyright (c) 1994, Regents of the University of California
 *
 * NOTES
 *	  the genbki.sh script reads this file and generates .bki
 *	  information from the DATA() statements.
 *
 *-------------------------------------------------------------------------
 */
#ifndef WEAVER_RELCHECK_H
#define WEAVER_RELCHECK_H

/* ----------------
 *		weaverdb.h contains the system type definintions and the
 *		CATALOG(), BOOTSTRAP and DATA() sugar words so this file
 *		can be read by both genbki.sh and the C compiler.
 * ----------------
 */

/* ----------------
 *		weaver_relcheck definition.  cpp turns this into
 *		typedef struct FormData_weaver_relcheck
 * ----------------
 */
CATALOG(weaver_relcheck) BOOTSTRAP
{
	Oid			rcrelid;
	NameData	rcname;
	text		rcbin;
	text		rcsrc;
} FormData_weaver_relcheck;

/* ----------------
 *		Form_weaver_relcheck corresponds to a pointer to a tuple with
 *		the format of weaver_relcheck relation.
 * ----------------
 */
typedef FormData_weaver_relcheck *Form_weaver_relcheck;

/* ----------------
 *		compiler constants for weaver_relcheck
 * ----------------
 */
#define Natts_weaver_relcheck				4
#define Anum_weaver_relcheck_rcrelid		1
#define Anum_weaver_relcheck_rcname			2
#define Anum_weaver_relcheck_rcbin			3
#define Anum_weaver_relcheck_rcsrc			4

#endif	 /* WEAVER_RELCHECK_H */
