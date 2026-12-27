/*-------------------------------------------------------------------------
 *
 * indexam.c
 *	  general index access method routines
 *
 * Portions Copyright (c) 2000-2024, Myron Scott  <myron@weaverdb.org>
 * Portions Copyright (c) 1996-2000, PostgreSQL, Inc
 * Portions Copyright (c) 1994, Regents of the University of California
 *
 *
 * IDENTIFICATION
 *
 *
 * INTERFACE ROUTINES
 *		index_open		- open an index relation by relationId
 *		index_openr		- open a index relation by name
 *		index_close		- close a index relation
 *		index_beginscan - start a scan of an index
 *		index_rescan	- restart a scan of an index
 *		index_endscan	- end a scan
 *		index_insert	- insert an index tuple into a relation
 *		index_delete	- delete an item from an index relation
 *		index_markpos	- mark a scan position
 *		index_restrpos	- restore a scan position
 *		index_getnext	- get the next tuple from a scan
 * **	index_fetch		- retrieve tuple with tid
 * **	index_replace	- replace a tuple
 * **	index_getattr	- get an attribute from an index tuple
 *		index_getprocid - get a support procedure id from the rel tuple
 *
 *		IndexScanIsValid - check index scan
 *
 * NOTES
 *		This file contains the index_ routines which used
 *		to be a scattered collection of stuff in access/genam.
 *
 *		The ** routines: index_fetch, index_replace, and index_getattr
 *		have not yet been implemented.	They may not be needed.
 *
 * old comments
 *		Scans are implemented as follows:
 *
 *		`0' represents an invalid item pointer.
 *		`-' represents an unknown item pointer.
 *		`X' represents a known item pointers.
 *		`+' represents known or invalid item pointers.
 *		`*' represents any item pointers.
 *
 *		State is represented by a triple of these symbols in the order of
 *		previous, current, next.  Note that the case of reverse scans works
 *		identically.
 *
 *				State	Result
 *		(1)		+ + -	+ 0 0			(if the next item pointer is invalid)
 *		(2)				+ X -			(otherwise)
 *		(3)		* 0 0	* 0 0			(no change)
 *		(4)		+ X 0	X 0 0			(shift)
 *		(5)		* + X	+ X -			(shift, add unknown)
 *
 *		All other states cannot occur.
 *
 *		Note: It would be possible to cache the status of the previous and
 *			  next item pointer using the flags.
 *
 *-------------------------------------------------------------------------
 */

#include "weaverdb.h"
#include "env/env.h"
#include "access/genam.h"
#include "access/heapam.h"
#include "access/blobstorage.h"
#include "access/xact.h"
#include "catalog/weaver_type.h"
#include "fmgr.h"
#include "utils/relcache.h"
#include "utils/mcxt.h"
#include "miscadmin.h"

/* ----------------------------------------------------------------
 *					macros used in index_ routines
 * ----------------------------------------------------------------
 */
#define RELATION_CHECKS \
( \
	AssertMacro(RelationIsValid(relation)), \
	AssertMacro(PointerIsValid(relation->rd_am)) \
)

#define SCAN_CHECKS \
( \
	AssertMacro(IndexScanIsValid(scan)), \
	AssertMacro(RelationIsValid(scan->relation)), \
	AssertMacro(PointerIsValid(scan->relation->rd_am)) \
)

#define GET_REL_PROCEDURE(x,y) \
( \
	procedure = relation->rd_am->y, \
	(!RegProcedureIsValid(procedure)) ? \
		elog(ERROR, "index_%s: invalid %s regproc", \
			CppAsString(x), CppAsString(y)) \
	: (void)NULL \
)

#define GET_SCAN_PROCEDURE(x,y) \
( \
	procedure = scan->relation->rd_am->y, \
	(!RegProcedureIsValid(procedure)) ? \
		elog(ERROR, "index_%s: invalid %s regproc", \
			CppAsString(x), CppAsString(y)) \
	: (void)NULL \
)


/* ----------------------------------------------------------------
 *				   index_ interface functions
 * ----------------------------------------------------------------
 */
