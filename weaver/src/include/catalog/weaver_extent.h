/*-------------------------------------------------------------------------
 *
 * weaver_extent.h
 *
 *
 * Portions Copyright (c) 2000-2024, Myron Scott  <myron@weaverdb.org>
 *
 * NOTES
 *	  the genbki.sh script reads this file and generates .bki
 *	  information from the DATA() statements.
 *
 *-------------------------------------------------------------------------
 */
#ifndef WEAVER_EXTENT_H
#define WEAVER_EXTENT_H

/* ----------------
 *		weaverdb.h contains the system type definintions and the
 *		CATALOG(), BOOTSTRAP and DATA() sugar words so this file
 *		can be read by both genbki.sh and the C compiler.
 * ----------------
 */

/* ----------------
 *		weaver_schema definition.  cpp turns this into
 *		typedef struct FormData_weaver_schema
 * ----------------
 */
CATALOG(weaver_extent) BOOTSTRAP
{
	Oid         relid;
	int2        allocation;
        bool        percentage;
} FormData_weaver_extent;

/* ----------------
 *		Form_weaver_database corresponds to a pointer to a tuple with
 *		the format of weaver_database relation.
 * ----------------
 */
typedef FormData_weaver_extent *Form_weaver_extent;

/* ----------------
 *		compiler constants for weaver_schema
 * ----------------
 */
#define Natts_weaver_extent				3
#define Anum_weaver_extent_relid		1
#define Anum_weaver_extent_allocation		2
#define Anum_weaver_extent_percentage		3
#endif	 /* WEAVER_EXTENT_H */


