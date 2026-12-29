/*-------------------------------------------------------------------------
 *
 * dbwriter_cio_test.c
 *	  Test-only driver for DBWriter / CriticalIO hold regressions (issue #30).
 *
 * Links weaver_engine directly so the test can hold and release CriticalIO
 * locks while real DBWriter and SyncWriter threads run against a datadir.
 *
 * Usage: weaver_dbwriter_cio_test -D datadir <case>
 *   cases:
 *     ready_waittime_zero
 *     ready_unfriendly_signal
 *     primed_preserves_state_and_signals
 *     flush_while_waiting_cio
 *     primed_synctimeout_zero
 *     software_cow_read_vs_write
 *
 *-------------------------------------------------------------------------
 */

#ifndef BLCKSZ
#define BLCKSZ 8192
#endif
#ifndef LIB_EXTERN
#define LIB_EXTERN
#endif

#include <fcntl.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <unistd.h>

#include "WeaverInterface.h"
#include "connectionutil.h"

/* Internal DBWriter/Env entry points from libweaver_engine.a. */
extern long CriticalIOHold(void);
extern long CriticalIORelease(void);
extern bool FlushAllDirtyBuffers(bool wait);
extern void *CreateEnv(void *parent);
extern void SetEnv(void *env);
extern void DestroyEnv(void *env);

/* Internal buffer-pool probe helpers from shadow_probe.c. */
extern int probe_list_buffers(const char *relname, int *buf_ids, int max_ids);
extern long probe_copy_buffer_images(int buf_id, void *data_out, void *shadow_out);
extern int probe_verify_advance_shadow_crc(int buf_id, long gen);
extern int probe_test_advance_locking(int buf_id);
extern int probe_test_software_cow(const char *dbname, unsigned long dbid, const char *relname);
extern int probe_test_flush_writelock_no_deadlock(const char *dbname, unsigned long dbid, const char *relname);
extern int probe_verify_shadow_contains(const char *relname, const char *needle);

/* Internal B-tree helpers from btree_reap_helper.c. */
extern int test_btree_reap_empty_leaf(const char *dbname, unsigned long dbid, const char *indexname);
extern int test_btree_fixroot_level(const char *dbname, unsigned long dbid, const char *indexname);

/* Internal helpers from remaining_cio_helper.c. */
extern int test_pipeline_blob_writes(const char *dbname, unsigned long dbid, const char *relname);
extern int test_full_vacuum_rel(const char *dbname, unsigned long dbid, const char *relname);

static long long
now_ms(void)
{
	struct timeval tv;

	gettimeofday(&tv, NULL);
	return (long long) tv.tv_sec * 1000LL + (long long) tv.tv_usec / 1000LL;
}

static void
sleep_ms(int ms)
{
	usleep((useconds_t) ms * 1000U);
}

static int
exec_sql(OpaqueWConn conn, const char *sql)
{
	if (WStreamExec(conn, sql) != 0 || WGetErrorCode(conn) != 0) {
		const char *text = WGetErrorText(conn);

		fprintf(stderr, "SQL failed (%ld): %s -- %s\n",
				WGetErrorCode(conn),
				(text && text[0]) ? text : "unknown error",
				sql);
		WRollback(conn);
		return 1;
	}
	return 0;
}

typedef struct {
	const char *dbname;
	const char *setup_sql;
	const char *commit_sql;
	int rc;
	long long done_ms;
} WorkerArgs;

static void *
commit_worker(void *arg)
{
	WorkerArgs *w = (WorkerArgs *) arg;
	OpaqueWConn conn = WCreateConnection("", "", w->dbname);

	if (conn == NULL || !WIsValidConnection(conn)) {
		fprintf(stderr, "worker: cannot connect to %s\n", w->dbname);
		w->rc = 1;
		w->done_ms = now_ms();
		return NULL;
	}

	if (w->setup_sql != NULL && exec_sql(conn, w->setup_sql) != 0) {
		w->rc = 1;
		w->done_ms = now_ms();
		WDestroyConnection(conn);
		return NULL;
	}

	w->rc = exec_sql(conn, w->commit_sql);
	w->done_ms = now_ms();
	WDestroyConnection(conn);
	return NULL;
}

static void
quiet_wrapup(void)
{
	int nfd;

	fflush(stdout);
	fflush(stderr);
	nfd = open("/dev/null", O_WRONLY);
	if (nfd >= 0) {
		dup2(nfd, STDOUT_FILENO);
		dup2(nfd, STDERR_FILENO);
		close(nfd);
	}
	if (prepareforshutdown())
		wrapupweaverbackend();
}

static int
init_engine(const char *datadir, const char *extra_props)
{
	char vars[4096];

	if (snprintf(vars, sizeof(vars),
				 "datadir=%s;allow_anonymous=true;disable_crc=TRUE;"
				 "stdlog=FALSE;%s",
				 datadir, extra_props) >= (int) sizeof(vars)) {
		fprintf(stderr, "datadir too long\n");
		return 1;
	}
	if (!initweaverbackend(vars)) {
		fprintf(stderr, "initweaverbackend failed for %s\n", datadir);
		return 1;
	}
	return 0;
}

static int
setup_table(const char *dbname, const char *extra_sql)
{
	OpaqueWConn conn = WCreateConnection("", "", dbname);
	int rc = 0;

	if (conn == NULL || !WIsValidConnection(conn)) {
		fprintf(stderr, "setup: cannot connect to %s\n", dbname);
		return 1;
	}
	if (exec_sql(conn, "set XactCommitType to 'FAST_DURABLE'") != 0 ||
		exec_sql(conn, "create table cio_t (id int4)") != 0) {
		rc = 1;
	} else if (extra_sql != NULL && exec_sql(conn, extra_sql) != 0) {
		rc = 1;
	}
	WDestroyConnection(conn);
	return rc;
}

/*
 * Case 1: READY with wait_timeout == 0 while CriticalIOHold is active.
 * Previously deadlocked holding cart->checkpoint in DBWriter's spin loop.
 */
static int
case_ready_waittime_zero(const char *datadir)
{
	pthread_t tid;
	WorkerArgs w;
	long g0, g1;
	long long release_ms, elapsed;

	if (init_engine(datadir, "waittime=0;synctimeout=5000;transcareful=true;") != 0)
		return 1;
	if (setup_table("template1", NULL) != 0)
		return 1;

	g0 = CriticalIOHold();

	memset(&w, 0, sizeof(w));
	w.dbname = "template1";
	w.commit_sql = "insert into cio_t values (1)";
	if (pthread_create(&tid, NULL, commit_worker, &w) != 0) {
		CriticalIORelease();
		return 1;
	}

	/* Give the worker time to commit and DBWriter time to reach READY. */
	sleep_ms(100);

	release_ms = now_ms();
	g1 = CriticalIORelease();
	pthread_join(tid, NULL);

	if (g0 <= 0 || g1 != g0) {
		fprintf(stderr, "ready_waittime_zero: generation mismatch g0=%ld g1=%ld\n", g0, g1);
		return 1;
	}
	if (w.rc != 0) {
		fprintf(stderr, "ready_waittime_zero: worker failed\n");
		return 1;
	}
	elapsed = w.done_ms - release_ms;
	if (elapsed > 1500) {
		fprintf(stderr, "ready_waittime_zero: commit too slow after release (%lld ms)\n", elapsed);
		return 1;
	}
	return 0;
}

/*
 * Case 2: READY with !isTransFriendly and large wait_timeout (3000ms).
 * Verifies DBWriter does not deadlock and CriticalIORelease() wakes it
 * promptly instead of sleeping the full wait_timeout.
 */
static int
case_ready_unfriendly_signal(const char *datadir)
{
	pthread_t tid;
	WorkerArgs w;
	long g0, g1;
	long long release_ms, elapsed;

	if (init_engine(datadir, "waittime=3000;synctimeout=5000;transcareful=false;") != 0)
		return 1;
	if (setup_table("template1", NULL) != 0)
		return 1;

	g0 = CriticalIOHold();

	memset(&w, 0, sizeof(w));
	w.dbname = "template1";
	w.setup_sql = "set XactCommitType to 'FAST_DURABLE'";
	w.commit_sql = "insert into cio_t values (2)";
	if (pthread_create(&tid, NULL, commit_worker, &w) != 0) {
		CriticalIORelease();
		return 1;
	}

	sleep_ms(100);

	release_ms = now_ms();
	g1 = CriticalIORelease();
	pthread_join(tid, NULL);

	if (g0 <= 0 || g1 != g0) {
		fprintf(stderr, "ready_unfriendly_signal: generation mismatch g0=%ld g1=%ld\n", g0, g1);
		return 1;
	}
	if (w.rc != 0) {
		fprintf(stderr, "ready_unfriendly_signal: worker failed\n");
		return 1;
	}
	elapsed = w.done_ms - release_ms;
	if (elapsed > 1000) {
		fprintf(stderr,
				"ready_unfriendly_signal: expected immediate wake from CriticalIORelease, took %lld ms (waittime=3000)\n",
				elapsed);
		return 1;
	}
	return 0;
}