/* ----------------
 *		index_open - open an index relation by relationId
 *
 *		presently the relcache routines do all the work we need
 *		to open/close index relations.	However, callers of index_open
 *		expect it to succeed, so we need to check for a failure return.
 *
 *		Note: we acquire no lock on the index.	An AccessShareLock is
 *		acquired by index_beginscan (and released by index_endscan).
 * ----------------
 */
Relation
index_open(Oid relationId)
{
	Relation	r;

	r = RelationIdGetRelation(relationId,DEFAULTDBOID);

	if (!RelationIsValid(r))
		elog(ERROR, "Index %" PRIu64 " does not exist", relationId);

	if (r->rd_rel->relkind != RELKIND_INDEX)
		elog(ERROR, "%s is not an index relation", RelationGetRelationName(r));

	return r;
}

/* ----------------
 *		index_openr - open a index relation by name
 *
 *		As above, but lookup by name instead of OID.
 * ----------------
 */
Relation
index_openr(char *relationName)
{
	Relation	r;

	r = RelationNameGetRelation(relationName,GetDatabaseId());

	if (!RelationIsValid(r))
		elog(ERROR, "Index '%s' does not exist", relationName);

	if (r->rd_rel->relkind != RELKIND_INDEX)
		elog(ERROR, "%s is not an index relation", RelationGetRelationName(r));

	return r;
}

/* ----------------
 *		index_close - close a index relation
 *
 *		presently the relcache routines do all the work we need
 *		to open/close index relations.
 * ----------------
 */
void
index_close(Relation relation)
{
	RelationClose(relation);
}

/* ----------------
 *		index_insert - insert an index tuple into a relation
 * ----------------
 */
InsertIndexResult
index_insert(Relation relation,
			 Datum *datum,
			 char *nulls,
			 ItemPointer heap_t_ctid,
			 Relation heapRel,bool is_put)
{
	RegProcedure procedure;
	InsertIndexResult specificResult;

	RELATION_CHECKS;
	GET_REL_PROCEDURE(insert, aminsert);

	/* ----------------
	 *	have the am's insert proc do all the work.
	 * ----------------
	 */
        

	specificResult = (InsertIndexResult)
		DatumGetPointer(fmgr(procedure, relation, datum, nulls, heap_t_ctid, heapRel, is_put));

	if (TraceIndexEnabled()) {
		const char *res = "null";
		char keybuf[32];
		char heapbuf[40];
		char idxbuf[40];

		keybuf[0] = '\0';
		if (specificResult != NULL) {
			switch (specificResult->result) {
				case INDEX_INSERTED:
					res = "inserted";
					break;
				case INDEX_UNIQUE_VIOLATION:
					res = "unique_violation";
					break;
				case INDEX_QUEUED:
					res = "queued";
					break;
				default:
					res = "other";
					break;
			}
		}
		if (datum != NULL && nulls != NULL && nulls[0] != 'n'
			&& RelationGetDescr(relation) != NULL
			&& RelationGetDescr(relation)->natts >= 1
			&& RelationGetDescr(relation)->attrs[0]->atttypid == INT4OID) {
			snprintf(keybuf, sizeof(keybuf), " key=%d", DatumGetInt32(datum[0]));
		}
		if (ItemPointerIsValid(heap_t_ctid))
			snprintf(heapbuf, sizeof(heapbuf), "(%lu,%u)",
					 (unsigned long) ItemPointerGetBlockNumber(heap_t_ctid),
					 (unsigned) ItemPointerGetOffsetUnchecked(heap_t_ctid));
		else
			snprintf(heapbuf, sizeof(heapbuf), "(invalid)");
		if (specificResult != NULL && ItemPointerIsValid(&specificResult->pointer))
			snprintf(idxbuf, sizeof(idxbuf), "(%lu,%u)",
					 (unsigned long) ItemPointerGetBlockNumber(&specificResult->pointer),
					 (unsigned) ItemPointerGetOffsetUnchecked(&specificResult->pointer));
		else
			snprintf(idxbuf, sizeof(idxbuf), "(invalid)");
		TraceIndexOp("insert %s heap=%s%s xid=%lu result=%s idx=%s",
					 RelationGetRelationName(relation),
					 heapbuf, keybuf,
					 (unsigned long) GetCurrentTransactionId(),
					 res, idxbuf);
	}

	/* must be pfree'ed */
	return specificResult;
}

