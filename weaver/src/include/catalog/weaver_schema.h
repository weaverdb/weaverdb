
/*-------------------------------------------------------------------------
 *
 * weaver_schema.h
 *	  definition of the system "schema" relation (weaver_schema)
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
#ifndef WEAVER_SCHEMA_H
#define WEAVER_SCHEMA_H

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
CATALOG(weaver_schema) BOOTSTRAP
{
	NameData	schemaname;
	int4		owner;
	int4		encoding;
    Oid			database;
	text		schemapath;		/* VARIABLE LENGTH FIELD */
} FormData_weaver_schema;

/* ----------------
 *		Form_weaver_database corresponds to a pointer to a tuple with
 *		the format of weaver_database relation.
 * ----------------
 */
typedef FormData_weaver_schema *Form_weaver_schema;

/* ----------------
 *		compiler constants for weaver_schema
 * ----------------
 */
#define Natts_weaver_schema				5
#define Anum_weaver_schema_schemaname		1
#define Anum_weaver_schema_owner		2
#define Anum_weaver_schema_encoding		3
#define Anum_weaver_schema_database		4
#define Anum_weaver_schema_datpath		5
#endif	 /* WEAVER_SCHEMA_H */


