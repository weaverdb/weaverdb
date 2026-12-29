/*-------------------------------------------------------------------------
 *
 * shadow_probe.c
 *	  Internal buffer-pool probe helpers for weaver_dbwriter_cio_test.
 *
 * Kept in its own translation unit so internal backend headers do not clash
 * with the client-side WeaverInterface.h definitions in dbwriter_cio_test.c.
 *
 *-------------------------------------------------------------------------
 */

#include "weaverdb.h"
#include "env/env.h"
#include "access/heapam.h"
#include "access/xact.h"
#include "miscadmin.h"
#include "storage/buf_internals.h"
#include "storage/bufmgr.h"
#include "storage/bufpage.h"
#include "storage/multithread.h"
#include "storage/sinval.h"
#include "utils/catcache.h"
#include "utils/mcxt.h"
#include "utils/rel.h"
#include "utils/relcache.h"
#include "utils/syscache.h"

extern bool CallableInitInvalidationState(void);

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int
probe_list_buffers(const char *relname, int *buf_ids, int max_ids)
{
	int			i;
	int			count = 0;

	if (BufferDescriptors == NULL || relname == NULL || buf_ids == NULL || max_ids <= 0)
		return 0;

	for (i = 0; i < MaxBuffers && count < max_ids; i++)
	{
		BufferDesc *buf = &BufferDescriptors[i];
		bool		match = false;

		pthread_mutex_lock(&(buf->cntx_lock.guard));
		if ((buf->locflags & BM_VALID) &&
			strcmp(buf->blind.relname, relname) == 0)
		{
			match = true;
		}
		pthread_mutex_unlock(&(buf->cntx_lock.guard));

		if (match)
			buf_ids[count++] = i;
	}
	return count;
}

long
probe_copy_buffer_images(int buf_id, void *data_out, void *shadow_out)
{
	BufferDesc *buf;
	long		gen;

	if (buf_id < 0 || buf_id >= MaxBuffers || BufferDescriptors == NULL)
		return -1;

	buf = &BufferDescriptors[buf_id];
	pthread_mutex_lock(&(buf->cntx_lock.guard));
	if (data_out != NULL)
		memcpy(data_out, buf->data, BLCKSZ);
	if (shadow_out != NULL)
		memcpy(shadow_out, buf->shadow, BLCKSZ);
	gen = buf->generation;
	pthread_mutex_unlock(&(buf->cntx_lock.guard));

	return gen;
}

int
probe_verify_advance_shadow_crc(int buf_id, long gen)
{
	BufferDesc *buf;
	Block		blk;

	if (buf_id < 0 || buf_id >= MaxBuffers || BufferDescriptors == NULL)
		return 0;

	buf = &BufferDescriptors[buf_id];
	blk = AdvanceBufferIO(gen, buf, false);
	if (blk == NULL)
		return 0;
	return PageConfirmChecksum((Page) blk) ? 1 : 0;
}

typedef struct {
	BufferDesc *buf;
	long		gen_same;
	long		target_gen;
	pthread_mutex_t mu;
	pthread_cond_t cv;
	int			ready;
	int			done;
	int			rc;
	char		err[192];
} AdvanceLockWorker;

static void *
advance_lock_worker_main(void *arg)
{
	AdvanceLockWorker *w = (AdvanceLockWorker *) arg;
	Block		blk;

	/* Fast path: already-shadowed generation must not wait on BM_WRITELOCK. */
	blk = AdvanceBufferIO(w->gen_same, w->buf, false);
	if (blk != (Block) w->buf->shadow)
	{
		snprintf(w->err, sizeof(w->err), "fast-path AdvanceBufferIO returned unexpected block");
		w->rc = 1;
		goto done;
	}

	pthread_mutex_lock(&w->mu);
	w->ready = 1;
	pthread_cond_signal(&w->cv);
	pthread_mutex_unlock(&w->mu);

	/* Must wait for BM_WRITELOCK before copying buf->data -> buf->shadow. */
	blk = AdvanceBufferIO(w->target_gen, w->buf, false);
	if (blk != (Block) w->buf->shadow || !PageConfirmChecksum((Page) blk))
	{
		snprintf(w->err, sizeof(w->err), "AdvanceBufferIO failed or produced invalid checksum");
		w->rc = 1;
	}

done:
	pthread_mutex_lock(&w->mu);
	w->ready = 1;
	w->done = 1;
	pthread_cond_broadcast(&w->cv);
	pthread_mutex_unlock(&w->mu);
	return NULL;
}

