/*-------------------------------------------------------------------------
 *
 * weaver_shadow.h
 *	  definition of the system "shadow" relation (weaver_shadow)
 *	  along with the relation's initial contents.
 *		  weaver_user is now a public accessible view on weaver_shadow.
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
 *		  WHENEVER the definition for weaver_shadow changes, the
 *		  view creation of weaver_user must be changed in initdb.sh!
 *
 *-------------------------------------------------------------------------
 */
#ifndef WEAVER_SHADOW_H
#define WEAVER_SHADOW_H


/* Prototype required for superuser() from superuser.c */

bool		superuser(void);

/* ----------------
 *		weaver_shadow definition.  cpp turns this into
 *		typedef struct FormData_weaver_shadow
 * ----------------
 */
CATALOG(weaver_shadow) BOOTSTRAP
{
	NameData	usename;
	int4		usesysid;
	bool		usecreatedb;
	bool		usetrace;
	bool		usesuper;
	bool		usecatupd;
	text		passwd;
	int4		valuntil;
} FormData_weaver_shadow;

/* ----------------
 *		Form_weaver_shadow corresponds to a pointer to a tuple with
 *		the format of weaver_shadow relation.
 * ----------------
 */
typedef FormData_weaver_shadow *Form_weaver_shadow;

/* ----------------
 *		compiler constants for weaver_shadow
 * ----------------
 */
#define Natts_weaver_shadow				8
#define Anum_weaver_shadow_usename			1
#define Anum_weaver_shadow_usesysid			2
#define Anum_weaver_shadow_usecreatedb		3
#define Anum_weaver_shadow_usetrace			4
#define Anum_weaver_shadow_usesuper			5
#define Anum_weaver_shadow_usecatupd		6
#define Anum_weaver_shadow_passwd			7
#define Anum_weaver_shadow_valuntil			8

/* ----------------
 *		initial contents of weaver_shadow
 *
 * The uppercase quantities will be replaced at initdb time with
 * user choices.
 * ----------------
 */
DATA(insert OID = 0 ( WEAVERDB PGUID t t t t _null_ _null_ ));

#endif	 /* WEAVER_SHADOW_H */