/*
 * Case 3: sync_timeout expires while CriticalIOHold is active (NOT_READY -> PRIMED).
 * Verifies DBWriter waits without deadlocking, CriticalIORelease() wakes it
 * promptly, and PRIMED is preserved (so it advances immediately without
 * downgrading to READY and sleeping for waittime=3000ms).
 */
static int
case_primed_preserves_state_and_signals(const char *datadir)
{
	long g0, g1, g_cur;
	long long release_ms, elapsed;

	if (init_engine(datadir, "waittime=3000;synctimeout=150;maxlogcount=64;transcareful=false;") != 0)
		return 1;
	/*
	 * Create table and insert a row with FAST_DURABLE so DBWriter logs it,
	 * hands dirty buffers to sync_group (sync_buffers > 0), and enters
	 * NOT_READY with sync_timeout=150ms.
	 */
	if (setup_table("template1", "insert into cio_t values (10)") != 0)
		return 1;

	/* Hold the write group across sync_timeout expiration. */
	g0 = CriticalIOHold();
	sleep_ms(350);

	release_ms = now_ms();
	g1 = CriticalIORelease();
	if (g0 <= 0 || g1 != g0) {
		fprintf(stderr, "primed_preserves_state_and_signals: generation mismatch g0=%ld g1=%ld\n", g0, g1);
		return 1;
	}

	/* Poll until DBWriter advances the PRIMED write group. */
	g_cur = g0;
	while (now_ms() - release_ms < 2500) {
		long h = CriticalIOHold();
		long r = CriticalIORelease();

		if (r != h) {
			fprintf(stderr, "primed_preserves_state_and_signals: hold/release mismatch h=%ld r=%ld\n", h, r);
			return 1;
		}
		g_cur = h;
		if (g_cur > g0)
			break;
		sleep_ms(10);
	}
	elapsed = now_ms() - release_ms;

	if (g_cur <= g0) {
		fprintf(stderr, "primed_preserves_state_and_signals: write group did not advance after release\n");
		return 1;
	}
	if (elapsed > 1000) {
		fprintf(stderr,
				"primed_preserves_state_and_signals: PRIMED advance took %lld ms (waittime=3000)\n",
				elapsed);
		return 1;
	}
	return 0;
}

/*
 * Case 4: FlushAllDirtyBuffers(true) called while another/same backend still
 * holds CriticalIOHold() and DBWriter is waiting for cioHolds in CheckWriteGroupState().
 * Verifies DBWriter services FLUSHING cleanly without AB-BA deadlock.
 */
static int
case_flush_while_waiting_cio(const char *datadir)
{
	pthread_t tid;
	WorkerArgs w;
	long g0, g1;
	long long flush_start, flush_elapsed, release_ms, commit_elapsed;

	if (init_engine(datadir, "waittime=3000;synctimeout=5000;transcareful=false;") != 0)
		return 1;
	if (setup_table("template1", "insert into cio_t values (20)") != 0)
		return 1;

	g0 = CriticalIOHold();

	memset(&w, 0, sizeof(w));
	w.dbname = "template1";
	w.setup_sql = "set XactCommitType to 'FAST_DURABLE'";
	w.commit_sql = "insert into cio_t values (21)";
	if (pthread_create(&tid, NULL, commit_worker, &w) != 0) {
		CriticalIORelease();
		return 1;
	}

	sleep_ms(100);

	flush_start = now_ms();
	{
		void *env = CreateEnv(NULL);

		SetEnv(env);
		FlushAllDirtyBuffers(true);
		SetEnv(NULL);
		DestroyEnv(env);
	}
	flush_elapsed = now_ms() - flush_start;

	release_ms = now_ms();
	g1 = CriticalIORelease();
	pthread_join(tid, NULL);

	if (g0 <= 0 || g1 != g0) {
		fprintf(stderr, "flush_while_waiting_cio: generation mismatch g0=%ld g1=%ld\n", g0, g1);
		return 1;
	}
	if (w.rc != 0) {
		fprintf(stderr, "flush_while_waiting_cio: worker failed\n");
		return 1;
	}
	if (flush_elapsed > 1500) {
		fprintf(stderr, "flush_while_waiting_cio: FlushAllDirtyBuffers took %lld ms\n", flush_elapsed);
		return 1;
	}
	commit_elapsed = w.done_ms - release_ms;
	if (commit_elapsed > 1000) {
		fprintf(stderr, "flush_while_waiting_cio: commit after release took %lld ms\n", commit_elapsed);
		return 1;
	}
	return 0;
}

/*
 * Case 5: NOT_READY -> PRIMED when sync_timeout == 0 while CriticalIOHold is active.
 */
static int
case_primed_synctimeout_zero(const char *datadir)
{
	pthread_t tid;
	WorkerArgs w;
	long g0, g1;
	long long release_ms, elapsed;

	if (init_engine(datadir, "waittime=3000;synctimeout=0;transcareful=true;") != 0)
		return 1;
	if (setup_table("template1", NULL) != 0)
		return 1;

	g0 = CriticalIOHold();

	memset(&w, 0, sizeof(w));
	w.dbname = "template1";
	w.commit_sql = "insert into cio_t values (30)";
	if (pthread_create(&tid, NULL, commit_worker, &w) != 0) {
		CriticalIORelease();
		return 1;
	}

	sleep_ms(100);

	release_ms = now_ms();
	g1 = CriticalIORelease();
	pthread_join(tid, NULL);

	if (g0 <= 0 || g1 != g0) {
		fprintf(stderr, "primed_synctimeout_zero: generation mismatch g0=%ld g1=%ld\n", g0, g1);
		return 1;
	}
	if (w.rc != 0) {
		fprintf(stderr, "primed_synctimeout_zero: worker failed\n");
		return 1;
	}
	elapsed = w.done_ms - release_ms;
	if (elapsed > 1000) {
		fprintf(stderr,
				"primed_synctimeout_zero: commit after release took %lld ms (waittime=3000)\n",
				elapsed);
		return 1;
	}
	return 0;
}

#define MAX_PROBE_BUFS 64

static int
bump_write_group(OpaqueWConn conn, int *seq)
{
	char		sql[128];
	int			i;

	if (exec_sql(conn, "set XactCommitType to 'FAST_DURABLE'") != 0)
		return 1;
	for (i = 0; i < 2; i++) {
		snprintf(sql, sizeof(sql), "insert into cio_bump values (%d)", (*seq)++);
		if (exec_sql(conn, sql) != 0)
			return 1;
	}
	return 0;
}

static int
verify_shadow_capture(OpaqueWConn conn, int *bump_seq,
					  const char *relname, const char *sql,
					  bool in_tx, const char *label)
{
	static unsigned char pre_data[MAX_PROBE_BUFS][BLCKSZ];
	static unsigned char post_data[BLCKSZ];
	static unsigned char post_shadow[BLCKSZ];
	int			buf_ids[MAX_PROBE_BUFS];
	long		gen_before[MAX_PROBE_BUFS];
	int			nbufs;
	int			i;
	int			mutated = 0;
	long		pinned_gen;
	long		rel_gen;

	if (bump_write_group(conn, bump_seq) != 0)
		return 1;

	if (exec_sql(conn, "set XactCommitType to 'TRANSIENT'") != 0)
		return 1;

	nbufs = probe_list_buffers(relname, buf_ids, MAX_PROBE_BUFS);
	if (nbufs <= 0) {
		fprintf(stderr, "pre_section_shadow_capture(%s): no resident buffers for %s\n",
				label, relname);
		return 1;
	}

	if (in_tx && exec_sql(conn, "begin") != 0)
		return 1;

	/*
	 * Pin the current write group so DBWriter cannot advance past pinned_gen
	 * while we execute the mutation and inspect bufHdr->shadow.
	 */
	pinned_gen = CriticalIOHold();
	if (pinned_gen <= 0) {
		CriticalIORelease();
		fprintf(stderr, "pre_section_shadow_capture(%s): expected pinned_gen > 0, got %ld\n",
				label, pinned_gen);
		return 1;
	}

	for (i = 0; i < nbufs; i++) {
		gen_before[i] = probe_copy_buffer_images(buf_ids[i], pre_data[i], NULL);
		if (gen_before[i] >= pinned_gen) {
			CriticalIORelease();
			fprintf(stderr,
					"pre_section_shadow_capture(%s): buf %d already at gen %ld >= pinned_gen %ld\n",
					label, buf_ids[i], gen_before[i], pinned_gen);
			return 1;
		}
	}

	if (exec_sql(conn, sql) != 0) {
		CriticalIORelease();
		return 1;
	}

	for (i = 0; i < nbufs; i++) {
		long		gen_after = probe_copy_buffer_images(buf_ids[i], post_data, post_shadow);

		if (memcmp(post_data, pre_data[i], BLCKSZ) == 0)
			continue;

		mutated++;
		if (gen_after != pinned_gen) {
			CriticalIORelease();
			fprintf(stderr,
					"pre_section_shadow_capture(%s): buf %d expected gen=%ld after mutation, got %ld (gen_before=%ld)\n",
					label, buf_ids[i], pinned_gen, gen_after, gen_before[i]);
			return 1;
		}
		if (memcmp(post_shadow, pre_data[i], BLCKSZ) != 0) {
			int			off;

			for (off = 0; off < BLCKSZ; off++) {
				if (post_shadow[off] != pre_data[i][off])
					break;
			}
			CriticalIORelease();
			fprintf(stderr,
					"pre_section_shadow_capture(%s): buf %d shadow mismatch at offset %d (pre=0x%02x shadow=0x%02x post=0x%02x)\n",
					label, buf_ids[i], off, pre_data[i][off], post_shadow[off], post_data[off]);
			return 1;
		}
		if (!probe_verify_advance_shadow_crc(buf_ids[i], pinned_gen)) {
			CriticalIORelease();
			fprintf(stderr,
					"pre_section_shadow_capture(%s): buf %d AdvanceBufferIO produced invalid checksum on shadowed page\n",
					label, buf_ids[i]);
			return 1;
		}
	}

	if (mutated == 0) {
		CriticalIORelease();
		fprintf(stderr, "pre_section_shadow_capture(%s): no buffer of %s mutated\n",
				label, relname);
		return 1;
	}

	rel_gen = CriticalIORelease();
	if (rel_gen != pinned_gen) {
		fprintf(stderr, "pre_section_shadow_capture(%s): release gen mismatch %ld != %ld\n",
				label, rel_gen, pinned_gen);
		return 1;
	}

	if (in_tx && exec_sql(conn, "commit") != 0)
		return 1;

	return 0;
}