/* ----------------
 *		index_delete - delete an item from an index relation
 * ----------------
 */
void
index_delete(Relation relation, ItemPointer indexItem)
{
	RegProcedure procedure;

	RELATION_CHECKS;
	GET_REL_PROCEDURE(delete, amdelete);

	if (ItemPointerIsValid(indexItem))
		TraceIndexOp("delete %s idx=(%lu,%u) xid=%lu",
					 RelationGetRelationName(relation),
					 (unsigned long) ItemPointerGetBlockNumber(indexItem),
					 (unsigned) ItemPointerGetOffsetUnchecked(indexItem),
					 (unsigned long) GetCurrentTransactionId());
	else
		TraceIndexOp("delete %s idx=(invalid) xid=%lu",
					 RelationGetRelationName(relation),
					 (unsigned long) GetCurrentTransactionId());
	fmgr(procedure, relation, indexItem);
}

TupleCount index_bulkdelete(Relation relation,int delcount, ItemPointerData* del_heappointers)
{
	RegProcedure procedure;

	RELATION_CHECKS;
	GET_REL_PROCEDURE(bulkdelete, ambulkdelete);

	TraceIndexOp("bulkdelete %s count=%d xid=%lu",
				 RelationGetRelationName(relation), delcount,
				 (unsigned long) GetCurrentTransactionId());
	return (TupleCount)DatumGetLong(fmgr(procedure, relation, delcount, del_heappointers));
}

/*
 * Optional post-bulkdelete vacuum cleanup. AMs without amvacuumcleanup
 * (btree, hash, …) leave the slot InvalidOid and this is a no-op.
 */
void
index_vacuumcleanup(Relation relation)
{
	RegProcedure procedure;

	RELATION_CHECKS;
	procedure = relation->rd_am->amvacuumcleanup;
	if (!RegProcedureIsValid(procedure))
		return;

	TraceIndexOp("vacuumcleanup %s xid=%lu",
				 RelationGetRelationName(relation),
				 (unsigned long) GetCurrentTransactionId());
	fmgr(procedure, relation);
}

/* ----------------
 *		index_beginscan - start a scan of an index
 * ----------------
 */
IndexScanDesc
index_beginscan(Relation relation,
				bool scanFromEnd,
				uint16 numberOfKeys,
				ScanKey key)
{
	IndexScanDesc scandesc;
	RegProcedure procedure;

	RELATION_CHECKS;
	GET_REL_PROCEDURE(beginscan, ambeginscan);

	RelationIncrementReferenceCount(relation);

	/* ----------------
	 *	Acquire AccessShareLock for the duration of the scan
	 *
	 *	Note: we could get an SI inval message here and consequently have
	 *	to rebuild the relcache entry.	The refcount increment above
	 *	ensures that we will rebuild it and not just flush it...
	 * ----------------
	 */
	LockRelation(relation, AccessShareLock);

	scandesc = (IndexScanDesc)
		fmgr(procedure, relation, scanFromEnd, numberOfKeys, key);

	return scandesc;
}

/* ----------------
 *		index_rescan  - restart a scan of an index
 * ----------------
 */
void
index_rescan(IndexScanDesc scan, bool scanFromEnd, ScanKey key)
{
	RegProcedure procedure;

	SCAN_CHECKS;
	GET_SCAN_PROCEDURE(rescan, amrescan);

	fmgr(procedure, scan, scanFromEnd, key);
}

/* ----------------
 *		index_endscan - end a scan
 * ----------------
 */