int
probe_test_advance_locking(int buf_id)
{
	BufferDesc *buf;
	unsigned char orig_data[BLCKSZ];
	unsigned char orig_shadow[BLCKSZ];
	long		orig_gen, gen_same, target_gen;
	size_t		body_off;
	AdvanceLockWorker w;
	pthread_t	tid;
	int			rc = 0;

	if (buf_id < 0 || buf_id >= MaxBuffers || BufferDescriptors == NULL)
		return 1;

	buf = &BufferDescriptors[buf_id];
	if (!ManualPin(buf, true))
		return 1;

	pthread_mutex_lock(&(buf->cntx_lock.guard));
	while (buf->r_locks > 0 || (buf->locflags & BM_WRITELOCK))
	{
		buf->w_waiting++;
		pthread_cond_wait(&(buf->cntx_lock.gate), &(buf->cntx_lock.guard));
		buf->w_waiting--;
	}
	buf->locflags |= BM_WRITELOCK;
	memcpy(orig_data, buf->data, BLCKSZ);
	memcpy(orig_shadow, buf->shadow, BLCKSZ);
	orig_gen = buf->generation;
	gen_same = (orig_gen > 0) ? orig_gen : 1;
	target_gen = gen_same + 1;
	buf->generation = gen_same;
	memcpy(buf->shadow, orig_data, BLCKSZ);
	pthread_mutex_unlock(&(buf->cntx_lock.guard));

	/* Simulate mid-mutation bytes while BM_WRITELOCK is held. */
	memset(buf->data, 0x5A, BLCKSZ);

	memset(&w, 0, sizeof(w));
	w.buf = buf;
	w.gen_same = gen_same;
	w.target_gen = target_gen;
	pthread_mutex_init(&w.mu, NULL);
	pthread_cond_init(&w.cv, NULL);

	if (pthread_create(&tid, NULL, advance_lock_worker_main, &w) != 0)
		rc = 1;
	else
	{
		pthread_mutex_lock(&w.mu);
		while (!w.ready)
			pthread_cond_wait(&w.cv, &w.mu);
		pthread_mutex_unlock(&w.mu);

		usleep(25000);
		pthread_mutex_lock(&w.mu);
		if (w.rc == 0 && w.done)
		{
			fprintf(stderr, "probe_test_advance_locking: AdvanceBufferIO did not wait for BM_WRITELOCK\n");
			rc = 1;
		}
		pthread_mutex_unlock(&w.mu);
	}

	/* Restore clean page before releasing BM_WRITELOCK. */
	memcpy(buf->data, orig_data, BLCKSZ);
	pthread_mutex_lock(&(buf->cntx_lock.guard));
	buf->locflags &= ~BM_WRITELOCK;
	pthread_cond_broadcast(&(buf->cntx_lock.gate));
	pthread_mutex_unlock(&(buf->cntx_lock.guard));

	if (rc == 0 || w.ready)
		pthread_join(tid, NULL);
	pthread_cond_destroy(&w.cv);
	pthread_mutex_destroy(&w.mu);

	if (w.rc != 0)
	{
		fprintf(stderr, "probe_test_advance_locking: %s\n", w.err);
		rc = 1;
	}

	body_off = (size_t) ((unsigned long) &((PageHeader) orig_data)->pd_linp - (unsigned long) orig_data);
	pthread_mutex_lock(&(buf->cntx_lock.guard));
	if (rc == 0 && (buf->generation != target_gen ||
					memcmp(buf->shadow + body_off, orig_data + body_off, BLCKSZ - body_off) != 0))
	{
		fprintf(stderr, "probe_test_advance_locking: shadow captured mid-mutation sentinel (gen=%ld)\n",
				buf->generation);
		rc = 1;
	}
	memcpy(buf->shadow, orig_shadow, BLCKSZ);
	buf->generation = orig_gen;
	pthread_mutex_unlock(&(buf->cntx_lock.guard));

	ManualUnpin(buf, true);
	return rc;
}

