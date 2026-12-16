/*-------------------------------------------------------------------------
 *
 * weaver_log.h
 *	  the system log relation "weaver_log" is not a "heap" relation.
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
 *	  to access weaver_log should some day go here -cim 6/18/90
 *
 *-------------------------------------------------------------------------
 */
#ifndef WEAVER_LOG_H
#define WEAVER_LOG_H

/* ----------------
 *		weaverdb.h contains the system type definintions and the
 *		CATALOG(), BOOTSTRAP and DATA() sugar words so this file
 *		can be read by both genbki.sh and the C compiler.
 * ----------------
 */

CATALOG(weaver_log) BOOTSTRAP
{
	Oid			logfoo;
} FormData_weaver_log;

typedef FormData_weaver_log *Form_weaver_log;

#define Natts_weaver_log			1
#define Anum_weaver_log_logfoo		1

#endif	 /* WEAVER_LOG_H */
