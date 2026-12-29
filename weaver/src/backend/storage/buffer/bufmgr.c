/*-------------------------------------------------------------------------
 *
 * bufmgr.c
 *	  buffer manager interface routines
 *
 * Portions Copyright (c) 2000-2024, Myron Scott  <myron@weaverdb.org>
 * Portions Copyright (c) 1996-2000, PostgreSQL, Inc
 * Portions Copyright (c) 1994, Regents of the University of California
 *
 *
 * IDENTIFICATION
 *
 *
 *-------------------------------------------------------------------------
 */
/*
 *
 * BufferAlloc() -- lookup a buffer in the buffer table.  If
 *		it isn't there add it, but do not read data into memory.
 *		This is used when we are about to reinitialize the
 *		buffer so don't care what the current disk contents are.
 *		BufferAlloc() also pins the new buffer in memory.
 *
 * ReadBuffer() -- like BufferAlloc() but reads the data
 *		on a buffer cache miss.
 *
 * ReleaseBuffer() -- unpin the buffer
 *
 * WriteNoReleaseBuffer() -- mark the buffer contents as "dirty"
 *		but don't unpin.  The disk IO is delayed until buffer
 *		replacement.
 *
 * WriteBuffer() -- WriteNoReleaseBuffer() + ReleaseBuffer()
 *
 * FlushBuffer() -- Write buffer immediately.  Can unpin, or not,
 *		depending on parameter.
 *
 * BufferSync() -- flush all dirty buffers in the buffer pool.
 *
 * InitBufferPool() -- Init the buffer module.
 *
 * See other files:
 *		freelist.c -- chooses victim for buffer replacement
 *		buf_table.c -- manages the buffer lookup table
 */

#include <unistd.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <execinfo.h>

#include "weaverdb.h"

#include "env/env.h"
#include "env/dbwriter.h"
#include "env/poolsweep.h"
#include "env/properties.h"
#include "env/freespace.h"

#include "executor/execdebug.h"
#include "miscadmin.h"
#ifdef SPIN_IS_MUTEX
#include "storage/m_lock.h"
#else
#include "storage/s_lock.h"
#endif
#include "storage/smgr.h"
#include "utils/relcache.h"
#include "storage/bufmgr.h"
#include "storage/bufpage.h"
#include "storage/localbuf.h"
#include "utils/memutils.h"

static BufferDesc *BufferAlloc(Relation reln, BlockNumber blockNum, bool *foundPtr);

static void UnpinBuffer(BufferCxt cxt, BufferDesc *buf);
static int PinBuffer(BufferCxt cxt, BufferDesc *buf);
static void InvalidateBuffer(BufferCxt cxt, BufferDesc* buf);

static int DirectWriteBuffer(Relation rel, Buffer buffer);
static bits8 UnlockIndividualBuffer(bits8 buflock, BufferDesc* buffer);

static bool InboundBufferIO(BufferDesc* header);
static bool CancelInboundBufferIO(BufferDesc* header);
static bool ClearBufferIO(BufferDesc* header);
static bool WaitBufferIO(bool write_mode, BufferDesc *buf);

static bool ShadowBufferIfNeeded(long gen, BufferDesc* buf);
static void ShadowBufferForMutation(Buffer buffer);

static SectionId   buffer_section_id = SECTIONID("BMGR");

#ifdef TLS
TLS BufferEnv* buffers_global = NULL;
#else
#define buffers_global GetEnv()->buffers_global
#endif

typedef struct bufenv {
    /*  buffer_init.c   */
    long                       guard;
    long	   *		PrivateRefCount;	/* also used in freelist.c */
    int	   *		PinnedBufs;		/* dense list of pinned buf_ids */
    int	   *		PinnedPos;		/* index in PinnedBufs, or -1 */
    int                         num_pinned;
    int	   *		CriticalMark;	/* buffers this CriticalIO unit has marked */
    int	   *		CriticalMarkedBufs;	/* dense list of deferred buf_ids */
    int                         num_critical_marked;
    bits8	   *		BufferLocks;		/* flag bits showing locks I have set */
    int                         total_pins;
    bool                        DidWrite;
    int                         critical_io_depth;
    long                        pinned_generation;	/* gen at CriticalIO unit start, -1 if unheld */
} BufferEnv;

static void
MarkCriticalBuffer(BufferEnv *env, int buf_id) {
    if (env->CriticalMark[buf_id] == 0) {
        env->CriticalMarkedBufs[env->num_critical_marked++] = buf_id;
    }
    env->CriticalMark[buf_id] += 1;
}

static void
TrackPinnedBuffer(BufferEnv *env, int buf_id) {
    if (env->PinnedPos[buf_id] < 0) {
        int pos = env->num_pinned++;
        env->PinnedBufs[pos] = buf_id;
        env->PinnedPos[buf_id] = pos;
    }
}

static void
UntrackPinnedBuffer(BufferEnv *env, int buf_id) {
    int pos = env->PinnedPos[buf_id];
    if (pos >= 0) {
        int last_pos = --env->num_pinned;
        if (pos != last_pos) {
            int moved = env->PinnedBufs[last_pos];
            env->PinnedBufs[pos] = moved;
            env->PinnedPos[moved] = pos;
        }
        env->PinnedPos[buf_id] = -1;
    }
}


void		PrintBufferDescs(void);

/*
 * ReadBuffer -- returns a buffer containing the requested
 *		block of the requested relation.  If the blknum
 *		requested is P_NEW, extend the relation file and
 *		allocate a new block.
 *
 * Returns: the buffer number for the buffer containing
 *		the block read or NULL on an error.
 *
 * Assume when this function is called, that reln has been
 *		opened already.
 */

#undef ReadBuffer				/* conflicts with macro when BUFMGR_DEBUG
 * defined */
 
/*
 * ReadBuffer
 *
 */
