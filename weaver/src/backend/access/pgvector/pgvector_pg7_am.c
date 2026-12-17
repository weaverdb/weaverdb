/*
 * PG7-style weaver_am entry points for ivfflat and hnsw.
 *
 * WeaverDB registers access methods via weaver_am regprocs (btbuild pattern),
 * not PostgreSQL 9.6+ amhandler / IndexAmRoutine. These wrappers adapt the
 * catalog calling convention to the pgvector index implementation.
 */

#include "weaverdb.h"

#include "access/amapi.h"
#include "access/funcindex.h"
#include "access/genam.h"
#include "access/heapam.h"
#include "access/istrat.h"
#include "access/skey.h"
#include "env/env.h"
#include "catalog/index.h"
#include "catalog/weaver_index.h"
#include "fmgr.h"
#include "hnsw.h"
#include "ivfflat.h"
#include "pgvector_cost.h"
#include "pgvector_index.h"
#include "pgvector_scan.h"
#include "nodes/primnodes.h"
#include "nodes/relation.h"
#include "utils/builtins.h"
#include "utils/rel.h"
#include "utils/syscache.h"

#include "catalog/weaver_am.h"
#include "nodes/execnodes.h"

extern Datum ExecEvalExpr(Node *expression, ExprContext *econtext, Oid *returnType,
						  bool *isNull, bool *isDone);

/*
 * btree/gist/rtree close the build relations in ambuild (NoLock — the
 * ShareLock is held until end of transaction). HNSW/IVFFlat omitted that,
 * so CREATE INDEX left rd_refcnt==1 and RelationCacheCommitChecker logged
 * "refcount of 1 at commit".
 */
static void
pgvector_close_build_rels(Relation heap, Relation index)
{
	if (!IsNormalProcessingMode())
		return;
	heap_close(heap, NoLock);
	index_close(index);
}

PgvectorIndexInfo *
BuildIndexInfo(Relation index)
{
	PgvectorIndexInfo  *info;
	int			natts;

	natts = RelationGetNumberOfAttributes(index);
	info = (PgvectorIndexInfo *) palloc0(sizeof(PgvectorIndexInfo));
	info->ii_NumKeyAttributes = natts;
	info->ii_NumIndexAttrs = natts;
	info->ii_Concurrent = false;
	return info;
}

static PgvectorIndexInfo *
pgvector_make_indexinfo(int natts, AttrNumber *attnum, FuncIndexInfo *finfo)
{
	PgvectorIndexInfo  *info;

	info = (PgvectorIndexInfo *) palloc0(sizeof(PgvectorIndexInfo));
	info->ii_NumKeyAttributes = natts;
	info->ii_NumIndexAttrs = natts;
	info->ii_KeyAttributeNumbers = attnum;
	info->ii_FuncIndexInfo = finfo;
	info->ii_Concurrent = false;
	return info;
}

typedef struct PgvectorBulkDelState
{
	int			delcount;
	ItemPointerData *items;
} PgvectorBulkDelState;

static int
pgvector_cmp_itemptr(const void *left, const void *right)
{
	BlockNumber lblk = ItemPointerGetBlockNumber((ItemPointer) left);
	BlockNumber rblk = ItemPointerGetBlockNumber((ItemPointer) right);
	OffsetNumber loff,
				roff;

	if (lblk < rblk)
		return -1;
	if (lblk > rblk)
		return 1;

	loff = ItemPointerGetOffsetNumber((ItemPointer) left);
	roff = ItemPointerGetOffsetNumber((ItemPointer) right);

	if (loff < roff)
		return -1;
	if (loff > roff)
		return 1;

	return 0;
}

static InsertIndexResult
pgvector_new_insert_result(void)
{
	InsertIndexResult res;

	res = (InsertIndexResult) palloc(sizeof(InsertIndexResultData));
	res->result = INDEX_INSERTED;
	return res;
}

static bool
pgvector_bulkdel_callback(void *tid, void *state)
{
	PgvectorBulkDelState *st = (PgvectorBulkDelState *) state;

	if (st->delcount <= 0 || st->items == NULL)
		return false;

	return bsearch(tid, st->items, (size_t) st->delcount,
				   sizeof(ItemPointerData), pgvector_cmp_itemptr) != NULL;
}

