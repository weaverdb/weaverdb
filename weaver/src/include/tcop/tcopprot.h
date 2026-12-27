/*-------------------------------------------------------------------------
 *
 * tcopprot.h
 *	  prototypes for weaverdb.c.
 *
 *
 * Portions Copyright (c) 2000-2024, Myron Scott  <myron@weaverdb.org>
 * Portions Copyright (c) 1996-2000, PostgreSQL, Inc
 * Portions Copyright (c) 1994, Regents of the University of California
 *
 *
 *
 * OLD COMMENTS
 *	  This file was created so that other c files could get the two
 *	  function prototypes without having to include tcop.h which single
 *	  handedly includes the whole f*cking tree -- mer 5 Nov. 1991
 *
 *-------------------------------------------------------------------------
 */
#ifndef TCOPPROT_H
#define TCOPPROT_H

#include <setjmp.h>
#include "executor/execdesc.h"
#include "parser/parse_node.h"

#if defined(_WIN32) && defined(_MSC_VER)
extern __declspec(align(16)) DLLIMPORT sigjmp_buf Warn_restart;
#elif defined(_WIN32)
extern sigjmp_buf Warn_restart __attribute__((aligned(16)));
#else
extern DLLIMPORT sigjmp_buf Warn_restart;
#endif
extern bool Warn_restart_ready;
extern bool ExitAfterAbort;

#ifndef BOOTSTRAP_INCLUDE
#ifdef __cplusplus
extern "C" {
#endif

extern List *weaver_parse_and_rewrite(char *query_string,
					 Oid *typev, 
					 char** argnames,
					 int nargs,
					 bool aclOverride);
extern Plan *weaver_plan_query(Query *querytree);
extern void weaver_exec_query_acl_override(char *query_string);
extern void weaver_exec_query_dest(char *query_string,
				   CommandDest dest,
				   bool aclOverride);

#endif	 /* BOOTSTRAP_INCLUDE */

extern void handle_warn(SIGNAL_ARGS);
extern void quickdie(SIGNAL_ARGS);
extern void die(SIGNAL_ARGS);
extern void FloatExceptionHandler(SIGNAL_ARGS);
extern void CancelQuery(void);
extern int PostgresMain(int argc, char *argv[],
			 int real_argc, char *real_argv[]);
extern void ResetUsage(void);
extern void ShowUsage(void);
#ifdef __cplusplus
}
#endif

#endif	 /* TCOPPROT_H */
