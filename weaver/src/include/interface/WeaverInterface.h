/*-------------------------------------------------------------------------
 *
 *	WeaverInterface.h 
 *		external embedding interface for weaverdb
 *
 * Portions Copyright (c) 2000-2024, Myron Scott  <myron@weaverdb.org>
 *
 * IDENTIFICATION
 *	
 *
 *-------------------------------------------------------------------------
 */

#ifndef _WEAVERINTERFACE_H_
#define _WEAVERINTERFACE_H_

#include <stdint.h>

/*  leave some space for line item ids and header info try and squeeze two
    BLOBs per page  */

#define BLOBSIZE  (BLCKSZ)

#define INT2TYPE	21
#define INT4TYPE	23
#define VARCHARTYPE	1043
#define BOOLTYPE	16
#define CHARTYPE	18
#define METANAMETYPE	19   // column name transfer
#define BYTEATYPE        17
#define TEXTTYPE         25
#define BLOBTYPE         1803
#define JAVATYPE         1830
#define NATIVEJAVATYPE         30000
#define CONNECTORTYPE         1136
#define TIMESTAMPTYPE    1184
#define FLOATTYPE    700
#define DOUBLETYPE    701
#define LONGTYPE    20
#define SLOTTYPE     	1901
#define ARRAYTYPE	1902
#define PATTERNTYPE	1903
#define FUNCTIONTYPE	7733
#define STREAMTYPE	1834

#ifdef __cplusplus
extern "C" {
#endif

typedef struct error {
	int rc;
	short place;
	char  state[40];
	char text[256];
} Error;

typedef int (*transferfunc)(void* userenv, int varType, void *varAdd, int varSize);
#define PIPING_ERROR  -2
#define NULL_VALUE  -1
#define TRUNCATION_VALUE -32
#define CLOSE_OP -4
#define LENGTH_QUERY_OP -8
#define NULL_CHECK_OP -16

typedef struct Connection* OpaqueWConn;
typedef struct preparedplan* OpaquePreparedStatement;

LIB_EXTERN OpaqueWConn WCreateConnection(const char* name, const char * paslong, const char* connect);
LIB_EXTERN OpaqueWConn WCreateSubConnection(OpaqueWConn  conn);
LIB_EXTERN int64_t WDestroyConnection(OpaqueWConn  conn);
LIB_EXTERN int64_t WBegin(OpaqueWConn conn,int64_t trans);
LIB_EXTERN OpaquePreparedStatement WPrepareStatement(OpaqueWConn conn,const char* Statement);
LIB_EXTERN int64_t WDestroyPreparedStatement(OpaquePreparedStatement stmt);
LIB_EXTERN char* WStatement(OpaquePreparedStatement stmt);
LIB_EXTERN int64_t WBindTransfer(OpaquePreparedStatement stmt, const char* var, int type, void* userenv, transferfunc func); 
LIB_EXTERN int64_t WOutputTransfer(OpaquePreparedStatement stmt, short pos, int type, void* userenv, transferfunc func);
LIB_EXTERN int64_t WExec(OpaquePreparedStatement conn );
LIB_EXTERN int64_t WFetch( OpaquePreparedStatement conn );
LIB_EXTERN int64_t WPrepare(OpaqueWConn conn );
LIB_EXTERN int64_t WCommit( OpaqueWConn conn );
LIB_EXTERN int64_t WRollback(OpaqueWConn conn );
LIB_EXTERN int64_t WCancel( OpaqueWConn conn );
LIB_EXTERN int64_t WCancelAndJoin(OpaqueWConn conn);
LIB_EXTERN int64_t WBeginProcedure(OpaqueWConn conn );
LIB_EXTERN int64_t WEndProcedure( OpaqueWConn conn );
LIB_EXTERN int64_t WUserLock(OpaqueWConn conn, const char* group,uint32_t val,char lockit);
LIB_EXTERN int64_t WIsValidConnection(OpaqueWConn conn);
LIB_EXTERN int64_t WGetTransactionId(OpaqueWConn conn);
LIB_EXTERN int64_t WGetCommandId(OpaqueWConn conn);

LIB_EXTERN void* WAllocConnectionMemory(OpaqueWConn conn, size_t size);
LIB_EXTERN void* WAllocTransactionMemory(OpaqueWConn conn, size_t size);
LIB_EXTERN void* WAllocStatementMemory(OpaquePreparedStatement conn, size_t size);
LIB_EXTERN void WFreeMemory(OpaqueWConn conn, void* pointer);
LIB_EXTERN void WCheckMemory(OpaqueWConn conn);

LIB_EXTERN int64_t WExecCount(OpaquePreparedStatement conn);
LIB_EXTERN int64_t WFetchIsComplete(OpaquePreparedStatement conn);
LIB_EXTERN int64_t WGetErrorCode(OpaqueWConn conn);
LIB_EXTERN const char* WGetErrorText(OpaqueWConn conn);
LIB_EXTERN const char* WGetErrorState(OpaqueWConn conn);

LIB_EXTERN int64_t WStreamExec(OpaqueWConn conn,const char* statement);

LIB_EXTERN void WConnectStdIO(OpaqueWConn conn,void* pipeargs,transferfunc in,transferfunc out);
LIB_EXTERN void* WDisconnectStdIO(OpaqueWConn conn);

/*
 * FFM / pure-Java function invoker support.
 * Registers a function pointer (upcall stub from Java) that the engine will use
 * to invoke LANGUAGE 'java' procedures instead of (or in addition to) the old JNI path.
 */
LIB_EXTERN void WRegisterJavaFunctionInvoker(void* invokerFn);

#ifdef __cplusplus
}
#endif

#endif
