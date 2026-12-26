#include "weaverdb.h"

#include "access/genam.h"
#include "catalog/weaver_index.h"
#include "commands/vacuum.h"
#include "env/env.h"
#include "env/freespace.h"
#include "hnsw.h"
#include "nodes/weaver_list.h"
#include "pgvector_pagewalk.h"
#include "storage/bufmgr.h"
#include "storage/itemid.h"
#include "storage/itemptr.h"
#include "storage/lmgr.h"
#include "utils/memutils.h"
#include "utils/rel.h"
#include "utils/syscache.h"

#include "varatt.h"

/*
 * Check if deleted list contains an index TID
 */
static bool
DeletedContains(tidhash_hash * deleted, ItemPointer indextid)
{
	return tidhash_lookup(deleted, *indextid) != NULL;
}

/*
 * Mid-write crashes can leave garbage nextblkno / neighbor TIDs. Never
 * ReadBuffer those — Weaver will wait on I/O or grow the file.
 */
#define HnswBlockInRange		PgvectorBlockInRange
#define HnswSafeNextElementBlkno	PgvectorSafeNextBlkno

static int
HnswNeighborStoredCount(ItemId itemid, HnswNeighborTuple ntup)
{
	Size		itemsz;
	int			maxcount;

	itemsz = ItemIdGetLength(itemid);
	if (itemsz < offsetof(HnswNeighborTupleData, indextids))
		return 0;
	maxcount = (itemsz - offsetof(HnswNeighborTupleData, indextids)) /
		sizeof(ItemPointerData);
	if (ntup->count > maxcount)
		return maxcount;
	return ntup->count;
}

/*
 * Remove deleted heap TIDs
 *
 * OK to remove for entry point, since always considered for searches and inserts
 */
static void
RemoveHeapTids(HnswVacuumState * vacuumstate)
{
	BlockNumber blkno = HNSW_HEAD_BLKNO;
	HnswElement highestPoint = &vacuumstate->highestPoint;
	Relation	index = vacuumstate->index;
	BufferAccessStrategy bas = vacuumstate->bas;
	HnswElement entryPoint = HnswGetEntryPoint(vacuumstate->index);
	IndexBulkDeleteResult *stats = vacuumstate->stats;

	/* Store separately since highestPoint.level is uint8 */
	int			highestLevel = -1;
	BlockNumber nblocks = RelationGetNumberOfBlocks(index);
	int			steps = 0;

	/* Initialize highest point */
	highestPoint->blkno = InvalidBlockNumber;
	highestPoint->offno = InvalidOffsetNumber;

	while (HnswBlockInRange(index, blkno) && steps++ < nblocks)
	{
		Buffer		buf;
		Page		page;
		OffsetNumber offno;
		OffsetNumber maxoffno;
		bool		updated = false;
		bool		own_section = false;

		vacuum_delay_point();

		buf = ReadBufferExtended(index, MAIN_FORKNUM, blkno, RBM_NORMAL, bas);
		LockBuffer(index, buf, BUFFER_LOCK_EXCLUSIVE);
		page = BufferGetPage(buf);
		if (PageIsNew(page) || PageIsEmpty(page) ||
			HnswPageGetOpaque(page)->page_id != HNSW_PAGE_ID)
		{
			UnlockReleaseBuffer(buf);
			break;
		}
		maxoffno = PgvectorClampMaxOff(PageGetMaxOffsetNumber(page));

		/* Iterate over nodes */
		for (offno = FirstOffsetNumber; offno <= maxoffno; offno = OffsetNumberNext(offno))
		{
			ItemId		itemid = PageGetItemId(page, offno);
			HnswElementTuple etup;
			int			idx = 0;
			bool		itemUpdated = false;

			if (!ItemIdIsUsed(itemid))
				continue;
			etup = (HnswElementTuple) PageGetItem(page, itemid);

			/* Skip neighbor tuples */
			if (!HnswIsElementTuple(etup))
				continue;

			if (ItemPointerIsValid(&etup->heaptids[0]))
			{
				for (int i = 0; i < HNSW_HEAPTIDS; i++)
				{
					/* Stop at first unused */
					if (!ItemPointerIsValid(&etup->heaptids[i]))
						break;

					if (vacuumstate->callback((void *) &etup->heaptids[i], vacuumstate->callback_state))
					{
						if (!updated && !itemUpdated)
						{
							if (GetCriticalIODepth() == 0)
							{
								BeginCriticalIO();
								own_section = true;
							}
						}
						itemUpdated = true;
						stats->tuples_removed++;
					}
					else
					{
						/* Move to front of list */
						etup->heaptids[idx++] = etup->heaptids[i];
						stats->num_index_tuples++;
					}
				}

				if (itemUpdated)
				{
					/* Mark rest as invalid */
					for (int i = idx; i < HNSW_HEAPTIDS; i++)
						ItemPointerSetInvalid(&etup->heaptids[i]);

					updated = true;
				}
			}

			if (!ItemPointerIsValid(&etup->heaptids[0]))
			{
				ItemPointerData ip;
				bool		found;

				/* Add to deleted list */
				ItemPointerSet(&ip, blkno, offno);

				tidhash_insert(vacuumstate->deleted, ip, &found);
				Assert(!found);
			}
			else if (etup->level > highestLevel && !(entryPoint != NULL && blkno == entryPoint->blkno && offno == entryPoint->offno))
			{
				/* Keep track of highest non-entry point */
				highestPoint->blkno = blkno;
				highestPoint->offno = offno;
				highestPoint->level = etup->level;
				highestLevel = etup->level;
			}
		}

		blkno = HnswSafeNextElementBlkno(index, BufferGetBlockNumber(buf),
										 HnswPageGetOpaque(page)->nextblkno);

		/*
		 * Persist heap-TID compaction. UnlockReleaseBuffer alone would drop
		 * in-memory updates on eviction; HnswWriteBuffer schedules the write.
		 */
		if (updated)
		{
			HnswWriteBuffer(index, buf);
			if (own_section)
				EndCriticalIO();
		}
		else
			UnlockReleaseBuffer(buf);
	}
}