/*
 * Case 6: Pre-section buffer mutations must shadow the unmodified pre-image
 * before mutating bufHdr->data (issue #34).
 */
static int
case_pre_section_shadow_capture(const char *datadir)
{
	char		vars[4096];
	OpaqueWConn conn;
	int			bump_seq = 1;
	int			rc = 0;

	if (snprintf(vars, sizeof(vars),
				 "datadir=%s;allow_anonymous=true;disable_crc=FALSE;"
				 "stdlog=FALSE;waittime=3000;synctimeout=5000;transcareful=false;",
				 datadir) >= (int) sizeof(vars)) {
		fprintf(stderr, "datadir too long\n");
		return 1;
	}
	if (!initweaverbackend(vars)) {
		fprintf(stderr, "initweaverbackend failed for %s\n", datadir);
		return 1;
	}

	conn = WCreateConnection("", "", "template1");
	if (conn == NULL || !WIsValidConnection(conn)) {
		fprintf(stderr, "pre_section_shadow_capture: cannot connect\n");
		return 1;
	}

	if (exec_sql(conn, "set XactCommitType to 'FAST_DURABLE'") != 0 ||
		exec_sql(conn, "create table cio_bump (id int4)") != 0 ||
		exec_sql(conn, "create table cio_shadow_t (id int4, val varchar(32))") != 0 ||
		exec_sql(conn, "create index cio_shadow_idx on cio_shadow_t (id)") != 0 ||
		exec_sql(conn, "create sequence cio_shadow_seq") != 0 ||
		exec_sql(conn, "insert into cio_shadow_t values (1, 'a')") != 0 ||
		exec_sql(conn, "insert into cio_shadow_t values (2, 'b')") != 0 ||
		exec_sql(conn, "insert into cio_shadow_t values (3, 'c')") != 0 ||
		exec_sql(conn, "select count(*) from cio_shadow_t") != 0 ||
		exec_sql(conn, "select nextval('cio_shadow_seq')") != 0) {
		WDestroyConnection(conn);
		return 1;
	}

	/* 1. heap_mark4update */
	if (verify_shadow_capture(conn, &bump_seq, "cio_shadow_t",
							  "select id from cio_shadow_t where id = 1 for update",
							  true, "heap_mark4update") != 0)
		rc = 1;

	/* 2. heap_update */
	if (rc == 0 &&
		verify_shadow_capture(conn, &bump_seq, "cio_shadow_t",
							  "update cio_shadow_t set val = 'updated' where id = 2",
							  true, "heap_update") != 0)
		rc = 1;

	/* 3. heap_delete */
	if (rc == 0 &&
		verify_shadow_capture(conn, &bump_seq, "cio_shadow_t",
							  "delete from cio_shadow_t where id = 3",
							  true, "heap_delete") != 0)
		rc = 1;

	/* 4. Sequence nextval */
	if (rc == 0 &&
		verify_shadow_capture(conn, &bump_seq, "cio_shadow_seq",
							  "select nextval('cio_shadow_seq')",
							  true, "sequence_nextval") != 0)
		rc = 1;

	/* 5. Catalog in-place update (setRelhasindexInplace on weaver_class) */
	if (rc == 0) {
		if (exec_sql(conn, "set XactCommitType to 'FAST_DURABLE'") != 0 ||
			exec_sql(conn, "create table cio_idx_t (id int4)") != 0 ||
			exec_sql(conn, "insert into cio_idx_t values (1)") != 0 ||
			exec_sql(conn, "select count(*) from weaver_class") != 0) {
			rc = 1;
		} else if (verify_shadow_capture(conn, &bump_seq, "weaver_class",
										 "create index cio_idx_t_id on cio_idx_t (id)",
										 false, "setRelhasindexInplace") != 0) {
			rc = 1;
		}
	}

	WDestroyConnection(conn);
	return rc;
}

typedef struct {
	char value[256];
	int got;
} ScalarXfer;

static int
scalar_out_transfer(void *userenv, int varType, void *varAdd, int varSize)
{
	ScalarXfer *s = (ScalarXfer *) userenv;

	if (varType == METANAMETYPE || varSize < 0 || varAdd == NULL)
		return (varSize > 0) ? varSize : 0;

	if (!s->got) {
		size_t n = (size_t) varSize;
		if (n >= sizeof(s->value))
			n = sizeof(s->value) - 1;
		memcpy(s->value, varAdd, n);
		s->value[n] = '\0';
		s->got = 1;
	}
	return varSize;
}

static int
query_scalar(OpaqueWConn conn, const char *sql, char *out, size_t outsz)
{
	OpaquePreparedStatement plan;
	ScalarXfer xfer;
	long rc;

	memset(&xfer, 0, sizeof(xfer));
	if (WBegin(conn, 0) != 0) {
		WRollback(conn);
		return 1;
	}
	plan = WPrepareStatement(conn, sql);
	if (plan == NULL) {
		WRollback(conn);
		return 1;
	}
	WOutputTransfer(plan, 1, VARCHARTYPE, &xfer, scalar_out_transfer);
	rc = WExec(plan);
	if (rc != 0 || WGetErrorCode(conn) != 0) {
		WDestroyPreparedStatement(plan);
		WRollback(conn);
		return 1;
	}
	for (;;) {
		rc = WFetch(plan);
		if (rc == 4)
			break;
		if (rc != 0 || WGetErrorCode(conn) != 0) {
			WDestroyPreparedStatement(plan);
			WRollback(conn);
			return 1;
		}
	}
	WDestroyPreparedStatement(plan);
	if (WCommit(conn) != 0)
		return 1;
	if (!xfer.got)
		return 1;
	snprintf(out, outsz, "%s", xfer.value);
	return 0;
}

static int
expect_sql_fail(OpaqueWConn conn, const char *sql)
{
	if (WStreamExec(conn, sql) == 0 && WGetErrorCode(conn) == 0) {
		fprintf(stderr, "expected SQL to fail but succeeded: %s\n", sql);
		return 1;
	}
	WRollback(conn);
	return 0;
}

/*
 * Case 7 (issue #36): First insert into an empty unique index invokes
 * _bt_wait_unique() -> _bt_search(..., BT_WRITE) -> _bt_tryroot() at depth 0.
 */
static int
case_btree_empty_unique_root(const char *datadir)
{
	OpaqueWConn conn;
	char sql[512];
	char out[64];
	int i;

	if (init_engine(datadir, "trace_index=true;waittime=50;synctimeout=50;transcareful=true;buffers=64;") != 0)
		return 1;

	conn = WCreateConnection("", "", "template1");
	if (conn == NULL || !WIsValidConnection(conn))
		return 1;

	if (exec_sql(conn, "create table cio_uniq_t (id int4, val varchar(64))") != 0 ||
		exec_sql(conn, "create unique index cio_uniq_t_idx on cio_uniq_t (id)") != 0) {
		WDestroyConnection(conn);
		return 1;
	}

	for (i = 1; i <= 200; i++) {
		snprintf(sql, sizeof(sql),
				 "insert into cio_uniq_t (id, val) values (%d, 'v%04d')", i, i);
		if (exec_sql(conn, sql) != 0) {
			WDestroyConnection(conn);
			return 1;
		}
	}

	if (expect_sql_fail(conn, "insert into cio_uniq_t (id, val) values (1, 'dup')") != 0) {
		WDestroyConnection(conn);
		return 1;
	}

	if (query_scalar(conn, "select count(*) from cio_uniq_t", out, sizeof(out)) != 0 ||
		strcmp(out, "200") != 0) {
		fprintf(stderr, "btree_empty_unique_root: expected count 200, got '%s'\n", out);
		WDestroyConnection(conn);
		return 1;
	}

	if (query_scalar(conn, "select id from cio_uniq_t where id = 150", out, sizeof(out)) != 0 ||
		strcmp(out, "150") != 0) {
		fprintf(stderr, "btree_empty_unique_root: expected id 150, got '%s'\n", out);
		WDestroyConnection(conn);
		return 1;
	}

	WDestroyConnection(conn);
	return 0;
}