typedef struct {
	const char *dbname;
	Oid			dbid;
	const char *relname;
	int			rc;
} CowProbeArgs;

static int
run_software_cow(const char *relname)
{
	Relation	rel;
	Buffer		buffer;
	BufferDesc *buf;
	long		gen_before;
	long		pinned_gen;
	Block		page;

	if (relname == NULL)
		return 1;

	StartTransactionCommand();
	rel = heap_openr((char *) relname, AccessShareLock);
	buffer = ReadBuffer(rel, 0);
	if (!BufferIsValid(buffer))
	{
		fprintf(stderr, "software_cow: ReadBuffer failed for %s\n", relname);
		heap_close(rel, AccessShareLock);
		CommitTransactionCommand();
		return 1;
	}

	buf = &BufferDescriptors[buffer - 1];
	gen_before = buf->generation;

	BeginCriticalIO();
	pinned_gen = GetPinnedBufferGeneration();
	if (pinned_gen <= 0)
	{
		fprintf(stderr, "software_cow: expected pinned generation > 0, got %ld\n",
				pinned_gen);
		EndCriticalIO();
		ReleaseBuffer(rel, buffer);
		heap_close(rel, AccessShareLock);
		CommitTransactionCommand();
		return 1;
	}

	if (gen_before >= pinned_gen)
	{
		fprintf(stderr,
				"software_cow: buffer generation %ld is not stale relative to pinned %ld\n",
				gen_before, pinned_gen);
		EndCriticalIO();
		ReleaseBuffer(rel, buffer);
		heap_close(rel, AccessShareLock);
		CommitTransactionCommand();
		return 1;
	}

	LockBuffer(rel, buffer, BUFFER_LOCK_SHARE);
	page = BufferGetBlock(buffer);
	if (page == NULL)
	{
		fprintf(stderr, "software_cow: BufferGetBlock returned NULL\n");
		LockBuffer(rel, buffer, BUFFER_LOCK_UNLOCK);
		EndCriticalIO();
		ReleaseBuffer(rel, buffer);
		heap_close(rel, AccessShareLock);
		CommitTransactionCommand();
		return 1;
	}
	if (buf->generation != gen_before)
	{
		fprintf(stderr,
				"software_cow: share-locked read froze buffer gen %ld -> %ld\n",
				gen_before, buf->generation);
		LockBuffer(rel, buffer, BUFFER_LOCK_UNLOCK);
		EndCriticalIO();
		ReleaseBuffer(rel, buffer);
		heap_close(rel, AccessShareLock);
		CommitTransactionCommand();
		return 1;
	}
	LockBuffer(rel, buffer, BUFFER_LOCK_UNLOCK);

	{
		char		pre_lock[BLCKSZ];

		memcpy(pre_lock, buf->data, BLCKSZ);
		LockBuffer(rel, buffer, BUFFER_LOCK_EXCLUSIVE);
		if (buf->generation != pinned_gen)
		{
			fprintf(stderr,
					"software_cow: write lock did not freeze buffer (gen=%ld pinned=%ld)\n",
					buf->generation, pinned_gen);
			LockBuffer(rel, buffer, BUFFER_LOCK_UNLOCK);
			EndCriticalIO();
			ReleaseBuffer(rel, buffer);
			heap_close(rel, AccessShareLock);
			CommitTransactionCommand();
			return 1;
		}
		if (memcmp(buf->shadow, pre_lock, BLCKSZ) != 0)
		{
			fprintf(stderr, "software_cow: shadow does not match pre-lock live page\n");
			LockBuffer(rel, buffer, BUFFER_LOCK_UNLOCK);
			EndCriticalIO();
			ReleaseBuffer(rel, buffer);
			heap_close(rel, AccessShareLock);
			CommitTransactionCommand();
			return 1;
		}
	}

	LockBuffer(rel, buffer, BUFFER_LOCK_UNLOCK);
	EndCriticalIO();
	ReleaseBuffer(rel, buffer);
	heap_close(rel, AccessShareLock);
	CommitTransactionCommand();
	return 0;
}