Buffer
ReadBuffer(Relation reln, BlockNumber blockNum) {
    BufferDesc *bufHdr;
    int			extend;			/* extending the file by one block */
    int			status;
    bool		found;
    bool		isLocalBuf;
    BlockNumber         check = blockNum;
    BufferEnv* bufenv = RelationGetBufferCxt(reln);
    IOStatus            iostatus;
    
    extend = (blockNum == P_NEW);
    isLocalBuf = reln->rd_myxactonly;
    
    if ( extend ) {
        union {
            double align;
            char   data[BLCKSZ];
        } buffer;

        MemSet(buffer.data, 0x00, BLCKSZ);
        PageInit((Page)buffer.data, BLCKSZ, 0);
        PageInsertChecksum((Page)buffer.data);
        
        reln->rd_nblocks = smgrextend(reln->rd_smgr, buffer.data, 1);
        if ( reln->rd_nblocks <= 0 ) return InvalidBuffer;
        blockNum = reln->rd_nblocks - 1;
        NoteFreespaceRelationSize(reln, (BlockNumber) reln->rd_nblocks);
    }
    
    if (isLocalBuf) {
        bufHdr = LocalBufferAlloc(reln, blockNum, &found);
    } else {
        /*
         * lookup the buffer.  IO_IN_PROGRESS is set if the requested
         * block is not currently in memory.
         */
        bufHdr = BufferAlloc(reln, blockNum, &found);
    }
    
    if (!bufHdr)
        return InvalidBuffer;
    
    /* if it's already in the buffer pool, we're done */
    if (found) {
        return BufferDescriptorGetBuffer(bufHdr);
    }
    
    if ( reln->readtrigger != NULL ) {
        BufferTrigger*  trigger = reln->readtrigger;
        if ( trigger->when == TRIGGER_READ ) {
                trigger->call(reln,trigger->args);
        }
    }
    
    if ( !isLocalBuf ) {
        iostatus = ReadBufferIO(bufHdr);
        if ( iostatus == IO_FAIL)  {
            elog(DEBUG, "read buffer failed in io start bufid:%d dbid:%ld relid:%ld blk:%ld\n",
                bufHdr->buf_id,
                bufHdr->tag.relId.dbId,
                bufHdr->tag.relId.relId,
                bufHdr->tag.blockNum);
           ErrorBufferIO(iostatus, bufHdr);
           InvalidateBuffer(bufenv,bufHdr);
           UnpinBuffer(bufenv, bufHdr);
           return InvalidBuffer;
        }
    }
    
    status = smgrread(reln->rd_smgr, blockNum, (char *) (bufHdr->data));
    if ( isLocalBuf ) {
        bufHdr->generation = -1;
    }
    
    if ( !isLocalBuf && status == SM_SUCCESS ) {
        if ( reln->rd_rel->relkind == RELKIND_INDEX ) {
            if ( !PageIsNew((Page)bufHdr->data) && !PageConfirmChecksum((Page)bufHdr->data) ) {
                char* index = GetProperty("index_corruption");
                if ( index == NULL || (strcasecmp(index,"IGNORE") != 0)  ) {
                    AddReindexRequest(RelationGetRelationName(reln),GetDatabaseName(),bufHdr->tag.relId.relId,bufHdr->tag.relId.dbId);
                    status = SM_FAIL;
                }
                elog(WARN, "Index Page is corrupted name:%s page:%ld check:%ld\n", NameStr(reln->rd_rel->relname), blockNum,check);
                elog(WARN, "checksum=%lld\n", ((PageHeader)bufHdr->data)->checksum);
            }
        } else if ( reln->rd_rel->relkind == RELKIND_RELATION ) {
            if ( !PageIsNew((Page)(bufHdr->data)) && !PageConfirmChecksum((Page)(bufHdr->data)) ) {
                char* heap = GetProperty("heap_corruption");

                if ( heap != NULL && (strcasecmp(heap,"IGNORE") == 0)  ) {
                    PageInsertChecksum((Page)(bufHdr->data));
                    SetBufferCommitInfoNeedsSave(BufferDescriptorGetBuffer(bufHdr));
                } else {
                    PageInit((Page)(bufHdr->data),BLCKSZ,0);
                    status = SM_FAIL;
                }
                elog(WARN, "Heap Page is corrupted name:%s page:%ld", NameStr(reln->rd_rel->relname), blockNum);
           }
        }
    }
    /* lock buffer manager again to update IO IN PROGRESS */
    
    if (status == SM_FAIL) {
        if ( !isLocalBuf ) {
            elog(DEBUG, "read buffer failed bufid:%d dbid:%ld relid:%ld blk:%ld",
                bufHdr->buf_id,
                bufHdr->tag.relId.dbId,
                bufHdr->tag.relId.relId,
                bufHdr->tag.blockNum);
            ErrorBufferIO(iostatus,bufHdr);
            InvalidateBuffer(bufenv,bufHdr);
            UnpinBuffer(bufenv, bufHdr);
        }
        return InvalidBuffer;
    }
    
    /* copy read in data to shadow page */
    if ( !isLocalBuf ) {
        pthread_mutex_lock(&(bufHdr->cntx_lock.guard));
        memmove(bufHdr->shadow, bufHdr->data, BLCKSZ);
        bufHdr->generation = -1;
        pthread_mutex_unlock(&(bufHdr->cntx_lock.guard));
    /* If anyone was waiting for IO to complete, wake them up now */
        TerminateBufferIO(iostatus,bufHdr);
    }

    return BufferDescriptorGetBuffer(bufHdr);
}

/*
 * BufferAlloc -- Get a buffer from the buffer pool but dont
 *		read it.
 *
 * Returns: descriptor for buffer
 *
 * When this routine returns, the BufMgrLock is guaranteed NOT be held.
 */
static BufferDesc *
BufferAlloc(Relation reln, BlockNumber blockNum, bool *foundPtr) {
    BufferDesc 	*buf = NULL;		/* identity of requested block */
    BufferTag	newTag;			/* identity of requested block */
    BufferEnv*  bufenv = RelationGetBufferCxt(reln);
    
    /* create a new tag so we can lookup the buffer */
    /* assume that the relation is already open */
    AssertArg(blockNum != P_NEW);
    
    INIT_BUFFERTAG(&newTag, reln, blockNum);
    
    while ( buf == NULL ) {
        BufferDesc*  freebuffer = NULL;
        /* see if the block is in the buffer pool already */
        buf = BufTableLookup(reln->rd_rel->relkind, &newTag);
        /*   if buf != NULL we have a buffer but we have
         no idea what state it's in until we pin it    */
        if ( buf != NULL ) {
            if ( !PinBuffer(bufenv, buf) ) {
                buf = NULL;
            } else {
                /*  wait for the buffer IO to complete if not done already  */
                /*  make sure that we have the right one from the pin       */
                if (buf->tag.blockNum == blockNum &&
                    buf->tag.relId.relId == reln->rd_lockInfo.lockRelId.relId &&
                    buf->tag.relId.dbId == reln->rd_lockInfo.lockRelId.dbId ) {
                        if ( WaitBufferIO(false, buf) ) {
                            *foundPtr = true;
                            return buf;
                        } else {
                            UnpinBuffer(bufenv, buf);
                            buf = NULL;
                        }
                } else {
                    UnpinBuffer(bufenv, buf);
                    buf = NULL;
                }
            }
        } else {
            freebuffer = GetFreeBuffer(reln);

            Assert ( freebuffer != NULL );
            InboundBufferIO(freebuffer);
            
            if ( BufTableReplace(freebuffer, reln, blockNum) ) {
                strcpy(freebuffer->blind.dbname, GetDatabaseName());
                strcpy(freebuffer->blind.relname, RelationGetPhysicalRelationName(reln));
                bufenv->PrivateRefCount[freebuffer->buf_id] = 1;
                TrackPinnedBuffer(bufenv, freebuffer->buf_id);
                bufenv->total_pins++;
                *foundPtr = FALSE;
                buf = freebuffer;
                return buf;
            } else {
                freebuffer->blind.dbname[0] = '\0';
                freebuffer->blind.relname[0] = '\0';
                /*  a valid buffer was found during replace, clean up and cycle around again */
                CancelInboundBufferIO(freebuffer);
                PutFreeBuffer(freebuffer);
                buf = NULL;
            }
        }
    }
    return buf;
}

bool BufferIsPrivate(Relation relation, Buffer buffer) {
    BufferDesc*  buf;
    BufferEnv* cxt = RelationGetBufferCxt(relation);
    bool priv = false;
    
    if (BufferIsLocal(buffer))
        return true;

    buf = &(BufferDescriptors[buffer - 1]);

    pthread_mutex_lock(&(buf->cntx_lock.guard));
    priv = (buf->pageaccess == 1 && cxt->PrivateRefCount[buf->buf_id] == 1);
    pthread_mutex_unlock(&(buf->cntx_lock.guard));
    return priv;
}

bool BufferPrivateCheck(Relation relation, Buffer buffer,buffer_check check) {
    BufferDesc*  buf;
    BufferEnv* cxt = RelationGetBufferCxt(relation);
    bool priv = false;
    
    if (BufferIsLocal(buffer))
        return true;

    buf = &(BufferDescriptors[buffer - 1]);

    pthread_mutex_lock(&(buf->cntx_lock.guard));
    priv = (buf->pageaccess == 1 &&
            cxt->PrivateRefCount[buf->buf_id] == 1 &&
            buf->r_locks == 0 &&
            !(buf->locflags & BM_EXCLUSIVEMASK) &&
            !(cxt->BufferLocks[buf->buf_id] & (BL_R_LOCK | BL_W_LOCK)));
    if ( priv ) {
        buf->w_owner = GetEnv()->eid;
        buf->locflags |= BM_EXCLUSIVEMASK;
        cxt->BufferLocks[buf->buf_id] |= BL_W_LOCK;
    }
    pthread_mutex_unlock(&(buf->cntx_lock.guard));

    if ( priv ) {
        ShadowBufferForMutation(buffer);
        priv = check(relation,buffer);
        LockBuffer(relation, buffer, BUFFER_LOCK_UNLOCK);
    }
    return priv;    
}

/*
 * WriteBuffer
 *
 *		Marks buffer contents as dirty (actual write happens later).
 *
 * Assume that buffer is pinned.  Assume that reln is
 *		valid.
 *
 * Side Effects:
 *		Pin count is decremented.
 */

