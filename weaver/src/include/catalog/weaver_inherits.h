/*-------------------------------------------------------------------------
 *
 * weaver_inherits.h
 *	  definition of the system "inherits" relation (weaver_inherits)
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
#ifndef WEAVER_INHERITS_H
#define WEAVER_INHERITS_H

/* ----------------
 *		weaverdb.h contains the system type definintions and the
 *		CATALOG(), BOOTSTRAP and DATA() sugar words so this file
 *		can be read by both genbki.sh and the C compiler.
 * ----------------
 */

/* ----------------
 *		weaver_inherits definition.  cpp turns this into
 *		typedef struct FormData_weaver_inherits
 * ----------------
 */
CATALOG(weaver_inherits)
{
	Oid			inhrelid;
	Oid			inhparent;
	int4		inhseqno;
} FormData_weaver_inherits;

/* ----------------
 *		Form_weaver_inherits corresponds to a pointer to a tuple with
 *		the format of weaver_inherits relation.
 * ----------------
 */
typedef FormData_weaver_inherits *Form_weaver_inherits;

/* ----------------
 *		compiler constants for weaver_inherits
 * ----------------
 */
#define Natts_weaver_inherits				3
#define Anum_weaver_inherits_inhrelid		1
#define Anum_weaver_inherits_inhparent		2
#define Anum_weaver_inherits_inhseqno		3


#endif	 /* WEAVER_INHERITS_H */
