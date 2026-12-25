/*-------------------------------------------------------------------------
 *
 * btree_reap_helper.c
 *	  Backend-internal helper for weaver_dbwriter_cio_test to exercise
 *	  _bt_reap() (3-page unlink) and _bt_fixroot() at CriticalIO depth 0
 *	  under trace_index=true.
 *
 *-------------------------------------------------------------------------
 */

#include <pthread.h>
#include <stdio.h>
#include <string.h>

#include "weaverdb.h"
#include "env/env.h"
#include "env/freespace.h"
#include "access/nbtree.h"
#include "access/xact.h"
#include "miscadmin.h"
#include "storage/bufmgr.h"
#include "storage/multithread.h"
#include "storage/sinval.h"
#include "storage/smgr.h"
#include "utils/catcache.h"
#include "utils/mcxt.h"
#include "utils/relcache.h"
#include "utils/syscache.h"

extern bool CallableInitInvalidationState(void);

typedef struct {
	const char *dbname;
	Oid dbid;
	const char *indexname;
	int mode; /* 0 = reap empty middle leaf, 1 = fixroot across leaf level */
	int rc;
} HelperArgs;

static OffsetNumber
find_downlink_off(Page page, BlockNumber child_blk)
{
	BTPageOpaque op = (BTPageOpaque) PageGetSpecialPointer(page);
	OffsetNumber maxoff = PageGetMaxOffsetNumber(page);
	OffsetNumber off;

	for (off = P_FIRSTDATAKEY(op); off <= maxoff; off++) {
		ItemId iid = PageGetItemId(page, off);
		BTItem item = (BTItem) PageGetItem(page, iid);
		if (ItemPointerGetBlockNumber(&(item->bti_itup.t_tid)) == child_blk)
			return off;
	}
	return InvalidOffsetNumber;
}

static int
run_reap_empty_leaf(const char *indexname)
{
	Relation rel;
	BlockNumber nblocks, blk;
	BlockNumber target = InvalidBlockNumber;
	BlockNumber parent = InvalidBlockNumber;
	BlockNumber left = InvalidBlockNumber;
	BlockNumber right = InvalidBlockNumber;
	bool reaped;

	StartTransactionCommand();
	rel = RelationNameGetRelation((char *) indexname, DEFAULTDBOID);
	if (!RelationIsValid(rel)) {
		fprintf(stderr, "btree_reap_helper: index %s not found\n", indexname);
		AbortTransaction();
		return 1;
	}

	nblocks = RelationGetNumberOfBlocks(rel);
	for (blk = 1; blk < nblocks; blk++) {
		Buffer b = _bt_getbuf(rel, blk, BT_READ);
		Page p = BufferGetPage(b);
		BTPageOpaque op = (BTPageOpaque) PageGetSpecialPointer(p);

		if (P_ISLEAF(op) && !P_ISROOT(op) && !P_ISREAPED(op) && !P_ISFREE(op) &&
			!P_LEFTMOST(op) && !P_RIGHTMOST(op) && _bt_empty(p) &&
			op->btpo_parent != BTREE_METAPAGE && op->btpo_parent != InvalidBlockNumber &&
			op->btpo_parent < nblocks) {
			target = blk;
			parent = op->btpo_parent;
			left = op->btpo_prev;
			right = op->btpo_next;
			_bt_relbuf(rel, b);
			break;
		}
		_bt_relbuf(rel, b);
	}

	if (target == InvalidBlockNumber) {
		fprintf(stderr, "btree_reap_helper: no empty middle leaf page found in %s (nblocks=%lu)\n",
				indexname, (unsigned long) nblocks);
		RelationClose(rel);
		CommitTransactionCommand();
		return 1;
	}

	/* Orphan target by removing its parent downlink in a clean 1-page section. */
	{
		Buffer pbuf = _bt_getbuf(rel, parent, BT_WRITE);
		OffsetNumber off;

		BeginCriticalIO();
		off = find_downlink_off(BufferGetPage(pbuf), target);
		if (off == InvalidOffsetNumber) {
			_bt_relbuf(rel, pbuf);
			EndCriticalIO();
			fprintf(stderr, "btree_reap_helper: downlink for blk %lu not found in parent %lu\n",
					(unsigned long) target, (unsigned long) parent);
			RelationClose(rel);
			CommitTransactionCommand();
			return 1;
		}
		PageIndexTupleDelete(BufferGetPage(pbuf), off);
		_bt_wrtbuf(rel, pbuf);
		EndCriticalIO();
	}

	RelationClose(rel);
	CommitTransactionCommand();

	/* Now invoke _bt_reap() at CriticalIO depth 0 on the orphaned 3-page chain. */
	StartTransactionCommand();
	rel = RelationNameGetRelation((char *) indexname, DEFAULTDBOID);
	if (!RelationIsValid(rel)) {
		AbortTransaction();
		return 1;
	}

	if (GetCriticalIODepth() != 0) {
		fprintf(stderr, "btree_reap_helper: expected depth 0 before _bt_reap\n");
		RelationClose(rel);
		CommitTransactionCommand();
		return 1;
	}

	reaped = _bt_reap(rel, target);
	if (!reaped) {
		fprintf(stderr, "btree_reap_helper: _bt_reap returned false for blk %lu\n",
				(unsigned long) target);
		RelationClose(rel);
		CommitTransactionCommand();
		return 1;
	}

	if (GetCriticalIODepth() != 0) {
		fprintf(stderr, "btree_reap_helper: CriticalIO depth leaked after _bt_reap\n");
		RelationClose(rel);
		CommitTransactionCommand();
		return 1;
	}

	/* Verify left.next == right, right.prev == left, and target is BTP_FREE|BTP_REAPED. */
	{
		Buffer lb = _bt_getbuf(rel, left, BT_READ);
		Buffer tb = _bt_getbuf(rel, target, BT_READ);
		Buffer rb = _bt_getbuf(rel, right, BT_READ);
		BTPageOpaque lop = (BTPageOpaque) PageGetSpecialPointer(BufferGetPage(lb));
		BTPageOpaque top = (BTPageOpaque) PageGetSpecialPointer(BufferGetPage(tb));
		BTPageOpaque rop = (BTPageOpaque) PageGetSpecialPointer(BufferGetPage(rb));
		int ok = (lop->btpo_next == right) &&
				 (rop->btpo_prev == left) &&
				 P_ISFREE(top) && P_ISREAPED(top);

		_bt_relbuf(rel, rb);
		_bt_relbuf(rel, tb);
		_bt_relbuf(rel, lb);
		if (!ok) {
			fprintf(stderr, "btree_reap_helper: post-reap links invalid\n");
			RelationClose(rel);
			CommitTransactionCommand();
			return 1;
		}
	}

	RelationClose(rel);
	CommitTransactionCommand();
	return 0;
}

