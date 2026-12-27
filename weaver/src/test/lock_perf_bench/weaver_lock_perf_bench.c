/*-------------------------------------------------------------------------
 *
 * weaver_lock_perf_bench.c
 *    Performance benchmark evaluating all operations modified by recent
 *    locking and CriticalIO fixes (#15, #24, #28, #29, #42-#49).
 *
 * Links only public libweaver.so symbols (WeaverInterface.h, connectionutil.h)
 * so the exact same source compiles and runs identically against baseline
 * commits and HEAD.
 *
 * Usage:
 *   weaver_lock_perf_bench -D <datadir> [-b <buffers>] [-m main|careful|scale]
 *
 * Outputs machine-readable CSV lines:
 *   BENCH,<case>,<buffers>,<threads>,<ops>,<elapsed_ms>,<ops_per_sec>
 *
 *-------------------------------------------------------------------------
 */

#ifndef BLCKSZ
#define BLCKSZ 8192
#endif
#ifndef LIB_EXTERN
#define LIB_EXTERN
#endif

#include <ctype.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "WeaverInterface.h"
#include "connectionutil.h"

static double
now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static int
exec_sql(OpaqueWConn conn, const char *sql)
{
    if (WStreamExec(conn, sql) != 0 || WGetErrorCode(conn) != 0) {
        const char *text = WGetErrorText(conn);
        fprintf(stderr, "SQL failed (%ld): %s -- %.120s\n",
                WGetErrorCode(conn),
                (text && text[0]) ? text : "unknown error",
                sql);
        WRollback(conn);
        return 1;
    }
    return 0;
}

typedef struct {
    char buf[128];
    int got;
} ScalarOut;

static int
scalar_out_cb(void *userenv, int varType, void *varAdd, int varSize)
{
    ScalarOut *s = (ScalarOut *)userenv;
    if (varType == METANAMETYPE || varAdd == NULL || varSize < 0)
        return varSize > 0 ? varSize : 0;
    if (!s->got) {
        size_t n = (size_t)varSize;
        if (n >= sizeof(s->buf)) n = sizeof(s->buf) - 1;
        memcpy(s->buf, varAdd, n);
        s->buf[n] = '\0';
        s->got = 1;
    }
    return varSize;
}

static int
query_scalar(OpaqueWConn conn, const char *sql, char *out, size_t cap)
{
    OpaquePreparedStatement stmt;
    ScalarOut so;
    memset(&so, 0, sizeof(so));

    if (WBegin(conn, 0) != 0) return 1;
    stmt = WPrepareStatement(conn, sql);
    if (!stmt) { WRollback(conn); return 1; }
    WOutputTransfer(stmt, 1, VARCHARTYPE, &so, scalar_out_cb);
    if (WExec(stmt) != 0 || WGetErrorCode(conn) != 0) {
        WDestroyPreparedStatement(stmt);
        WRollback(conn);
        return 1;
    }
    while (WFetch(stmt) == 0) {}
    WDestroyPreparedStatement(stmt);
    if (WCommit(conn) != 0) return 1;
    if (!so.got) return 1;
    snprintf(out, cap, "%s", so.buf);
    return 0;
}

/* Prepared-statement transfer callbacks */
static int
int4_in_cb(void *userenv, int varType, void *varAdd, int varSize)
{
    int32_t *val = (int32_t *)userenv;
    (void)varType;
    if (varSize == NULL_CHECK_OP || varSize == CLOSE_OP)
        return 0;
    if (varSize == LENGTH_QUERY_OP)
        return 4;
    if (varAdd != NULL)
        memcpy(varAdd, val, 4);
    return 4;
}

typedef struct {
    const char *ptr;
    int len;
} StrParam;

static int
str_in_cb(void *userenv, int varType, void *varAdd, int varSize)
{
    StrParam *sp = (StrParam *)userenv;
    (void)varType;
    if (varSize == NULL_CHECK_OP || varSize == CLOSE_OP)
        return 0;
    if (varSize == LENGTH_QUERY_OP)
        return sp->len;
    if (varAdd != NULL) {
        int n = sp->len < varSize ? sp->len : varSize;
        if (n > 0)
            memcpy(varAdd, sp->ptr, (size_t)n);
        return n;
    }
    return sp->len;
}

static int
sink_out_cb(void *userenv, int varType, void *varAdd, int varSize)
{
    long *count = (long *)userenv;
    (void)varType;
    (void)varAdd;
    if (varType != METANAMETYPE && count != NULL)
        (*count)++;
    return varSize > 0 ? varSize : 0;
}

static int
format_vector(char *buf, size_t cap, int dims, int seed)
{
    size_t pos = 0;
    int d;
    if (cap < 4) return 1;
    buf[pos++] = '[';
    for (d = 0; d < dims; d++) {
        uint32_t h = (uint32_t)(seed * 2654435761u + d * 40503u);
        h ^= h >> 13;
        h *= 0x5bd1e995u;
        h ^= h >> 15;
        float v = ((float)(h & 0xFFFFu) / 32768.0f) - 1.0f;
        int n = snprintf(buf + pos, cap - pos, "%s%.4f", d == 0 ? "" : ",", v);
        if (n < 0 || (size_t)n >= cap - pos - 2)
            return 1;
        pos += (size_t)n;
    }
    buf[pos++] = ']';
    buf[pos] = '\0';
    return 0;
}