/*
 * Case 8 (issue #36): btbuild() with fastindexbuild=false calls _bt_doinsert()
 * at depth 0 under a small buffer pool (buffers=64).
 */
static int
case_btree_slow_build_small_pool(const char *datadir)
{
	OpaqueWConn conn;
	char sql[512];
	char out[64];
	char pad[96];
	int i;

	memset(pad, 'x', sizeof(pad) - 1);
	pad[sizeof(pad) - 1] = '\0';

	if (init_engine(datadir, "trace_index=true;fastindexbuild=false;waittime=50;synctimeout=50;transcareful=true;buffers=64;") != 0)
		return 1;

	conn = WCreateConnection("", "", "template1");
	if (conn == NULL || !WIsValidConnection(conn))
		return 1;

	if (exec_sql(conn, "create table cio_build_t (id int4, k varchar(128))") != 0) {
		WDestroyConnection(conn);
		return 1;
	}

	for (i = 1; i <= 300; i++) {
		snprintf(sql, sizeof(sql),
				 "insert into cio_build_t (id, k) values (%d, 'k%04d_%s')", i, i, pad);
		if (exec_sql(conn, sql) != 0) {
			WDestroyConnection(conn);
			return 1;
		}
	}

	if (exec_sql(conn, "create unique index cio_build_t_idx on cio_build_t (k)") != 0) {
		WDestroyConnection(conn);
		return 1;
	}

	snprintf(sql, sizeof(sql),
			 "insert into cio_build_t (id, k) values (999, 'k%04d_%s')", 150, pad);
	if (expect_sql_fail(conn, sql) != 0) {
		WDestroyConnection(conn);
		return 1;
	}

	snprintf(sql, sizeof(sql),
			 "select id from cio_build_t where k = 'k%04d_%s'", 275, pad);
	if (query_scalar(conn, sql, out, sizeof(out)) != 0 || strcmp(out, "275") != 0) {
		fprintf(stderr, "btree_slow_build_small_pool: expected id 275, got '%s'\n", out);
		WDestroyConnection(conn);
		return 1;
	}

	WDestroyConnection(conn);
	return 0;
}

/*
 * Case 9 (issue #36): Deferred btree index (_bt_processqueue at depth 0)
 * inserting 300 wide keys in one transaction under a small buffer pool (buffers=64).
 */
static int
case_btree_deferred_queue_small_pool(const char *datadir)
{
	OpaqueWConn conn;
	char sql[512];
	char out[64];
	char pad[96];
	int i;

	memset(pad, 'q', sizeof(pad) - 1);
	pad[sizeof(pad) - 1] = '\0';

	if (init_engine(datadir, "trace_index=true;waittime=50;synctimeout=50;transcareful=true;buffers=64;") != 0)
		return 1;

	conn = WCreateConnection("", "", "template1");
	if (conn == NULL || !WIsValidConnection(conn))
		return 1;

	if (exec_sql(conn, "create table cio_def_t (id int4, k varchar(128))") != 0 ||
		exec_sql(conn, "create unique index cio_def_t_idx on cio_def_t (k) with (deferred)") != 0) {
		WDestroyConnection(conn);
		return 1;
	}

	if (exec_sql(conn, "begin") != 0) {
		WDestroyConnection(conn);
		return 1;
	}
	for (i = 1; i <= 300; i++) {
		snprintf(sql, sizeof(sql),
				 "insert into cio_def_t (id, k) values (%d, 'd%04d_%s')", i, i, pad);
		if (exec_sql(conn, sql) != 0) {
			WDestroyConnection(conn);
			return 1;
		}
	}
	if (exec_sql(conn, "commit") != 0) {
		WDestroyConnection(conn);
		return 1;
	}

	snprintf(sql, sizeof(sql),
			 "insert into cio_def_t (id, k) values (999, 'd%04d_%s')", 42, pad);
	if (expect_sql_fail(conn, sql) != 0) {
		WDestroyConnection(conn);
		return 1;
	}

	snprintf(sql, sizeof(sql),
			 "select id from cio_def_t where k = 'd%04d_%s'", 250, pad);
	if (query_scalar(conn, sql, out, sizeof(out)) != 0 || strcmp(out, "250") != 0) {
		fprintf(stderr, "btree_deferred_queue_small_pool: expected id 250, got '%s'\n", out);
		WDestroyConnection(conn);
		return 1;
	}

	WDestroyConnection(conn);
	return 0;
}

/*
 * Case 10 (issue #36): Delete a middle range of keys from a multi-leaf B-tree,
 * vacuum, then exercise _bt_reap() (3-page unlink) and _bt_fixroot() at depth 0.
 */
static int
case_btree_reap_unlink(const char *datadir)
{
	OpaqueWConn conn;
	char sql[512];
	char out[64];
	char pad[160];
	unsigned long dbid;
	int i;

	memset(pad, 'r', sizeof(pad) - 1);
	pad[sizeof(pad) - 1] = '\0';

	if (init_engine(datadir, "trace_index=true;waittime=50;synctimeout=50;transcareful=true;buffers=64;") != 0)
		return 1;

	conn = WCreateConnection("", "", "template1");
	if (conn == NULL || !WIsValidConnection(conn))
		return 1;

	if (query_scalar(conn, "select oid from weaver_database where datname = 'template1'",
					 out, sizeof(out)) != 0) {
		fprintf(stderr, "btree_reap_unlink: failed to lookup template1 oid\n");
		WDestroyConnection(conn);
		return 1;
	}
	dbid = strtoul(out, NULL, 10);

	if (exec_sql(conn, "create table cio_reap_t (id int4, k varchar(200))") != 0 ||
		exec_sql(conn, "create unique index cio_reap_t_idx on cio_reap_t (k)") != 0) {
		WDestroyConnection(conn);
		return 1;
	}

	for (i = 1; i <= 240; i++) {
		snprintf(sql, sizeof(sql),
				 "insert into cio_reap_t (id, k) values (%d, 'r%04d_%s')", i, i, pad);
		if (exec_sql(conn, sql) != 0) {
			WDestroyConnection(conn);
			return 1;
		}
	}

	if (exec_sql(conn, "delete from cio_reap_t where id >= 40 and id <= 200") != 0 ||
		exec_sql(conn, "vacuum cio_reap_t") != 0) {
		WDestroyConnection(conn);
		return 1;
	}

	if (test_btree_reap_empty_leaf("template1", dbid, "cio_reap_t_idx") != 0) {
		WDestroyConnection(conn);
		return 1;
	}

	if (test_btree_fixroot_level("template1", dbid, "cio_reap_t_idx") != 0) {
		WDestroyConnection(conn);
		return 1;
	}

	if (query_scalar(conn, "select count(*) from cio_reap_t", out, sizeof(out)) != 0 ||
		strcmp(out, "79") != 0) {
		fprintf(stderr, "btree_reap_unlink: expected count 79, got '%s'\n", out);
		WDestroyConnection(conn);
		return 1;
	}

	snprintf(sql, sizeof(sql),
			 "select id from cio_reap_t where k = 'r%04d_%s'", 220, pad);
	if (query_scalar(conn, sql, out, sizeof(out)) != 0 || strcmp(out, "220") != 0) {
		fprintf(stderr, "btree_reap_unlink: expected id 220, got '%s'\n", out);
		WDestroyConnection(conn);
		return 1;
	}

	snprintf(sql, sizeof(sql),
			 "select id from cio_reap_t where k = 'r%04d_%s'", 10, pad);
	if (query_scalar(conn, sql, out, sizeof(out)) != 0 || strcmp(out, "10") != 0) {
		fprintf(stderr, "btree_reap_unlink: expected id 10, got '%s'\n", out);
		WDestroyConnection(conn);
		return 1;
	}

	WDestroyConnection(conn);
	return 0;
}

/*
 * Case 11 (issue #35): lazy_respan_blobs with an indexed table holding
 * multi-segment blobs under a small buffer pool (buffers=64).
 */