void
ivfflatbuild(Relation heap,
			 Relation index,
			 int natts,
			 AttrNumber *attnum,
			 IndexStrategy istrat,
			 uint16 pcount,
			 Datum *params,
			 FuncIndexInfo *finfo,
			 PredInfo *predInfo)
{
	PgvectorIndexInfo  *indexInfo;
	IndexBuildResult *result;

	(void) istrat;
	(void) predInfo;

	{
		int			lists = IVFFLAT_DEFAULT_LISTS;

		if (pcount > 0 && params != NULL)
			lists = DatumGetInt32(params[0]);

		if (lists < IVFFLAT_MIN_LISTS || lists > IVFFLAT_MAX_LISTS)
			elog(ERROR, "ivfflat lists must be between %d and %d",
				 IVFFLAT_MIN_LISTS, IVFFLAT_MAX_LISTS);

		IvfflatSetBuildLists(RelationGetRelid(index), lists);
		indexInfo = pgvector_make_indexinfo(natts, attnum, finfo);
		result = ivfflat_buildindex(heap, index, indexInfo);
		IvfflatClearBuildLists(RelationGetRelid(index));
	}
	if (result != NULL)
		pfree(result);
	pgvector_close_build_rels(heap, index);
}

InsertIndexResult
ivfflatinsert(Relation rel,
			  Datum *datum,
			  char *nulls,
			  ItemPointer ht_ctid,
			  Relation heapRel,
			  bool is_put)
{
	bool		isnull[INDEX_MAX_KEYS];
	int			natts;
	PgvectorIndexInfo  *indexInfo;

	(void) is_put;

	natts = RelationGetNumberOfAttributes(rel);
	if (natts > INDEX_MAX_KEYS)
		natts = INDEX_MAX_KEYS;

	for (int i = 0; i < natts; i++)
		isnull[i] = (nulls[i] == 'n');

	if (isnull[0])
		return (InsertIndexResult) NULL;

	indexInfo = BuildIndexInfo(rel);
	(void) ivfflat_insertindex(rel, datum, isnull, ht_ctid, heapRel,
							   UNIQUE_CHECK_NO, indexInfo);
	pfree(indexInfo);
	return pgvector_new_insert_result();
}

bool
ivfflatgettuple(IndexScanDesc scan, ScanDirection dir)
{
	return ivfflat_gettupleindex(scan, dir);
}

char *
ivfflatbeginscan(Relation rel, bool fromEnd, uint16 keysz, ScanKey scankey)
{
	IndexScanDesc scan;

	scan = ivfflat_beginscanindex(rel, (int) keysz, 0);
	if (scankey != NULL && keysz > 0)
		memmove(scan->keyData, scankey, keysz * sizeof(ScanKeyData));
	scan->scanFromEnd = fromEnd;
	return (char *) scan;
}

void
ivfflatrescan(IndexScanDesc scan, bool fromEnd, ScanKey scankey)
{
	(void) fromEnd;
	ivfflat_rescanindex(scan, scankey, scan->numberOfKeys, NULL, 0);
}

void
ivfflatendscan(IndexScanDesc scan)
{
	ivfflat_endscanindex(scan);
}

TupleCount
ivfflatbulkdelete(Relation rel, int delcount, ItemPointerData *del_heappointers)
{
	IndexVacuumInfo info;
	IndexBulkDeleteResult *stats;
	PgvectorBulkDelState st;

	memset(&info, 0, sizeof(info));
	info.index = rel;

	if (delcount > 1 && del_heappointers != NULL)
		qsort(del_heappointers, (size_t) delcount, sizeof(ItemPointerData),
			  pgvector_cmp_itemptr);

	st.delcount = delcount;
	st.items = del_heappointers;

	stats = ivfflat_bulkdeleteindex(&info, NULL, pgvector_bulkdel_callback, &st);
	if (stats == NULL)
		return 0;
	return (TupleCount) stats->tuples_removed;
}

void
ivfflatvacuumcleanup(Relation rel)
{
	IndexVacuumInfo info;
	IndexBulkDeleteResult stats;

	memset(&info, 0, sizeof(info));
	info.index = rel;
	memset(&stats, 0, sizeof(stats));
	/* PG7 does not thread IndexBulkDeleteResult from bulkdelete; refresh pages. */
	(void) ivfflat_vacuumcleanupindex(&info, &stats);
}

/*
 * Crash recover one IVFFlat page (amfreetuple / recoverpage slot).
 * Returns the block number if empty after cleanup, else InvalidBlockNumber.
 */