static void
emit_result(const char *name, int buffers, int threads, long ops, double ms)
{
    double ops_sec = ms > 0.0 ? ((double)ops * 1000.0 / ms) : 0.0;
    printf("BENCH,%s,%d,%d,%ld,%.3f,%.2f\n", name, buffers, threads, ops, ms, ops_sec);
    fflush(stdout);
}

static int
init_engine(const char *datadir, int buffers, int careful, int waittime, int synctimeout)
{
    char vars[4096];
    if (snprintf(vars, sizeof(vars),
                 "datadir=%s;allow_anonymous=true;disable_crc=FALSE;"
                 "stdlog=FALSE;buffers=%d;waittime=%d;synctimeout=%d;"
                 "transcareful=%s;sortmem=16384;blobsegments=2048;",
                 datadir, buffers, waittime, synctimeout,
                 careful ? "true" : "false") >= (int)sizeof(vars)) {
        fprintf(stderr, "datadir too long\n");
        return 1;
    }
    if (!initweaverbackend(vars)) {
        fprintf(stderr, "initweaverbackend failed for %s\n", datadir);
        return 1;
    }
    return 0;
}

/*
 * Advance DBWriter past generation 1 so we are in steady-state operation
 * (pinned_generation > 0) before starting any timed benchmark.
 */
static int
warmup_past_gen1(OpaqueWConn conn)
{
    if (exec_sql(conn, "create table bench_warmup (id int4)") != 0) return 1;
    for (int i = 1; i <= 5; i++) {
        char sql[128];
        snprintf(sql, sizeof(sql), "insert into bench_warmup (id) values (%d)", i);
        if (exec_sql(conn, sql) != 0) return 1;
    }
    usleep(80000);
    if (exec_sql(conn, "insert into bench_warmup (id) values (100)") != 0) return 1;
    usleep(80000);
    return 0;
}

static void
quiet_shutdown(void)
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

/* =========================================================================
 * 1. Heap + B-Tree Bulk INSERT (single txn, prepared stmt)
 * 2. Heap + B-Tree UPDATE (single txn, prepared stmt)
 * 3. Heap SELECT ... FOR UPDATE (heap_mark4update, single txn, prepared stmt)
 * 4. Heap DELETE + VACUUM (vacuumlazy + btbulkdelete + BufferPrivateCheck)
 * 5. B-Tree CREATE INDEX (nbtsort + _bt_wrtbuf)
 * ========================================================================= */
static int
bench_heap_btree_suite(OpaqueWConn conn, int buffers)
{
    const int N_INS = 20000;
    const int N_UPD = 10000;
    const int N_FUP = 10000;
    const int N_IDX = 20000;
    int32_t id = 0, val = 0;
    char pad[120];
    StrParam sp;
    OpaquePreparedStatement stmt;
    double t0, t1;

    memset(pad, 'x', sizeof(pad) - 1);
    pad[sizeof(pad) - 1] = '\0';
    sp.ptr = pad;
    sp.len = (int)strlen(pad);

    if (exec_sql(conn, "create table bt_t (id int4, val int4, payload varchar(128))") != 0 ||
        exec_sql(conn, "create unique index bt_t_id_idx on bt_t (id)") != 0)
        return 1;

    /* 1. Bulk INSERT with B-Tree index */
    if (WBegin(conn, 0) != 0) return 1;
    stmt = WPrepareStatement(conn, "insert into bt_t (id, val, payload) values ($id, $val, $pad)");
    if (!stmt) return 1;
    WBindTransfer(stmt, "id", INT4TYPE, &id, int4_in_cb);
    WBindTransfer(stmt, "val", INT4TYPE, &val, int4_in_cb);
    WBindTransfer(stmt, "pad", VARCHARTYPE, &sp, str_in_cb);

    t0 = now_ms();
    for (int i = 1; i <= N_INS; i++) {
        id = (int32_t)(((uint32_t)i * 2654435761u) & 0x7FFFFFFFu);
        val = i;
        if (WExec(stmt) != 0 || WGetErrorCode(conn) != 0) {
            fprintf(stderr, "bt insert failed at %d: %s\n", i, WGetErrorText(conn));
            return 1;
        }
    }
    if (WCommit(conn) != 0) return 1;
    t1 = now_ms();
    WDestroyPreparedStatement(stmt);
    emit_result("heap_btree_bulk_insert", buffers, 1, N_INS, t1 - t0);

    usleep(30000);

    /* 2. Indexed UPDATE (heap_update + B-tree insert + shadow capture) */
    if (WBegin(conn, 0) != 0) return 1;
    stmt = WPrepareStatement(conn, "update bt_t set val = $val where id = $id");
    if (!stmt) return 1;
    WBindTransfer(stmt, "val", INT4TYPE, &val, int4_in_cb);
    WBindTransfer(stmt, "id", INT4TYPE, &id, int4_in_cb);

    t0 = now_ms();
    for (int i = 1; i <= N_UPD; i++) {
        id = (int32_t)(((uint32_t)i * 2654435761u) & 0x7FFFFFFFu);
        val = i + 100000;
        if (WExec(stmt) != 0 || WGetErrorCode(conn) != 0) {
            fprintf(stderr, "bt update failed at %d: %s\n", i, WGetErrorText(conn));
            return 1;
        }
    }
    if (WCommit(conn) != 0) return 1;
    t1 = now_ms();
    WDestroyPreparedStatement(stmt);
    emit_result("heap_btree_update", buffers, 1, N_UPD, t1 - t0);

    usleep(30000);

    /* 3. SELECT ... FOR UPDATE (heap_mark4update pre-section shadow capture) */
    if (WBegin(conn, 0) != 0) return 1;
    stmt = WPrepareStatement(conn, "select val from bt_t where id = $id for update");
    if (!stmt) return 1;
    WBindTransfer(stmt, "id", INT4TYPE, &id, int4_in_cb);
    long sink = 0;
    WOutputTransfer(stmt, 1, INT4TYPE, &sink, sink_out_cb);

    t0 = now_ms();
    for (int i = 1; i <= N_FUP; i++) {
        id = (int32_t)(((uint32_t)i * 2654435761u) & 0x7FFFFFFFu);
        if (WExec(stmt) != 0 || WGetErrorCode(conn) != 0) {
            fprintf(stderr, "for update failed at %d: %s\n", i, WGetErrorText(conn));
            return 1;
        }
        while (WFetch(stmt) == 0) {}
    }
    if (WCommit(conn) != 0) return 1;
    t1 = now_ms();
    WDestroyPreparedStatement(stmt);
    emit_result("heap_btree_for_update", buffers, 1, N_FUP, t1 - t0);

    usleep(30000);

    /* 4. DELETE 50% + VACUUM (heap_delete + vacuumlazy + btbulkdelete) */
    t0 = now_ms();
    if (exec_sql(conn, "delete from bt_t where val <= 110000 and val > 100000") != 0) return 1;
    if (exec_sql(conn, "vacuum bt_t") != 0) return 1;
    t1 = now_ms();
    emit_result("heap_btree_delete_vacuum", buffers, 1, N_UPD, t1 - t0);

    /* 5. B-Tree CREATE INDEX on 20,000 rows */
    if (exec_sql(conn, "create table bt_build_t (id int4, k int4, payload varchar(64))") != 0)
        return 1;
    if (WBegin(conn, 0) != 0) return 1;
    stmt = WPrepareStatement(conn, "insert into bt_build_t (id, k, payload) values ($id, $val, $pad)");
    if (!stmt) return 1;
    sp.len = 48;
    WBindTransfer(stmt, "id", INT4TYPE, &id, int4_in_cb);
    WBindTransfer(stmt, "val", INT4TYPE, &val, int4_in_cb);
    WBindTransfer(stmt, "pad", VARCHARTYPE, &sp, str_in_cb);
    for (int i = 1; i <= N_IDX; i++) {
        id = i;
        val = (int32_t)(((uint32_t)i * 2654435761u) & 0x7FFFFFFFu);
        if (WExec(stmt) != 0) return 1;
    }
    if (WCommit(conn) != 0) return 1;
    WDestroyPreparedStatement(stmt);
    usleep(30000);

    t0 = now_ms();
    if (exec_sql(conn, "create index bt_build_k_idx on bt_build_t (k)") != 0) return 1;
    t1 = now_ms();
    emit_result("btree_create_index", buffers, 1, N_IDX, t1 - t0);

    return 0;
}