static int
case_lazy_respan_blobs_small_pool(const char *datadir)
{
	OpaqueWConn conn;
	char *sql;
	char payload[10240];
	char before_ctid[64];
	char after_ctid[64];
	char out[64];
	int i;
	int moved = 0;

	memset(payload, 'B', sizeof(payload) - 1);
	payload[sizeof(payload) - 1] = '\0';

	if (init_engine(datadir, "trace_index=true;waittime=50;synctimeout=50;transcareful=true;buffers=64;blobsegments=2048;") != 0)
		return 1;

	conn = WCreateConnection("", "", "template1");
	if (conn == NULL || !WIsValidConnection(conn))
		return 1;

	if (exec_sql(conn, "create table cio_blob_t (id int4, data blob)") != 0 ||
		exec_sql(conn, "create unique index cio_blob_t_idx on cio_blob_t (id)") != 0) {
		WDestroyConnection(conn);
		return 1;
	}

	sql = (char *) malloc(sizeof(payload) + 256);
	if (sql == NULL) {
		WDestroyConnection(conn);
		return 1;
	}

	for (i = 1; i <= 30; i++) {
		snprintf(sql, sizeof(payload) + 256,
				 "insert into cio_blob_t (id, data) values (%d, '%s')", i, payload);
		if (exec_sql(conn, sql) != 0) {
			free(sql);
			WDestroyConnection(conn);
			return 1;
		}
	}
	free(sql);

	if (query_scalar(conn, "select ctid from cio_blob_t where id = 30",
					 before_ctid, sizeof(before_ctid)) != 0) {
		fprintf(stderr, "lazy_respan_blobs_small_pool: failed to read initial ctid\n");
		WDestroyConnection(conn);
		return 1;
	}

	if (exec_sql(conn, "set respan cio_blob_t") != 0) {
		WDestroyConnection(conn);
		return 1;
	}

	for (i = 0; i < 150; i++) {
		sleep_ms(100);
		if (query_scalar(conn, "select ctid from cio_blob_t where id = 30",
						 after_ctid, sizeof(after_ctid)) == 0 &&
			strcmp(before_ctid, after_ctid) != 0) {
			moved = 1;
			break;
		}
	}

	if (!moved) {
		fprintf(stderr, "lazy_respan_blobs_small_pool: row 30 did not respan (ctid stayed %s)\n",
				before_ctid);
		WDestroyConnection(conn);
		return 1;
	}

	if (query_scalar(conn, "select count(*) from cio_blob_t", out, sizeof(out)) != 0 ||
		strcmp(out, "30") != 0) {
		fprintf(stderr, "lazy_respan_blobs_small_pool: expected count 30, got '%s'\n", out);
		WDestroyConnection(conn);
		return 1;
	}

	for (i = 1; i <= 30; i++) {
		char q[128];
		char expect[32];

		snprintf(q, sizeof(q), "select id from cio_blob_t where id = %d", i);
		snprintf(expect, sizeof(expect), "%d", i);
		if (query_scalar(conn, q, out, sizeof(out)) != 0 || strcmp(out, expect) != 0) {
			fprintf(stderr, "lazy_respan_blobs_small_pool: index lookup failed for id=%d (got '%s')\n",
					i, out);
			WDestroyConnection(conn);
			return 1;
		}
	}

	if (expect_sql_fail(conn, "insert into cio_blob_t (id, data) values (15, 'dup')") != 0) {
		WDestroyConnection(conn);
		return 1;
	}

	WDestroyConnection(conn);
	return 0;
}

static int
format_vector_literal(char *buf, size_t bufsz, int dim, int seed)
{
	size_t pos = 0;
	int d;

	if (bufsz < 4)
		return 1;
	buf[pos++] = '[';
	for (d = 0; d < dim; d++) {
		int val = ((seed * 31 + d * 17) % 100) + 1;
		int n = snprintf(buf + pos, bufsz - pos, "%s%d", d == 0 ? "" : ",", val);
		if (n < 0 || (size_t) n >= bufsz - pos)
			return 1;
		pos += (size_t) n;
	}
	if (pos + 2 > bufsz)
		return 1;
	buf[pos++] = ']';
	buf[pos] = '\0';
	return 0;
}

/*
 * Case 12 (issue #37): pgvector HNSW build, on-disk insert, and vacuum
 * (including separate element/neighbor pages in MarkDeleted) under buffers=64.
 */
static int
case_pgvector_hnsw_small_pool(const char *datadir)
{
	OpaqueWConn conn;
	char *vec;
	char *sql;
	char out[64];
	int i;

	if (init_engine(datadir, "trace_index=true;waittime=50;synctimeout=50;transcareful=true;buffers=64;") != 0)
		return 1;

	conn = WCreateConnection("", "", "template1");
	if (conn == NULL || !WIsValidConnection(conn))
		return 1;

	vec = (char *) malloc(16384);
	sql = (char *) malloc(16896);
	if (vec == NULL || sql == NULL) {
		free(vec);
		free(sql);
		WDestroyConnection(conn);
		return 1;
	}

	if (exec_sql(conn, "create table cio_hnsw_t (id int4, emb vector)") != 0) {
		free(vec);
		free(sql);
		WDestroyConnection(conn);
		return 1;
	}

	for (i = 1; i <= 120; i++) {
		if (format_vector_literal(vec, 16384, 64, i) != 0) {
			free(vec);
			free(sql);
			WDestroyConnection(conn);
			return 1;
		}
		snprintf(sql, 16896, "insert into cio_hnsw_t (id, emb) values (%d, '%s')", i, vec);
		if (exec_sql(conn, sql) != 0) {
			free(vec);
			free(sql);
			WDestroyConnection(conn);
			return 1;
		}
	}

	if (exec_sql(conn, "create index cio_hnsw_t_idx on cio_hnsw_t using hnsw (emb vector_l2_ops) with (m = 16, ef_construction = 32)") != 0) {
		free(vec);
		free(sql);
		WDestroyConnection(conn);
		return 1;
	}

	for (i = 121; i <= 150; i++) {
		if (format_vector_literal(vec, 16384, 64, i) != 0) {
			free(vec);
			free(sql);
			WDestroyConnection(conn);
			return 1;
		}
		snprintf(sql, 16896, "insert into cio_hnsw_t (id, emb) values (%d, '%s')", i, vec);
		if (exec_sql(conn, sql) != 0) {
			free(vec);
			free(sql);
			WDestroyConnection(conn);
			return 1;
		}
	}

	if (exec_sql(conn, "delete from cio_hnsw_t where id <= 60") != 0 ||
		exec_sql(conn, "vacuum cio_hnsw_t") != 0) {
		free(vec);
		free(sql);
		WDestroyConnection(conn);
		return 1;
	}

	if (format_vector_literal(vec, 16384, 64, 140) != 0) {
		free(vec);
		free(sql);
		WDestroyConnection(conn);
		return 1;
	}
	snprintf(sql, 16896, "select id from cio_hnsw_t order by emb <-> '%s' limit 1", vec);
	if (query_scalar(conn, sql, out, sizeof(out)) != 0 || atoi(out) <= 60) {
		fprintf(stderr, "pgvector_hnsw_small_pool: expected live id > 60, got '%s'\n", out);
		free(vec);
		free(sql);
		WDestroyConnection(conn);
		return 1;
	}

	/*
	 * 1980-dim float4 vectors (~7928 bytes) force combinedSize > HNSW_MAX_SIZE
	 * so each element and its neighbor tuple reside on separate pages
	 * (nbuf != buf in MarkDeleted).
	 */
	if (exec_sql(conn, "create table cio_hnsw_sep (id int4, emb vector)") != 0) {
		free(vec);
		free(sql);
		WDestroyConnection(conn);
		return 1;
	}

	for (i = 1; i <= 8; i++) {
		if (format_vector_literal(vec, 16384, 1980, i) != 0) {
			free(vec);
			free(sql);
			WDestroyConnection(conn);
			return 1;
		}
		snprintf(sql, 16896, "insert into cio_hnsw_sep (id, emb) values (%d, '%s')", i, vec);
		if (exec_sql(conn, sql) != 0) {
			free(vec);
			free(sql);
			WDestroyConnection(conn);
			return 1;
		}
	}

	if (exec_sql(conn, "create index cio_hnsw_sep_idx on cio_hnsw_sep using hnsw (emb vector_l2_ops) with (m = 16, ef_construction = 32)") != 0 ||
		exec_sql(conn, "delete from cio_hnsw_sep where id <= 4") != 0 ||
		exec_sql(conn, "vacuum cio_hnsw_sep") != 0) {
		free(vec);
		free(sql);
		WDestroyConnection(conn);
		return 1;
	}

	if (format_vector_literal(vec, 16384, 1980, 7) != 0) {
		free(vec);
		free(sql);
		WDestroyConnection(conn);
		return 1;
	}
	snprintf(sql, 16896, "select id from cio_hnsw_sep order by emb <-> '%s' limit 1", vec);
	if (query_scalar(conn, sql, out, sizeof(out)) != 0 || atoi(out) <= 4) {
		fprintf(stderr, "pgvector_hnsw_small_pool: expected separate-page live id > 4, got '%s'\n", out);
		free(vec);
		free(sql);
		WDestroyConnection(conn);
		return 1;
	}

	free(vec);
	free(sql);
	WDestroyConnection(conn);
	return 0;
}

/*
 * Case 13 (issue #37): pgvector IVFFlat build with a single list spanning >64
 * pages (exceeding buffers=64), multi-page list headers, on-disk page append
 * inserts, and vacuum.
 */
