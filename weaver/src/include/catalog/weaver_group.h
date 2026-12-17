/*-------------------------------------------------------------------------
 *
 * weaver_group.h
 *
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
#ifndef WEAVER_GROUP_H
#define WEAVER_GROUP_H

/* ----------------
 *		weaverdb.h contains the system type definintions and the
 *		CATALOG(), BOOTSTRAP and DATA() sugar words so this file
 *		can be read by both genbki.sh and the C compiler.
 * ----------------
 */

CATALOG(weaver_group) BOOTSTRAP
{
	NameData	groname;
	int4		grosysid;
	text		grolist;
} FormData_weaver_group;

/* VARIABLE LENGTH STRUCTURE */

typedef FormData_weaver_group *Form_weaver_group;

#define Natts_weaver_group			3
#define Anum_weaver_group_groname	1
#define Anum_weaver_group_grosysid	2
#define Anum_weaver_group_grolist	3

#endif	 /* WEAVER_GROUP_H */