/* =========================================================================
 * 6. HASH index build + incremental inserts (#24, #46)
 * ========================================================================= */
static int
bench_hash_index(OpaqueWConn conn, int buffers)
{
    const int N_BASE = 5000;
    const int N_INS = 3000;
    int32_t id = 0, val = 0;
    OpaquePreparedStatement stmt;
    double t0, t1;

    if (exec_sql(conn, "create table hash_t (id int4, val int4)") != 0) return 1;
    if (WBegin(conn, 0) != 0) return 1;
    stmt = WPrepareStatement(conn, "insert into hash_t (id, val) values ($id, $val)");
    if (!stmt) return 1;
    WBindTransfer(stmt, "id", INT4TYPE, &id, int4_in_cb);
    WBindTransfer(stmt, "val", INT4TYPE, &val, int4_in_cb);
    for (int i = 1; i <= N_BASE; i++) {
        id = i;
        val = i * 7;
        if (WExec(stmt) != 0) return 1;
    }
    if (WCommit(conn) != 0) return 1;
    WDestroyPreparedStatement(stmt);
    usleep(30000);

    t0 = now_ms();
    if (exec_sql(conn, "create index hash_t_idx on hash_t using hash (id)") != 0) return 1;
    if (WBegin(conn, 0) != 0) return 1;
    stmt = WPrepareStatement(conn, "insert into hash_t (id, val) values ($id, $val)");
    if (!stmt) return 1;
    WBindTransfer(stmt, "id", INT4TYPE, &id, int4_in_cb);
    WBindTransfer(stmt, "val", INT4TYPE, &val, int4_in_cb);
    for (int i = N_BASE + 1; i <= N_BASE + N_INS; i++) {
        id = i;
        val = i * 7;
        if (WExec(stmt) != 0) return 1;
    }
    if (WCommit(conn) != 0) return 1;
    t1 = now_ms();
    WDestroyPreparedStatement(stmt);
    emit_result("hash_index_build_insert", buffers, 1, N_BASE + N_INS, t1 - t0);
    return 0;
}

/* =========================================================================
 * 7 & 8. Sequence nextval() single-thread and 4-thread contention (#46, #49)
 * ========================================================================= */
typedef struct {
    int tid;
    int ops;
    int rc;
} SeqWorkerArgs;