static int
case_pgvector_ivfflat_small_pool(const char *datadir)
{
	OpaqueWConn conn;
	char vec[2048];
	char sql[2304];
	char out[64];
	int i;

	if (init_engine(datadir, "trace_index=true;waittime=50;synctimeout=50;transcareful=true;buffers=64;sortmem=16384;") != 0)
		return 1;

	conn = WCreateConnection("", "", "template1");
	if (conn == NULL || !WIsValidConnection(conn))
		return 1;

	if (exec_sql(conn, "create table cio_ivf_t (id int4, emb vector)") != 0) {
		WDestroyConnection(conn);
		return 1;
	}

	if (exec_sql(conn, "begin") != 0) {
		WDestroyConnection(conn);
		return 1;
	}
	for (i = 1; i <= 1050; i++) {
		if (format_vector_literal(vec, sizeof(vec), 128, i) != 0) {
			WDestroyConnection(conn);
			return 1;
		}
		snprintf(sql, sizeof(sql), "insert into cio_ivf_t (id, emb) values (%d, '%s')", i, vec);
		if (exec_sql(conn, sql) != 0) {
			WDestroyConnection(conn);
			return 1;
		}
	}
	if (exec_sql(conn, "commit") != 0) {
		WDestroyConnection(conn);
		return 1;
	}

	/* Single list spans >70 entry pages, exceeding the 64-buffer pool. */
	if (exec_sql(conn, "create index cio_ivf_t_idx on cio_ivf_t using ivfflat (emb vector_l2_ops) with (lists = 1)") != 0) {
		WDestroyConnection(conn);
		return 1;
	}

	/* On-disk inserts trigger ivfinsert.c list-chain walk and page append. */
	for (i = 1051; i <= 1080; i++) {
		if (format_vector_literal(vec, sizeof(vec), 128, i) != 0) {
			WDestroyConnection(conn);
			return 1;
		}
		snprintf(sql, sizeof(sql), "insert into cio_ivf_t (id, emb) values (%d, '%s')", i, vec);
		if (exec_sql(conn, sql) != 0) {
			WDestroyConnection(conn);
			return 1;
		}
	}

	if (exec_sql(conn, "delete from cio_ivf_t where id <= 200") != 0 ||
		exec_sql(conn, "vacuum cio_ivf_t") != 0) {
		WDestroyConnection(conn);
		return 1;
	}

	if (format_vector_literal(vec, sizeof(vec), 128, 900) != 0) {
		WDestroyConnection(conn);
		return 1;
	}
	snprintf(sql, sizeof(sql), "select id from cio_ivf_t order by emb <-> '%s' limit 1", vec);
	if (query_scalar(conn, sql, out, sizeof(out)) != 0 || atoi(out) <= 200) {
		fprintf(stderr, "pgvector_ivfflat_small_pool: expected live id > 200, got '%s'\n", out);
		WDestroyConnection(conn);
		return 1;
	}

	/* Multi-page CreateListPages with 100 list centers (~8 list pages). */
	if (exec_sql(conn, "create index cio_ivf_t_lists_idx on cio_ivf_t using ivfflat (emb vector_l2_ops) with (lists = 100)") != 0) {
		WDestroyConnection(conn);
		return 1;
	}

	WDestroyConnection(conn);
	return 0;
}

/*
 * Case 14 (issue #38): Multi-chunk write_pipeline_segment_blob streaming at
 * CriticalIO depth 0 under buffers=64.
 */
static int
case_pipeline_blob_writes_small_pool(const char *datadir)
{
	OpaqueWConn conn;
	char out[64];
	unsigned long dbid;

	if (init_engine(datadir, "trace_index=true;waittime=50;synctimeout=50;transcareful=true;buffers=64;blobsegments=1024;") != 0)
		return 1;

	conn = WCreateConnection("", "", "template1");
	if (conn == NULL || !WIsValidConnection(conn))
		return 1;

	if (query_scalar(conn, "select oid from weaver_database where datname = 'template1'",
					 out, sizeof(out)) != 0) {
		WDestroyConnection(conn);
		return 1;
	}
	dbid = strtoul(out, NULL, 10);

	if (exec_sql(conn, "create table cio_pipe_t (id int4, data blob)") != 0) {
		WDestroyConnection(conn);
		return 1;
	}

	if (test_pipeline_blob_writes("template1", dbid, "cio_pipe_t") != 0) {
		WDestroyConnection(conn);
		return 1;
	}

	WDestroyConnection(conn);
	return 0;
}

/*
 * Case 15 (issue #39): vacuum heap cleanup and tuple movement
 * (HEAP_MOVED_IN/HEAP_MOVED_OUT), plus weaver_class / weaver_attribute /
 * weaver_statistic stats updates.
 */
static int
case_full_vacuum_compaction_and_stats(const char *datadir)
{
	OpaqueWConn conn;
	char sql[512];
	char pad[280];
	char out[64];
	unsigned long dbid;
	int i;

	memset(pad, 'V', sizeof(pad) - 1);
	pad[sizeof(pad) - 1] = '\0';

	if (init_engine(datadir, "trace_index=true;waittime=50;synctimeout=50;transcareful=true;buffers=64;") != 0)
		return 1;

	conn = WCreateConnection("", "", "template1");
	if (conn == NULL || !WIsValidConnection(conn))
		return 1;

	if (query_scalar(conn, "select oid from weaver_database where datname = 'template1'",
					 out, sizeof(out)) != 0) {
		WDestroyConnection(conn);
		return 1;
	}
	dbid = strtoul(out, NULL, 10);

	if (exec_sql(conn, "create table cio_fvac_move (id int4, payload varchar(300))") != 0 ||
		exec_sql(conn, "create table cio_fvac_reap (id int4, payload varchar(300))") != 0) {
		WDestroyConnection(conn);
		return 1;
	}

	if (exec_sql(conn, "begin") != 0) {
		WDestroyConnection(conn);
		return 1;
	}
	for (i = 1; i <= 200; i++) {
		snprintf(sql, sizeof(sql),
				 "insert into cio_fvac_move (id, payload) values (%d, 'm%04d_%s')", i, i, pad);
		if (exec_sql(conn, sql) != 0) {
			WDestroyConnection(conn);
			return 1;
		}
	}
	for (i = 1; i <= 60; i++) {
		snprintf(sql, sizeof(sql),
				 "insert into cio_fvac_reap (id, payload) values (%d, 'r%04d_%s')", i, i, pad);
		if (exec_sql(conn, sql) != 0) {
			WDestroyConnection(conn);
			return 1;
		}
	}
	if (exec_sql(conn, "commit") != 0) {
		WDestroyConnection(conn);
		return 1;
	}

	/*
	 * Delete lower-page rows in cio_fvac_move so vc_repair_frag moves live
	 * rows from upper pages down into lower pages; delete trailing rows in
	 * cio_fvac_reap so vc_vacheap runs without fragmentation repair.
	 */
	if (exec_sql(conn, "delete from cio_fvac_move where id <= 150") != 0 ||
		exec_sql(conn, "delete from cio_fvac_reap where id > 30") != 0) {
		WDestroyConnection(conn);
		return 1;
	}

	if (test_full_vacuum_rel("template1", dbid, "cio_fvac_move") != 0 ||
		test_full_vacuum_rel("template1", dbid, "cio_fvac_reap") != 0) {
		WDestroyConnection(conn);
		return 1;
	}

	if (query_scalar(conn, "select count(*) from cio_fvac_move", out, sizeof(out)) != 0 ||
		strcmp(out, "50") != 0) {
		fprintf(stderr, "full_vacuum_compaction_and_stats: expected 50 in cio_fvac_move, got '%s'\n", out);
		WDestroyConnection(conn);
		return 1;
	}

	if (query_scalar(conn, "select count(*) from cio_fvac_reap", out, sizeof(out)) != 0 ||
		strcmp(out, "30") != 0) {
		fprintf(stderr, "full_vacuum_compaction_and_stats: expected 30 in cio_fvac_reap, got '%s'\n", out);
		WDestroyConnection(conn);
		return 1;
	}

	if (query_scalar(conn, "select reltuples from weaver_class where relname = 'cio_fvac_move'",
					 out, sizeof(out)) != 0 || strcmp(out, "50") != 0) {
		fprintf(stderr, "full_vacuum_compaction_and_stats: expected reltuples 50, got '%s'\n", out);
		WDestroyConnection(conn);
		return 1;
	}

	WDestroyConnection(conn);
	return 0;
}

/*
 * Case 16 (issue #40): CREATE SCHEMA (createschema), multi-parent INHERITS
 * (StoreCatalogInheritance -> weaver_ipl), and multi-page CLUSTER (rebuildheap)
 * under trace_index=true and buffers=64.
 */
