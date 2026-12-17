/*-------------------------------------------------------------------------
 *
 * weaver_ipl.h
 *	  definition of the system "ipl" relation (weaver_ipl)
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
#ifndef WEAVER_IPL_H
#define WEAVER_IPL_H

/* ----------------
 *		weaverdb.h contains the system type definintions and the
 *		CATALOG(), BOOTSTRAP and DATA() sugar words so this file
 *		can be read by both genbki.sh and the C compiler.
 * ----------------
 */

/* ----------------
 *		weaver_ipl definition.	cpp turns this into
 *		typedef struct FormData_weaver_ipl
 * ----------------
 */
CATALOG(weaver_ipl)
{
	Oid			iplrelid;
	Oid			iplipl;
	int4		iplseqno;
} FormData_weaver_ipl;

/* ----------------
 *		Form_weaver_ipl corresponds to a pointer to a tuple with
 *		the format of weaver_ipl relation.
 * ----------------
 */
typedef FormData_weaver_ipl *Form_weaver_ipl;

/* ----------------
 *		compiler constants for weaver_ipl
 * ----------------
 */
#define Natts_weaver_ipl			3
#define Anum_weaver_ipl_iplrelid	1
#define Anum_weaver_ipl_iplipl		2
#define Anum_weaver_ipl_iplseqno	3


#endif	 /* WEAVER_IPL_H */