/*
 * Dependent multi-page mutations must run inside a single CriticalIO unit
 * (depth 1). Depth above 1 is a nested BeginCriticalIO and always warns.
 * At depth 0, sequential single-page writes are allowed quietly even when
 * they share a command; warn only if the backend currently holds more than
 * one buffer write lock.
 */
void
NoteCriticalIODepth(Relation rel, BufferDesc *bufHdr)
{
	static __thread int noting = 0;
	int			depth;
	void	   *frames[48];
	int			nframes;
	char	  **syms;
	int			i;
	const char *relname;

	depth = GetCriticalIODepth();
	if (depth == 1 || noting)
		return;

	relname = (rel != NULL) ? RelationGetRelationName(rel) : NULL;
	if (relname == NULL || relname[0] == '\0')
		relname = bufHdr->blind.relname;

	if (depth == 0)
	{
		BufferEnv  *env = GetBufferCxt();
		int			wlocks = 0;

		for (i = 0; i < MaxBuffers; i++)
		{
			if (env->BufferLocks[i] & BL_W_LOCK)
				wlocks++;
		}

		if (wlocks <= 1)
			return;

		noting = 1;
		elog(WARN, "CriticalIO depth 0 multi-page write (%d write locks) writing %s blk %lu",
			 wlocks,
			 relname != NULL ? relname : "?",
			 (unsigned long) bufHdr->tag.blockNum);
	}
	else
	{
		noting = 1;
		elog(WARN, "CriticalIO depth %d writing %s blk %lu",
			 depth,
			 relname != NULL ? relname : "?",
			 (unsigned long) bufHdr->tag.blockNum);
	}

	nframes = backtrace(frames, 48);
	syms = backtrace_symbols(frames, nframes);
	if (syms != NULL)
	{
		for (i = 0; i < nframes; i++)
			elog(WARN, "CriticalIO stack: %s", syms[i]);
		free(syms);
	}
	noting = 0;
}

#undef WriteBuffer

int
WriteBuffer(Relation rel, Buffer buffer) {
    BufferDesc *bufHdr;
    BufferEnv* bufenv = RelationGetBufferCxt(rel);

    if (BufferIsLocal(buffer))
        return WriteLocalBuffer(rel, buffer, TRUE);
    
    if (BAD_BUFFER_ID(buffer))
        return FALSE;
    
    bufHdr = &BufferDescriptors[buffer - 1];
    
    bufenv->DidWrite = true;
    GetTransactionInfo()->SharedBufferChanged = true;
    
    /*  What we are doing here is registering the buffer for a write with the DBWriter thread  	*/
    /*  when the transaction commits or bfrmgr runs out of buffers, the DBWriter writes some   	*/
    /*  buffers out and commits transactions that need to be commited and unpins the buffer there  	*/
    
    /*  this passes control of the pin to the DBWriter so reset PrivateRef to zero   */
    /* doing this processing in RegisterBufferWrite code so we only have to grab the
        io mutex once
     */
    
    /*  we are manually unpinning the buffer by decrementing PrivateRefCount by one.
     *	if PrivateRefCount hits zero, past control of unpinning the shared ref count to
     *	DBWriter thread to Decrement the shared buffer count by one when the
     *	thread is finished writing.
     */
    /*
        unlock the io guard before registering the write
        b/c the Register command locks the buffer on its own
     */
    /*
     * Defer writes for any active loggable CriticalIO section, including
     * the first write group (generation 1, where pinned_generation is 0;
     * CriticalIOHold returns -1 when no hold is taken), so a mid-cart
     * FlushWriteGroup cannot flush a partial CriticalIO unit.
     */
    bool defer = bufenv->critical_io_depth > 0 && bufenv->pinned_generation >= 0;
    RegisterBufferWrite(bufHdr, defer, bufenv->PrivateRefCount[bufHdr->buf_id] == 1);
    if (defer) {
        MarkCriticalBuffer(bufenv, bufHdr->buf_id);
    }
    bufenv->PrivateRefCount[bufHdr->buf_id]--;
    if (bufenv->PrivateRefCount[bufHdr->buf_id] == 0) {
        UntrackPinnedBuffer(bufenv, bufHdr->buf_id);
    }
    bufenv->total_pins--;
    
    return TRUE;
}

int
SyncRelation(Relation rel) {
    return smgrsync(rel->rd_smgr);
}

int
FlushBuffer(Relation rel, Buffer buffer) {

    if (BufferIsLocal(buffer))
        return FlushLocalBuffer(rel, buffer) ? STATUS_OK : STATUS_ERROR;
    
    if (BAD_BUFFER_ID(buffer))
        return STATUS_ERROR;

    return DirectWriteBuffer(rel, buffer);
}

int
DirectWriteBuffer(Relation rel, Buffer buffer) {
    BufferDesc *bufHdr;
    Oid			relId;
    BufferEnv* bufenv = RelationGetBufferCxt(rel);
    int			status = STATUS_OK;
    IOStatus            iostatus;
        
        if ( bufenv != NULL ) {
            bufenv->DidWrite = true;
        } else {
            Assert(IsDBWriter());
        }
        
        bufHdr = &BufferDescriptors[buffer - 1];
        /*  rely on the fact that the buffer is already pinned so
we don't have to lock  */
        
        relId = bufHdr->tag.relId.relId;
        
        Assert ( relId == RelationGetRelid(rel) );
        
        if ( bufenv != NULL ) {
            GetTransactionInfo()->SharedBufferChanged = true;
        }
        
        /*
         * Grab a read lock on the buffer to ensure that no
         * other backend changes its contents while we write it;
         * see comments in BufferSync().
         */
retry:
        iostatus = WriteBufferIO(bufHdr,WRITE_FLUSH);
        if ( iostatus == IO_SUCCESS) {
            Block data = AdvanceBufferIO(0, bufHdr, true);

            status = smgrflush(rel->rd_smgr, bufHdr->tag.blockNum, data);
            if (status == SM_FAIL) {
                elog(WARN, "FlushBuffer: cannot flush block %lu of the relation %s",
                bufHdr->tag.blockNum, bufHdr->blind.relname);
                ErrorBufferIO(iostatus,bufHdr);
                sleep(3);
                goto retry;
            } else {
                /* copy new page to shadow */
                TerminateBufferIO(iostatus,bufHdr);
            }
        } else {
            elog(DEBUG, "write buffer failed in io start bufid:%d dbid:%ld relid:%ld blk:%ld\n",
                bufHdr->buf_id,
                bufHdr->tag.relId.dbId,
                bufHdr->tag.relId.relId,
                bufHdr->tag.blockNum);
            ErrorBufferIO(iostatus,bufHdr);
            sleep(3);
            goto retry;
        }
        
        if ( bufenv != NULL ) {
            UnpinBuffer(bufenv, bufHdr);
        } else {
            ManualUnpin(bufHdr, true);
        }
        
        return ( status == SM_FAIL ) ? STATUS_ERROR : STATUS_OK;
}

/*
 * WriteNoReleaseBuffer -- like WriteBuffer, but do not unpin the buffer
 *						   when the operation is complete.
 */
long
WriteNoReleaseBufferGen(Relation rel, Buffer buffer) {
    BufferEnv* env = GetBufferCxt();

    BufferDesc *bufHdr;
    long generation;

    if (BufferIsLocal(buffer)) {
        WriteLocalBuffer(rel, buffer, FALSE);
        return -1;
    }

    if (BAD_BUFFER_ID(buffer))
        return -1;

    bufHdr = &BufferDescriptors[buffer - 1];

    RelationGetBufferCxt(rel)->DidWrite = true;
    GetTransactionInfo()->SharedBufferChanged = true;

    /*
     * See WriteBuffer for why we did this. Mark dirty in RegisterBufferWrite
     * under the write-group lock so a concurrent FLUSHING pass cannot clear
     * BM_DIRTY while this caller waits for the flush to finish.
     */
    bool defer = env->critical_io_depth > 0 && env->pinned_generation >= 0;
    generation = RegisterBufferWrite(bufHdr, defer, false);
    if (defer) {
        MarkCriticalBuffer(env, bufHdr->buf_id);
    }
    return generation;
}

