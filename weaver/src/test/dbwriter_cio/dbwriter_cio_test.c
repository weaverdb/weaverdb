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

	/* 4. Lazy vacuum heap cleanup on a table with settled hint bits */
	if (rc == 0) {
		if (exec_sql(conn, "set XactCommitType to 'FAST_DURABLE'") != 0 ||
			exec_sql(conn, "create table cio_vac_t (id int4, val varchar(32))") != 0 ||
			exec_sql(conn, "create index cio_vac_idx on cio_vac_t (id)") != 0 ||
			exec_sql(conn, "insert into cio_vac_t values (1, 'keep')") != 0 ||
			exec_sql(conn, "insert into cio_vac_t values (2, 'drop')") != 0 ||
			exec_sql(conn, "delete from cio_vac_t where id = 2") != 0 ||
			bump_write_group(conn, &bump_seq) != 0 ||
			exec_sql(conn, "select count(*) from cio_vac_t") != 0) {
			rc = 1;
		} else if (verify_shadow_capture(conn, &bump_seq, "cio_vac_t",
										 "vacuum cio_vac_t",
										 false, "lazy_vacuum_heap") != 0) {
			rc = 1;
		}
	}

	/* 5. Sequence nextval */
	if (rc == 0 &&
		verify_shadow_capture(conn, &bump_seq, "cio_shadow_seq",
							  "select nextval('cio_shadow_seq')",
							  true, "sequence_nextval") != 0)
		rc = 1;

	/* 6. Catalog in-place update (setRelhasindexInplace on weaver_class) */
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

	/* Hard watchdog so a deadlock fails fast instead of hanging CI. */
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
	else {
		fprintf(stderr, "unknown test case: %s\n", test_case);
		return 2;
	}

	if (rc == 0)
		quiet_wrapup();
	return rc;
}