static void *
seq_worker(void *arg)
{
    SeqWorkerArgs *w = (SeqWorkerArgs *)arg;
    OpaqueWConn conn = WCreateConnection("", "", "template1");
    OpaquePreparedStatement stmt;
    long sink = 0;

    if (!conn || !WIsValidConnection(conn)) {
        w->rc = 1;
        return NULL;
    }
    if (WBegin(conn, 0) != 0) {
        w->rc = 1;
        WDestroyConnection(conn);
        return NULL;
    }
    stmt = WPrepareStatement(conn, "select nextval('bench_seq')");
    if (!stmt) {
        w->rc = 1;
        WRollback(conn);
        WDestroyConnection(conn);
        return NULL;
    }
    WOutputTransfer(stmt, 1, LONGTYPE, &sink, sink_out_cb);

    for (int i = 0; i < w->ops; i++) {
        if (WExec(stmt) != 0 || WGetErrorCode(conn) != 0) {
            fprintf(stderr, "seq worker %d failed at %d: %s\n", w->tid, i, WGetErrorText(conn));
            w->rc = 1;
            break;
        }
        while (WFetch(stmt) == 0) {}
    }
    WDestroyPreparedStatement(stmt);
    if (w->rc == 0 && WCommit(conn) != 0) w->rc = 1;
    WDestroyConnection(conn);
    return NULL;
}

static int
bench_sequences(OpaqueWConn conn, int buffers)
{
    const int N_1T = 20000;
    const int N_4T_PER = 5000;
    double t0, t1;

    if (exec_sql(conn, "create sequence bench_seq") != 0) return 1;
    usleep(30000);

    {
        SeqWorkerArgs w = {0, N_1T, 0};
        t0 = now_ms();
        seq_worker(&w);
        t1 = now_ms();
        if (w.rc != 0) return 1;
        emit_result("sequence_nextval_1t", buffers, 1, N_1T, t1 - t0);
    }

    usleep(30000);

    {
        pthread_t th[4];
        SeqWorkerArgs args[4];
        t0 = now_ms();
        for (int i = 0; i < 4; i++) {
            args[i].tid = i;
            args[i].ops = N_4T_PER;
            args[i].rc = 0;
            pthread_create(&th[i], NULL, seq_worker, &args[i]);
        }
        for (int i = 0; i < 4; i++) {
            pthread_join(th[i], NULL);
            if (args[i].rc != 0) return 1;
        }
        t1 = now_ms();
        emit_result("sequence_nextval_4t", buffers, 4, 4L * N_4T_PER, t1 - t0);
    }
    return 0;
}

/* =========================================================================
 * 9. Concurrent 4-thread DML (INSERT + UPDATE on shared B-Tree table)
 * ========================================================================= */
typedef struct {
    int tid;
    int n_ins;
    int n_upd;
    int batch;
    int rc;
} ConcDmlArgs;

static void *
conc_dml_worker(void *arg)
{
    ConcDmlArgs *w = (ConcDmlArgs *)arg;
    OpaqueWConn conn = WCreateConnection("", "", "template1");
    int32_t id = 0, val = 0;
    char pad[64];
    StrParam sp;
    OpaquePreparedStatement ins_stmt, upd_stmt;

    memset(pad, 'd', sizeof(pad) - 1);
    pad[sizeof(pad) - 1] = '\0';
    sp.ptr = pad;
    sp.len = 48;

    if (!conn || !WIsValidConnection(conn)) {
        w->rc = 1;
        return NULL;
    }

    int base = w->tid * 100000;
    for (int off = 0; off < w->n_ins; off += w->batch) {
        int end = off + w->batch;
        if (end > w->n_ins) end = w->n_ins;
        if (WBegin(conn, 0) != 0) { w->rc = 1; break; }
        ins_stmt = WPrepareStatement(conn, "insert into conc_t (id, val, payload) values ($id, $val, $pad)");
        if (!ins_stmt) { w->rc = 1; WRollback(conn); break; }
        WBindTransfer(ins_stmt, "id", INT4TYPE, &id, int4_in_cb);
        WBindTransfer(ins_stmt, "val", INT4TYPE, &val, int4_in_cb);
        WBindTransfer(ins_stmt, "pad", VARCHARTYPE, &sp, str_in_cb);
        for (int i = off; i < end; i++) {
            id = base + i + 1;
            val = i;
            if (WExec(ins_stmt) != 0 || WGetErrorCode(conn) != 0) {
                fprintf(stderr, "conc ins t%d fail: %s\n", w->tid, WGetErrorText(conn));
                w->rc = 1;
                break;
            }
        }
        WDestroyPreparedStatement(ins_stmt);
        if (w->rc != 0) { WRollback(conn); break; }
        if (WCommit(conn) != 0) { w->rc = 1; break; }
    }

    if (w->rc == 0) {
        for (int off = 0; off < w->n_upd; off += w->batch) {
            int end = off + w->batch;
            if (end > w->n_upd) end = w->n_upd;
            if (WBegin(conn, 0) != 0) { w->rc = 1; break; }
            upd_stmt = WPrepareStatement(conn, "update conc_t set val = $val where id = $id");
            if (!upd_stmt) { w->rc = 1; WRollback(conn); break; }
            WBindTransfer(upd_stmt, "val", INT4TYPE, &val, int4_in_cb);
            WBindTransfer(upd_stmt, "id", INT4TYPE, &id, int4_in_cb);
            for (int i = off; i < end; i++) {
                id = base + i + 1;
                val = i + 50000;
                if (WExec(upd_stmt) != 0 || WGetErrorCode(conn) != 0) {
                    fprintf(stderr, "conc upd t%d fail: %s\n", w->tid, WGetErrorText(conn));
                    w->rc = 1;
                    break;
                }
            }
            WDestroyPreparedStatement(upd_stmt);
            if (w->rc != 0) { WRollback(conn); break; }
            if (WCommit(conn) != 0) { w->rc = 1; break; }
        }
    }

    WDestroyConnection(conn);
    return NULL;
}

