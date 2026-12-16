/*-------------------------------------------------------------------------
 *
 * weaver_attrdef.h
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
#ifndef WEAVER_ATTRDEF_H
#define WEAVER_ATTRDEF_H

/* ----------------
 *		weaverdb.h contains the system type definintions and the
 *		CATALOG(), BOOTSTRAP and DATA() sugar words so this file
 *		can be read by both genbki.sh and the C compiler.
 * ----------------
 */

/* ----------------
 *		weaver_attrdef definition.	cpp turns this into
 *		typedef struct FormData_weaver_attrdef
 * ----------------
 */
CATALOG(weaver_attrdef) BOOTSTRAP
{
	Oid			adrelid;
	int2		adnum;
	text		adbin;
	text		adsrc;
} FormData_weaver_attrdef;

/* ----------------
 *		Form_weaver_attrdef corresponds to a pointer to a tuple with
 *		the format of weaver_attrdef relation.
 * ----------------
 */
typedef FormData_weaver_attrdef *Form_weaver_attrdef;

/* ----------------
 *		compiler constants for weaver_attrdef
 * ----------------
 */
#define Natts_weaver_attrdef				4
#define Anum_weaver_attrdef_adrelid			1
#define Anum_weaver_attrdef_adnum			2
#define Anum_weaver_attrdef_adbin			3
#define Anum_weaver_attrdef_adsrc			4


#endif	 /* WEAVER_ATTRDEF_H */