static int
run_fixroot_level(const char *indexname)
{
	Relation rel;
	BlockNumber nblocks, blk;
	BlockNumber leftmost = InvalidBlockNumber;

	StartTransactionCommand();
	rel = RelationNameGetRelation((char *) indexname, DEFAULTDBOID);
	if (!RelationIsValid(rel)) {
		AbortTransaction();
		return 1;
	}

	nblocks = RelationGetNumberOfBlocks(rel);
	for (blk = 1; blk < nblocks; blk++) {
		Buffer b = _bt_getbuf(rel, blk, BT_READ);
		Page p = BufferGetPage(b);
		BTPageOpaque op = (BTPageOpaque) PageGetSpecialPointer(p);

		if (P_ISLEAF(op) && P_LEFTMOST(op) && !P_RIGHTMOST(op) &&
			!P_ISREAPED(op) && !P_ISFREE(op)) {
			leftmost = blk;
			_bt_relbuf(rel, b);
			break;
		}
		_bt_relbuf(rel, b);
	}

	if (leftmost == InvalidBlockNumber) {
		fprintf(stderr, "btree_reap_helper: no multi-page leaf level found in %s\n", indexname);
		RelationClose(rel);
		CommitTransactionCommand();
		return 1;
	}

	/* Call _bt_fixroot() at depth 0 on the leftmost leaf page across all siblings. */
	{
		Buffer lbuf = _bt_getbuf(rel, leftmost, BT_WRITE);
		Buffer newroot;

		if (GetCriticalIODepth() != 0) {
			_bt_relbuf(rel, lbuf);
			RelationClose(rel);
			CommitTransactionCommand();
			return 1;
		}

		newroot = _bt_fixroot(rel, lbuf, true);
		BeginCriticalIO();
		_bt_wrtbuf(rel, newroot);
		EndCriticalIO();

		if (GetCriticalIODepth() != 0) {
			fprintf(stderr, "btree_reap_helper: CriticalIO depth leaked after _bt_fixroot\n");
			RelationClose(rel);
			CommitTransactionCommand();
			return 1;
		}
	}

	RelationClose(rel);
	CommitTransactionCommand();
	return 0;
}

static void *
helper_thread_main(void *arg)
{
	HelperArgs *h = (HelperArgs *) arg;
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
		fprintf(stderr, "btree_reap_helper: elog(ERROR) caught: %s\n",
				env->errortext[0] ? env->errortext : "unknown");
		if (CurrentXactInProgress())
			AbortTransaction();
		h->rc = 1;
	} else {
		if (h->mode == 0)
			h->rc = run_reap_empty_leaf(h->indexname);
		else
			h->rc = run_fixroot_level(h->indexname);
	}

	DestroyThread();
	SetEnv(NULL);
	DestroyEnv(env);
	return NULL;
}

int
test_btree_reap_empty_leaf(const char *dbname, unsigned long dbid, const char *indexname)
{
	pthread_t tid;
	HelperArgs args;

	args.dbname = dbname;
	args.dbid = (Oid) dbid;
	args.indexname = indexname;
	args.mode = 0;
	args.rc = 1;

	if (pthread_create(&tid, NULL, helper_thread_main, &args) != 0)
		return 1;
	pthread_join(tid, NULL);
	return args.rc;
}

int
test_btree_fixroot_level(const char *dbname, unsigned long dbid, const char *indexname)
{
	pthread_t tid;
	HelperArgs args;

	args.dbname = dbname;
	args.dbid = (Oid) dbid;
	args.indexname = indexname;
	args.mode = 1;
	args.rc = 1;

	if (pthread_create(&tid, NULL, helper_thread_main, &args) != 0)
		return 1;
	pthread_join(tid, NULL);
	return args.rc;
}