static int
bench_concurrent_dml(OpaqueWConn conn, int buffers)
{
    const int N_INS = 2000;
    const int N_UPD = 1000;
    pthread_t th[4];
    ConcDmlArgs args[4];
    double t0, t1;

    if (exec_sql(conn, "create table conc_t (id int4, val int4, payload varchar(64))") != 0 ||
        exec_sql(conn, "create unique index conc_t_idx on conc_t (id)") != 0)
        return 1;
    usleep(30000);

    t0 = now_ms();
    for (int i = 0; i < 4; i++) {
        args[i].tid = i;
        args[i].n_ins = N_INS;
        args[i].n_upd = N_UPD;
        args[i].batch = 50;
        args[i].rc = 0;
        pthread_create(&th[i], NULL, conc_dml_worker, &args[i]);
    }
    for (int i = 0; i < 4; i++) {
        pthread_join(th[i], NULL);
        if (args[i].rc != 0) return 1;
    }
    t1 = now_ms();
    emit_result("concurrent_dml_4t", buffers, 4, 4L * (N_INS + N_UPD), t1 - t0);
    return 0;
}

/* =========================================================================
 * 10. Careful autocommit 4-thread (DBWriter CheckWriteGroupState + cioHolds)
 * ========================================================================= */
typedef struct {
    int tid;
    int ops;
    int rc;
} AutoCommitArgs;

static void *
autocommit_worker(void *arg)
{
    AutoCommitArgs *w = (AutoCommitArgs *)arg;
    OpaqueWConn conn = WCreateConnection("", "", "template1");
    int32_t id = 0;
    if (!conn || !WIsValidConnection(conn)) { w->rc = 1; return NULL; }

    for (int i = 0; i < w->ops; i++) {
        if (WBegin(conn, 0) != 0) { w->rc = 1; break; }
        OpaquePreparedStatement stmt = WPrepareStatement(conn, "insert into ac_t (id) values ($id)");
        if (!stmt) { w->rc = 1; WRollback(conn); break; }
        id = w->tid * 10000 + i + 1;
        WBindTransfer(stmt, "id", INT4TYPE, &id, int4_in_cb);
        if (WExec(stmt) != 0 || WGetErrorCode(conn) != 0) {
            fprintf(stderr, "ac t%d fail: %s\n", w->tid, WGetErrorText(conn));
            w->rc = 1;
            WDestroyPreparedStatement(stmt);
            WRollback(conn);
            break;
        }
        WDestroyPreparedStatement(stmt);
        if (WCommit(conn) != 0) { w->rc = 1; break; }
    }
    WDestroyConnection(conn);
    return NULL;
}

static int
bench_autocommit_careful(OpaqueWConn conn, int buffers)
{
    const int OPS_PER = 100;
    pthread_t th[4];
    AutoCommitArgs args[4];
    double t0, t1;

    if (exec_sql(conn, "create table ac_t (id int4)") != 0 ||
        exec_sql(conn, "create unique index ac_t_idx on ac_t (id)") != 0)
        return 1;

    t0 = now_ms();
    for (int i = 0; i < 4; i++) {
        args[i].tid = i;
        args[i].ops = OPS_PER;
        args[i].rc = 0;
        pthread_create(&th[i], NULL, autocommit_worker, &args[i]);
    }
    for (int i = 0; i < 4; i++) {
        pthread_join(th[i], NULL);
        if (args[i].rc != 0) return 1;
    }
    t1 = now_ms();
    emit_result("autocommit_careful_4t", buffers, 4, 4L * OPS_PER, t1 - t0);
    return 0;
}

/* =========================================================================
 * 11 & 12. pgvector HNSW and IVFFlat (#24, #46, #48)
 * ========================================================================= */
static int
bench_pgvector_hnsw(OpaqueWConn conn, int buffers)
{
    const int N_BUILD = 400;
    const int N_INC = 150;
    const int DIMS = 64;
    char vec[2048];
    char sql[2304];
    double t0, t1;

    if (exec_sql(conn, "create table vec_hnsw (id int4, emb vector)") != 0) return 1;
    if (exec_sql(conn, "begin") != 0) return 1;
    for (int i = 1; i <= N_BUILD; i++) {
        format_vector(vec, sizeof(vec), DIMS, i);
        snprintf(sql, sizeof(sql), "insert into vec_hnsw (id, emb) values (%d, '%s')", i, vec);
        if (exec_sql(conn, sql) != 0) return 1;
    }
    if (exec_sql(conn, "commit") != 0) return 1;
    usleep(30000);

    t0 = now_ms();
    if (exec_sql(conn, "create index vec_hnsw_idx on vec_hnsw using hnsw (emb vector_l2_ops) with (m = 16, ef_construction = 32)") != 0)
        return 1;
    t1 = now_ms();
    emit_result("pgvector_hnsw_build", buffers, 1, N_BUILD, t1 - t0);

    usleep(30000);

    t0 = now_ms();
    if (exec_sql(conn, "begin") != 0) return 1;
    for (int i = N_BUILD + 1; i <= N_BUILD + N_INC; i++) {
        format_vector(vec, sizeof(vec), DIMS, i);
        snprintf(sql, sizeof(sql), "insert into vec_hnsw (id, emb) values (%d, '%s')", i, vec);
        if (exec_sql(conn, sql) != 0) return 1;
    }
    if (exec_sql(conn, "commit") != 0) return 1;
    t1 = now_ms();
    emit_result("pgvector_hnsw_insert", buffers, 1, N_INC, t1 - t0);

    usleep(30000);

    t0 = now_ms();
    if (exec_sql(conn, "delete from vec_hnsw where id <= 200") != 0) return 1;
    if (exec_sql(conn, "vacuum vec_hnsw") != 0) return 1;
    t1 = now_ms();
    emit_result("pgvector_hnsw_vacuum", buffers, 1, 200, t1 - t0);

    return 0;
}

