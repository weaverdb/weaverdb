/*-------------------------------------------------------------------------
 *
 * remaining_cio_helper.c
 *	  Backend-internal helper for weaver_dbwriter_cio_test to exercise:
 *	    - write_pipeline_segment_blob() multi-chunk streaming at depth 0
 *	      (issue #38)
 *	    - full VACUUM (vacuum.c: vc_scanheap, vc_repair_frag, vc_vacheap,
 *	      vc_updstats) under trace_index=true and buffers=64 (issue #39)
 *
 *-------------------------------------------------------------------------
 */

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "weaverdb.h"
#include "env/env.h"
#include "access/blobstorage.h"
#include "access/heapam.h"
#include "access/xact.h"
#include "commands/vacuum.h"
#include "miscadmin.h"
#include "storage/bufmgr.h"
#include "storage/multithread.h"
#include "storage/sinval.h"
#include "utils/catcache.h"
#include "utils/mcxt.h"
#include "utils/relcache.h"
#include "utils/syscache.h"

extern bool CallableInitInvalidationState(void);

typedef struct {
	const char *dbname;
	Oid dbid;
	const char *relname;
	int mode; /* 0 = pipeline blob writes, 1 = full vacuum with analyze */
	int rc;
} RemainingHelperArgs;

static int
run_pipeline_blob_writes(const char *relname)
{
	Relation rel;
	Datum pipe;
	Datum header;
	bytea *rebuilt;
	const int chunk_sizes[3] = { 12288, 10240, 3500 };
	const int total_len = 12288 + 10240 + 3500;
	char *expected;
	int offset = 0;
	int c, i;

	expected = (char *) malloc((size_t) total_len);
	if (expected == NULL)
		return 1;
	for (i = 0; i < total_len; i++)
		expected[i] = (char) ('A' + (i % 26));

	StartTransactionCommand();
	rel = RelationNameGetRelation((char *) relname, DEFAULTDBOID);
	if (!RelationIsValid(rel)) {
		fprintf(stderr, "remaining_cio_helper: relation %s not found\n", relname);
		free(expected);
		AbortTransaction();
		return 1;
	}

	pipe = open_write_pipeline_blob(rel);
	for (c = 0; c < 3; c++) {
		int sz = chunk_sizes[c];
		bytea *chunk = (bytea *) palloc(VARHDRSZ + sz);

		SETVARSIZE(chunk, VARHDRSZ + sz);
		memcpy(VARDATA(chunk), expected + offset, (size_t) sz);
		offset += sz;
		write_pipeline_segment_blob(pipe, chunk);
		pfree(chunk);
	}
	header = close_write_pipeline_blob(pipe);
	{
		/* Persist header bytes outside transaction memory before commit. */
		int hdr_len = VARSIZE(DatumGetPointer(header)) & 0x00ffffff;
		char *hdr_copy = (char *) malloc((size_t) hdr_len);

		if (hdr_copy == NULL) {
			free(expected);
			RelationClose(rel);
			AbortTransaction();
			return 1;
		}
		memcpy(hdr_copy, DatumGetPointer(header), (size_t) hdr_len);
		RelationClose(rel);
		CommitTransactionCommand();

		StartTransactionCommand();
		SetQuerySnapshot();
		rebuilt = rebuild_indirect_blob(PointerGetDatum(hdr_copy));
		free(hdr_copy);
	}

	if (rebuilt == NULL || (VARSIZE(rebuilt) - VARHDRSZ) != total_len ||
		memcmp(VARDATA(rebuilt), expected, (size_t) total_len) != 0) {
		fprintf(stderr, "remaining_cio_helper: rebuilt pipeline blob mismatch (got %d, expected %d)\n",
				rebuilt != NULL ? (int) (VARSIZE(rebuilt) - VARHDRSZ) : -1, total_len);
		free(expected);
		AbortTransaction();
		return 1;
	}

	pfree(rebuilt);
	free(expected);
	CommitTransactionCommand();
	return 0;
}

static int
run_full_vacuum_rel(const char *relname)
{
	Relation rel;
	Oid relid;

	StartTransactionCommand();
	rel = RelationNameGetRelation((char *) relname, DEFAULTDBOID);
	if (!RelationIsValid(rel)) {
		fprintf(stderr, "remaining_cio_helper: relation %s not found\n", relname);
		AbortTransaction();
		return 1;
	}
	relid = rel->rd_id;
	RelationClose(rel);
	CommitTransactionCommand();

	StartTransactionCommand();
	lazy_open_vacuum_rel(relid, false, false);
	CommitTransactionCommand();

	StartTransactionCommand();
	lazy_fragmentation_scan_rel(relid, true, NORMAL, 1);
	CommitTransactionCommand();

	StartTransactionCommand();
	lazy_open_vacuum_rel(relid, true, false);
	analyze_rel(relid);
	CommitTransactionCommand();
	return 0;
}

static void *
remaining_helper_thread_main(void *arg)
{
	RemainingHelperArgs *h = (RemainingHelperArgs *) arg;
	Env *env = CreateEnv(NULL);

	SetEnv(env);
	SetProcessingMode(InitProcessing);
	MemoryContextInit();
	SetDatabaseName((char *) h->dbname);
	env->DatabaseId = h->dbid;
	InitThread(NORMAL_THREAD);
	if (!CallableInitInvalidationState()) {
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

	if (setjmp(env->errorContext)) {
		fprintf(stderr, "remaining_cio_helper: elog(ERROR) caught: %s\n",
				env->errortext[0] ? env->errortext : "unknown");
		if (CurrentXactInProgress())
			AbortTransaction();
		h->rc = 1;
	} else {
		if (h->mode == 0)
			h->rc = run_pipeline_blob_writes(h->relname);
		else
			h->rc = run_full_vacuum_rel(h->relname);
	}

	DestroyThread();
	SetEnv(NULL);
	DestroyEnv(env);
	return NULL;
}

int
test_pipeline_blob_writes(const char *dbname, unsigned long dbid, const char *relname)
{
	pthread_t tid;
	RemainingHelperArgs args;

	args.dbname = dbname;
	args.dbid = (Oid) dbid;
	args.relname = relname;
	args.mode = 0;
	args.rc = 1;

	if (pthread_create(&tid, NULL, remaining_helper_thread_main, &args) != 0)
		return 1;
	pthread_join(tid, NULL);
	return args.rc;
}

int
test_full_vacuum_rel(const char *dbname, unsigned long dbid, const char *relname)
{
	pthread_t tid;
	RemainingHelperArgs args;

	args.dbname = dbname;
	args.dbid = (Oid) dbid;
	args.relname = relname;
	args.mode = 1;
	args.rc = 1;

	if (pthread_create(&tid, NULL, remaining_helper_thread_main, &args) != 0)
		return 1;
	pthread_join(tid, NULL);
	return args.rc;
}