void
index_endscan(IndexScanDesc scan)
{
	RegProcedure procedure;

	SCAN_CHECKS;
	GET_SCAN_PROCEDURE(endscan, amendscan);

	fmgr(procedure, scan);

	/* Release lock and refcount acquired by index_beginscan */

	UnlockRelation(scan->relation, AccessShareLock);

	RelationDecrementReferenceCount(scan->relation);

	/* Release the scan data structure itself */
	IndexScanEnd(scan);
}

/* ----------------
 *		index_markpos  - mark a scan position
 * ----------------
 */
void
index_markpos(IndexScanDesc scan)
{
	RegProcedure procedure;

	SCAN_CHECKS;
	GET_SCAN_PROCEDURE(markpos, ammarkpos);

	fmgr(procedure, scan);
}

/* ----------------
 *		index_restrpos	- restore a scan position
 * ----------------
 */
void
index_restrpos(IndexScanDesc scan)
{
	RegProcedure procedure;

	SCAN_CHECKS;
	GET_SCAN_PROCEDURE(restrpos, amrestrpos);

	fmgr(procedure, scan);
}

/* ----------------
 *		index_getnext - get the next tuple from a scan
 *
 *		A RetrieveIndexResult is a index tuple/heap tuple pair
 * ----------------
 */
bool
index_getnext(IndexScanDesc scan,
			  ScanDirection direction)
{
	bool result;

	SCAN_CHECKS;

	/* ----------------
	 *	Look up the access procedure only once per scan.
	 * ----------------
	 */
	if (scan->fn_getnext.fn_oid == InvalidOid)
	{
		RegProcedure procedure;

		GET_SCAN_PROCEDURE(getnext, amgettuple);
		fmgr_info(procedure, &scan->fn_getnext);
	}

	/* ----------------
	 *	have the am's gettuple proc do all the work.
	 * ----------------
	 */
	result = DatumGetChar((*fmgr_faddr_2(&scan->fn_getnext))(PointerGetDatum(scan), direction));

	return result;
}

/* ----------------
 *		index_cost_estimator
 *
 *		Fetch the amcostestimate procedure OID for an index.
 *
 *		We could combine fetching and calling the procedure,
 *		as index_insert does for example; but that would require
 *		importing a bunch of planner/optimizer stuff into this file.
 * ----------------
 */
RegProcedure
index_cost_estimator(Relation relation)
{
	RegProcedure procedure;

	RELATION_CHECKS;
	GET_REL_PROCEDURE(cost_estimator, amcostestimate);

	return procedure;
}

/* ----------------
 *		index_getprocid
 *
 *		Some indexed access methods may require support routines that are
 *		not in the operator class/operator model imposed by weaver_am.	These
 *		access methods may store the OIDs of registered procedures they
 *		need in weaver_amproc.	These registered procedure OIDs are ordered in
 *		a way that makes sense to the access method, and used only by the
 *		access method.	The general index code doesn't know anything about
 *		the routines involved; it just builds an ordered list of them for
 *		each attribute on which an index is defined.
 *
 *		This routine returns the requested procedure OID for a particular
 *		indexed attribute.
 * ----------------
 */
RegProcedure
index_getprocid(Relation irel,
				AttrNumber attnum,
				uint16 procnum)
{
	RegProcedure *loc;
	int			amsupport;

	amsupport = irel->rd_am->amsupport;
	loc = irel->rd_support;

	Assert(loc != NULL);
	Assert(attnum >= 1 && attnum <= irel->rd_rel->relnatts);
	Assert(procnum >= 1 && procnum <= amsupport);

	return loc[(attnum - 1) * amsupport + (procnum - 1)];
}

/*
 * index_getprocinfo
 *		Return a cached FmgrInfo for an index support procedure (weaver_amproc).
 */