static int
bench_pgvector_ivfflat(OpaqueWConn conn, int buffers)
{
    const int N_BUILD = 2000;
    const int N_INC = 500;
    const int DIMS = 64;
    char vec[2048];
    char sql[2304];
    double t0, t1;

    if (exec_sql(conn, "create table vec_ivf (id int4, emb vector)") != 0) return 1;
    if (exec_sql(conn, "begin") != 0) return 1;
    for (int i = 1; i <= N_BUILD; i++) {
        format_vector(vec, sizeof(vec), DIMS, i + 10000);
        snprintf(sql, sizeof(sql), "insert into vec_ivf (id, emb) values (%d, '%s')", i, vec);
        if (exec_sql(conn, sql) != 0) return 1;
    }
    if (exec_sql(conn, "commit") != 0) return 1;
    usleep(30000);

    t0 = now_ms();
    if (exec_sql(conn, "create index vec_ivf_idx on vec_ivf using ivfflat (emb vector_l2_ops) with (lists = 16)") != 0)
        return 1;
    t1 = now_ms();
    emit_result("pgvector_ivfflat_build", buffers, 1, N_BUILD, t1 - t0);

    usleep(30000);

    t0 = now_ms();
    if (exec_sql(conn, "begin") != 0) return 1;
    for (int i = N_BUILD + 1; i <= N_BUILD + N_INC; i++) {
        format_vector(vec, sizeof(vec), DIMS, i + 10000);
        snprintf(sql, sizeof(sql), "insert into vec_ivf (id, emb) values (%d, '%s')", i, vec);
        if (exec_sql(conn, sql) != 0) return 1;
    }
    if (exec_sql(conn, "commit") != 0) return 1;
    t1 = now_ms();
    emit_result("pgvector_ivfflat_insert", buffers, 1, N_INC, t1 - t0);

    usleep(30000);

    t0 = now_ms();
    if (exec_sql(conn, "delete from vec_ivf where id <= 500") != 0) return 1;
    if (exec_sql(conn, "vacuum vec_ivf") != 0) return 1;
    t1 = now_ms();
    emit_result("pgvector_ivfflat_vacuum", buffers, 1, 500, t1 - t0);

    return 0;
}

/* =========================================================================
 * 13. Multi-segment BLOB inserts + lazy_respan_blobs (#47, #48)
 * ========================================================================= */
static int
bench_blobs_and_respan(OpaqueWConn conn, int buffers)
{
    const int N_BLOBS = 120;
    const int BLOB_LEN = 20000;
    char *payload = malloc((size_t)BLOB_LEN + 1);
    char *sql = malloc((size_t)BLOB_LEN + 256);
    char before_ctid[64], after_ctid[64];
    double t0, t1;

    if (!payload || !sql) { free(payload); free(sql); return 1; }
    for (int i = 0; i < BLOB_LEN; i++)
        payload[i] = (char)('A' + (i % 26));
    payload[BLOB_LEN] = '\0';

    if (exec_sql(conn, "create table blob_t (id int4, data blob)") != 0 ||
        exec_sql(conn, "create unique index blob_t_idx on blob_t (id)") != 0) {
        free(payload); free(sql); return 1;
    }
    usleep(30000);

    t0 = now_ms();
    if (exec_sql(conn, "begin") != 0) { free(payload); free(sql); return 1; }
    for (int i = 1; i <= N_BLOBS; i++) {
        snprintf(sql, (size_t)BLOB_LEN + 256,
                 "insert into blob_t (id, data) values (%d, '%s')", i, payload);
        if (exec_sql(conn, sql) != 0) { free(payload); free(sql); return 1; }
    }
    if (exec_sql(conn, "commit") != 0) { free(payload); free(sql); return 1; }
    t1 = now_ms();
    emit_result("blob_multiseg_insert", buffers, 1, N_BLOBS, t1 - t0);

    usleep(30000);

    if (query_scalar(conn, "select ctid from blob_t where id = 120", before_ctid, sizeof(before_ctid)) != 0) {
        free(payload); free(sql); return 1;
    }

    t0 = now_ms();
    if (exec_sql(conn, "set respan blob_t") != 0) { free(payload); free(sql); return 1; }
    int moved = 0;
    for (int p = 0; p < 3000; p++) {
        usleep(5000);
        if (query_scalar(conn, "select ctid from blob_t where id = 120", after_ctid, sizeof(after_ctid)) == 0 &&
            strcmp(before_ctid, after_ctid) != 0) {
            moved = 1;
            break;
        }
    }
    t1 = now_ms();
    if (!moved) {
        fprintf(stderr, "blob_lazy_respan: timed out waiting for respan\n");
        free(payload); free(sql); return 1;
    }
    emit_result("blob_lazy_respan", buffers, 1, N_BLOBS, t1 - t0);

    free(payload);
    free(sql);
    return 0;
}