/*
 * Check for deleted neighbors
 */
static bool
NeedsUpdated(HnswVacuumState * vacuumstate, HnswElement element)
{
	Relation	index = vacuumstate->index;
	BufferAccessStrategy bas = vacuumstate->bas;
	Buffer		buf;
	Page		page;
	HnswNeighborTuple ntup;
	bool		needsUpdated = false;
	int			count;

	if (!HnswBlockInRange(index, element->neighborPage) ||
		!OffsetNumberIsValid(element->neighborOffno))
		return false;

	if (element->neighborOffno < FirstOffsetNumber)
		return false;

	buf = ReadBufferExtended(index, MAIN_FORKNUM, element->neighborPage, RBM_NORMAL, bas);
	LockBuffer(index, buf, BUFFER_LOCK_SHARE);
	page = BufferGetPage(buf);
	if (element->neighborOffno > PageGetMaxOffsetNumber(page) ||
		!ItemIdIsUsed(PageGetItemId(page, element->neighborOffno)))
	{
		UnlockReleaseBuffer(buf);
		return false;
	}
	ntup = (HnswNeighborTuple) PageGetItem(page, PageGetItemId(page, element->neighborOffno));

	if (!HnswIsNeighborTuple(ntup))
	{
		UnlockReleaseBuffer(buf);
		return false;
	}

	/* Check neighbors */
	count = HnswNeighborStoredCount(PageGetItemId(page, element->neighborOffno), ntup);
	for (int i = 0; i < count; i++)
	{
		ItemPointer indextid = &ntup->indextids[i];

		if (!ItemPointerIsValid(indextid))
			continue;

		/* Check if in deleted list */
		if (DeletedContains(vacuumstate->deleted, indextid))
		{
			needsUpdated = true;
			break;
		}
	}

	/* Also update if layer 0 is not full */
	/* This could indicate too many candidates being deleted during insert */
	if (!needsUpdated && count > 0)
		needsUpdated = !ItemPointerIsValid(&ntup->indextids[count - 1]);

	UnlockReleaseBuffer(buf);

	return needsUpdated;
}

/*
 * Repair graph for a single element
 */
static void
RepairGraphElement(HnswVacuumState * vacuumstate, HnswElement element, HnswElement entryPoint)
{
	Relation	index = vacuumstate->index;
	HnswSupport *support = &vacuumstate->support;
	Buffer		buf;
	Page		page;
	int			m = vacuumstate->m;
	int			efConstruction = vacuumstate->efConstruction;
	BufferAccessStrategy bas = vacuumstate->bas;
	HnswNeighborTuple ntup = vacuumstate->ntup;
	Size		ntupSize = HNSW_NEIGHBOR_TUPLE_SIZE(element->level, m);
	char	   *base = NULL;

	/* Skip if element is entry point */
	if (entryPoint != NULL && element->blkno == entryPoint->blkno && element->offno == entryPoint->offno)
		return;

	/* Init fields */
	HnswInitNeighbors(base, element, m, NULL);
	element->heaptidsLength = 0;

	/* Find neighbors for element, skipping itself */
	HnswFindElementNeighbors(base, element, entryPoint, index, support, m, efConstruction, true);

	/* Zero memory for each element */
	MemSet(ntup, 0, HNSW_TUPLE_ALLOC_SIZE);

	/* Update neighbor tuple */
	/* Do this before getting page to minimize locking */
	HnswSetNeighborTuple(base, ntup, element, m);

	/* Get neighbor page */
	if (!HnswBlockInRange(index, element->neighborPage))
		return;
	buf = ReadBufferExtended(index, MAIN_FORKNUM, element->neighborPage, RBM_NORMAL, bas);
	LockBuffer(index, buf, BUFFER_LOCK_EXCLUSIVE);

	{
		bool		own_section = (GetCriticalIODepth() == 0);

		if (own_section)
			BeginCriticalIO();
		page = BufferGetPage(buf);

		/* Overwrite tuple */
		if (!PageIndexTupleOverwrite(page, element->neighborOffno, (Item) ntup, ntupSize))
			elog(ERROR, "failed to add index item to \"%s\"", RelationGetRelationName(index));

		/* Commit neighbor page via WriteBuffer */
		HnswWriteBuffer(index, buf);
		if (own_section)
			EndCriticalIO();
	}

	/* Update neighbors (each page framed by UpdateNeighborOnDisk at depth 0) */
	HnswUpdateNeighborsOnDisk(index, support, element, m, true, false);
}

