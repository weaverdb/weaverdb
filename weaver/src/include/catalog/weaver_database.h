/*-------------------------------------------------------------------------
 *
 * weaver_database.h
 *	  definition of the system "database" relation (weaver_database)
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
#ifndef WEAVER_DATABASE_H
#define WEAVER_DATABASE_H

/* ----------------
 *		weaverdb.h contains the system type definintions and the
 *		CATALOG(), BOOTSTRAP and DATA() sugar words so this file
 *		can be read by both genbki.sh and the C compiler.
 * ----------------
 */

/* ----------------
 *		weaver_database definition.  cpp turns this into
 *		typedef struct FormData_weaver_database
 * ----------------
 */
CATALOG(weaver_database) BOOTSTRAP
{
	NameData	datname;
	int4		datdba;
	int4		encoding;
	text		datpath;		/* VARIABLE LENGTH FIELD */
} FormData_weaver_database;

/* ----------------
 *		Form_weaver_database corresponds to a pointer to a tuple with
 *		the format of weaver_database relation.
 * ----------------
 */
typedef FormData_weaver_database *Form_weaver_database;

/* ----------------
 *		compiler constants for weaver_database
 * ----------------
 */
#define Natts_weaver_database				4
#define Anum_weaver_database_datname		1
#define Anum_weaver_database_datdba			2
#define Anum_weaver_database_encoding		3
#define Anum_weaver_database_datpath		4
#endif	 /* WEAVER_DATABASE_H */