Datum
ivfflatrecoverpage(Relation rel, BlockNumber block)
{
	return LongGetDatum(ivfflat_recoverpage(rel, block));
}

void
ivfflatdelete(Relation rel, ItemPointer tid)
{
	(void) rel;
	(void) tid;
}

/* -------- HNSW PG7 entry points -------- */

void
hnswbuild(Relation heap,
		  Relation index,
		  int natts,
		  AttrNumber *attnum,
		  IndexStrategy istrat,
		  uint16 pcount,
		  Datum *params,
		  FuncIndexInfo *finfo,
		  PredInfo *predInfo)
{
	PgvectorIndexInfo  *indexInfo;
	IndexBuildResult *result;

	(void) istrat;
	(void) predInfo;

	{
		int			m = 0;
		int			ef = 0;

		if (pcount > 0 && params != NULL)
			m = DatumGetInt32(params[0]);
		if (pcount > 1 && params != NULL)
			ef = DatumGetInt32(params[1]);

		if (m != 0 && (m < HNSW_MIN_M || m > HNSW_MAX_M))
			elog(ERROR, "hnsw m must be between %d and %d", HNSW_MIN_M, HNSW_MAX_M);
		if (ef != 0 && (ef < HNSW_MIN_EF_CONSTRUCTION || ef > HNSW_MAX_EF_CONSTRUCTION))
			elog(ERROR, "hnsw ef_construction must be between %d and %d",
				 HNSW_MIN_EF_CONSTRUCTION, HNSW_MAX_EF_CONSTRUCTION);

		HnswSetBuildParams(RelationGetRelid(index), m, ef);
		indexInfo = pgvector_make_indexinfo(natts, attnum, finfo);
		result = hnsw_buildindex(heap, index, indexInfo);
		HnswClearBuildParams(RelationGetRelid(index));
	}
	if (result != NULL)
		pfree(result);
	pgvector_close_build_rels(heap, index);
}

InsertIndexResult
hnswinsert(Relation rel,
		   Datum *datum,
		   char *nulls,
		   ItemPointer ht_ctid,
		   Relation heapRel,
		   bool is_put)
{
	bool		isnull[INDEX_MAX_KEYS];
	int			natts;
	PgvectorIndexInfo  *indexInfo;

	(void) is_put;

	natts = RelationGetNumberOfAttributes(rel);
	if (natts > INDEX_MAX_KEYS)
		natts = INDEX_MAX_KEYS;

	for (int i = 0; i < natts; i++)
		isnull[i] = (nulls[i] == 'n');

	if (isnull[0])
		return (InsertIndexResult) NULL;

	indexInfo = BuildIndexInfo(rel);
	(void) hnsw_insertindex(rel, datum, isnull, ht_ctid, heapRel,
							UNIQUE_CHECK_NO, indexInfo);
	pfree(indexInfo);
	return pgvector_new_insert_result();
}

bool
hnswgettuple(IndexScanDesc scan, ScanDirection dir)
{
	return hnsw_gettupleindex(scan, dir);
}

char *
hnswbeginscan(Relation rel, bool fromEnd, uint16 keysz, ScanKey scankey)
{
	IndexScanDesc scan;

	scan = hnsw_beginscanindex(rel, (int) keysz, 0);
	if (scankey != NULL && keysz > 0)
		memmove(scan->keyData, scankey, keysz * sizeof(ScanKeyData));
	scan->scanFromEnd = fromEnd;
	return (char *) scan;
}

void
hnswrescan(IndexScanDesc scan, bool fromEnd, ScanKey scankey)
{
	(void) fromEnd;
	hnsw_rescanindex(scan, scankey, scan->numberOfKeys, NULL, 0);
}

void
hnswendscan(IndexScanDesc scan)
{
	hnsw_endscanindex(scan);
}

TupleCount
hnswbulkdelete(Relation rel, int delcount, ItemPointerData *del_heappointers)
{
	IndexVacuumInfo info;
	IndexBulkDeleteResult *stats;
	PgvectorBulkDelState st;

	memset(&info, 0, sizeof(info));
	info.index = rel;

	if (delcount > 1 && del_heappointers != NULL)
		qsort(del_heappointers, (size_t) delcount, sizeof(ItemPointerData),
			  pgvector_cmp_itemptr);

	st.delcount = delcount;
	st.items = del_heappointers;

	stats = hnsw_bulkdeleteindex(&info, NULL, pgvector_bulkdel_callback, &st);
	if (stats == NULL)
		return 0;
	return (TupleCount) stats->tuples_removed;
}