int
WriteNoReleaseBuffer(Relation rel, Buffer buffer) {
    if (BufferIsLocal(buffer))
        return WriteLocalBuffer(rel, buffer, FALSE);

    if (BAD_BUFFER_ID(buffer))
        return STATUS_ERROR;

    WriteNoReleaseBufferGen(rel, buffer);
    return STATUS_OK;
}

#undef ReleaseAndReadBuffer
/*
 * ReleaseAndReadBuffer -- combine ReleaseBuffer() and ReadBuffer()
 *		so that only one semop needs to be called.
 *
 */
Buffer
ReleaseAndReadBuffer(Buffer buffer,
Relation relation,
BlockNumber blockNum) {
    BufferDesc *bufHdr;
    
    if (BufferIsValid(buffer)) {
        if (BufferIsLocal(buffer)) {
            bufHdr = GetLocalBufferDescriptor((-buffer) - 1);
            if (bufHdr->tag.relId.relId == RelationGetRelid(relation) &&
            bufHdr->tag.blockNum == blockNum) {
                return buffer;
            } else {
                DecrLocalRefCount(-buffer - 1);
            }
        } else {            
            bufHdr = &BufferDescriptors[buffer - 1];
            if ( CheckBufferId(bufHdr, blockNum, relation->rd_id, GetDatabaseId()) ) {
                if ( WaitBufferIO(false, bufHdr) ) {
                    return buffer;
                }
            }
            UnpinBuffer(RelationGetBufferCxt(relation),bufHdr);
        }
    }
    return ReadBuffer(relation, blockNum);
}

/* ----------------------------------------------
 *		ResetBufferPool
 *
 *		This routine is supposed to be called when a transaction aborts.
 *		it will release all the buffer pins held by the transaction.
 *		Currently, we also call it during commit if BufferPoolCheckLeak
 *		detected a problem --- in that case, isCommit is TRUE, and we
 *		only clean up buffer pin counts.
 *
 * During abort, we also forget any pending fsync requests.  Dirtied buffers
 * will still get written, eventually, but there will be no fsync for them.
 *
 * ----------------------------------------------
 */
void
ResetBufferPool(bool isCommit) {
    int			i;
    BufferEnv* env = GetBufferCxt();
    
    /* Drop any CriticalIO held across an elog(ERROR) longjmp. */
    AbortCriticalIO();

    /*	printf("reseting buffer pool\n");   */
    for (i = 0; i < MaxBuffers; i++) {
        if (env->PrivateRefCount[i] != 0) {
            BufferDesc *buf;
            buf = &BufferDescriptors[i];
            
            ManualUnpin(buf, true);
        }
        env->PrivateRefCount[i] = 0;
        env->PinnedPos[i] = -1;
    }
    env->num_pinned = 0;
    env->total_pins = 0;
    ResetLocalBufferPool();
    
    if (!isCommit) {
        smgrabort();
    }
}

/* -----------------------------------------------
 *		BufferPoolCheckLeak
 *
 *		check if there is buffer leak
 *
 * -----------------------------------------------
 */
int
BufferPoolCheckLeak() {
    int			i;
    int			result = 0;
    BufferEnv* env = GetBufferCxt();
    
    for (i = 0; i < MaxBuffers; i++) {
        if (env->PrivateRefCount[i] != 0) {
            BufferDesc *buf = &(BufferDescriptors[i]);
            
            elog(WARN,
            "Buffer Leak: [%03d] (freeNext=%ld, \
            relname=%s, blockNum=%ld, flags=0x%x, refCount=%d %ld)",
            i, buf->freeNext,
            buf->blind.relname, buf->tag.blockNum, buf->ioflags,
            buf->refCount, env->PrivateRefCount[i]);
            result++;
        }
    }
    return result;
}

int
BufferPoolCountHolds() {
    int			i;
    int			result = 0;
    BufferEnv* env = GetBufferCxt();
    
    for (i = 0; i < MaxBuffers; i++) {
        if (env->PrivateRefCount[i] != 0) {
               result++;
        }
    }
    return result;
}

/* ------------------------------------------------
 *		FlushBufferPool
 *
 *		flush all dirty blocks in buffer pool to disk
 *
 * ------------------------------------------------
 */
/*
 * BufferGetBlockNumber
 *		Returns the block number associated with a buffer.
 *
 * Note:
 *		Assumes that the buffer is valid.
 */
BlockNumber
BufferGetBlockNumber(Buffer buffer) {
    Assert(BufferIsValid(buffer));
    
    /* XXX should be a critical section */
    if (BufferIsLocal(buffer))
        return GetLocalBufferDescriptor((-buffer) - 1)->tag.blockNum;
    else
        return BufferDescriptors[buffer - 1].tag.blockNum;
}

/* ---------------------------------------------------------------------
 *		ReleaseRelationBuffers
 *
 *		This function removes all the buffered pages for a relation
 *		from the buffer pool.  Dirty pages are simply dropped, without
 *		bothering to write them out first.  This is used when the
 *		relation is about to be deleted.  We assume that the caller
 *		holds an exclusive lock on the relation, which should assure
 *		that no new buffers will be acquired for the rel meanwhile.
 *
 *		XXX currently it sequentially searches the buffer pool, should be
 *		changed to more clever ways of searching.
 * --------------------------------------------------------------------
 */

void
InvalidateRelationBuffers(Relation rel) {
    Oid			relid = RelationGetRelid(rel);
    int			i;
    BufferDesc *buf;
    Oid			dbid = GetDatabaseId();
    
    BufferCxt   bufcxt = RelationGetBufferCxt(rel);
    
    if (rel->rd_myxactonly) {
        for (i = 0; i < NLocBuffer; i++) {
            buf = GetLocalBufferDescriptor(i);
            if (buf->tag.relId.relId == relid) {
                ReleaseLocalBuffer(i);
            }
        }
        return;
    }
        
    for (i = 1; i <= MaxBuffers; i++) {
        buf = &BufferDescriptors[i - 1];
        
        if ( PinBuffer(bufcxt, buf) ) {
            /* Now we can do what we came for */
            if ( CheckBufferId(buf, InvalidBlockNumber, relid, dbid) ) {
                InvalidateBuffer(bufcxt,buf);
            }
            UnpinBuffer(bufcxt, buf);
        }
    }
}


/* ---------------------------------------------------------------------
 *		DropBuffers
 *
 *		This function removes all the buffers in the buffer cache for a
 *		particular database.  Dirty pages are simply dropped, without
 *		bothering to write them out first.  This is used when we destroy a
 *		database, to avoid trying to flush data to disk when the directory
 *		tree no longer exists.	Implementation is pretty similar to
 *		ReleaseRelationBuffers() which is for destroying just one relation.
 * --------------------------------------------------------------------
 */
void
DropBuffers(Oid dbid) {
    int			i;
    BufferDesc *buf;
    BufferCxt    bufcxt = GetBufferCxt();
    
    FlushAllDirtyBuffers(true);
    for (i = 1; i <= MaxBuffers; i++) {
        buf = &BufferDescriptors[i - 1];
        
        if ( PinBuffer(bufcxt, buf) ) {
            /* Now we can do what we came for */
            if ( CheckBufferId(buf, InvalidBlockNumber, -1, dbid) ) {
                InvalidateBuffer(bufcxt,buf);
            }
            UnpinBuffer(bufcxt, buf);
        }
    }
}

/* -----------------------------------------------------------------
 *		PrintBufferDescs
 *
 *		this function prints all the buffer descriptors, for debugging
 *		use only.
 * -----------------------------------------------------------------
 */
void
PrintBufferDescs() {
    int			i;
    BufferDesc *buf = BufferDescriptors;
    BufferEnv* env = GetBufferCxt();
    
    if (IsMultiuser()) {
        for (i = 0; i < MaxBuffers; ++i, ++buf) {
            elog(DEBUG, "[%02d] (freeNext=%ld, relname=%s, \
            blockNum=%ld, flags=0x%x, refCount=%d %ld)",
            i, buf->freeNext,
            buf->blind.relname, buf->tag.blockNum, buf->ioflags,
            buf->refCount, env->PrivateRefCount[i]);
        }
    } else {
        /* interactive backend */
        for (i = 0; i < MaxBuffers; ++i, ++buf) {
            printf("[%-2d] (%s, %ld) flags=0x%x, refcnt=%d %ld)\n",
            i, buf->blind.relname, buf->tag.blockNum,
            buf->ioflags, buf->refCount, env->PrivateRefCount[i]);
        }
    }
}

