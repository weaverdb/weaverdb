/*
 * HNSW env + lock tranche for WeaverDB (build/scan in hnswbuild.c / hnswscan.c).
 */

#include "weaverdb.h"

#include "env/env.h"

#include "access/genam.h"
#include "hnsw.h"
#include "pgvector_index.h"

static SectionId hnsw_env_id = SECTIONID("HNSW");

#ifdef TLS
TLS HnswGlobals *hnsw_globals = NULL;
#else
#define hnsw_globals GetEnv()->hnsw_globals
#endif

int			hnsw_lock_tranche_id;

HnswGlobals *
HnswGetEnv(void)
{
	HnswGlobals *info = hnsw_globals;

	if (info == NULL)
	{
		info = (HnswGlobals *) AllocateEnvSpace(hnsw_env_id, sizeof(HnswGlobals));
		info->ef_search = HNSW_DEFAULT_EF_SEARCH;
		info->iterative_scan = HNSW_ITERATIVE_SCAN_OFF;
		info->max_scan_tuples = 20000;
		info->scan_mem_multiplier = 1.0;
		info->build_workers = HNSW_DEFAULT_BUILD_WORKERS;
		hnsw_globals = info;
	}
	return info;
}

void
HnswInitLockTranche(void)
{
	if (hnsw_lock_tranche_id == 0)
		hnsw_lock_tranche_id = LWLockNewTrancheId();
}

void
HnswInit(void)
{
	(void) HnswGetEnv();
	HnswInitLockTranche();
}

#include "storage/bufmgr.h"

/*
 * The page is filled and the lock is dropped. Callers (insert, build,
 * vacuum) must already hold the CriticalIO section opened before the page
 * was edited, so the pre-image is shadowed for the current write group
 * (issue #34).
 */
void
HnswWriteBuffer(Relation index, Buffer buf)
{
	LockBuffer(index, buf, BUFFER_LOCK_UNLOCK);
	WriteBuffer(index, buf);
}