/*
 * Repair graph entry point
 */
static void
RepairGraphEntryPoint(HnswVacuumState * vacuumstate)
{
	Relation	index = vacuumstate->index;
	HnswSupport *support = &vacuumstate->support;
	HnswElement highestPoint = &vacuumstate->highestPoint;
	HnswElement entryPoint;
	MemoryContext oldCtx = MemoryContextSwitchTo(vacuumstate->tmpCtx);

	if (!BlockNumberIsValid(highestPoint->blkno))
		highestPoint = NULL;

	/*
	 * Repair graph for highest non-entry point. Highest point may be outdated
	 * due to inserts that happen during and after RemoveHeapTids.
	 */
	if (highestPoint != NULL)
	{
		/* Get a shared lock */
		LockPage(index, HNSW_UPDATE_LOCK, ShareLock);

		/* Load element */
		HnswLoadElement(highestPoint, NULL, NULL, index, support, true, NULL);

		/* Repair if needed */
		if (NeedsUpdated(vacuumstate, highestPoint))
			RepairGraphElement(vacuumstate, highestPoint, HnswGetEntryPoint(index));

		/* Release lock */
		UnlockPage(index, HNSW_UPDATE_LOCK, ShareLock);
	}

	/* Prevent concurrent inserts when possibly updating entry point */
	LockPage(index, HNSW_UPDATE_LOCK, ExclusiveLock);

	/* Get latest entry point */
	entryPoint = HnswGetEntryPoint(index);

	if (entryPoint != NULL)
	{
		ItemPointerData epData;

		ItemPointerSet(&epData, entryPoint->blkno, entryPoint->offno);

		if (DeletedContains(vacuumstate->deleted, &epData))
		{
			/*
			 * Replace the entry point with the highest point. If highest
			 * point is outdated and empty, the entry point will be empty
			 * until an element is repaired.
			 */
			HnswUpdateMetaPage(index, HNSW_UPDATE_ENTRY_ALWAYS, highestPoint, InvalidBlockNumber, MAIN_FORKNUM, false);
		}
		else
		{
			/*
			 * Repair the entry point with the highest point. If highest point
			 * is outdated, this can remove connections at higher levels in
			 * the graph until they are repaired, but this should be fine.
			 */
			HnswLoadElement(entryPoint, NULL, NULL, index, support, true, NULL);

			if (NeedsUpdated(vacuumstate, entryPoint))
			{
				/* Reset neighbors from previous update */
				if (highestPoint != NULL)
					HnswPtrStore((char *) NULL, highestPoint->neighbors, (HnswNeighborArrayPtr *) NULL);

				RepairGraphElement(vacuumstate, entryPoint, highestPoint);
			}
		}
	}

	/* Release lock */
	UnlockPage(index, HNSW_UPDATE_LOCK, ExclusiveLock);

	/* Reset memory context */
	MemoryContextSwitchTo(oldCtx);
	MemoryContextReset(vacuumstate->tmpCtx);
}

/*
 * Repair graph for all elements
 */
