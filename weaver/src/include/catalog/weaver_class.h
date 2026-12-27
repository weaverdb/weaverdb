/*-------------------------------------------------------------------------
 *
 * weaver_class.h
 *	  definition of the system "relation" relation (weaver_class)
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
 *	  ``weaver_relation'' is being replaced by ``weaver_class''.  currently
 *	  we are only changing the name in the catalogs but someday the
 *	  code will be changed too. -cim 2/26/90
 *	  [it finally happens.	-ay 11/5/94]
 *
 *	  the genbki.sh script reads this file and generates .bki
 *	  information from the DATA() statements.
 *
 *-------------------------------------------------------------------------
 */
#ifndef WEAVER_RELATION_H
#define WEAVER_RELATION_H

/* ----------------
 *		weaverdb.h contains the system type definintions and the
 *		CATALOG(), BOOTSTRAP and DATA() sugar words so this file
 *		can be read by both genbki.sh and the C compiler.
 * ----------------
 */

/* ----------------
 *		weaver_class definition.  cpp turns this into
 *		typedef struct FormData_weaver_class
 *
 *		Note: the #if 0, #endif around the BKI_BEGIN.. END block
 *			  below keeps cpp from seeing what is meant for the
 *			  genbki script: weaver_relation is now called weaver_class, but
 *			  only in the catalogs -cim 2/26/90
 * ----------------
 */

/* ----------------
 *		This structure is actually variable-length (the last attribute is
 *		a WEAVERDB array).	Hence, sizeof(FormData_weaver_class) does not
 *		describe the fixed-length or actual size of the structure.
 *		FormData_weaver_class.relacl may not be correctly aligned, either,
 *		if aclitem and struct varlena don't align together.  Hence,
 *		you MUST use heap_getattr() to get the relacl field.
 * ----------------
 */
CATALOG(weaver_class) BOOTSTRAP
{
	NameData	relname;
	Oid			reltype;
	int4		relowner;
	Oid			relam;
	int64		relpages;		/* 64-bit on LP64 and LLP64; C long is 32-bit on Windows */
	int64		reltuples;
	Oid			rellongrelid;
	bool		relhasindex;
	bool		relisshared;
	char		relkind;
	int2		relnatts;

	/*
	 * relnatts is the number of user attributes this class has.  There
	 * must be exactly this many instances in Class weaver_attribute for this
	 * class which have attnum > 0 (= user attribute).
	 */
	int2		relchecks;		/* # of CHECK constraints, not stored in
								 * db? */
	int2		reltriggers;	/* # of TRIGGERs */
	int2		relukeys;		/* # of Unique keys */
	int2		relfkeys;		/* # of FOREIGN KEYs */
	int2		relrefs;		/* # of references to this relation */
	bool		relhaspkey;		/* has PRIMARY KEY */
	bool		relhasrules;
	text		relacl;		/* this is here for the catalog */
} FormData_weaver_class;

#define CLASS_TUPLE_SIZE \
	 (offsetof(FormData_weaver_class,relhasrules) + sizeof(bool))

/* ----------------
 *		Form_weaver_class corresponds to a pointer to a tuple with
 *		the format of weaver_class relation.
 * ----------------
 */
typedef FormData_weaver_class *Form_weaver_class;

/* ----------------
 *		compiler constants for weaver_class
 * ----------------
 */

/* ----------------
 *		Natts_weaver_class_fixed is used to tell routines that insert new
 *		weaver_class tuples (as opposed to replacing old ones) that there's no
 *		relacl field.
 * ----------------
 */
#define Natts_weaver_class_fixed			18
#define Natts_weaver_class					19
#define Anum_weaver_class_relname			1
#define Anum_weaver_class_reltype			2
#define Anum_weaver_class_relowner			3
#define Anum_weaver_class_relam				4
#define Anum_weaver_class_relpages			5
#define Anum_weaver_class_reltuples			6
#define Anum_weaver_class_rellongrelid		7
#define Anum_weaver_class_relhasindex		8
#define Anum_weaver_class_relisshared		9
#define Anum_weaver_class_relkind			10
#define Anum_weaver_class_relnatts			11
#define Anum_weaver_class_relchecks			12
#define Anum_weaver_class_reltriggers		13
#define Anum_weaver_class_relukeys			14
#define Anum_weaver_class_relfkeys			15
#define Anum_weaver_class_relrefs			16
#define Anum_weaver_class_relhaspkey		17
#define Anum_weaver_class_relhasrules		18
#define Anum_weaver_class_relacl			19

