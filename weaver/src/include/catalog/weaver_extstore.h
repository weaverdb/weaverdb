/*-------------------------------------------------------------------------
 *
 * weaver_extstore.h
 *
 *
 * Portions Copyright (c) 2000-2024, Myron Scott  <myron@weaverdb.org>
 * Portions Copyright (c) 1996-2000, PostgreSQL, Inc
 * Portions Copyright (c) 1994, Regents of the University of California
 *
 *
 *
 *
 *-------------------------------------------------------------------------
 */
#ifndef WEAVER_EXTSTORE_H
#define WEAVER_EXTSTORE_H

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
CATALOG(weaver_extstore)
{
	Oid			extrelid;
	Oid			extstore;
	int2                    extattnum;
} FormData_weaver_extstore;

/* ----------------
 *		Form_weaver_extstore corresponds to a pointer to a tuple with
 *		the format of weaver_extstore relation.
 * ----------------
 */
typedef FormData_weaver_extstore *Form_weaver_extstore;

/* ----------------
 *		compiler constants for weaver_extstore
 * ----------------
 */
#define Natts_weaver_extstore				3
#define Anum_weaver_extstore_extrelid		1
#define Anum_weaver_extstore_extstore		2
#define Anum_weaver_extstore_extattnum		3


#endif	 /* WEAVER_EXTSTORE_H */