static void
RepairGraph(HnswVacuumState * vacuumstate)
{
	Relation	index = vacuumstate->index;
	BufferAccessStrategy bas = vacuumstate->bas;
	BlockNumber blkno = HNSW_HEAD_BLKNO;
	BlockNumber nblocks = RelationGetNumberOfBlocks(index);
	int			steps = 0;

	/*
	 * Wait for inserts to complete. Inserts before this point may have
	 * neighbors about to be deleted. Inserts after this point will not.
	 */
	LockPage(index, HNSW_UPDATE_LOCK, ExclusiveLock);
	UnlockPage(index, HNSW_UPDATE_LOCK, ExclusiveLock);

	/* Repair entry point first */
	RepairGraphEntryPoint(vacuumstate);

	while (HnswBlockInRange(index, blkno) && steps++ < nblocks)
	{
		Buffer		buf;
		Page		page;
		OffsetNumber offno;
		OffsetNumber maxoffno;
		List	   *elements = NIL;
		ListCell   *lc2;
		MemoryContext oldCtx;

		vacuum_delay_point();

		oldCtx = MemoryContextSwitchTo(vacuumstate->tmpCtx);

		buf = ReadBufferExtended(index, MAIN_FORKNUM, blkno, RBM_NORMAL, bas);
		LockBuffer(index, buf, BUFFER_LOCK_SHARE);
		page = BufferGetPage(buf);
		if (PageIsNew(page) || PageIsEmpty(page) ||
			HnswPageGetOpaque(page)->page_id != HNSW_PAGE_ID)
		{
			UnlockReleaseBuffer(buf);
			MemoryContextSwitchTo(oldCtx);
			MemoryContextReset(vacuumstate->tmpCtx);
			break;
		}
		maxoffno = PgvectorClampMaxOff(PageGetMaxOffsetNumber(page));

		/* Load items into memory to minimize locking */
		for (offno = FirstOffsetNumber; offno <= maxoffno; offno = OffsetNumberNext(offno))
		{
			ItemId		itemid = PageGetItemId(page, offno);
			HnswElementTuple etup;
			HnswElement element;

			if (!ItemIdIsUsed(itemid))
				continue;
			etup = (HnswElementTuple) PageGetItem(page, itemid);

			/* Skip neighbor tuples */
			if (!HnswIsElementTuple(etup))
				continue;

			/* Skip updating neighbors if being deleted */
			if (!ItemPointerIsValid(&etup->heaptids[0]))
				continue;

			/* Create an element */
			element = HnswInitElementFromBlock(blkno, offno);
			HnswLoadElementFromTuple(element, etup, false, true);

			elements = lappend(elements, element);
		}

		blkno = HnswSafeNextElementBlkno(index, blkno,
										 HnswPageGetOpaque(page)->nextblkno);

		UnlockReleaseBuffer(buf);

		/* Update neighbor pages */
		foreach(lc2, elements)
		{
			HnswElement element = (HnswElement) lfirst(lc2);
			HnswElement entryPoint;
			LOCKMODE	lockmode = ShareLock;

			/* Check if any neighbors point to deleted values */
			if (!NeedsUpdated(vacuumstate, element))
				continue;

			/* Get a shared lock */
			LockPage(index, HNSW_UPDATE_LOCK, lockmode);

			/* Refresh entry point for each element */
			entryPoint = HnswGetEntryPoint(index);

			/* Prevent concurrent inserts when likely updating entry point */
			if (entryPoint == NULL || element->level > entryPoint->level)
			{
				/* Release shared lock */
				UnlockPage(index, HNSW_UPDATE_LOCK, lockmode);

				/* Get exclusive lock */
				lockmode = ExclusiveLock;
				LockPage(index, HNSW_UPDATE_LOCK, lockmode);

				/* Get latest entry point after lock is acquired */
				entryPoint = HnswGetEntryPoint(index);
			}

			/* Repair connections */
			RepairGraphElement(vacuumstate, element, entryPoint);

			/*
			 * Update metapage if needed. Should only happen if entry point
			 * was replaced and highest point was outdated.
			 */
			if (entryPoint == NULL || element->level > entryPoint->level)
				HnswUpdateMetaPage(index, HNSW_UPDATE_ENTRY_GREATER, element, InvalidBlockNumber, MAIN_FORKNUM, false);

			/* Release lock */
			UnlockPage(index, HNSW_UPDATE_LOCK, lockmode);
		}

		/* Reset memory context */
		MemoryContextSwitchTo(oldCtx);
		MemoryContextReset(vacuumstate->tmpCtx);
	}
}

/*
 * Mark items as deleted
 */