void
PrintPinnedBufs() {
    int			i;
    BufferDesc *buf = BufferDescriptors;
    BufferEnv* env = GetBufferCxt();
    
    for (i = 0; i < MaxBuffers; ++i, ++buf) {
        if (env->PrivateRefCount[i] > 0)
            elog(WARN, "[%02d] (freeNext=%ld, relname=%s, \
            blockNum=%ld, flags=0x%x, refCount=%d %ld)\n",
            i, buf->freeNext, buf->blind.relname,
            buf->tag.blockNum, buf->ioflags,
            buf->refCount, env->PrivateRefCount[i]);
    }
}


#undef ReleaseBuffer

/*
 * ReleaseBuffer -- remove the pin on a buffer without
 *		marking it dirty.
 *
 */
int
ReleaseBuffer(Relation rel, Buffer buffer) {
    BufferDesc *bufHdr;
    BufferEnv* env = RelationGetBufferCxt(rel);
    
    if (BufferIsLocal(buffer)) {
        Assert(GetLocalRefCount(-buffer - 1) > 0);
        DecrLocalRefCount(-buffer - 1);
        return STATUS_OK;
    }
    
    if (BAD_BUFFER_ID(buffer))
        return STATUS_ERROR;
    
    bufHdr = &BufferDescriptors[buffer - 1];
    
    UnpinBuffer(env,bufHdr);

    return STATUS_OK;
}

int
BiasBuffer(Relation rel, Buffer buffer) {
    BufferEnv* env = RelationGetBufferCxt(rel);
    BufferDesc *bufHdr;
    
    if (BufferIsLocal(buffer)) {
        return STATUS_ERROR;
    }
    
    if (BAD_BUFFER_ID(buffer))
        return STATUS_ERROR;
    
    bufHdr = &BufferDescriptors[buffer - 1];
    
    if ( env->PrivateRefCount[buffer - 1] >= 0 ) {
        BiasPinned(bufHdr);
        return STATUS_OK;
    }
    
    return STATUS_ERROR;
}

/*
 * SetBufferCommitInfoNeedsSave
 *
 *	Mark a buffer dirty when we have updated tuple commit-status bits in it.
 *
 * This is similar to WriteNoReleaseBuffer, except that we do not set
 * SharedBufferChanged or BufferDirtiedByMe, because we have not made a
 * critical change that has to be flushed to disk before xact commit --- the
 * status-bit update could be redone by someone else just as easily.  The
 * buffer will be marked dirty, but it will not be written to disk until
 * there is another reason to write it.
 *
 * This routine might get called many times on the same page, if we are making
 * the first scan after commit of an xact that added/deleted many tuples.
 * So, be as quick as we can if the buffer is already dirty.
 */
void
SetBufferCommitInfoNeedsSave(Buffer buffer) {
    BufferDesc *bufHdr;
    
    if (BufferIsLocal(buffer))
        return;
    
    if (BAD_BUFFER_ID(buffer))
        return;
    
    bufHdr = &BufferDescriptors[buffer - 1];
    
    DirtyBufferIO(bufHdr);
}


void
UnlockBuffers(void) {
    BufferDesc *buf;
    int			i;
    BufferEnv* bufenv = GetBufferCxt();

    AbortCriticalIO();
    
    for (i = 0; i < MaxBuffers; i++) {
        if (bufenv->BufferLocks[i] == 0)
            continue;
        
        Assert(BufferIsValid(i + 1));
        buf = &(BufferDescriptors[i]);
        
        pthread_mutex_lock(&(buf->cntx_lock.guard));
        
        bufenv->BufferLocks[i] = UnlockIndividualBuffer(bufenv->BufferLocks[i], buf);
        
        pthread_mutex_unlock(&(buf->cntx_lock.guard));
        bufenv->BufferLocks[i] = 0;
    }
}

int
LockBuffer(Relation rel, Buffer buffer, int mode) {
    BufferDesc     *buf;
    bits8	    buflock = 0;
    int             locking_error = 0;

    Assert(BufferIsValid(buffer));

    if (BufferIsLocal(buffer))
        return locking_error;

    if ( rel != NULL ) {
        buflock = RelationGetBufferCxt(rel)->BufferLocks[buffer - 1];
    } 

    buf = &(BufferDescriptors[buffer - 1]);
    
    pthread_mutex_lock(&(buf->cntx_lock.guard));
    
    switch (mode) {
        case BUFFER_LOCK_UNLOCK:
            if ( rel == NULL ) {
                buflock |= BL_R_LOCK;
                if ( buf->r_waiting ) pthread_cond_broadcast(&buf->cntx_lock.gate);
            }
            buflock = UnlockIndividualBuffer(buflock, buf);
            break;
        case BUFFER_LOCK_REF_EXCLUSIVE:
            /*
                    don't need the guard b/c once we get out of the
                    while loop, the only reference to the buffer
                    is the one we got,  broadcast after we set the
                    lock so that any blocked ManualPin will become unblocked
             */
            Assert(!(BL_R_LOCK & buflock));
            Assert(!(BL_W_LOCK & buflock));
            while ((buf->pageaccess) > (buf->e_waiting + 1)) {
                buf->e_waiting++;
                pthread_cond_wait(&buf->cntx_lock.gate, &(buf->cntx_lock.guard));
                buf->e_waiting--;
            }
            buf->locflags |= BM_EXCLUSIVEMASK;
            buflock |= (BL_W_LOCK);
            break;
        case BUFFER_LOCK_SHARE:
            /*  don't wait for e_waiting b/c it is useless unless pins wait for buf->e-waiting  */
            Assert(!(BL_R_LOCK & buflock));
            Assert(!(BL_W_LOCK & buflock));
            while( (buf->locflags & BM_WRITELOCK) || buf->w_waiting > 0 ) {
                buf->r_waiting++;
                pthread_cond_wait(&(buf->cntx_lock.gate), &(buf->cntx_lock.guard));
                buf->r_waiting--;
                if ( !(buf->locflags & BM_WRITELOCK) ) break;
            }
            (buf->r_locks)++;
            buflock |= BL_R_LOCK;
            break;
        case BUFFER_LOCK_EXCLUSIVE:
        case BUFFER_LOCK_READ_EXCLUSIVE:
            Assert(!(BL_R_LOCK & buflock));
            Assert(!(BL_W_LOCK & buflock));
            while ( (buf->r_locks > 0) || (buf->locflags & BM_WRITELOCK) ) {
                buf->w_waiting++;
                pthread_cond_wait(&(buf->cntx_lock.gate), &(buf->cntx_lock.guard));
                buf->w_waiting--;
            }
            buf->w_owner = GetEnv()->eid;
            buf->locflags |= (BM_WRITELOCK);
            buflock |= (BL_W_LOCK);
            break;                  
        default:
            elog(ERROR, "LockBuffer: unknown lock mode %d", mode);
    }
    pthread_mutex_unlock(&(buf->cntx_lock.guard));
    
    if ( rel != NULL ) {
        RelationGetBufferCxt(rel)->BufferLocks[buffer-1] = buflock;
    }

    /*
     * Freeze the pre-image when this backend takes a write lock during a
     * loggable CriticalIO hold.  Mutations happen after the lock and before
     * WriteBuffer, so the freeze cannot wait for dirtying.
     */
    if (buflock & BL_W_LOCK)
        ShadowBufferForMutation(buffer);
    
    return locking_error;
    
}

