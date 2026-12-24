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
	else {
		fprintf(stderr, "unknown test case: %s\n", test_case);
		return 2;
	}

	if (rc == 0)
		quiet_wrapup();
	return rc;
}
