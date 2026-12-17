/*-------------------------------------------------------------------------
 *
 * weaver_variable.h
 *	  the system variable relation "weaver_variable" is not a "heap" relation.
 *	  it is automatically created by the transam/ code and the
 *	  information here is all bogus and is just here to make the
 *	  relcache code happy.
 *
 *
 * Portions Copyright (c) 2000-2024, Myron Scott  <myron@weaverdb.org>
 * Portions Copyright (c) 1996-2000, PostgreSQL, Inc
 * Portions Copyright (c) 1994, Regents of the University of California
 *
 *
 *
 * NOTES
 *	  The structures and macros used by the transam/ code
 *	  to access weaver_variable should someday go here -cim 6/18/90
 *
 *-------------------------------------------------------------------------
 */
#ifndef WEAVER_VARIABLE_H
#define WEAVER_VARIABLE_H

/* ----------------
 *		weaverdb.h contains the system type definintions and the
 *		CATALOG(), BOOTSTRAP and DATA() sugar words so this file
 *		can be read by both genbki.sh and the C compiler.
 * ----------------
 */

CATALOG(weaver_variable) BOOTSTRAP
{
	Oid			varfoo;
} FormData_weaver_variable;

typedef FormData_weaver_variable *Form_weaver_variable;

#define Natts_weaver_variable		1
#define Anum_weaver_variable_varfoo 1

#endif	 /* WEAVER_VARIABLE_H */