static int
case_catalog_schema_inherit_cluster(const char *datadir)
{
	OpaqueWConn conn;
	char sql[512];
	char pad[240];
	char out[64];
	int i;

	memset(pad, 'C', sizeof(pad) - 1);
	pad[sizeof(pad) - 1] = '\0';

	if (init_engine(datadir, "trace_index=true;waittime=50;synctimeout=50;transcareful=true;buffers=64;") != 0)
		return 1;

	conn = WCreateConnection("", "", "template1");
	if (conn == NULL || !WIsValidConnection(conn))
		return 1;

	/* 1. createschema() in dbcommands.c */
	if (exec_sql(conn, "create schema cio_s1") != 0 ||
		exec_sql(conn, "create schema cio_s2") != 0) {
		WDestroyConnection(conn);
		return 1;
	}
	if (query_scalar(conn, "select count(*) from weaver_schema where schemaname = 'cio_s1' or schemaname = 'cio_s2'",
					 out, sizeof(out)) != 0 || strcmp(out, "2") != 0) {
		fprintf(stderr, "catalog_schema_inherit_cluster: expected 2 schemas, got '%s'\n", out);
		WDestroyConnection(conn);
		return 1;
	}

	/* 2. StoreCatalogInheritance() -> weaver_ipl in creatinh.c */
	if (exec_sql(conn, "create table cio_p1 (a int4)") != 0 ||
		exec_sql(conn, "create table cio_p2 (b int4)") != 0 ||
		exec_sql(conn, "create table cio_child (c int4) inherits (cio_p1, cio_p2)") != 0 ||
		exec_sql(conn, "create table cio_grandchild (d int4) inherits (cio_child)") != 0) {
		WDestroyConnection(conn);
		return 1;
	}
	if (query_scalar(conn, "select count(*) from weaver_ipl", out, sizeof(out)) != 0 ||
		atoi(out) < 5) {
		fprintf(stderr, "catalog_schema_inherit_cluster: expected >= 5 weaver_ipl rows, got '%s'\n", out);
		WDestroyConnection(conn);
		return 1;
	}

	/* 3. rebuildheap() in cluster.c across multiple heap pages */
	if (exec_sql(conn, "create table cio_clust_t (id int4, pad varchar(256))") != 0) {
		WDestroyConnection(conn);
		return 1;
	}
	if (exec_sql(conn, "begin") != 0) {
		WDestroyConnection(conn);
		return 1;
	}
	for (i = 200; i >= 1; i--) {
		snprintf(sql, sizeof(sql),
				 "insert into cio_clust_t (id, pad) values (%d, 'c%04d_%s')", i, i, pad);
		if (exec_sql(conn, sql) != 0) {
			WDestroyConnection(conn);
			return 1;
		}
	}
	if (exec_sql(conn, "commit") != 0 ||
		exec_sql(conn, "create index cio_clust_t_idx on cio_clust_t (id)") != 0 ||
		exec_sql(conn, "cluster cio_clust_t_idx on cio_clust_t") != 0) {
		WDestroyConnection(conn);
		return 1;
	}

	if (query_scalar(conn, "select count(*) from cio_clust_t", out, sizeof(out)) != 0 ||
		strcmp(out, "200") != 0) {
		fprintf(stderr, "catalog_schema_inherit_cluster: expected 200 clustered rows, got '%s'\n", out);
		WDestroyConnection(conn);
		return 1;
	}
	if (query_scalar(conn, "select id from cio_clust_t where id = 1", out, sizeof(out)) != 0 ||
		strcmp(out, "1") != 0) {
		fprintf(stderr, "catalog_schema_inherit_cluster: lookup after cluster failed (got '%s')\n", out);
		WDestroyConnection(conn);
		return 1;
	}

	WDestroyConnection(conn);
	return 0;
}

/*
 * Case 17: Verify AdvanceBufferIO waits for BM_WRITELOCK before shadowing
 * buf->data and takes the unlocked fast path when already shadowed.
 */
static int
case_advance_buffer_locking(const char *datadir)
{
	char		vars[4096];
	OpaqueWConn conn;
	int			buf_ids[MAX_PROBE_BUFS];
	int			nbufs;
	int			rc;

	if (snprintf(vars, sizeof(vars),
				 "datadir=%s;allow_anonymous=true;disable_crc=FALSE;"
				 "stdlog=FALSE;waittime=100;synctimeout=200;transcareful=true;",
				 datadir) >= (int) sizeof(vars)) {
		fprintf(stderr, "datadir too long\n");
		return 1;
	}
	if (!initweaverbackend(vars)) {
		fprintf(stderr, "initweaverbackend failed for %s\n", datadir);
		return 1;
	}

	conn = WCreateConnection("", "", "template1");
	if (conn == NULL || !WIsValidConnection(conn))
		return 1;

	if (exec_sql(conn, "create table cio_adv_t (id int4, val varchar(64))") != 0 ||
		exec_sql(conn, "insert into cio_adv_t values (1, 'hello')") != 0 ||
		exec_sql(conn, "select count(*) from cio_adv_t") != 0) {
		WDestroyConnection(conn);
		return 1;
	}

	nbufs = probe_list_buffers("cio_adv_t", buf_ids, MAX_PROBE_BUFS);
	if (nbufs <= 0) {
		fprintf(stderr, "advance_buffer_locking: no resident buffer for cio_adv_t\n");
		WDestroyConnection(conn);
		return 1;
	}

	rc = probe_test_advance_locking(buf_ids[0]);
	WDestroyConnection(conn);
	return rc;
}

/*
 * Case 18: a share-locked BufferGetBlock stays unfrozen, and the pre-image
 * is frozen when the backend takes a write lock.
 */
static int
case_software_cow_read_vs_write(const char *datadir)
{
	char		vars[4096];
	OpaqueWConn conn;
	char		out[64];
	unsigned long dbid;
	int			rc;

	if (snprintf(vars, sizeof(vars),
				 "datadir=%s;allow_anonymous=true;disable_crc=FALSE;"
				 "stdlog=FALSE;waittime=100;synctimeout=200;transcareful=false;",
				 datadir) >= (int) sizeof(vars)) {
		fprintf(stderr, "datadir too long\n");
		return 1;
	}
	if (!initweaverbackend(vars)) {
		fprintf(stderr, "initweaverbackend failed for %s\n", datadir);
		return 1;
	}

	conn = WCreateConnection("", "", "template1");
	if (conn == NULL || !WIsValidConnection(conn))
		return 1;

	if (exec_sql(conn, "set XactCommitType to 'FAST_DURABLE'") != 0 ||
		exec_sql(conn, "create table cio_bump (id int4)") != 0 ||
		exec_sql(conn, "create table cio_cow_t (id int4, val varchar(64))") != 0 ||
		exec_sql(conn, "insert into cio_cow_t values (1, 'cow')") != 0 ||
		exec_sql(conn, "insert into cio_cow_t values (2, 'cow2')") != 0 ||
		exec_sql(conn, "insert into cio_bump values (1)") != 0 ||
		exec_sql(conn, "insert into cio_bump values (2)") != 0 ||
		exec_sql(conn, "select count(*) from cio_cow_t") != 0) {
		WDestroyConnection(conn);
		return 1;
	}

	if (query_scalar(conn, "select oid from weaver_database where datname = 'template1'",
					 out, sizeof(out)) != 0) {
		WDestroyConnection(conn);
		return 1;
	}
	dbid = strtoul(out, NULL, 10);
	rc = probe_test_software_cow("template1", dbid, "cio_cow_t");
	WDestroyConnection(conn);
	return rc;
}

static int
case_flush_writelock_no_deadlock(const char *datadir)
{
	OpaqueWConn conn;
	char out[64];
	unsigned long dbid;
	int rc;

	if (init_engine(datadir, "waittime=2000;synctimeout=5000;transcareful=true;") != 0)
		return 1;

	conn = WCreateConnection("", "", "template1");
	if (conn == NULL || !WIsValidConnection(conn))
		return 1;

	if (exec_sql(conn, "create table cio_flush_t (id int4, val varchar(64))") != 0 ||
		exec_sql(conn, "insert into cio_flush_t values (1, 'init')") != 0) {
		WDestroyConnection(conn);
		return 1;
	}

	if (query_scalar(conn, "select oid from weaver_database where datname = 'template1'",
					 out, sizeof(out)) != 0) {
		WDestroyConnection(conn);
		return 1;
	}
	dbid = strtoul(out, NULL, 10);
	rc = probe_test_flush_writelock_no_deadlock("template1", dbid, "cio_flush_t");
	WDestroyConnection(conn);
	return rc;
}

typedef struct {
	int			worker_id;
	int			rows;
	int			rc;
} FlushWriterArgs;

static void *
flush_stress_writer(void *arg)
{
	FlushWriterArgs *w = (FlushWriterArgs *) arg;
	OpaqueWConn conn = WCreateConnection("", "", "template1");
	char		sql[256];
	int			i;

	if (conn == NULL || !WIsValidConnection(conn)) {
		w->rc = 1;
		return NULL;
	}

	for (i = 0; i < w->rows; i++) {
		int id = w->worker_id * 1000 + i;
		snprintf(sql, sizeof(sql),
				 "insert into cio_fstress values (%d, 'worker_%d_row_%d_padding_data_0123456789')",
				 id, w->worker_id, i);
		if (exec_sql(conn, sql) != 0) {
			w->rc = 1;
			break;
		}
		if ((i % 5) == 0) {
			snprintf(sql, sizeof(sql),
					 "update cio_fstress set val = 'updated_%d_%d' where id = %d",
					 w->worker_id, i, id);
			if (exec_sql(conn, sql) != 0) {
				w->rc = 1;
				break;
			}
		}
	}

	WDestroyConnection(conn);
	return NULL;
}