bits8 UnlockIndividualBuffer(bits8 buflock, BufferDesc * buf) {
    bool  signal = false;

    if (buflock & BL_R_LOCK) {
        Assert(buf->r_locks > 0);
        (buf->r_locks)--;
        buflock &= ~BL_R_LOCK;
        if ( buf->r_locks == 0 ) {
            signal = true;
        }
    } else if (buflock & BL_W_LOCK) {
        Assert(buf->locflags & BM_WRITELOCK);
        if (buf->locflags & BM_EXCLUSIVE) {
            Assert(buf->pageaccess <= buf->e_waiting + 1);
        }
        signal = true;
        buf->w_owner = 0;
        buflock &= ~BL_W_LOCK;
        buf->locflags &= BM_REMOVEWRITEMASK;
    }

    if ( signal ) {
        if ( buf->r_waiting + buf->p_waiting > 0) {
            pthread_cond_broadcast(&buf->cntx_lock.gate);
        } else if ( (buf->w_waiting + buf->e_waiting) > 0 ) {
            pthread_cond_signal(&buf->cntx_lock.gate);
        }
    }
    
    return buflock;
}

bool
BufferHasError(Buffer buf) {
    int err = 0;
    
    if ( BufferIsLocal(buf) ) return false;

    BufferDesc* bufHdr = &BufferDescriptors[buf - 1];
    pthread_mutex_lock(&bufHdr->io_in_progress_lock.guard);
    err = ( bufHdr->ioflags & BM_IO_ERROR );
    pthread_mutex_unlock(&bufHdr->io_in_progress_lock.guard);
    return ( err ) ? true : false;
}

bool
WaitBufferIO(bool write_mode, BufferDesc *buf) {
    bool valid = true;
    int mask = ( write_mode ) ? (BM_IOOP_MASK) : (BM_READ_IN_PROGRESS | BM_INBOUND);
    
    pthread_mutex_lock(&buf->io_in_progress_lock.guard);
    
    while ( buf->ioflags & mask )  {
        pthread_cond_wait(&buf->io_in_progress_lock.gate, &buf->io_in_progress_lock.guard);
    }
    valid = !(buf->ioflags & BM_IO_ERROR);

    pthread_mutex_unlock(&buf->io_in_progress_lock.guard);

    DTRACE_PROBE4(weaver_engine,buffer__waitbufferio,buf->tag.relId.dbId,buf->tag.relId.relId,buf->tag.blockNum,valid);    

    return valid;
}

bool
InboundBufferIO(BufferDesc *buf) {  
    bool dirty = false;
    pthread_mutex_lock(&buf->io_in_progress_lock.guard);

    Assert( !(buf->ioflags & BM_IOOP_MASK) );
    
    buf->ioflags = 0;
    buf->ioflags |= (BM_INBOUND);
   
    pthread_mutex_unlock(&buf->io_in_progress_lock.guard);

     DTRACE_PROBE4(weaver_engine,buffer__inboundbufferio,buf->tag.relId.dbId,buf->tag.relId.relId,buf->tag.blockNum,dirty);    
   
    return dirty;  
}

bool
CancelInboundBufferIO(BufferDesc *buf) {  /*  clears the inbound flag  */
    bool dirty = false;
    pthread_mutex_lock(&buf->io_in_progress_lock.guard);

    Assert(buf->ioflags & BM_INBOUND);
    
    buf->ioflags &= ~(BM_INBOUND);
    buf->ioflags |= BM_IO_ERROR;
        
    pthread_cond_broadcast(&buf->io_in_progress_lock.gate);
        
    pthread_mutex_unlock(&buf->io_in_progress_lock.guard);
    
    return dirty;  
}

IOStatus
ReadBufferIO(BufferDesc *buf) {  /*  clears the inbound flag  */
    IOStatus iostatus = IO_SUCCESS;
    
    pthread_mutex_lock(&buf->io_in_progress_lock.guard);
	/* we would not be reading in the buffer is some other io is occuring */
    Assert( !(buf->ioflags & BM_IOOP_MASK) );
    
    Assert( BufferIsLocal(BufferDescriptorGetBuffer(buf)) || (buf->ioflags & BM_INBOUND) );
    
    if ( !( buf->ioflags & BM_IO_ERROR ) ) {
        buf->ioflags &= ~( BM_INBOUND );
        buf->ioflags |= (BM_READ_IN_PROGRESS);
    } else {
        iostatus = IO_FAIL;
    }
    
    pthread_mutex_unlock(&buf->io_in_progress_lock.guard);

    DTRACE_PROBE4(weaver_engine,buffer__readbufferio,buf->tag.relId.dbId,buf->tag.relId.relId,buf->tag.blockNum,iostatus);

    return iostatus;
}

IOStatus
LogBufferIO(BufferDesc *buf) {  /*  clears the inbound flag  */
    int dirty = 0;
    IOStatus  iostatus = IO_SUCCESS;

    pthread_mutex_lock(&buf->io_in_progress_lock.guard);

    while ( buf->ioflags & BM_IOOP_MASK ) {
        pthread_cond_wait(&buf->io_in_progress_lock.gate, &buf->io_in_progress_lock.guard);
    }

    if ( buf->ioflags & BM_IO_ERROR ) {
/*
        elog(DEBUG, "LogBufferIO: previous error bufid:%d dbid:%ld relid:%ld blk:%ld",
                buf->buf_id,
                buf->tag.relId.dbId,
                buf->tag.relId.relId,
                buf->tag.blockNum);
*/
        iostatus = IO_FAIL;
    } else {
        dirty = (buf->ioflags & BM_DIRTY);

        if ( dirty ) {
            buf->ioflags |= (BM_LOG_IN_PROGRESS);
            buf->ioflags &= ~(BM_DIRTY);
        }

        DTRACE_PROBE4(weaver_engine,buffer__logbufferio,buf->tag.relId.dbId,buf->tag.relId.relId,buf->tag.blockNum,dirty);

        if ( !dirty ) {
            iostatus = IO_FAIL;
        }
    }
    pthread_mutex_unlock(&buf->io_in_progress_lock.guard);
    return iostatus;
}

void
CancelLogBufferIO(BufferDesc *buf) {
    pthread_mutex_lock(&buf->io_in_progress_lock.guard);
    if (buf->ioflags & BM_LOG_IN_PROGRESS) {
        buf->ioflags &= ~(BM_LOG_IN_PROGRESS);
        buf->ioflags |= BM_DIRTY;
        pthread_cond_broadcast(&buf->io_in_progress_lock.gate);
    }
    pthread_mutex_unlock(&buf->io_in_progress_lock.guard);
}

IOStatus
WriteBufferIO(BufferDesc *buf, WriteMode mode) {  /*  clears the inbound flag  */
    int dirty = 0;
    IOStatus  iostatus = IO_SUCCESS;

    pthread_mutex_lock(&buf->io_in_progress_lock.guard);

    while ( buf->ioflags & BM_IOOP_MASK ) {
        pthread_cond_wait(&buf->io_in_progress_lock.gate, &buf->io_in_progress_lock.guard);
    }

    if ( buf->ioflags & BM_IO_ERROR ) {
        iostatus = IO_FAIL;
    } else {
/*  flushes are always dirty  */
        switch ( mode ) {
            case WRITE_FLUSH:
                dirty = 1;
        /*  file will be flushed  */
        /* can remove both flags b/c flushes only occur on Var and Log relations */
                Assert(buf->kind == RELKIND_SPECIAL);
                buf->ioflags &= ~(BM_LOGGED | BM_DIRTY);
                break;
            case WRITE_COMMIT:
                dirty = (buf->ioflags & ( BM_DIRTY | BM_LOGGED ));  
                buf->ioflags &= ~(BM_LOGGED | BM_DIRTY);
                break;
            case WRITE_NORMAL:
            default:
                /* a write is warranted logged or dirty but only remove the logged flag 
                 * as we still need to log it if we are not in commit mode*/
                dirty = (buf->ioflags & ( BM_DIRTY | BM_LOGGED ));
                if (dirty)
                    buf->ioflags &= ~(BM_LOGGED);
            }

        DTRACE_PROBE4(weaver_engine,buffer__writebufferio,buf->tag.relId.dbId,buf->tag.relId.relId,buf->tag.blockNum,dirty);
        if ( dirty ) {
     /*  logging is skipped in single user mode  */
            buf->ioflags |= BM_WRITE_IN_PROGRESS;
        } else {
            iostatus = IO_CLEAN;
        }
    }
    pthread_mutex_unlock(&buf->io_in_progress_lock.guard);
    
    return iostatus;
}