/* ----------------
 *		initial contents of weaver_class
 * ----------------
 */

DATA(insert OID = 1247 (  weaver_type 71		  PGUID 0 0 0 0 f f r 16 0 0 0 0 0 f f _null_ ));
DESCR("");
DATA(insert OID = 1249 (  weaver_attribute 75	  PGUID 0 0 0 0 f f r 15 0 0 0 0 0 f f _null_ ));
DESCR("");
DATA(insert OID = 1255 (  weaver_proc 81		  PGUID 0 0 0 0 f f r 16 0 0 0 0 0 f f _null_ ));
DESCR("");
DATA(insert OID = 1259 (  weaver_class 83		  PGUID 0 0 0 0 f f r 19 0 0 0 0 0 f f _null_ ));
DESCR("");
DATA(insert OID = 1260 (  weaver_shadow 86		  PGUID 0 0 0 0 f t r 8  0 0 0 0 0 f f _null_ ));
DESCR("");
DATA(insert OID = 1261 (  weaver_group 87		  PGUID 0 0 0 0 f t r 3  0 0 0 0 0 f f _null_ ));
DESCR("");
DATA(insert OID = 1262 (  weaver_database 88	  PGUID 0 0 0 0 f t r 4  0 0 0 0 0 f f _null_ ));
DESCR("");
DATA(insert OID = 1628 (  weaver_schema 964	  PGUID 0 0 0 0 f t r 5  0 0 0 0 0 f f _null_ ));
DESCR("");
DATA(insert OID = 1264 (  weaver_variable 90	  PGUID 0 0 0 0 f t s 1  0 0 0 0 0 f f _null_ ));
DESCR("");
DATA(insert OID = 1269 (  weaver_log  99		  PGUID 0 0 0 0 f t s 1  0 0 0 0 0 f f _null_ ));
DESCR("");
DATA(insert OID = 376  (  weaver_xactlock  0	  PGUID 0 0 0 0 f t s 1  0 0 0 0 0 f f _null_ ));
DESCR("");
DATA(insert OID = 1215 (  weaver_attrdef 109	  PGUID 0 0 0 0 t t r 4  0 0 0 0 0 f f _null_ ));
DESCR("");
DATA(insert OID = 1216 (  weaver_relcheck 110	  PGUID 0 0 0 0 t t r 4  0 0 0 0 0 f f _null_ ));
DESCR("");
DATA(insert OID = 1219 (  weaver_trigger 111	  PGUID 0 0 0 0 t t r 13  0 0 0 0 0 f f _null_ ));
DESCR("");
DATA(insert OID = 1835 (  weaver_extent 1836	  PGUID 0 0 0 0 t t r 3  0 0 0 0 0 f f _null_ ));
DESCR("");

#define RelOid_weaver_type			1247
#define RelOid_weaver_attribute		1249
#define RelOid_weaver_proc			1255
#define RelOid_weaver_class			1259
#define RelOid_weaver_shadow		1260
#define RelOid_weaver_group			1261
#define RelOid_weaver_database		1262
#define RelOid_weaver_variable		1264
#define RelOid_weaver_log			1269
#define RelOid_weaver_attrdef		1215
#define RelOid_weaver_relcheck		1216
#define RelOid_weaver_trigger		1219

/* Xact lock pseudo-table */
#define XactLockTableId			376

#define		  RELKIND_INDEX			  'i'		/* secondary index */
#define		  RELKIND_LOBJECT		  'l'		/* large objects */
#define		  RELKIND_RELATION		  'r'		/* cataloged heap */
#define		  RELKIND_SPECIAL		  's'		/* special (non-heap) */
#define		  RELKIND_SEQUENCE		  'S'		/* SEQUENCE relation */
#define		  RELKIND_UNCATALOGED             'u'		/* temporary heap */
#define		  RELKIND_LONGVALUE		  'v'		/* moved off huge values */
#define		  RELKIND_BIGBLOCK		  'b'		/* big block size buffer */
#define		  RELKIND_INVALID		  'I'		/* big block size buffer */

#endif	 /* WEAVER_RELATION_H */