/* =========================================================================
 * 14. CLUSTER (rebuildheap per-tuple CriticalIO) + DDL burst (#15, #48)
 * ========================================================================= */
static int
bench_cluster_and_ddl_split(OpaqueWConn conn, int buffers, int do_cluster, int do_ddl)
{
    const int N_CLUST = 8000;
    const int N_DDL = 15;
    int32_t id = 0;
    char pad[120];
    StrParam sp;
    OpaquePreparedStatement stmt;
    char sql[256];
    double t0, t1;

    memset(pad, 'c', sizeof(pad) - 1);
    pad[sizeof(pad) - 1] = '\0';
    sp.ptr = pad;
    sp.len = 96;

    if (do_cluster) {
        if (exec_sql(conn, "create table clust_t (id int4, pad varchar(128))") != 0) return 1;
        if (WBegin(conn, 0) != 0) return 1;
        stmt = WPrepareStatement(conn, "insert into clust_t (id, pad) values ($id, $pad)");
        if (!stmt) return 1;
        WBindTransfer(stmt, "id", INT4TYPE, &id, int4_in_cb);
        WBindTransfer(stmt, "pad", VARCHARTYPE, &sp, str_in_cb);
        for (int i = N_CLUST; i >= 1; i--) {
            id = i;
            if (WExec(stmt) != 0) return 1;
        }
        if (WCommit(conn) != 0) return 1;
        WDestroyPreparedStatement(stmt);
        if (exec_sql(conn, "create index clust_t_idx on clust_t (id)") != 0) return 1;
        usleep(30000);

        t0 = now_ms();
        if (exec_sql(conn, "cluster clust_t_idx on clust_t") != 0) return 1;
        t1 = now_ms();
        emit_result("cluster_rebuildheap", buffers, 1, N_CLUST, t1 - t0);
    }

    if (do_ddl) {
        if (exec_sql(conn, "create table ddl_p1 (a int4)") != 0 ||
            exec_sql(conn, "create table ddl_p2 (b int4)") != 0)
            return 1;
        usleep(30000);

        t0 = now_ms();
        for (int i = 0; i < N_DDL; i++) {
            snprintf(sql, sizeof(sql), "create table ddl_c_%d (c int4) inherits (ddl_p1, ddl_p2)", i);
            if (exec_sql(conn, sql) != 0) return 1;
            snprintf(sql, sizeof(sql), "alter table ddl_c_%d rename to ddl_r_%d", i, i);
            if (exec_sql(conn, sql) != 0) return 1;
            snprintf(sql, sizeof(sql), "drop table ddl_r_%d", i);
            if (exec_sql(conn, sql) != 0) return 1;
        }
        t1 = now_ms();
        emit_result("ddl_inherits_rename_drop", buffers, 1, N_DDL * 3, t1 - t0);
    }
    return 0;
}

/* =========================================================================
 * 15. Control: Read-only 4-thread indexed point SELECTs (#49 fast-path)
 * ========================================================================= */
typedef struct {
    int tid;
    int ops;
    int max_id;
    int rc;
} ReadWorkerArgs;

static void *
read_worker(void *arg)
{
    ReadWorkerArgs *w = (ReadWorkerArgs *)arg;
    OpaqueWConn conn = WCreateConnection("", "", "template1");
    int32_t id = 0;
    long sink = 0;
    OpaquePreparedStatement stmt;

    if (!conn || !WIsValidConnection(conn)) { w->rc = 1; return NULL; }
    if (WBegin(conn, 0) != 0) { w->rc = 1; WDestroyConnection(conn); return NULL; }
    stmt = WPrepareStatement(conn, "select id from bt_build_t where k = $id");
    if (!stmt) { w->rc = 1; WRollback(conn); WDestroyConnection(conn); return NULL; }
    WBindTransfer(stmt, "id", INT4TYPE, &id, int4_in_cb);
    WOutputTransfer(stmt, 1, INT4TYPE, &sink, sink_out_cb);

    for (int i = 0; i < w->ops; i++) {
        int idx = ((w->tid * 3989 + i * 7) % w->max_id) + 1;
        id = (int32_t)(((uint32_t)idx * 2654435761u) & 0x7FFFFFFFu);
        if (WExec(stmt) != 0 || WGetErrorCode(conn) != 0) {
            w->rc = 1;
            break;
        }
        while (WFetch(stmt) == 0) {}
    }
    WDestroyPreparedStatement(stmt);
    if (w->rc == 0 && WCommit(conn) != 0) w->rc = 1;
    WDestroyConnection(conn);
    return NULL;
}

static int
bench_readonly_select(int buffers)
{
    const int OPS_PER = 4000;
    pthread_t th[4];
    ReadWorkerArgs args[4];
    double t0, t1;

    t0 = now_ms();
    for (int i = 0; i < 4; i++) {
        args[i].tid = i;
        args[i].ops = OPS_PER;
        args[i].max_id = 20000;
        args[i].rc = 0;
        pthread_create(&th[i], NULL, read_worker, &args[i]);
    }
    for (int i = 0; i < 4; i++) {
        pthread_join(th[i], NULL);
        if (args[i].rc != 0) return 1;
    }
    t1 = now_ms();
    emit_result("readonly_select_4t", buffers, 4, 4L * OPS_PER, t1 - t0);
    return 0;
}

/* =========================================================================
 * 16. Connection create / simple query / destroy lifecycle (#28, #29)
 * ========================================================================= */