static void *
flush_stress_flusher(void *arg)
{
	volatile int *stop = (volatile int *) arg;
	void	   *env = CreateEnv(NULL);
	int			i = 0;

	SetEnv(env);
	while (!(*stop)) {
		FlushAllDirtyBuffers((i++ % 2) == 0);
		sleep_ms(2);
	}
	SetEnv(NULL);
	DestroyEnv(env);
	return NULL;
}

static int
case_flush_concurrent_writes_small_pool(const char *datadir)
{
	enum { NWORKERS = 4, ROWS_PER_WORKER = 40 };
	OpaqueWConn conn;
	pthread_t	wtids[NWORKERS];
	pthread_t	ftid;
	FlushWriterArgs wargs[NWORKERS];
	volatile int stop_flush = 0;
	char		out[64];
	int			i;
	int			expected = NWORKERS * ROWS_PER_WORKER;

	if (init_engine(datadir, "buffers=64;waittime=200;synctimeout=500;transcareful=false;") != 0)
		return 1;

	conn = WCreateConnection("", "", "template1");
	if (conn == NULL || !WIsValidConnection(conn))
		return 1;

	if (exec_sql(conn, "create table cio_fstress (id int4, val varchar(128))") != 0 ||
		exec_sql(conn, "create index cio_fstress_idx on cio_fstress (id)") != 0) {
		WDestroyConnection(conn);
		return 1;
	}

	if (pthread_create(&ftid, NULL, flush_stress_flusher, (void *) &stop_flush) != 0) {
		WDestroyConnection(conn);
		return 1;
	}

	for (i = 0; i < NWORKERS; i++) {
		wargs[i].worker_id = i + 1;
		wargs[i].rows = ROWS_PER_WORKER;
		wargs[i].rc = 0;
		if (pthread_create(&wtids[i], NULL, flush_stress_writer, &wargs[i]) != 0) {
			stop_flush = 1;
			pthread_join(ftid, NULL);
			WDestroyConnection(conn);
			return 1;
		}
	}

	for (i = 0; i < NWORKERS; i++)
		pthread_join(wtids[i], NULL);

	stop_flush = 1;
	pthread_join(ftid, NULL);

	for (i = 0; i < NWORKERS; i++) {
		if (wargs[i].rc != 0) {
			fprintf(stderr, "flush_concurrent_writes_small_pool: worker %d failed\n", i);
			WDestroyConnection(conn);
			return 1;
		}
	}

	if (query_scalar(conn, "select count(*) from cio_fstress", out, sizeof(out)) != 0 ||
		atoi(out) != expected) {
		fprintf(stderr, "flush_concurrent_writes_small_pool: expected %d rows, got %s\n",
				expected, out);
		WDestroyConnection(conn);
		return 1;
	}

	WDestroyConnection(conn);
	return 0;
}

static int
case_flush_shadow_recopy(const char *datadir)
{
	OpaqueWConn conn;
	void	   *env;

	/*
	 * Long waittime + synctimeout keeps the active cart on the same
	 * generation across a mid-cart FlushAllDirtyBuffers(true) and a
	 * follow-up write before commit.
	 */
	if (init_engine(datadir, "waittime=3000;synctimeout=5000;transcareful=true;") != 0)
		return 1;

	conn = WCreateConnection("", "", "template1");
	if (conn == NULL || !WIsValidConnection(conn))
		return 1;

	if (exec_sql(conn, "create table cio_recopy_t (id int4, val varchar(64))") != 0 ||
		exec_sql(conn, "begin") != 0 ||
		exec_sql(conn, "insert into cio_recopy_t values (1, 'MARKER_BEFORE_FLUSH_111')") != 0) {
		WDestroyConnection(conn);
		return 1;
	}

	/* Mid-cart flush on the active generation before commit. */
	env = CreateEnv(NULL);
	SetEnv(env);
	FlushAllDirtyBuffers(true);
	SetEnv(NULL);
	DestroyEnv(env);

	/*
	 * Second write to the same page in the same cart (still the same
	 * generation), then commit.  Because the mid-cart flush wrote directly
	 * from data without advancing bufHdr->generation to the cart generation,
	 * LogBuffers at commit time must copy data -> shadow so the shadow log
	 * captures both the pre-flush and post-flush writes.
	 */
	if (exec_sql(conn, "insert into cio_recopy_t values (2, 'MARKER_AFTER_FLUSH_222')") != 0 ||
		exec_sql(conn, "commit") != 0) {
		WDestroyConnection(conn);
		return 1;
	}

	if (!probe_verify_shadow_contains("cio_recopy_t", "MARKER_BEFORE_FLUSH_111") ||
		!probe_verify_shadow_contains("cio_recopy_t", "MARKER_AFTER_FLUSH_222")) {
		fprintf(stderr, "flush_shadow_recopy: shadow stale after mid-cart flush (missing expected markers)\n");
		WDestroyConnection(conn);
		return 1;
	}

	WDestroyConnection(conn);
	return 0;
}

int
main(int argc, char **argv)
{
	const char *datadir = NULL;
	const char *test_case = NULL;
	int i;
	int rc;

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "-D") == 0 && i + 1 < argc)
			datadir = argv[++i];
		else if (argv[i][0] != '-' && test_case == NULL)
			test_case = argv[i];
		else {
			fprintf(stderr, "usage: %s -D datadir <case>\n", argv[0]);
			return 2;
		}
	}

	if (datadir == NULL || test_case == NULL) {
		fprintf(stderr, "usage: %s -D datadir <case>\n", argv[0]);
		return 2;
	}

	/* Hard watchdog so a deadlock or buffer-exhaustion hang fails fast. */
	if (strncmp(test_case, "btree_", 6) == 0 ||
		strncmp(test_case, "lazy_respan_", 12) == 0 ||
		strncmp(test_case, "pgvector_", 9) == 0 ||
		strncmp(test_case, "pipeline_", 9) == 0 ||
		strncmp(test_case, "full_vacuum_", 12) == 0 ||
		strncmp(test_case, "catalog_", 8) == 0 ||
		strncmp(test_case, "flush_concurrent_", 17) == 0)
		alarm(60);
	else
		alarm(15);

	if (strcmp(test_case, "ready_waittime_zero") == 0)
		rc = case_ready_waittime_zero(datadir);
	else if (strcmp(test_case, "ready_unfriendly_signal") == 0)
		rc = case_ready_unfriendly_signal(datadir);
	else if (strcmp(test_case, "primed_preserves_state_and_signals") == 0)
		rc = case_primed_preserves_state_and_signals(datadir);
	else if (strcmp(test_case, "flush_while_waiting_cio") == 0)
		rc = case_flush_while_waiting_cio(datadir);
	else if (strcmp(test_case, "primed_synctimeout_zero") == 0)
		rc = case_primed_synctimeout_zero(datadir);
	else if (strcmp(test_case, "pre_section_shadow_capture") == 0)
		rc = case_pre_section_shadow_capture(datadir);
	else if (strcmp(test_case, "btree_empty_unique_root") == 0)
		rc = case_btree_empty_unique_root(datadir);
	else if (strcmp(test_case, "btree_slow_build_small_pool") == 0)
		rc = case_btree_slow_build_small_pool(datadir);
	else if (strcmp(test_case, "btree_deferred_queue_small_pool") == 0)
		rc = case_btree_deferred_queue_small_pool(datadir);
	else if (strcmp(test_case, "btree_reap_unlink") == 0)
		rc = case_btree_reap_unlink(datadir);
	else if (strcmp(test_case, "lazy_respan_blobs_small_pool") == 0)
		rc = case_lazy_respan_blobs_small_pool(datadir);
	else if (strcmp(test_case, "pgvector_hnsw_small_pool") == 0)
		rc = case_pgvector_hnsw_small_pool(datadir);
	else if (strcmp(test_case, "pgvector_ivfflat_small_pool") == 0)
		rc = case_pgvector_ivfflat_small_pool(datadir);
	else if (strcmp(test_case, "pipeline_blob_writes_small_pool") == 0)
		rc = case_pipeline_blob_writes_small_pool(datadir);
	else if (strcmp(test_case, "full_vacuum_compaction_and_stats") == 0)
		rc = case_full_vacuum_compaction_and_stats(datadir);
	else if (strcmp(test_case, "catalog_schema_inherit_cluster") == 0)
		rc = case_catalog_schema_inherit_cluster(datadir);
	else if (strcmp(test_case, "advance_buffer_locking") == 0)
		rc = case_advance_buffer_locking(datadir);
	else if (strcmp(test_case, "software_cow_read_vs_write") == 0)
		rc = case_software_cow_read_vs_write(datadir);
	else if (strcmp(test_case, "flush_writelock_no_deadlock") == 0)
		rc = case_flush_writelock_no_deadlock(datadir);
	else if (strcmp(test_case, "flush_concurrent_writes_small_pool") == 0)
		rc = case_flush_concurrent_writes_small_pool(datadir);
	else if (strcmp(test_case, "flush_shadow_recopy") == 0)
		rc = case_flush_shadow_recopy(datadir);
	else {
		fprintf(stderr, "unknown test case: %s\n", test_case);
		return 2;
	}

	if (rc == 0)
		quiet_wrapup();
	return rc;
}