FmgrInfo *
index_getprocinfo(Relation irel, AttrNumber attnum, uint16 procnum)
{
	FmgrInfo   *loc;
	int			natts;
	int			amsupport;
	int			idx;
	RegProcedure procid;

	natts = irel->rd_rel->relnatts;
	amsupport = irel->rd_am->amsupport;

	Assert(irel->rd_support != NULL);
	Assert(attnum >= 1 && attnum <= natts);
	Assert(procnum >= 1 && procnum <= amsupport);

	if (irel->rd_procinfo == NULL)
	{
		Size		size = (Size) natts * amsupport * sizeof(FmgrInfo);
		MemoryContext oldcxt;

		/*
		 * Cached for the lifetime of the relcache entry (see relcache.c).
		 * pgvector index AMs call index_getprocinfo from short-lived insert
		 * or scan memory contexts; must not allocate rd_procinfo there.
		 */
		oldcxt = MemoryContextSwitchTo(MemoryContextGetEnv()->CacheMemoryContext);
		loc = (FmgrInfo *) palloc(size);
		MemSet(loc, 0, size);
		irel->rd_procinfo = loc;
		MemoryContextSwitchTo(oldcxt);
	}
	else
		loc = irel->rd_procinfo;

	idx = (attnum - 1) * amsupport + (procnum - 1);

	if (loc[idx].fn_oid == InvalidOid && loc[idx].fn_addr == NULL)
	{
		procid = index_getprocid(irel, attnum, procnum);
		if (RegProcedureIsValid(procid))
			fmgr_info(procid, &loc[idx]);
	}

	return &loc[idx];
}

Datum
GetIndexValue(HeapTuple tuple,
			  TupleDesc hTupDesc,
			  int attOff,
			  AttrNumber *attrNums,
			  FuncIndexInfo *fInfo,
			  bool *attNull)
{
	Datum		returnVal;
	bool		isNull = FALSE;

	if (PointerIsValid(fInfo) && FIgetProcOid(fInfo) != InvalidOid)
	{
		int			i;
		int			nargs = FIgetnArgs(fInfo);
		Datum	   *attData = (Datum *) palloc(nargs * sizeof(Datum));
		bool		mustfree[nargs];

		for (i = 0; i < nargs; i++)
		{
			AttrNumber	attnum = attrNums[i];
			Form_weaver_attribute attr = NULL;

			attData[i] = HeapGetAttr(tuple, attnum, hTupDesc, attNull);
			mustfree[i] = false;

			/*
			 * oid is attribute -2 and ctid is -1. They are not stored in
			 * TupleDesc.attrs, so attrs[attnum - 1] is before the array.
			 */
			if (attnum > 0)
				attr = hTupDesc->attrs[attnum - 1];

			if (attr != NULL && attr->attstorage == 'e' && !(*attNull) &&
				attr->attlen == -1 && !attr->attbyval &&
				ISINDIRECT(DatumGetPointer(attData[i]))) {
				attData[i] = materialize_blob_datum(attData[i]);
				mustfree[i] = true;
			}

			if (*attNull)
				isNull = TRUE;
		}
		returnVal = (Datum) fmgr_array_args(FIgetProcOid(fInfo),
											nargs,
											(char **) attData,
											&isNull);
		/*
		 * Free materialized values before the array that holds them.
		 * The other order reads attData after pfree.
		 */
		for (i = 0; i < nargs; i++)
		{
			if (mustfree[i])
				pfree(DatumGetPointer(attData[i]));
		}
		pfree(attData);
		*attNull = isNull;
	}
	else {
		AttrNumber	attnum = attrNums[attOff];

		returnVal = HeapGetAttr(tuple, attnum, hTupDesc, attNull);
		/*
		 * heap_sysoffset indexes the oid system column (attribute -2).
		 * attrs[attnum - 1] is not that column. Release loads a NULL
		 * there and faults; Debug happened to read a mapped word and
		 * continued. System attributes are fixed-length, not indirect.
		 */
		if (attnum > 0 && !(*attNull))
		{
			Form_weaver_attribute attr = hTupDesc->attrs[attnum - 1];

			if (attr != NULL && attr->attlen == -1 && !attr->attbyval &&
				ISINDIRECT(DatumGetPointer(returnVal)))
				returnVal = materialize_blob_datum(returnVal);
		}
	}


	return returnVal;
}