typedef struct {
    int tid;
    int ops;
    int rc;
} ConnWorkerArgs;

static void *
conn_worker(void *arg)
{
    ConnWorkerArgs *w = (ConnWorkerArgs *)arg;
    for (int i = 0; i < w->ops; i++) {
        OpaqueWConn conn = WCreateConnection("", "", "template1");
        if (!conn || !WIsValidConnection(conn)) {
            w->rc = 1;
            return NULL;
        }
        if (WBegin(conn, 0) != 0) { w->rc = 1; WDestroyConnection(conn); return NULL; }
        OpaquePreparedStatement stmt = WPrepareStatement(conn, "select 1");
        if (!stmt) { w->rc = 1; WRollback(conn); WDestroyConnection(conn); return NULL; }
        long sink = 0;
        WOutputTransfer(stmt, 1, INT4TYPE, &sink, sink_out_cb);
        if (WExec(stmt) != 0) { w->rc = 1; }
        while (w->rc == 0 && WFetch(stmt) == 0) {}
        WDestroyPreparedStatement(stmt);
        WCommit(conn);
        WDestroyConnection(conn);
        if (w->rc != 0) return NULL;
    }
    return NULL;
}

static int
bench_conn_lifecycle(int buffers)
{
    const int OPS_PER = 60;
    pthread_t th[4];
    ConnWorkerArgs args[4];
    double t0, t1;

    t0 = now_ms();
    for (int i = 0; i < 4; i++) {
        args[i].tid = i;
        args[i].ops = OPS_PER;
        args[i].rc = 0;
        pthread_create(&th[i], NULL, conn_worker, &args[i]);
    }
    for (int i = 0; i < 4; i++) {
        pthread_join(th[i], NULL);
        if (args[i].rc != 0) return 1;
    }
    t1 = now_ms();
    emit_result("conn_lifecycle_4t", buffers, 4, 4L * OPS_PER, t1 - t0);
    return 0;
}

int
main(int argc, char **argv)
{
    const char *datadir = NULL;
    const char *mode = "main";
    int buffers = 2048;
    int i;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-D") == 0 && i + 1 < argc) {
            datadir = argv[++i];
        } else if (strcmp(argv[i], "-b") == 0 && i + 1 < argc) {
            buffers = atoi(argv[++i]);
        } else if (strcmp(argv[i], "-m") == 0 && i + 1 < argc) {
            mode = argv[++i];
        }
    }
    if (!datadir) {
        fprintf(stderr, "Usage: %s -D <datadir> [-b <buffers>] [-m main|careful|scale]\n", argv[0]);
        return 2;
    }

    int careful = (strcmp(mode, "careful") == 0) ? 1 : 0;
    int waittime = careful ? 5 : 10;
    int synctimeout = careful ? 20 : 50;

    if (init_engine(datadir, buffers, careful, waittime, synctimeout) != 0)
        return 1;

    OpaqueWConn conn = WCreateConnection("", "", "template1");
    if (!conn || !WIsValidConnection(conn)) {
        fprintf(stderr, "Failed to connect to template1\n");
        quiet_shutdown();
        return 1;
    }

    int rc = 0;
    if (warmup_past_gen1(conn) != 0) {
        rc = 1;
    } else if (strcmp(mode, "careful") == 0) {
        rc = bench_autocommit_careful(conn, buffers);
    } else if (strcmp(mode, "concurrent") == 0) {
        rc = bench_concurrent_dml(conn, buffers);
    } else if (strcmp(mode, "cluster") == 0) {
        rc = bench_cluster_and_ddl_split(conn, buffers, 1, 0);
    } else if (strcmp(mode, "ddl") == 0) {
        rc = bench_cluster_and_ddl_split(conn, buffers, 0, 1);
    } else if (strcmp(mode, "scale") == 0) {
        if (rc == 0) rc = bench_heap_btree_suite(conn, buffers);
        if (rc == 0) rc = bench_sequences(conn, buffers);
    } else if (strcmp(mode, "core") == 0) {
        if (rc == 0) rc = bench_heap_btree_suite(conn, buffers);
        if (rc == 0) rc = bench_hash_index(conn, buffers);
        if (rc == 0) rc = bench_sequences(conn, buffers);
        if (rc == 0) rc = bench_pgvector_hnsw(conn, buffers);
        if (rc == 0) rc = bench_pgvector_ivfflat(conn, buffers);
        if (rc == 0) rc = bench_blobs_and_respan(conn, buffers);
        if (rc == 0) rc = bench_readonly_select(buffers);
        if (rc == 0) rc = bench_conn_lifecycle(buffers);
    } else {
        if (rc == 0) rc = bench_heap_btree_suite(conn, buffers);
        if (rc == 0) rc = bench_hash_index(conn, buffers);
        if (rc == 0) rc = bench_sequences(conn, buffers);
        if (rc == 0) rc = bench_concurrent_dml(conn, buffers);
        if (rc == 0) rc = bench_pgvector_hnsw(conn, buffers);
        if (rc == 0) rc = bench_pgvector_ivfflat(conn, buffers);
        if (rc == 0) rc = bench_blobs_and_respan(conn, buffers);
        if (rc == 0) rc = bench_cluster_and_ddl_split(conn, buffers, 1, 1);
        if (rc == 0) rc = bench_readonly_select(buffers);
        if (rc == 0) rc = bench_conn_lifecycle(buffers);
    }

    WDestroyConnection(conn);
    quiet_shutdown();
    return rc;
}
