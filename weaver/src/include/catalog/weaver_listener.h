/*-------------------------------------------------------------------------
 *
 * weaver_listener.h
 *	  Asynchronous notification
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
#ifndef WEAVER_LISTENER_H
#define WEAVER_LISTENER_H

/* ----------------
 *		weaverdb.h contains the system type definintions and the
 *		CATALOG(), BOOTSTRAP and DATA() sugar words so this file
 *		can be read by both genbki.sh and the C compiler.
 * ----------------
 */

/* ----------------------------------------------------------------
 *		weaver_listener definition.
 *
 *		cpp turns this into typedef struct FormData_weaver_listener
 * ----------------------------------------------------------------
 */

CATALOG(weaver_listener)
{
	NameData	relname;
	int4		listenerpid;
	int4		notification;
} FormData_weaver_listener;

/* ----------------
 *		compiler constants for weaver_listener
 * ----------------
 */
#define Natts_weaver_listener						3
#define Anum_weaver_listener_relname				1
#define Anum_weaver_listener_pid					2
#define Anum_weaver_listener_notify					3

/* ----------------
 *		initial contents of weaver_listener are NOTHING.
 * ----------------
 */


#endif	 /* WEAVER_LISTENER_H */
