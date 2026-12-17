/*-------------------------------------------------------------------------
 *
 * weaver_description.h
 *	  definition of the system "description" relation (weaver_description)
 *
 *
 * Portions Copyright (c) 2000-2024, Myron Scott  <myron@weaverdb.org>
 * Portions Copyright (c) 1996-2000, PostgreSQL, Inc
 * Portions Copyright (c) 1994, Regents of the University of California
 *
 *
 *
 * NOTES
 *		the genbki.sh script reads this file and generates .bki
 *		information from the DATA() statements.
 *
 *		XXX do NOT break up DATA() statements into multiple lines!
 *			the scripts are not as smart as you might think...
 *
 *-------------------------------------------------------------------------
 */
#ifndef WEAVER_DESCRIPTION_H
#define WEAVER_DESCRIPTION_H

/* ----------------
 *		weaverdb.h contains the system type definintions and the
 *		CATALOG(), BOOTSTRAP and DATA() sugar words so this file
 *		can be read by both genbki.sh and the C compiler.
 * ----------------
 */

/* ----------------
 *		weaver_description definition.	cpp turns this into
 *		typedef struct FormData_weaver_description
 * ----------------
 */
CATALOG(weaver_description)
{
	Oid			objoid;
	text		description;
} FormData_weaver_description;

/* ----------------
 *		Form_weaver_description corresponds to a pointer to a tuple with
 *		the format of weaver_description relation.
 * ----------------
 */
typedef FormData_weaver_description *Form_weaver_description;

/* ----------------
 *		compiler constants for weaver_descrpition
 * ----------------
 */
#define Natts_weaver_description			2
#define Anum_weaver_description_objoid		1
#define Anum_weaver_description_description 2

/* ----------------
 *		initial contents of weaver_description
 * ----------------
 */

/*
 *	Because the contents of this table are taken from the other *.h files,
 *	there is no initialization. It is loaded from initdb using a COPY
 *	statement.
 */

#endif	 /* WEAVER_DESCRIPTION_H */