bool
DirtyBufferIO(BufferDesc *buf) {  /*  clears the inbound flag  */
    bool dirty = false;
    pthread_mutex_lock(&buf->io_in_progress_lock.guard);
    
    buf->ioflags |= (BM_DIRTY); 
    dirty = true;
    
    pthread_mutex_unlock(&buf->io_in_progress_lock.guard);
    
    return dirty;
}


bool
IsDirtyBufferIO(BufferDesc *buf) { 
    bool dirty = false;
    pthread_mutex_lock(&buf->io_in_progress_lock.guard);
    
    if ( !(buf->ioflags & BM_IO_ERROR) && (buf->ioflags & BM_DIRTY) ) {
        dirty = true;
    }
    
    pthread_mutex_unlock(&buf->io_in_progress_lock.guard);
    return dirty;
}

void
ErrorBufferIO(IOStatus iostatus, BufferDesc *buf) {

    pthread_mutex_lock(&buf->io_in_progress_lock.guard);

    buf->ioflags = BM_IO_ERROR;
            
    elog(DEBUG, "IOError: %lu of the relation %s",
                buf->tag.blockNum, buf->blind.relname);

    pthread_cond_broadcast(&buf->io_in_progress_lock.gate);

    pthread_mutex_unlock(&buf->io_in_progress_lock.guard);
}

bool 
ClearBufferIO(BufferDesc *buf) {
    pthread_mutex_lock(&buf->io_in_progress_lock.guard);

    if ( (buf->ioflags & BM_IO_ERROR) ) {
        pthread_mutex_unlock(&buf->io_in_progress_lock.guard);
        return false;
    }
    
    while ( buf->ioflags & (BM_IOOP_MASK) )  {
        pthread_cond_wait(&buf->io_in_progress_lock.gate, &buf->io_in_progress_lock.guard);
    }

    buf->ioflags = BM_IO_ERROR;

    pthread_cond_broadcast(&buf->io_in_progress_lock.gate);    

    pthread_mutex_unlock(&buf->io_in_progress_lock.guard);
    
    return false;
}

/*
 * Function:TerminateBufferIO
 *	(Assumptions)
 *	My process is executing IO for the buffer
 *	BufMgrLock is held
 *	The buffer is Pinned
 *
 */
void
TerminateBufferIO(IOStatus iostatus, BufferDesc *buf) {
    pthread_mutex_lock(&buf->io_in_progress_lock.guard);

    if ( buf->ioflags & (BM_IOOP_MASK) ) {
/*  if IO is happening alert waiters they need to check state  */
        if ( buf->ioflags & BM_LOG_IN_PROGRESS ) {
            buf->ioflags |= BM_LOGGED;
        } else if ( buf->ioflags & BM_WRITE_IN_PROGRESS ) {

        }
        buf->ioflags &= ~(BM_IOOP_MASK);
        pthread_cond_broadcast(&buf->io_in_progress_lock.gate);
    }
    pthread_mutex_unlock(&buf->io_in_progress_lock.guard);  
}

/*
 *	This function is called from ProcReleaseSpins().
 *	BufMgrLock isn't held when this function is called.
 *	BM_IO_ERROR is always set. If BM_IO_ERROR was already
 *	set in case of output,this routine would kill all
 *	backends and reset postmaster.
 */
void
AbortBufferIO(void) {

}

bool
CheckBufferId(BufferDesc* buf, BlockNumber block, Oid relid, Oid dbid) {
    bool  valid = true;
    pthread_mutex_lock(&(buf->cntx_lock.guard));

    Assert(buf->refCount > 0);
    
    if ( relid != -1 && buf->tag.relId.relId != relid ) valid = false;
    if ( dbid != (Oid)0 && buf->tag.relId.dbId != dbid ) valid = false;
    if (  BlockNumberIsValid(block) && buf->tag.blockNum != block ) valid = false;
    if ( !(buf->locflags & BM_VALID) ) valid = false;
    
    pthread_mutex_unlock(&(buf->cntx_lock.guard));
/*    
    if (!valid) {
        elog(DEBUG, "buffer mis-match dbid:%ld relid:%ld blk:%ld != dbid:%ld relid:%ld blk:%ld",
                dbid,
                relid,
                block, 
                buf->tag.relId.dbId, buf->tag.relId.relId, buf->tag.blockNum);
    }
*/
    return valid;
}
/*
 * BufferGetBlock
 *		Returns a reference to a disk page image associated with a buffer.
 *
 * Note:
 *		Assumes buffer is valid.
 */
Block BufferGetBlock(Buffer buffer) {
    Assert(BufferIsValid(buffer));
    if ( BufferIsLocal(buffer) ) {
        return (Block) (GetLocalBufferDescriptor((-buffer) - 1)->data);
    } else {
        BufferDesc* bufHdr = &BufferDescriptors[buffer - 1];
        /*
         * Return the live page without freezing it.  Software copy-on-write
         * copies to shadow when this backend takes a write lock, or when
         * BeginCriticalIO finds a pin this backend already write-locks.
         */
        return bufHdr->data;
    }
}

/*
 * IncrBufferRefCount
 *		Increment the pin count on a buffer that we have *already* pinned
 *		at least once.
 *
 *		This macro cannot be used on a buffer we do not have pinned,
 *		because it doesn't change the shared buffer state.  Therefore the
 *		Assert checks are for refcount > 0.  Someone got this wrong once...
 */
void IncrBufferRefCount(Relation rel, Buffer buffer) {
    if ( BufferIsLocal(buffer) ) {
        IncrLocalBufferRefCount(-(buffer) - 1);
    } else {
        Assert(!BAD_BUFFER_ID(buffer));
	BufferCxt cxt = RelationGetBufferCxt(rel);
        Assert(cxt->PrivateRefCount[(buffer) - 1] > 0);
        cxt->PrivateRefCount[(buffer) - 1]++;
        cxt->total_pins++;
    }
}

/*
 * PinBuffer -- make buffer unavailable for replacement.
 */
int
PinBuffer(BufferCxt cxt, BufferDesc *buf) {
    int valid = 1;
    
    if (cxt->PrivateRefCount[buf->buf_id] == 0) {
        valid = ManualPin(buf, true);
    }
    if ( valid ) {
        if (cxt->PrivateRefCount[buf->buf_id] == 0) {
            TrackPinnedBuffer(cxt, buf->buf_id);
        }
        cxt->PrivateRefCount[buf->buf_id]++;
        cxt->total_pins++;
    }

    return valid;
}

/*
 * UnpinBuffer -- make buffer available for replacement.
 */
void
UnpinBuffer(BufferCxt cxt, BufferDesc *buf) {
    if ( cxt->PrivateRefCount[buf->buf_id] == 0 ) {
        elog(DEBUG,"too many unpins");
    }
    cxt->PrivateRefCount[buf->buf_id]--;
    cxt->total_pins--;
    if (cxt->PrivateRefCount[buf->buf_id] == 0) {
        UntrackPinnedBuffer(cxt, buf->buf_id);
        ManualUnpin(buf, true);
    }
}

void
InvalidateBuffer(BufferCxt cxt,BufferDesc *buf) {
    ClearBufferIO(buf);
    BufTableDelete(buf);
}

BufferCxt
GetBufferCxt() {
    /*  ignore cleanup, its done by the memory context  */
    BufferEnv* env = buffers_global;
    MemoryContext oldcxt;

    if ( env == NULL ) {
        env = AllocateEnvSpace(buffer_section_id, sizeof(BufferEnv));

        oldcxt = MemoryContextSwitchTo(MemoryContextGetTopContext());
#ifdef _LP64
        env->guard = 0xCAFEBABECAFEBABEL;
#else
        env->guard = 0xCAFEBABEL;
#endif
        env->PrivateRefCount = palloc(MaxBuffers*sizeof(long));
        memset(env->PrivateRefCount, 0, MaxBuffers*sizeof(long));
        env->PinnedBufs = palloc(MaxBuffers*sizeof(int));
        env->PinnedPos = palloc(MaxBuffers*sizeof(int));
        for (int i = 0; i < MaxBuffers; i++) {
            env->PinnedPos[i] = -1;
        }
        env->num_pinned = 0;
        env->CriticalMark = palloc(MaxBuffers*sizeof(int));
        memset(env->CriticalMark, 0, MaxBuffers*sizeof(int));
        env->CriticalMarkedBufs = palloc(MaxBuffers*sizeof(int));
        env->num_critical_marked = 0;
        env->total_pins = 0;
        
        env->BufferLocks = palloc(MaxBuffers*sizeof(bits8));
        memset(env->BufferLocks, 0, MaxBuffers* sizeof(bits8));
        
        env->DidWrite    = false;
        env->critical_io_depth = 0;
        env->pinned_generation = -1;
        
        MemoryContextSwitchTo(oldcxt);
        
        buffers_global = env;
    }

    return env;
}