void
hnswvacuumcleanup(Relation rel)
{
	IndexVacuumInfo info;
	IndexBulkDeleteResult stats;

	memset(&info, 0, sizeof(info));
	info.index = rel;
	memset(&stats, 0, sizeof(stats));
	/* PG7 does not thread IndexBulkDeleteResult from bulkdelete; refresh pages. */
	(void) hnsw_vacuumcleanupindex(&info, &stats);
}

/*
 * Crash recover one HNSW page (amfreetuple / recoverpage slot).
 * Returns the block number if empty after cleanup, else InvalidBlockNumber.
 */
Datum
hnswrecoverpage(Relation rel, BlockNumber block)
{
	return LongGetDatum(hnsw_recoverpage(rel, block));
}

void
hnswdelete(Relation rel, ItemPointer tid)
{
	(void) rel;
	(void) tid;
}

void
pgvector_bind_index_orderby(IndexScanDesc scan, Oid relam, Expr *orderExpr,
							ExprContext *econtext, Snapshot snapshot)
{
	ScanKeyData orderKey;
	Expr	   *expr;
	List	   *arglist;
	Datum		val;
	bool		isnull;
	bool		isDone;
	Relation	indexRel;
	Oid			indproc = InvalidOid;

	if (scan == NULL || orderExpr == NULL || !IsA(orderExpr, Expr))
		return;

	expr = (Expr *) orderExpr;
	if (expr->opType != OP_EXPR || !IsA(expr->oper, Oper))
		return;

	val = (Datum) 0;
	isnull = true;

	indexRel = scan->relation;
	if (indexRel != NULL)
	{
		HeapTuple	tuple;

		tuple = SearchSysCacheTuple(INDEXRELID,
									ObjectIdGetDatum(RelationGetRelid(indexRel)),
									0, 0, 0);
		if (HeapTupleIsValid(tuple))
			indproc = ((Form_weaver_index) GETSTRUCT(tuple))->indproc;
	}

	foreach(arglist, expr->args)
	{
		Node	   *arg = (Node *) lfirst(arglist);

		/*
		 * Indexed column side: plain Var, or functional f(col) where the
		 * func arg is a Var. Do NOT skip f($q) / f(subquery) even when
		 * funcid == indproc — that is the query vector (same conversion
		 * on both sides of <->). Skipping it left SK_ISNULL and mis-ordered
		 * ANN Index Scans over bytea_to_* expression indexes.
		 */
		if (IsA(arg, Var))
			continue;
		if (indproc != InvalidOid && IsA(arg, Expr))
		{
			Expr	   *fexpr = (Expr *) arg;

			if (fexpr->opType == FUNC_EXPR && IsA(fexpr->oper, Func) &&
				((Func *) fexpr->oper)->funcid == indproc &&
				fexpr->args != NIL &&
				IsA(lfirst(fexpr->args), Var))
				continue;
		}

		val = ExecEvalExpr(arg, econtext, NULL, &isnull, &isDone);
		break;
	}

	/*
	 * Order-by keys only need sk_argument (query vector). Do not call
	 * ScanKeyEntryInitialize with InvalidOid — it always fmgr_info's the
	 * procedure and fails.
	 */
	memset(&orderKey, 0, sizeof(orderKey));
	orderKey.sk_flags = isnull ? SK_ISNULL : 0;
	orderKey.sk_attno = (AttrNumber) 1;
	orderKey.sk_argument = val;

	if (relam == IVFFLAT_AM_OID)
	{
		IvfflatScanOpaque so = (IvfflatScanOpaque) scan->opaque;

		if (snapshot != NULL)
			so->xs_snapshot = snapshot;
		ivfflat_rescanindex(scan, scan->keyData, scan->numberOfKeys, &orderKey, 1);
	}
	else if (relam == HNSW_AM_OID)
	{
		HnswScanOpaque so = (HnswScanOpaque) scan->opaque;

		if (snapshot != NULL)
			so->xs_snapshot = snapshot;
		hnsw_rescanindex(scan, scan->keyData, scan->numberOfKeys, &orderKey, 1);
	}
}