static void *
cow_probe_thread_main(void *arg)
{
	CowProbeArgs *h = (CowProbeArgs *) arg;
	Env		   *env = CreateEnv(NULL);

	SetEnv(env);
	SetProcessingMode(InitProcessing);
	MemoryContextInit();
	SetDatabaseName((char *) h->dbname);
	env->DatabaseId = h->dbid;
	InitThread(NORMAL_THREAD);
	if (!CallableInitInvalidationState())
	{
		h->rc = 1;
		DestroyThread();
		SetEnv(NULL);
		DestroyEnv(env);
		return NULL;
	}
	RelationInitialize();
	InitCatalogCache();
	SetProcessingMode(NormalProcessing);
	SetTransactionCommitType(TRANSACTION_CAREFUL_COMMIT);

	if (setjmp(env->errorContext))
	{
		fprintf(stderr, "software_cow: elog(ERROR) caught: %s\n",
				env->errortext[0] ? env->errortext : "unknown");
		if (CurrentXactInProgress())
			AbortTransaction();
		h->rc = 1;
	}
	else
		h->rc = run_software_cow(h->relname);

	DestroyThread();
	SetEnv(NULL);
	DestroyEnv(env);
	return NULL;
}

int
probe_test_software_cow(const char *dbname, unsigned long dbid, const char *relname)
{
	CowProbeArgs args;
	pthread_t	tid;

	memset(&args, 0, sizeof(args));
	args.dbname = dbname;
	args.dbid = (Oid) dbid;
	args.relname = relname;
	args.rc = 1;

	if (pthread_create(&tid, NULL, cow_probe_thread_main, &args) != 0)
		return 1;
	pthread_join(tid, NULL);
	return args.rc;
}

extern bool FlushAllDirtyBuffers(bool wait);

typedef struct {
	int			iterations;
	volatile int stop;
	int			flushes;
} FlushHammerArgs;

static void *
flush_hammer_thread_main(void *arg)
{
	FlushHammerArgs *a = (FlushHammerArgs *) arg;
	Env		   *env = CreateEnv(NULL);

	SetEnv(env);
	while (!a->stop)
	{
		FlushAllDirtyBuffers(true);
		a->flushes++;
		usleep(1000);
	}
	SetEnv(NULL);
	DestroyEnv(env);
	return NULL;
}