void
BeginCriticalIO(void) {
    BufferEnv *env = GetBufferCxt();

    if (env->critical_io_depth++ == 0) {
        env->pinned_generation = CriticalIOHold();
        if (env->pinned_generation > 0) {
            /*
             * Freeze pins this backend already write-locks so mutations
             * through pre-fetched Page/tuple pointers cannot leak into the
             * prior write group (issue #34).  Share-locked read pins stay
             * unfrozen until a later write lock.
             */
            for (int i = 0; i < env->num_pinned; i++) {
                int buf_id = env->PinnedBufs[i];
                BufferDesc *bufHdr = &BufferDescriptors[buf_id];
                if (bufHdr->kind != RELKIND_SPECIAL &&
                    (env->BufferLocks[buf_id] & BL_W_LOCK)) {
                    ShadowBufferIfNeeded(env->pinned_generation, bufHdr);
                }
            }
        }
    }
}

void
EndCriticalIO(void) {
    BufferEnv *env = GetBufferCxt();

    Assert(env->critical_io_depth > 0);

    if (--env->critical_io_depth == 0) {
        if (env->pinned_generation >= 0) {
            long generation = CriticalIOReleaseWithUnmark(
                    env->CriticalMarkedBufs,
                    env->num_critical_marked,
                    env->CriticalMark);
            env->num_critical_marked = 0;
            Assert(env->pinned_generation == generation);
        }

        env->pinned_generation = -1;
    }
}

void
AbortCriticalIO(void) {
    BufferEnv *env = GetBufferCxt();

    if (env->critical_io_depth > 0) {
        if (env->pinned_generation >= 0) {
            long generation = CriticalIOReleaseWithUnmark(
                    env->CriticalMarkedBufs,
                    env->num_critical_marked,
                    env->CriticalMark);
            env->num_critical_marked = 0;
            Assert(env->pinned_generation == generation);
        }

        env->critical_io_depth = 0;
        env->pinned_generation = -1;
    }
}

bool
TraceBufferFlushEnabled(void)
{
    static int cached = -1;

    if (cached < 0)
        cached = (PropertyIsValid("trace_index") && GetBoolProperty("trace_index"))
            ? 1 : 0;
    return cached != 0;
}

bool ShadowBufferIfNeeded(long generation, BufferDesc* bufHdr) {
    bool shadowed = false;

    if (generation <= 0) {
        return false;
    }

    if (bufHdr->generation >= generation) {
        return false;
    }

    pthread_mutex_lock(&(bufHdr->cntx_lock.guard));
    if (bufHdr->generation < generation) {
        bool caller_holds_wlock = false;

        if ((bufHdr->locflags & BM_WRITELOCK) &&
            GetEnv() != NULL && !IsDBWriter()) {
            BufferEnv *env = buffers_global;
            if (env != NULL && (env->BufferLocks[bufHdr->buf_id] & BL_W_LOCK)) {
                caller_holds_wlock = true;
            }
        }

        if (!caller_holds_wlock) {
            while ((bufHdr->locflags & BM_WRITELOCK) &&
                   bufHdr->generation < generation) {
                bufHdr->r_waiting++;
                pthread_cond_wait(&(bufHdr->cntx_lock.gate), &(bufHdr->cntx_lock.guard));
                bufHdr->r_waiting--;
            }
        }

        if (bufHdr->generation < generation) {
            memmove(bufHdr->shadow, bufHdr->data, BLCKSZ);
            bufHdr->generation = generation;
            shadowed = true;
        }
    }
    pthread_mutex_unlock(&(bufHdr->cntx_lock.guard));

    return shadowed;
}

bool
BufferIsWriteLocked(BufferDesc *bufHdr) {
    bool locked;

    pthread_mutex_lock(&(bufHdr->cntx_lock.guard));
    locked = (bufHdr->locflags & BM_WRITELOCK) != 0;
    pthread_mutex_unlock(&(bufHdr->cntx_lock.guard));

    return locked;
}

/*
 * Non-blocking shadow snapshot for a mid-cart FLUSHING pass in LogBuffers.
 *
 * Follows the same generation rules as ShadowBufferIfNeeded: if gen <= 0 or
 * bufHdr->generation >= gen, bufHdr->shadow is already frozen for gen and
 * must not be overwritten with newer live mutations.
 *
 * When bufHdr->generation < gen, this returns NULL if BM_WRITELOCK is held
 * (avoiding deadlock with a writer blocked in GetCurrentWriteGroup), copies
 * data -> shadow otherwise, and caps bufHdr->generation at gen - 1 rather
 * than advancing it to gen:
 *  - Active BeginCriticalIO holders on this cart (pinned_generation == gen - 1)
 *    see bufHdr->generation >= gen - 1 and will not overwrite bufHdr->shadow
 *    while smgrlog() is reading it.
 *  - Subsequent mutations to this page in the same cart (still at generation
 *    gen) still see bufHdr->generation < gen and will recopy data -> shadow
 *    on a later flush or at commit time.
 */
Block
TryAdvanceBufferIO(long gen, BufferDesc *bufHdr) {
    if (bufHdr->kind == RELKIND_SPECIAL) {
        return (Block) bufHdr->data;
    }

    if (gen > 0 && bufHdr->generation < gen) {
        pthread_mutex_lock(&(bufHdr->cntx_lock.guard));
        if (bufHdr->generation < gen) {
            if (bufHdr->locflags & BM_WRITELOCK) {
                pthread_mutex_unlock(&(bufHdr->cntx_lock.guard));
                return NULL;
            }
            memmove(bufHdr->shadow, bufHdr->data, BLCKSZ);
            if (bufHdr->generation < gen - 1) {
                bufHdr->generation = gen - 1;
            }
        }
        pthread_mutex_unlock(&(bufHdr->cntx_lock.guard));
    }

    PageInsertChecksum((Page) bufHdr->shadow);
    return (Block) bufHdr->shadow;
}


Block AdvanceBufferIO(long gen, BufferDesc* bufHdr, bool forflush) {
    if (bufHdr->kind != RELKIND_SPECIAL && !forflush) {
        ShadowBufferIfNeeded(gen, bufHdr);
        PageInsertChecksum((Page)bufHdr->shadow);
        return (Block)bufHdr->shadow;
    } else {
        if (bufHdr->kind != RELKIND_SPECIAL) {
            PageInsertChecksum((Page)bufHdr->data);
        }
        return (Block)bufHdr->data;
    }
}

long
BufferGetIOGeneration(Buffer buffer) {
    if (BufferIsLocal(buffer) || BAD_BUFFER_ID(buffer))
        return -1;
    return BufferDescriptors[buffer - 1].generation;
}

long
GetPinnedBufferGeneration(void) {
    BufferEnv *env = GetBufferCxt();

    if (env->critical_io_depth > 0)
        return env->pinned_generation;
    return 0;
}

int
GetCriticalIODepth(void) {
    return GetBufferCxt()->critical_io_depth;
}

static void
ShadowBufferForMutation(Buffer buffer)
{
    BufferEnv  *env;
    BufferDesc *bufHdr;

    if (BufferIsLocal(buffer) || BAD_BUFFER_ID(buffer))
        return;

    env = GetBufferCxt();
    if (env->critical_io_depth <= 0 || env->pinned_generation <= 0)
        return;

    bufHdr = &BufferDescriptors[buffer - 1];
    if (bufHdr->kind != RELKIND_SPECIAL)
        ShadowBufferIfNeeded(env->pinned_generation, bufHdr);
}