static void
MarkDeleted(HnswVacuumState * vacuumstate)
{
	BlockNumber blkno = HNSW_HEAD_BLKNO;
	BlockNumber insertPage = InvalidBlockNumber;
	Relation	index = vacuumstate->index;
	BufferAccessStrategy bas = vacuumstate->bas;
	BlockNumber nblocks = RelationGetNumberOfBlocks(index);
	int			steps = 0;

	/*
	 * Wait for index scans to complete. Scans before this point may contain
	 * tuples about to be deleted. Scans after this point will not, since the
	 * graph has been repaired.
	 */
	LockPage(index, HNSW_SCAN_LOCK, ExclusiveLock);
	UnlockPage(index, HNSW_SCAN_LOCK, ExclusiveLock);

	while (HnswBlockInRange(index, blkno) && steps++ < nblocks)
	{
		Buffer		buf;
		Page		page;
		OffsetNumber offno;
		OffsetNumber maxoffno;

		vacuum_delay_point();

		buf = ReadBufferExtended(index, MAIN_FORKNUM, blkno, RBM_NORMAL, bas);

		/*
		 * ambulkdelete cannot delete entries from pages that are pinned by
		 * other backends
		 *
		 * https://www.postgresql.org/docs/current/index-locking.html
		 */
		LockBufferForCleanup(buf);

		page = BufferGetPage(buf);
		if (PageIsNew(page) || PageIsEmpty(page) ||
			HnswPageGetOpaque(page)->page_id != HNSW_PAGE_ID)
		{
			UnlockReleaseBuffer(buf);
			break;
		}
		maxoffno = PgvectorClampMaxOff(PageGetMaxOffsetNumber(page));

		/* Update element and neighbors together */
		for (offno = FirstOffsetNumber; offno <= maxoffno; offno = OffsetNumberNext(offno))
		{
			ItemId		eitemid = PageGetItemId(page, offno);
			HnswElementTuple etup;
			HnswNeighborTuple ntup;
			Buffer		nbuf;
			Page		npage;
			BlockNumber neighborPage;
			OffsetNumber neighborOffno;
			bool		own_section;

			if (!ItemIdIsUsed(eitemid))
				continue;
			etup = (HnswElementTuple) PageGetItem(page, eitemid);

			/* Skip neighbor tuples */
			if (!HnswIsElementTuple(etup))
				continue;

			/* Skip deleted tuples */
			if (etup->deleted)
			{
				/* Set to first free page */
				if (!BlockNumberIsValid(insertPage))
					insertPage = blkno;

				continue;
			}

			/* Skip live tuples */
			if (ItemPointerIsValid(&etup->heaptids[0]))
				continue;

			/* Get neighbor page */
			neighborPage = ItemPointerGetBlockNumber(&etup->neighbortid);
			neighborOffno = ItemPointerGetOffsetNumber(&etup->neighbortid);

			if (neighborPage == blkno)
			{
				nbuf = buf;
				npage = page;
			}
			else if (!HnswBlockInRange(index, neighborPage))
				continue;
			else
			{
				nbuf = ReadBufferExtended(index, MAIN_FORKNUM, neighborPage, RBM_NORMAL, bas);
				LockBuffer(index, nbuf, BUFFER_LOCK_EXCLUSIVE);
				npage = BufferGetPage(nbuf);
			}

			if (neighborOffno < FirstOffsetNumber ||
				neighborOffno > PageGetMaxOffsetNumber(npage) ||
				!ItemIdIsUsed(PageGetItemId(npage, neighborOffno)))
			{
				if (nbuf != buf)
					UnlockReleaseBuffer(nbuf);
				continue;
			}

			ntup = (HnswNeighborTuple) PageGetItem(npage, PageGetItemId(npage, neighborOffno));

			/*
			 * Frame this element + its neighbor page in one tight 1-2 page
			 * CriticalIO unit after acquiring nbuf's lock. BeginCriticalIO()
			 * shadows both pinned buffers before mutation, and writing both
			 * nbuf (when separate) and buf via WriteNoReleaseBuffer binds
			 * their matching version increments into a single write group
			 * without deferring unbounded neighbor buffers across the loop.
			 */
			own_section = (GetCriticalIODepth() == 0);
			if (own_section)
				BeginCriticalIO();

			/* Overwrite element */
			/* Use memset instead of MemSet to keep clang-tidy happy */
			etup->deleted = 1;
			memset(&etup->data, 0, VARSIZE_ANY(&etup->data));

			/* Overwrite neighbors */
			for (int i = 0; i < HnswNeighborStoredCount(PageGetItemId(npage, neighborOffno), ntup); i++)
				ItemPointerSetInvalid(&ntup->indextids[i]);

			/* Increment version */
			/* This is used to avoid incorrect reads for iterative scans */
			/* Reserve some bits for future use */
			etup->version++;
			if (etup->version > 15)
				etup->version = 1;
			ntup->version = etup->version;

			/*
			 * We modified the tuples in place, no need to call
			 * PageIndexTupleOverwrite
			 */

			/* Commit neighbor page (when separate) and element page together */
			if (nbuf != buf)
				HnswWriteBuffer(index, nbuf);
			WriteNoReleaseBuffer(index, buf);
			if (own_section)
				EndCriticalIO();

			/* Set to first free page */
			if (!BlockNumberIsValid(insertPage))
				insertPage = blkno;

			/* Prepare new xlog */
			page = BufferGetPage(buf);
		}

		blkno = HnswSafeNextElementBlkno(index, blkno,
										 HnswPageGetOpaque(page)->nextblkno);

		/*
		 * Every modified state of buf was already scheduled via
		 * WriteNoReleaseBuffer inside its CriticalIO unit above.
		 */
		UnlockReleaseBuffer(buf);
	}

	/* Update insert page last, after everything has been marked as deleted */
	HnswUpdateMetaPage(index, 0, NULL, insertPage, MAIN_FORKNUM, false);
}

/*
 * Initialize the vacuum state
 */
static void
InitVacuumState(HnswVacuumState * vacuumstate, IndexVacuumInfo *info, IndexBulkDeleteResult *stats, IndexBulkDeleteCallback callback, void *callback_state)
{
	Relation	index = info->index;

	if (stats == NULL)
		stats = (IndexBulkDeleteResult *) palloc0(sizeof(IndexBulkDeleteResult));

	vacuumstate->index = index;
	vacuumstate->stats = stats;
	vacuumstate->callback = callback;
	vacuumstate->callback_state = callback_state;
	vacuumstate->efConstruction = HnswGetEfConstruction(index);
	vacuumstate->bas = GetAccessStrategy(BAS_BULKREAD);
	vacuumstate->ntup = palloc0(HNSW_TUPLE_ALLOC_SIZE);
	vacuumstate->tmpCtx = AllocSetContextCreate(CurrentMemoryContext,
												"Hnsw vacuum temporary context",
												ALLOCSET_DEFAULT_SIZES);

	HnswInitSupport(&vacuumstate->support, index);

	/* Get m from metapage */
	HnswGetMetaPageInfo(index, &vacuumstate->m, NULL);

	/* Embedded element used during repair; must match HnswInitElementFromBlock */
	memset(&vacuumstate->highestPoint, 0, sizeof(HnswElementData));
	HnswPtrStore((char *) NULL, vacuumstate->highestPoint.neighbors, (HnswNeighborArrayPtr *) NULL);
	HnswPtrStore((char *) NULL, vacuumstate->highestPoint.value, (char *) NULL);

	/* Create hash table */
	vacuumstate->deleted = tidhash_create(CurrentMemoryContext, 256, NULL);
}