static int
run_flush_writelock_no_deadlock(const char *relname)
{
	Relation	rel;
	Buffer		buffer;
	BufferDesc *buf;
	FlushHammerArgs hammer;
	pthread_t	ftid;
	int			i;

	StartTransactionCommand();
	rel = heap_openr((char *) relname, AccessShareLock);
	if (rel == NULL)
	{
		fprintf(stderr, "flush_writelock: heap_openr(%s) failed\n", relname);
		CommitTransactionCommand();
		return 1;
	}

	buffer = ReadBuffer(rel, 0);
	if (!BufferIsValid(buffer))
	{
		fprintf(stderr, "flush_writelock: ReadBuffer(%s, 0) failed\n", relname);
		heap_close(rel, AccessShareLock);
		CommitTransactionCommand();
		return 1;
	}
	buf = &BufferDescriptors[buffer - 1];

	memset(&hammer, 0, sizeof(hammer));
	if (pthread_create(&ftid, NULL, flush_hammer_thread_main, &hammer) != 0)
	{
		ReleaseBuffer(rel, buffer);
		heap_close(rel, AccessShareLock);
		CommitTransactionCommand();
		return 1;
	}

	/*
	 * Hold BM_WRITELOCK on a dirty buffer in the active cart while a
	 * concurrent thread continuously runs FlushAllDirtyBuffers(true), then
	 * call WriteNoReleaseBuffer / BeginCriticalIO / EndCriticalIO while
	 * still holding BM_WRITELOCK.  If LogBuffers blocked on BM_WRITELOCK
	 * during FLUSHING while GetCurrentWriteGroup blocked on FLUSHING, this
	 * would AB-BA deadlock immediately.
	 */
	for (i = 0; i < 40; i++)
	{
		WriteNoReleaseBuffer(rel, buffer);
		LockBuffer(rel, buffer, BUFFER_LOCK_EXCLUSIVE);
		buf->generation = -1;
		usleep(2000);
		WriteNoReleaseBuffer(rel, buffer);
		BeginCriticalIO();
		WriteNoReleaseBuffer(rel, buffer);
		EndCriticalIO();
		LockBuffer(rel, buffer, BUFFER_LOCK_UNLOCK);
	}

	hammer.stop = 1;
	pthread_join(ftid, NULL);

	if (hammer.flushes <= 0)
	{
		fprintf(stderr, "flush_writelock: expected at least 1 completed flush\n");
		ReleaseBuffer(rel, buffer);
		heap_close(rel, AccessShareLock);
		CommitTransactionCommand();
		return 1;
	}

	/* Final flush after unlocking must succeed and leave no errors. */
	FlushAllDirtyBuffers(true);

	ReleaseBuffer(rel, buffer);
	heap_close(rel, AccessShareLock);
	CommitTransactionCommand();
	return 0;
}

static void *
flush_writelock_thread_main(void *arg)
{
	CowProbeArgs *h = (CowProbeArgs *) arg;
	Env		   *env = CreateEnv(NULL);

	SetEnv(env);
	SetProcessingMode(InitProcessing);
	MemoryContextInit();
	SetDatabaseName((char *) h->dbname);
	env->DatabaseId = h->dbid;
	InitThread(NORMAL_THREAD);
	if (!CallableInitInvalidationState())
	{
		h->rc = 1;
		DestroyThread();
		SetEnv(NULL);
		DestroyEnv(env);
		return NULL;
	}
	RelationInitialize();
	InitCatalogCache();
	SetProcessingMode(NormalProcessing);
	SetTransactionCommitType(TRANSACTION_CAREFUL_COMMIT);

	if (setjmp(env->errorContext))
	{
		fprintf(stderr, "flush_writelock: elog(ERROR) caught: %s\n",
				env->errortext[0] ? env->errortext : "unknown");
		if (CurrentXactInProgress())
			AbortTransaction();
		h->rc = 1;
	}
	else
		h->rc = run_flush_writelock_no_deadlock(h->relname);

	DestroyThread();
	SetEnv(NULL);
	DestroyEnv(env);
	return NULL;
}

int
probe_test_flush_writelock_no_deadlock(const char *dbname, unsigned long dbid, const char *relname)
{
	CowProbeArgs args;
	pthread_t	tid;

	memset(&args, 0, sizeof(args));
	args.dbname = dbname;
	args.dbid = (Oid) dbid;
	args.relname = relname;
	args.rc = 1;

	if (pthread_create(&tid, NULL, flush_writelock_thread_main, &args) != 0)
		return 1;
	pthread_join(tid, NULL);
	return args.rc;
}

int
probe_verify_shadow_contains(const char *relname, const char *needle)
{
	int			buf_ids[32];
	int			n;
	int			i;
	size_t		nlen;
	unsigned char shadow[BLCKSZ];

	if (relname == NULL || needle == NULL)
		return 0;
	nlen = strlen(needle);
	if (nlen == 0)
		return 0;

	n = probe_list_buffers(relname, buf_ids, 32);
	for (i = 0; i < n; i++)
	{
		size_t		off;

		if (probe_copy_buffer_images(buf_ids[i], NULL, shadow) < 0)
			continue;
		for (off = 0; off + nlen <= BLCKSZ; off++)
		{
			if (memcmp(shadow + off, needle, nlen) == 0)
				return 1;
		}
	}
	return 0;
}
