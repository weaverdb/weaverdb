/*-------------------------------------------------------------------------
 *
 *	dbwriter.h 
 *		single thread write to disk
 *
 * Portions Copyright (c) 2000-2024, Myron Scott  <myron@weaverdb.org>
 *
 * IDENTIFICATION
 *		 
 *
 *-------------------------------------------------------------------------
 */


#ifndef _DBWRITER_H_
#define _DBWRITER_H_


#include "c.h"

#include "storage/buf_internals.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum mode {
    SYNC_MODE,
    LOG_MODE
} DBMode;

void DBWriterInit(void);

void DBCreateWriterThread(DBMode mode);

void CommitDBBufferWrites(TransactionId xid,int state);

bool FlushAllDirtyBuffers(bool wait);

long RegisterBufferWrite(BufferDesc * bufHdr,bool defer, bool release);
long CriticalIOHold();
long CriticalIORelease();
long UnmarkDeferredWrites(int* criticals);
long CriticalIOReleaseWithUnmark(const int *buf_ids, int num_bufs, int *criticals);

void ClearAllDBWrites(BufferDesc* bufHdr);
void ShutdownDBWriter(void);
void PanicStopDBWriter(void);
bool IsDBWriter(void);

void ResetAccessCounts(Oid relid,Oid dbid);

char* RequestSnapshot(char* cmd);

long GetFlushTime(void);

#ifdef __cplusplus
}
#endif


#endif