/*
 * Free resources
 */
static void
FreeVacuumState(HnswVacuumState * vacuumstate)
{
	tidhash_destroy(vacuumstate->deleted);
	FreeAccessStrategy(vacuumstate->bas);
	pfree(vacuumstate->ntup);
	MemoryContextDelete(vacuumstate->tmpCtx);
}

/*
 * Bulk delete tuples from the index
 */
IndexBulkDeleteResult *
hnsw_bulkdeleteindex(IndexVacuumInfo *info, IndexBulkDeleteResult *stats,
					 IndexBulkDeleteCallback callback, void *callback_state)
{
	HnswVacuumState vacuumstate;

	if (stats == NULL)
		stats = (IndexBulkDeleteResult *) palloc0(sizeof(IndexBulkDeleteResult));
	if (RelationGetNumberOfBlocks(info->index) <= HNSW_HEAD_BLKNO)
		return stats;

	InitVacuumState(&vacuumstate, info, stats, callback, callback_state);

	/* Pass 1: Remove heap TIDs */
	RemoveHeapTids(&vacuumstate);

	/* Pass 2: Repair graph */
	RepairGraph(&vacuumstate);

	/* Pass 3: Mark as deleted */
	MarkDeleted(&vacuumstate);

	FreeVacuumState(&vacuumstate);

	return vacuumstate.stats;
}

/*
 * Clean up after a VACUUM operation
 */
IndexBulkDeleteResult *
hnsw_vacuumcleanupindex(IndexVacuumInfo *info, IndexBulkDeleteResult *stats)
{
	Relation	rel = info->index;

	if (info->analyze_only)
		return stats;

	/* stats is NULL if ambulkdelete not called */
	/* OK to return NULL if index not changed */
	if (stats == NULL)
		return NULL;

	stats->num_pages = RelationGetNumberOfBlocks(rel);

	return stats;
}

/*
 * Heap TID is stale if the heap block is missing, the offset is past
 * maxoff, or the line pointer is unused — same rule as btree recover.
 */
static bool
HnswHeapTidIsStale(Relation heaprel, ItemPointer tid)
{
	Buffer		heapbuf;
	Page		heappage;
	OffsetNumber off;
	bool		stale = false;

	if (!ItemPointerIsValid(tid))
		return true;
	if (!HnswBlockInRange(heaprel, ItemPointerGetBlockNumber(tid)))
		return true;

	heapbuf = ReadBuffer(heaprel, ItemPointerGetBlockNumber(tid));
	if (!BufferIsValid(heapbuf))
		return true;

	LockBuffer(heaprel, heapbuf, BUFFER_LOCK_SHARE);
	heappage = BufferGetPage(heapbuf);
	off = ItemPointerGetOffsetNumber(tid);
	if (off > PageGetMaxOffsetNumber(heappage))
		stale = true;
	else if (!ItemIdIsUsed(PageGetItemId(heappage, off)))
		stale = true;
	LockBuffer(heaprel, heapbuf, BUFFER_LOCK_UNLOCK);
	ReleaseBuffer(heaprel, heapbuf);
	return stale;
}

/*
 * Index TID (neighbor edge) is stale if the target index slot is unused or
 * not an element tuple.
 */
static bool
HnswIndexTidIsStale(Relation index, ItemPointer indextid)
{
	Buffer		buf;
	Page		page;
	OffsetNumber off;
	ItemId		itemid;
	HnswElementTuple etup;
	bool		stale = false;

	if (!ItemPointerIsValid(indextid))
		return true;
	if (!HnswBlockInRange(index, ItemPointerGetBlockNumber(indextid)))
		return true;

	buf = ReadBuffer(index, ItemPointerGetBlockNumber(indextid));
	if (!BufferIsValid(buf))
		return true;

	LockBuffer(index, buf, BUFFER_LOCK_SHARE);
	page = BufferGetPage(buf);
	off = ItemPointerGetOffsetNumber(indextid);
	if (off > PageGetMaxOffsetNumber(page))
		stale = true;
	else
	{
		itemid = PageGetItemId(page, off);
		if (!ItemIdIsUsed(itemid))
			stale = true;
		else
		{
			etup = (HnswElementTuple) PageGetItem(page, itemid);
			if (!HnswIsElementTuple(etup) || etup->deleted)
				stale = true;
			else if (!ItemPointerIsValid(&etup->heaptids[0]))
				stale = true;
		}
	}
	LockBuffer(index, buf, BUFFER_LOCK_UNLOCK);
	ReleaseBuffer(index, buf);
	return stale;
}

