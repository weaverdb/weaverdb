/*-------------------------------------------------------------------------
 *
 * weaver_rewrite.h
 *	  definition of the system "rewrite-rule" relation (weaver_rewrite)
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
#ifndef WEAVER_REWRITE_H
#define WEAVER_REWRITE_H

/* ----------------
 *		weaverdb.h contains the system type definintions and the
 *		CATALOG(), BOOTSTRAP and DATA() sugar words so this file
 *		can be read by both genbki.sh and the C compiler.
 * ----------------
 */

/* ----------------
 *		weaver_rewrite definition.	cpp turns this into
 *		typedef struct FormData_weaver_rewrite
 * ----------------
 */
CATALOG(weaver_rewrite)
{
	NameData	rulename;
	char		ev_type;
	Oid			ev_class;
	int2		ev_attr;
	bool		is_instead;
	lztext		ev_qual;
	lztext		ev_action;
} FormData_weaver_rewrite;

/* ----------------
 *		Form_weaver_rewrite corresponds to a pointer to a tuple with
 *		the format of weaver_rewrite relation.
 * ----------------
 */
typedef FormData_weaver_rewrite *Form_weaver_rewrite;

/* ----------------
 *		compiler constants for weaver_rewrite
 * ----------------
 */
#define Natts_weaver_rewrite				7
#define Anum_weaver_rewrite_rulename		1
#define Anum_weaver_rewrite_ev_type			2
#define Anum_weaver_rewrite_ev_class		3
#define Anum_weaver_rewrite_ev_attr			4
#define Anum_weaver_rewrite_is_instead		5
#define Anum_weaver_rewrite_ev_qual			6
#define Anum_weaver_rewrite_ev_action		7

#endif	 /* WEAVER_REWRITE_H */