typedef struct HnswRecoverCheck
{
	OffsetNumber offno;
	int16		kind;			/* 0 = element heaptid, 1 = neighbor edge */
	int16		idx;
	ItemPointerData tid;
	bool		stale;
} HnswRecoverCheck;

static int
HnswCollectRecoverChecks(Page page, OffsetNumber maxoff, HnswRecoverCheck *checks)
{
	OffsetNumber offno;
	int			ncheck = 0;

	for (offno = FirstOffsetNumber; offno <= maxoff; offno = OffsetNumberNext(offno))
	{
		ItemId		itemid = PageGetItemId(page, offno);
		Pointer		item;
		int			i;
		int			count;

		if (!ItemIdIsUsed(itemid))
			continue;
		item = PageGetItem(page, itemid);
		if (HnswIsElementTuple((HnswElementTuple) item))
		{
			HnswElementTuple etup = (HnswElementTuple) item;

			for (i = 0; i < HNSW_HEAPTIDS; i++)
			{
				if (!ItemPointerIsValid(&etup->heaptids[i]))
					break;
				if (checks != NULL)
				{
					checks[ncheck].offno = offno;
					checks[ncheck].kind = 0;
					checks[ncheck].idx = (int16) i;
					checks[ncheck].tid = etup->heaptids[i];
					checks[ncheck].stale = false;
				}
				ncheck++;
			}
		}
		else if (HnswIsNeighborTuple((HnswNeighborTuple) item))
		{
			HnswNeighborTuple ntup = (HnswNeighborTuple) item;

			count = HnswNeighborStoredCount(itemid, ntup);
			for (i = 0; i < count; i++)
			{
				if (!ItemPointerIsValid(&ntup->indextids[i]))
					continue;
				if (checks != NULL)
				{
					checks[ncheck].offno = offno;
					checks[ncheck].kind = 1;
					checks[ncheck].idx = (int16) i;
					checks[ncheck].tid = ntup->indextids[i];
					checks[ncheck].stale = false;
				}
				ncheck++;
			}
		}
	}
	return ncheck;
}

/*
 * Recover one HNSW index page after crash.
 *
 * Element tuples: drop heaptids that point at unused/missing heap LPs (same
 * invariant as btree recover / RemoveHeapTids). Neighbor tuples: invalidate
 * edges to unused or emptied element slots. Full graph repair remains the
 * job of the next vacuum; this only restores heap/index pointer consistency.
 *
 * Returns blkno if the page is empty (freespace candidate), else
 * InvalidBlockNumber.
 */
BlockNumber
hnsw_recoverpage(Relation index, BlockNumber blkno)
{
	Buffer		buf;
	Page		page;
	Relation	heaprel;
	HeapTuple	indextup;
	Oid			heapid;
	OffsetNumber offno;
	OffsetNumber maxoff;
	bool		dryrun = IsReadOnlyProcessingMode();
	bool		changed = false;
	bool		empty;
	HnswRecoverCheck *checks = NULL;
	int			ncheck;
	int			i;

	if (blkno == HNSW_METAPAGE_BLKNO)
		return InvalidBlockNumber;

	buf = ReadBuffer(index, blkno);
	LockBuffer(index, buf, BUFFER_LOCK_SHARE);
	page = BufferGetPage(buf);

	if (PageIsNew(page) || PageIsEmpty(page))
	{
		UnlockReleaseBuffer(buf);
		return blkno;
	}

	if (HnswPageGetOpaque(page)->page_id != HNSW_PAGE_ID)
	{
		UnlockReleaseBuffer(buf);
		return InvalidBlockNumber;
	}

	UnlockReleaseBuffer(buf);

	if (dryrun)
		return InvalidBlockNumber;

	indextup = SearchSysCacheTuple(INDEXRELID,
								   ObjectIdGetDatum(RelationGetRelid(index)),
								   PointerGetDatum(NULL),
								   PointerGetDatum(NULL),
								   PointerGetDatum(NULL));
	if (!HeapTupleIsValid(indextup))
		return InvalidBlockNumber;

	heapid = SysCacheGetAttr(INDEXRELID, indextup,
							 Anum_weaver_index_indrelid, NULL);
	heaprel = RelationIdGetRelation(heapid, DEFAULTDBOID);
	if (!RelationIsValid(heaprel))
		return InvalidBlockNumber;

	buf = ReadBuffer(index, blkno);
	LockBuffer(index, buf, BUFFER_LOCK_EXCLUSIVE);
	page = BufferGetPage(buf);
	maxoff = PgvectorClampMaxOff(PageGetMaxOffsetNumber(page));

	/*
	 * Collect TIDs, drop the exclusive page lock, then inspect heap / other
	 * index pages. Holding exclusive here while LockBuffer SHARE on another
	 * page deadlocks with concurrent vacuum bulkdelete / poolsweep recover.
	 */
	ncheck = HnswCollectRecoverChecks(page, maxoff, NULL);
	if (ncheck > 0)
		checks = palloc(sizeof(HnswRecoverCheck) * ncheck);
	ncheck = HnswCollectRecoverChecks(page, maxoff, checks);
	LockBuffer(index, buf, BUFFER_LOCK_UNLOCK);

	for (i = 0; i < ncheck; i++)
	{
		if (checks[i].kind == 0)
			checks[i].stale = HnswHeapTidIsStale(heaprel, &checks[i].tid);
		else if (ItemPointerGetBlockNumber(&checks[i].tid) == blkno)
		{
			OffsetNumber toff = ItemPointerGetOffsetNumber(&checks[i].tid);

			checks[i].stale = true;
			if (toff >= FirstOffsetNumber && toff <= maxoff)
			{
				ItemId		titemid = PageGetItemId(page, toff);
				HnswElementTuple tetup;

				if (ItemIdIsUsed(titemid))
				{
					tetup = (HnswElementTuple) PageGetItem(page, titemid);
					if (HnswIsElementTuple(tetup) && !tetup->deleted &&
						ItemPointerIsValid(&tetup->heaptids[0]))
						checks[i].stale = false;
				}
			}
		}
		else
			checks[i].stale = HnswIndexTidIsStale(index, &checks[i].tid);
	}

	LockBuffer(index, buf, BUFFER_LOCK_EXCLUSIVE);
	page = BufferGetPage(buf);
	maxoff = PgvectorClampMaxOff(PageGetMaxOffsetNumber(page));

	{
		bool		own_section = false;

		for (i = 0; i < ncheck; i++)
		{
			ItemId		itemid;
			Pointer		item;

			if (!checks[i].stale)
				continue;
			offno = checks[i].offno;
			if (offno > maxoff)
				continue;
			itemid = PageGetItemId(page, offno);
			if (!ItemIdIsUsed(itemid))
				continue;
			item = PageGetItem(page, itemid);
			if (checks[i].kind == 0)
			{
				HnswElementTuple etup = (HnswElementTuple) item;

				if (!HnswIsElementTuple(etup) || checks[i].idx >= HNSW_HEAPTIDS)
					continue;
				if (!ItemPointerEquals(&etup->heaptids[checks[i].idx], &checks[i].tid))
					continue;
				if (!changed)
				{
					if (GetCriticalIODepth() == 0)
					{
						BeginCriticalIO();
						own_section = true;
					}
				}
				ItemPointerSetInvalid(&etup->heaptids[checks[i].idx]);
				elog(WARN,
					 "hnsw: Removing orphan heaptid block: %lu offset: %u slot: %d",
					 (unsigned long) blkno, offno, checks[i].idx);
				changed = true;
			}
			else if (HnswIsNeighborTuple((HnswNeighborTuple) item))
			{
				HnswNeighborTuple ntup = (HnswNeighborTuple) item;
				int			count = HnswNeighborStoredCount(itemid, ntup);

				if (checks[i].idx >= count)
					continue;
				if (!ItemPointerEquals(&ntup->indextids[checks[i].idx], &checks[i].tid))
					continue;
				if (!changed)
				{
					if (GetCriticalIODepth() == 0)
					{
						BeginCriticalIO();
						own_section = true;
					}
				}
				ItemPointerSetInvalid(&ntup->indextids[checks[i].idx]);
				elog(WARN,
					 "hnsw: Removing orphan neighbor edge block: %lu offset: %u edge: %d",
					 (unsigned long) blkno, offno, checks[i].idx);
				changed = true;
			}
		}

		if (changed)
		{
			for (offno = FirstOffsetNumber; offno <= maxoff; offno = OffsetNumberNext(offno))
			{
				ItemId		itemid = PageGetItemId(page, offno);
				HnswElementTuple etup;
				int			idx = 0;

				if (!ItemIdIsUsed(itemid))
					continue;
				etup = (HnswElementTuple) PageGetItem(page, itemid);
				if (!HnswIsElementTuple(etup))
					continue;
				for (i = 0; i < HNSW_HEAPTIDS; i++)
				{
					if (ItemPointerIsValid(&etup->heaptids[i]))
						etup->heaptids[idx++] = etup->heaptids[i];
				}
				for (i = idx; i < HNSW_HEAPTIDS; i++)
					ItemPointerSetInvalid(&etup->heaptids[i]);
				if (!ItemPointerIsValid(&etup->heaptids[0]))
					etup->deleted = 1;
			}
		}

		if (checks != NULL)
			pfree(checks);

		empty = PageIsNew(page) || PageIsEmpty(page);

		if (changed)
		{
			HnswWriteBuffer(index, buf);
			if (own_section)
				EndCriticalIO();
		}
		else
			UnlockReleaseBuffer(buf);
	}

	RelationClose(heaprel);

	return empty ? blkno : InvalidBlockNumber;
}
