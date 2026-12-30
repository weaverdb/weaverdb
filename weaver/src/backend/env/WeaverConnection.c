/*-------------------------------------------------------------------------
 *
 *      WeaverConnection.c
 *               Lowest level of Weaverdb interface
 *
 * Copyright (c) 2000-2024, Myron Scott <weaverdb.org>
 *
 * IDENTIFICATION
 *
 *-------------------------------------------------------------------------
 */


#include <unistd.h>

#include <ctype.h>

#include <assert.h>
#include <setjmp.h>
#include <pthread.h>

#define _INTERNAL_WEAVERCONNECTION_BUILD_

#include "c.h"

#include "interface/connectionutil.h"
#include "env/properties.h"
#include "env/WeaverConnection.h"

#include "access/heapam.h"
#include "access/blobstorage.h"
#include "utils/relcache.h"
#include "libpq/libpq.h"
#include "catalog/weaver_shadow.h"
#include "lib/stringinfo.h"
#include "tcop/tcopprot.h"
#include "utils/syscache.h"
#include "catalog/weaver_type.h"
#include "executor/executor.h"
#include "tcop/pquery.h"
#include "tcop/utility.h"
#include "nodes/execnodes.h"
#include "nodes/parsenodes.h"
#include "env/dbwriter.h"
#include "env/dolhelper.h"

#include "storage/sinvaladt.h"
#include "storage/multithread.h"
#include "storage/sinval.h"
#include "storage/smgr.h"
#include "storage/lock.h"
#include "miscadmin.h"
#include "access/printtup.h"
#include "access/htup.h"
#include "parser/gramparse.h"
#include "catalog/heap.h"
#include "utils/temprel.h"
#include "parser/parse_coerce.h"
#include "parser/parserinfo.h"
#include "utils/java.h"

typedef enum {
    TRANSACTION_MEMORY,
    STATEMENT_MEMORY,
    CONNECTION_MEMORY
} mem_type;

/* buffer flusher for external world */

static long WDisposeConnection(OpaqueWConn conn);

static int TransferExecArgs(PreparedPlan* plan);
static PreparedPlan *ParsePlan(PreparedPlan * plan);
static void SetError(WConn connection, int sqlError, char* state, char* err);
static void* AllocMemory(WConn connection, mem_type type, size_t size);
static int ExpandSlots(PreparedPlan* connection,TransferType type);
static short CheckThreadContext(WConn);
static PreparedPlan* ClearPlan(PreparedPlan* plan);
static void FinishCancelledStatement(WConn connection);

static __thread int cancelCleanup;
static __thread int cancelAbortStarted;

static SectionId   connection_section_id = SECTIONID("CONN");
static pthread_mutex_t conn_children_lock = PTHREAD_MUTEX_INITIALIZER;

#define GETERROR(conn) conn->CDA.rc

#define SETUP(target) (WConn)target

#define READY(target, err, usingTransaction)  \
    if (!SetJavaEnv(target->env)) { \
        err = 454; \
        SetError(target, err, "CONTEXT", "could not attach connection to this thread"); \
    } else { \
    target->env->canJump = true; \
    \
    err = setjmp(target->env->errorContext);\
    if (err != 0) {\
        if (target->env->cancelled) \
            cancelCleanup = 1; \
        JavaClearRunningThread(); \
        target->env->canJump = false;\
        strncpy(connection->env->state, WeaverIsPanicked() ? "PANIC" : "ABORTONLY", 39);\
        target->stage = TRAN_ABORTONLY;\
        SetAbortOnly();\
        if (usingTransaction && !WeaverIsPanicked()) { \
            CommitTransactionCommand(); \
        } \
        WHandleError(target,err); \
        if (!WeaverIsPanicked()) { \
            WResetQuery(connection,true); \
        } \
        if (cancelCleanup && !WeaverIsPanicked()) \
            FinishCancelledStatement(target); \
    } else {\
        target->CDA.rc = 0;\
        if (usingTransaction) { \
            StartTransactionCommand(); \
        } \

#define RELEASE(target,usingTransaction) \
        if (usingTransaction) {\
            CommitTransactionCommand(); \
        } \
    } \
    if ((target)->env) (target)->env->canJump = false; \
    SetEnv(NULL); \
    } \


OpaqueWConn
WCreateConnection(const char *tName, const char *pass, const char *conn) {
    int sqlError = 0;
    Oid dbid = InvalidOid;
    WConn connection = NULL;
    Env*     env;

    if (!isinitialized()) return NULL;
    if (conn == NULL) return NULL;

    env = CreateEnv(NULL);
    if ( env == NULL ) {
        return NULL;
    } else {
        SetEnv(env);
        MemoryContextInit();
    }
    
    connection = AllocateEnvSpace(connection_section_id,sizeof (struct Connection));
    memset(connection, 0x00, sizeof (struct Connection));

    connection->validFlag = -1;
    connection->password = pass == NULL ? pstrdup("") : pstrdup(pass);
    connection->name = tName == NULL ? pstrdup("") : pstrdup(tName);
    connection->connect = pstrdup(conn);

    connection->memory = AllocSetContextCreate(GetEnvMemoryContext(),
						    "Connection",
						    ALLOCSET_DEFAULT_MINSIZE,
						  ALLOCSET_DEFAULT_INITSIZE,
						  ALLOCSET_DEFAULT_MAXSIZE);
    connection->env = env;
    connection->plan = NULL;

    connection->env->Mode = InitProcessing;

    SetDatabaseName(conn);
    GetRawDatabaseInfo(conn, &dbid, NULL);
    SetWhereToSendOutput(Local);

    if (dbid == InvalidOid) {
        sqlError = 99;
        strncpy(connection->env->errortext, "unsuccessful connection -- too many connections", 255);
        strncpy(connection->env->state, "DISCONNECTED", 39);
        /*  destroy env takes care of the memory cxt  */
        SetEnv(NULL);
        DestroyEnv(env);

        return NULL;
    } else {
        connection->env->DatabaseId = dbid;
    }

    /* from Init Relations cache from RelationInitialize();   */
    InitThread(NORMAL_THREAD);

    if ( !CallableInitInvalidationState() ) {
        strncpy(connection->env->errortext, "unsuccessful connection -- too many connections", 255);
        strncpy(connection->env->state, "DISCONNECTED", 39);
        
        DestroyThread();
        SetEnv(NULL);
        DestroyEnv(env);

        return NULL;
    }
    
    RelationInitialize();
    InitCatalogCache();

    SetProcessingMode(NormalProcessing);

    /* this code checks to see if the user is valid  */
    if (dbid != InvalidOid) {
        short winner = false;
        HeapTuple ht = NULL;
        char isNull = true;

        if (tName != NULL && strlen(tName) > 0) {
            ht = SearchSysCacheTuple(SHADOWNAME, PointerGetDatum(tName), 0, 0, 0);
            if (HeapTupleIsValid(ht)) {
                Datum dpass = SysCacheGetAttr(SHADOWNAME, ht, Anum_weaver_shadow_passwd, &isNull);
                if (!isNull) {
                    char cpass[64];
                    int stored_len = VARSIZE(dpass) - VARHDRSZ;
                    if (stored_len < 0)
                        stored_len = 0;
                    if (stored_len >= (int) sizeof(cpass))
                        stored_len = (int) sizeof(cpass) - 1;
                    memset(cpass, 0x00, sizeof(cpass));
                    if (stored_len > 0)
                        memcpy(cpass, VARDATA(dpass), (size_t) stored_len);
                    winner = (pass != NULL && strcmp(pass, cpass) == 0);
                    if (!winner) {
                        strncpy(connection->env->errortext, "user password does not match", 255);
                        sqlError = 1702;
                    }
                } else {
                    winner = true;
                }
            } else {
                sqlError = 1703;
                strncpy(connection->env->errortext, "user does not exist", 255);
                winner = false;
            }
        } else {
            if (!PropertyIsValid("allow_anonymous") || GetBoolProperty("allow_anonymous")) {
                winner = true;
            } else {
                strncpy(connection->env->errortext, "anonymous connections not allowed", 255);
                sqlError = 1704;
            }
        }
    }

    connection->stage = TRAN_INVALID;
    pthread_mutex_init(&connection->child_lock, NULL);
    connection->parent = NULL;
    connection->children = NULL;
    connection->next_child = NULL;
    connection->is_subconnection = false;
    connection->child_count = 0;
    connection->thread_owner = pthread_self();

    if (sqlError == 0) {
        connection->validFlag = 1;
        strncpy(connection->env->errortext, "successful connection", 255);
        strncpy(connection->env->state, "CONNECTED", 39);

        SetPgUserName(connection->name);
        SetUserId();
    } else {
        connection->validFlag = 0;
        strncpy(connection->env->state, "DISCONNECTED", 39);
        strncpy(connection->env->errortext, "connection failed", 255);
        WHandleError((OpaqueWConn) connection, sqlError);
    }

    SetEnv(NULL);

    return (OpaqueWConn) connection;
}

OpaqueWConn
WCreateSubConnection(OpaqueWConn parent) {
    int sqlError = 0;
    WConn connection = NULL;
    Env*              env;

    if (parent == NULL) {
        return NULL;
    }

    if (parent->is_subconnection) {
        sqlError = 99;
        strncpy(parent->env->errortext, "a sub-connection cannot spawn children", 255);
        strncpy(parent->env->state, "DISCONNECTED", 39);
        WHandleError(parent, sqlError);
        return connection;
    }
    
    env = CreateEnv(parent->env);
    
    if (env == NULL) {
        sqlError = 99;
        strncpy(parent->env->errortext, "unsuccessful connection -- too many connections", 255);
        strncpy(parent->env->state, "DISCONNECTED", 39);
        WHandleError(parent, sqlError);
        return connection;
    } else {
        /* Own sub-connection: not cancelled just because the parent is idle. */
        env->independent = true;
        SetEnv(env);
        MemoryContextInit();
    }
    
    connection = AllocateEnvSpace(connection_section_id,sizeof (struct Connection));
    memmove(connection, parent, sizeof (struct Connection));

    
    connection->env = env;
    connection->thread_owner = pthread_self();
    connection->transaction_owner = 0;
    connection->plan = NULL;
    connection->inselect = NULL;
    connection->parent = NULL;
    connection->children = NULL;
    connection->next_child = NULL;
    connection->is_subconnection = true;
    connection->child_count = 0;
    connection->child_trans = 0;
    connection->memory = AllocSetContextCreate(GetEnvMemoryContext(),
						    "Connection",
						    ALLOCSET_DEFAULT_MINSIZE,
						  ALLOCSET_DEFAULT_INITSIZE,
						  ALLOCSET_DEFAULT_MAXSIZE);
    pthread_mutex_init(&connection->child_lock, NULL);
    SetProcessingMode(InitProcessing);

    connection->env->DatabaseId = parent->env->DatabaseId;
    connection->env->DatabaseName = parent->env->DatabaseName;
    connection->env->DatabasePath = parent->env->DatabasePath;
    connection->env->UserName = parent->env->UserName;
    connection->env->UserId = parent->env->UserId;

    InitThread(NORMAL_THREAD);
    if ( !CallableInitInvalidationState() ) {
        pthread_mutex_destroy(&connection->child_lock);
        DestroyThread();
        SetEnv(NULL);
        DestroyEnv(env);
        return NULL;
    }
    
    RelationInitialize();
    InitCatalogCache();

    connection->env->Mode = NormalProcessing;
    connection->stage = TRAN_INVALID;

    pthread_mutex_lock(&conn_children_lock);
    connection->parent = parent;
    connection->next_child = parent->children;
    parent->children = connection;
    parent->child_count++;
    pthread_mutex_unlock(&conn_children_lock);

    SetEnv(NULL);

    return (OpaqueWConn) connection;
}

int64_t
WDestroyConnection(OpaqueWConn conn) {
    if ( conn == NULL ) return 0;

    if (!conn->is_subconnection) {
        for (;;) {
            pthread_t waitfor = 0;
            void* result;
            pthread_mutex_lock(&conn_children_lock);
            if (conn->child_count <= 0) {
                pthread_mutex_unlock(&conn_children_lock);
                break;
            }
            pthread_mutex_unlock(&conn_children_lock);
            waitfor = FindChildThread(conn->env);
            if (waitfor != 0) {
                pthread_join(waitfor, &result);
                continue;
            }
            /*
             * No joinable worker children remain; detach any open independent
             * sub-connections so closing the parent does not spin forever and
             * later helper close cannot UAF this parent.
             */
            pthread_mutex_lock(&conn_children_lock);
            while (conn->children != NULL) {
                WConn child = conn->children;
                conn->children = child->next_child;
                child->next_child = NULL;
                child->parent = NULL;
                if (child->env != NULL) {
                    pthread_mutex_lock(child->env->env_guard);
                    child->env->parent = NULL;
                    pthread_mutex_unlock(child->env->env_guard);
                }
            }
            conn->child_count = 0;
            pthread_mutex_unlock(&conn_children_lock);
            break;
        }
    }
    
    while ( conn->plan ) {
        /*
         * A helper may be closed by a thread other than the last carrier.
         * SetJavaEnv adopts only when no setjmp is live.
         */
        if (!SetJavaEnv(conn->env))
            return 0;
        WDestroyPreparedStatement(conn->plan);
        SetEnv(NULL);
    }
    
    if (conn->validFlag >= 0) {
        WCancelAndJoin(conn);
        if (WDisposeConnection(conn) != 0)
            return 0;
    }

    if (conn->is_subconnection) {
        pthread_mutex_lock(&conn_children_lock);
        if (conn->parent != NULL) {
            WConn parent = conn->parent;
            WConn *link = &parent->children;
            while (*link != NULL) {
                if (*link == conn) {
                    *link = conn->next_child;
                    break;
                }
                link = &(*link)->next_child;
            }
            conn->next_child = NULL;
            conn->parent = NULL;
            if (parent->child_count > 0)
                parent->child_count--;
        }
        pthread_mutex_unlock(&conn_children_lock);
    }

    pthread_mutex_destroy(&conn->child_lock);

    if (conn->env != NULL) {
        DestroyEnv(conn->env);
    }

    return 0;
}

int64_t
WBegin(OpaqueWConn conn, int64_t trans) {
    long err = 0;
    WConn connection = SETUP(conn);

    clearerror(connection->env);

    if (connection->transaction_owner != 0) {
        err = 454;
        SetError(connection, err, "CONTEXT", "transaction owner already set");
        return err;
    }

    READY(connection, err, true);

    /*  only do this if we are a top level connection  */
    if (!connection->is_subconnection) {
        WResetQuery(connection,false);
        BeginTransactionBlock();
    } else {
        pthread_mutex_lock(&conn_children_lock);
        WConn parent = connection->parent;
        if (parent == NULL) {
            pthread_mutex_unlock(&conn_children_lock);
            elog(ERROR, "parent connection has been closed");
        } else if (parent->stage == TRAN_INVALID) {
            pthread_mutex_unlock(&conn_children_lock);
            elog(ERROR, "parent transaction is not in a transaction");
        } else {
            pthread_mutex_lock(&parent->child_lock);
            parent->child_trans++;
            pthread_mutex_unlock(&parent->child_lock);
            pthread_mutex_unlock(&conn_children_lock);
            CloneParentTransaction();
        }
    }

    connection->transaction_owner = pthread_self();
    connection->stage = TRAN_BEGIN;

    RELEASE(connection, true);
    return err;
}

char*
WStatement(OpaquePreparedStatement plan) {
    return plan->statement;
}

OpaquePreparedStatement
WPrepareStatement(OpaqueWConn conn, const char *smt) {
    WConn connection = SETUP(conn);
    long err = 0;
    int k = 0;
    PreparedPlan* plan = NULL;
    MemoryContext plan_cxt,old;
    char          cxt_name[2048];
    
    if ( connection->stage == TRAN_ABORTONLY ) {
        err = 456;
        SetError(connection, err, "CONTEXT", "context not valid, an error has already occurred");
        return NULL;
    }

    if (CheckThreadContext(conn)) {
        return NULL;
    }

    READY(connection, err, false);

    if (CheckForCancel()) {
        elog(ERROR, "Query Cancelled");
    }
    
    snprintf(cxt_name,2048,"PreparedPlanContext:\"%s\"",smt);
    plan_cxt = AllocSetContextCreate(GetEnvMemoryContext(),
            cxt_name,
            ALLOCSET_DEFAULT_MINSIZE,
            ALLOCSET_DEFAULT_INITSIZE,
            ALLOCSET_DEFAULT_MAXSIZE);

    old = MemoryContextSwitchTo(plan_cxt);
    plan = (PreparedPlan *) palloc(sizeof (PreparedPlan));
    plan->statement = pstrdup(smt);
    plan->plan_cxt = plan_cxt;
    plan->owner = connection;
    plan->slots = START_ARGS;
    plan->slot = palloc(sizeof(InputOutput) * START_ARGS);
    memset(plan->slot, 0, sizeof (InputOutput) * START_ARGS);
    for (k=0;k<START_ARGS;k++) {
        plan->slot[k].transferType = TFREE;
    }

    plan->tupdesc = NULL;
    plan->state = NULL;
    plan->qdesc = NULL;
    
    plan->querytreelist = NULL;
    plan->plantreelist = NULL;
    
    plan->node_cxt = NULL;
    plan->exec_cxt = NULL;
    plan->stage = STMT_NEW;
    
    plan->next = connection->plan;
    connection->plan = plan;
    MemoryContextSwitchTo(old);
    RELEASE(connection, false);

    return plan;
}

int64_t
WDestroyPreparedStatement(OpaquePreparedStatement stmt) {
    WConn connection = SETUP(stmt->owner);
    long err;
    OpaquePreparedStatement* setter = &connection->plan;


    READY(connection,err, false);
    while (*setter != NULL && *setter != stmt) {
        setter = &(*setter)->next;
    }

    if (*setter != NULL) {
        Assert(*setter == stmt);
        *setter = stmt->next;

        WResetExecutor(stmt);
        if (connection->inselect == stmt) {
            connection->inselect = NULL;
        }

        MemoryContextDelete(stmt->plan_cxt);
    }

    RELEASE(connection, false);
    return err;
}

int64_t
WOutputTransfer(OpaquePreparedStatement plan, short pos, int type, void* userenv, transferfunc func) {
    WConn connection = SETUP(plan->owner);
    long err;
    int index;

    if (CheckThreadContext(connection)) {
        return GETERROR(connection);
    }

    READY(connection, err, false);

    if (CheckForCancel()) {
        elog(ERROR, "Query Cancelled");
    }

    if (pos > MAX_ARGS || pos <= 0) {
        coded_elog(ERROR, 101, "bad value - index must be greater than 0 and less than %d", MAX_ARGS);
    }
    /* find the right binder */
    for (index = 0; index < plan->slots; index++) {
        if (plan->slot[index].transferType == TFREE || plan->slot[index].index == pos)
            break;
    }

    if (index == plan->slots) {
        ExpandSlots(plan,TFREE);
    }

    plan->slot[index].transferType = TOUTPUT;
    plan->slot[index].index = pos;
    plan->slot[index].varType = type;
    plan->slot[index].userargs = userenv;
    plan->slot[index].transfer = func;

    RELEASE(connection, false);

    return err;
}

static int
WeaverLimitIntFromNode(Node *node, EState *estate, const char *what)
{
	Const	   *c;
	Param	   *p;
	ParamListInfo paramLI;
	int			i;

	if (node == NULL)
		return 0;

	switch (nodeTag(node))
	{
		case T_Const:
			c = (Const *) node;
			return (int) (c->constvalue);

		case T_Param:
			p = (Param *) node;
			paramLI = estate->es_param_list_info;

			if (paramLI == NULL)
				elog(ERROR, "parameter for %s not in executor state", what);
			for (i = 0; paramLI[i].kind != PARAM_INVALID; i++)
			{
				if (paramLI[i].kind == PARAM_NUM && paramLI[i].id == p->paramid)
					break;
			}
			if (paramLI[i].kind == PARAM_INVALID)
				elog(ERROR, "parameter for %s not in executor state", what);
			if (paramLI[i].isnull)
				elog(ERROR, "%s cannot be NULL value", what);
			return (int) (paramLI[i].value);

		default:
			elog(ERROR, "unexpected node type %d as %s", nodeTag(node), what);
	}
	return 0;
}

static void
WeaverInitFetchLimit(PreparedPlan *plan, Query *querytree)
{
	int			offset = 0;
	int			count = 0;

	plan->limit_offset = 0;
	plan->limit_count = 0;

	if (querytree->limitOffset != NULL)
	{
		offset = WeaverLimitIntFromNode(querytree->limitOffset, plan->state,
										"limit offset");
		if (offset < 0)
			elog(ERROR, "limit offset cannot be negative");
	}

	if (querytree->limitCount != NULL)
	{
		count = WeaverLimitIntFromNode(querytree->limitCount, plan->state,
									   "limit count");
		if (count < 0)
			elog(ERROR, "limit count cannot be negative");
	}

	plan->limit_offset = offset;
	plan->limit_count = count;
}

static TupleTableSlot *
WeaverFetchNextSlot(PreparedPlan *plan)
{
	TupleTableSlot *slot;

	for (;;)
	{
		slot = ExecProcNode(plan->qdesc->plantree);
		if (TupIsNull(slot))
			return slot;
		if (plan->limit_offset > 0)
		{
			plan->limit_offset--;
			ExecClearTuple(slot);
			continue;
		}
		return slot;
	}
}

/*
 * Autocommit cancel rolls the statement's transaction back and leaves
 * the connection usable. An explicit transaction stays abort-only.
 * cancelAbortStarted survives a longjmp out of AbortTransaction.
 */
static void
FinishCancelledStatement(WConn connection)
{
    TransactionState s = GetTransactionInfo()->CurrentTransactionState;

    if (cancelAbortStarted == 0
        && s->blockState == TBLOCK_ABORT
        && CurrentXactInProgress()) {
        cancelAbortStarted = 1;
        AbortTransaction();
        AbandonTransactionBlock();
    }
    s = GetTransactionInfo()->CurrentTransactionState;
    if (s->blockState == TBLOCK_DEFAULT)
        connection->stage = TRAN_INVALID;
    cancelCleanup = 0;
    cancelAbortStarted = 0;
}

int64_t
WExec(OpaquePreparedStatement plan) {
    WConn connection = SETUP(plan->owner);
    long err = 0;
    bool needsCommit = false;

    List *trackquery = NULL;
    List *trackplan = NULL;
    Plan *plantree = NULL;
    Query *querytree = NULL;

    if ( connection->stage == TRAN_ABORTONLY ) {
        err = 456;
        SetError(connection, err, "CONTEXT", "context not valid, an error has already occurred");
        return err;
    }

    if (CheckThreadContext(connection)) {
        return GETERROR(connection);
    }

    /*
     * Local setjmp, same shape as READY(connection, err, false). The
     * error path has to abort an autocommit transaction that this
     * statement started, which READY does not do.
     */
    volatile int xactAbortStarted = 0;

    if (!SetJavaEnv(connection->env)) {
        err = 454;
        SetError(connection, err, "CONTEXT", "could not attach connection to this thread");
        return err;
    }
    connection->env->canJump = true;

    err = setjmp(connection->env->errorContext);
    if (err != 0) {
        if (connection->env->cancelled)
            cancelCleanup = 1;
        JavaClearRunningThread();
        connection->env->canJump = false;
        strncpy(connection->env->state, WeaverIsPanicked() ? "PANIC" : "ABORTONLY", 39);
        connection->stage = TRAN_ABORTONLY;
        SetAbortOnly();
        /*
         * TBLOCK_AUTO becomes TBLOCK_ABORT. Roll that transaction back
         * now, before query cleanup, so a failed later command undoes
         * earlier commands in the same statement. An explicit user
         * transaction is left TBLOCK_ABORTONLY until the user ends it.
         */
        if (xactAbortStarted == 0 && !WeaverIsPanicked()
            && GetTransactionInfo()->CurrentTransactionState->blockState == TBLOCK_ABORT
            && CurrentXactInProgress()) {
            xactAbortStarted = 1;
            AbortTransaction();
            AbandonTransactionBlock();
        }
        /*
         * The autocommit transaction is gone. Drop the abort-only stage
         * so the next statement can run. TBLOCK_ABORTONLY stays put.
         */
        if (!WeaverIsPanicked()
            && GetTransactionInfo()->CurrentTransactionState->blockState == TBLOCK_DEFAULT)
            connection->stage = TRAN_INVALID;
        WHandleError(connection, err);
        if (!WeaverIsPanicked()) {
            WResetQuery(connection, true);
        }
        if (cancelCleanup && !WeaverIsPanicked())
            FinishCancelledStatement(connection);
    } else {
        connection->CDA.rc = 0;

    if (connection->inselect != NULL) {
        WResetExecutor(connection->inselect);
        connection->inselect = NULL;
    }

    WResetExecutor(plan);

    if (CheckForCancel()) {
        elog(ERROR, "Query Cancelled");
    }

    StartTransactionCommand();
    needsCommit = true;

    plan = ParsePlan(plan);
    plan->processed = 0;
    
    trackquery = plan->querytreelist;
    trackplan = plan->plantreelist;

    SetQuerySnapshot();

    while (trackquery) {

        querytree = (Query *) lfirst(trackquery);
        trackquery = lnext(trackquery);

        plantree = (Plan *) lfirst(trackplan);
        trackplan = lnext(trackplan);

        if (querytree->commandType == CMD_UTILITY) {
            ProcessUtility(querytree->utilityStmt, None);
            plan->processed += 1;  // one util op processed
        } else {
            plan->state = CreateExecutorState();
            plan->stage = STMT_EXEC;
            needsCommit = false;  // commit is handled in executor 

            if (TransferExecArgs(plan) == 0) {
                pfree(plan->state->es_param_list_info);
                plan->state->es_param_list_info = NULL;
            }
            
            plan->qdesc = CreateQueryDesc(querytree, plantree, None);

            plan->tupdesc = ExecutorStart(plan->qdesc, plan->state);
            plan->state->es_processed = 0;
            plan->state->es_lastoid = InvalidOid;

            if (plan->qdesc->operation != CMD_SELECT) {
                TupleTableSlot *slot = NULL;

                ItemPointerData tuple_ctid;
                int count = 0;

                do {
                    slot = ExecProcNode(plan->qdesc->plantree);
                    if (TupIsNull(slot))
                        break;

                    tuple_ctid = slot->val->t_self;

                    switch (plan->qdesc->operation) {
                        case CMD_INSERT:
                            slot->val->t_data->t_oid = GetGenId();
                            ExecAppend(slot, NULL, plan->state);
                            count++;
                            break;
                        case CMD_DELETE:
                            ExecDelete(slot, &tuple_ctid, plan->state);
                            count++;
                            break;
                        case CMD_UPDATE:
                            ExecReplace(slot, &tuple_ctid, plan->state);
                            count++;
                            break;
                        case CMD_PUT:
                            if ( ExecPut(slot,&tuple_ctid,plan->state) == HeapTupleUpdated ) {
                                count++;
                            }
                           break;                            
                        default:
                            elog(DEBUG, "ExecutePlan: unknown operation in queryDesc");
                            break;
                    }
                    if (count % 99 == 0 && CheckForCancel()) {
                        elog(ERROR, "Query Cancelled");
                    }
                } while (true);
                plan->processed += count;
                WResetExecutor(plan);
            } else {
                Assert(connection->inselect == NULL);
                connection->inselect = plan;
                WeaverInitFetchLimit(plan, querytree);
                plan->stage = STMT_FETCH;
            }
        }

        /*
         * One transaction covers every command in the statement.
         * Later commands have to see catalog rows from earlier ones.
         * DML already committed inside WResetExecutor, so skip the
         * counter once that transaction is gone. Commit once, after
         * the list, when this statement still owns the transaction.
         */
        if (trackquery != NULL && CurrentXactInProgress())
            CommandCounterIncrement();
    }
        if (needsCommit)
            CommitTransactionCommand();
    }
    if (connection->env)
        connection->env->canJump = false;
    SetEnv(NULL);
    return err;
}

int64_t
WFetch(OpaquePreparedStatement plan) {
    WConn connection = SETUP(plan->owner);
    long err;

    if (CheckThreadContext(connection)) {
        return GETERROR(connection);
    }
    READY(connection, err, false);

    if (plan->stage != STMT_FETCH) {
        elog(ERROR, "statement must be executed first executed");
    }
    if (connection->inselect == NULL) {
        elog(ERROR, "no statement executed");
    }

    if (connection->inselect != plan) {
        elog(ERROR, "cannot mix multiple select statements on the same connection");
    }
    if (CheckForCancel()) {
        elog(ERROR, "Query Cancelled");
    }

    if (plan->stage == STMT_EOD) {
        coded_elog(ERROR, 1405, "end of data already reached");
    }

    if (plan->fetch_cxt == NULL) {
        plan->fetch_cxt = AllocSetContextCreate(plan->exec_cxt,
            "FetchCxt",
            ALLOCSET_DEFAULT_MINSIZE,
            ALLOCSET_DEFAULT_INITSIZE,
            ALLOCSET_DEFAULT_MAXSIZE);
    } else {
        MemoryContextResetAndDeleteChildren(plan->fetch_cxt);
    }

    MemoryContext old = MemoryContextSwitchTo(plan->fetch_cxt);

    if (plan->limit_count > 0 && plan->processed >= plan->limit_count)
    {
        err = 4;
        WResetExecutor(plan);
        Assert(plan == connection->inselect);
        connection->inselect = NULL;
        plan->stage = STMT_EOD;
        goto fetch_done;
    }

    TupleTableSlot *slot = WeaverFetchNextSlot(plan);

    if (TupIsNull(slot)) {
        err = 4; /*  EOT ( End of Transmission ascii code */
        WResetExecutor(plan);
        Assert(plan == connection->inselect);
        connection->inselect = NULL;
        plan->stage = STMT_EOD;
   } else {
        HeapTuple tuple = slot->val;
        TupleDesc tdesc = slot->ttc_tupleDescriptor;
        int pos = 0;

        for (pos=0;pos<plan->slots;pos++) {
            if (plan->slot[pos].transferType == TOUTPUT) {
                Datum val = (Datum) NULL;
                char isnull = 0;

                if (tuple->t_data->t_natts < plan->slot[pos].index) {
                    continue;
                }
             
                if (plan->slot[pos].index <= 0) {
                    coded_elog(ERROR, 104, "unassigned attribute");
                }

                if (plan->processed == 0) {
                    TransferColumnName(&plan->slot[pos], tdesc->attrs[plan->slot[pos].index - 1]);
                }

                val = HeapGetAttr(tuple, plan->slot[pos].index, tdesc, &isnull);

                if (!isnull) {
                    if (!TransferToRegistered(&plan->slot[pos], tdesc->attrs[plan->slot[pos].index - 1], val, false)) {
                        Oid oType[1];
                        Oid iType[1];

                        oType[0] = plan->slot[pos].varType;
                        iType[0] = tdesc->attrs[plan->slot[pos].index - 1]->atttypid;
                        /* field was not transfered, try and coerce to see if it should someday  */
                        if (can_coerce_type(1, iType, oType)) {
                            coded_elog(ERROR, 105, "Types are compatible but conversion not implemented link type: %d result type: %d",
                                    plan->slot[pos].varType, tdesc->attrs[plan->slot[pos].index - 1]->atttypid);
                            break;
                        } else {
                            coded_elog(ERROR, 106, "Types do not match, no type conversion . position: %d type: %d result type: %d",
                                    plan->slot[pos].index, plan->slot[pos].varType, tdesc->attrs[plan->slot[pos].index - 1]->atttypid);
                            break;
                        }
                    }
                } else {
                    TransferToRegistered(&plan->slot[pos], tdesc->attrs[plan->slot[pos].index - 1], PointerGetDatum(NULL), true);
                }
            }
        }
        ExecClearTuple(slot);
        plan->state->es_processed++;
        plan->processed++;
        plan->stage = STMT_FETCH;
    }

fetch_done:
    MemoryContextSwitchTo(old);

    RELEASE(connection, false);
    return err;
}

int64_t
WFetchIsComplete(OpaquePreparedStatement stmt) {
    if (stmt->stage == STMT_EOD) return TRUE;
    else return FALSE;
}

int64_t
WPrepare(OpaqueWConn conn) {
    WConn connection = SETUP(conn);
    long err = 0;

    if (CheckThreadContext(connection)) {
        return GETERROR(connection);
    }

    if (connection->stage != TRAN_BEGIN) {
        SetError(connection, 456, "CONTEXT", "no transaction active");
        return 1;
    }

    READY(connection, err, false);
    if (IsAbortedTransactionBlockState()) {
        elog(ERROR, "Transaction is abort only");
    }

    if (CheckForCancel()) {
        elog(ERROR, "Query Cancelled");
    }
    RELEASE(connection, false);
    return err;
}

int64_t
WCommit(OpaqueWConn conn) {
    WConn connection = SETUP(conn);
    long err;

    if (CheckThreadContext(connection)) {
        return GETERROR(connection);
    }
    READY(connection, err, true);

    if (connection->stage == TRAN_INVALID) {
        elog(ERROR, "connection is currently in an invalid state for commit");
    }
    if (CheckForCancel()) {
        elog(ERROR, "Query Cancelled");
    }

    WResetQuery(connection,false);
    if (!connection->is_subconnection) {
        connection->stage = TRAN_COMMIT;
        CommitTransactionBlock();
    } else {
        CloseSubTransaction();
    }

    RELEASE(connection, true);
    connection->stage = TRAN_INVALID;
    connection->transaction_owner = 0;

    return err;
}

int64_t
WRollback(OpaqueWConn conn) {
    WConn connection = SETUP(conn);
    long err;

    if (CheckThreadContext(connection)) {
        return GETERROR(connection);
    }
    READY(connection, err, true);

    if (connection->stage == TRAN_INVALID) {
        elog(ERROR, "connection is currently in an invalid state for commit");
    }

    connection->stage = TRAN_ABORT;
    if (CurrentXactInProgress()) {
        WResetQuery(connection,false);
        if (!connection->is_subconnection) {
            AbortTransactionBlock();
        } else {
            CloseSubTransaction();
        }
    }

    RELEASE(connection, true);
    connection->transaction_owner = 0;
    connection->stage = TRAN_INVALID;

    return err;
}

int
ExpandSlots(PreparedPlan* plan, TransferType type) {
    int x=plan->slots;
    plan->slot = repalloc(plan->slot, sizeof(InputOutput) * plan->slots * 2);
    memset(plan->slot + (plan->slots),0x00,(sizeof(InputOutput) * plan->slots));
    for (x=plan->slots;x<plan->slots * 2;x++) {
        plan->slot[x].transferType = TFREE;
    }
    plan->slots *= 2;
    return plan->slots;
}

int64_t
WBindTransfer(OpaquePreparedStatement plan, const char* var, int type, void* userenv, transferfunc func) {
    WConn connection = SETUP(plan->owner);
    long err = 0;

    if (CheckThreadContext(connection)) {
        return GETERROR(connection);
    }
    READY(connection, err, false);

    /*  remove the marker flag of the named parameter if there is one */
    switch (*var) {
        case '$':
        case '?':
        case ':':
            var++;
    }

    int index = 0;
    if (CheckForCancel()) {
        elog(ERROR, "Query Cancelled");
    }

    /* find the right binder */
    for (index = 0; index < plan->slots; index++) {
        if (plan->slot[index].transferType == TFREE || strcmp(var, plan->slot[index].name) == 0)
            break;
    }

    if (index == plan->slots) {
        ExpandSlots(plan,TFREE);
    }
        
    if ( plan->slot[index].name == NULL ) {
        plan->slot[index].name = MemoryContextStrdup(plan->plan_cxt,var);
    }
    plan->slot[index].transferType = TINPUT;
    plan->slot[index].varType = type;
    plan->slot[index].userargs = userenv;
    plan->slot[index].transfer = func;
    
    RELEASE(connection, false);

    return err;
}

int64_t
WExecCount(OpaquePreparedStatement stmt) {
    return stmt->processed;
}

int64_t
WCancel(OpaqueWConn conn) {
    WConn connection = (WConn) conn;
    int sqlError = 0;

    /*
     * Callable from another thread while the owner is inside a statement
     * (canJump) or blocked in LANGUAGE java (java_runner). Setting the
     * flag when nothing is in setjmp leaves it latched. The next call's
     * READY longjmps before its result is assigned and returns that
     * uninitialized pointer. CreateWeaverStmtManager writes through it
     * and SIGSEGV. An idle cancel is a no-op.
     */
    if (connection == NULL || connection->env == NULL)
        return sqlError;
    if (!connection->env->canJump && connection->env->java_runner == NULL)
        return sqlError;

    connection->env->cancelled = true;
    JavaInterruptRunningThread(connection->env);

    return sqlError;
}

int64_t
WCancelAndJoin(OpaqueWConn conn) {
    WConn connection = (WConn) conn;
    int sqlError = 0;

    CancelEnvAndJoin(connection->env);

    return sqlError;
}

static long
WDisposeConnection(OpaqueWConn conn) {
    WConn connection = (WConn) conn;
    int sqlError = 0;

    if (connection->env == NULL)
        return sqlError;

    if ( !SetJavaEnv(connection->env) ) return -1;
    
    if (setjmp(connection->env->errorContext) == 0) {
        if (connection->validFlag == 1 && CurrentXactInProgress()) {
            if (connection->is_subconnection) {
                CloseSubTransaction();
            } else {
                AbortTransaction();
                AbandonTransactionBlock();
            }
        }
    }
    
    FreeXactSnapshot();
    DropNoNameRels();

    if (setjmp(connection->env->errorContext) == 0) {
        MasterUnLock();
        TransactionUnlock();
    }
#ifdef  USE_ASSERT_CHECKING  
    if (setjmp(connection->env->errorContext) == 0) {
        if (BufferPoolCheckLeak()) {
            elog(WARN, "Buffer leak in dispose connection");
            ResetBufferPool(false);
        }
    }
#endif
    if (setjmp(connection->env->errorContext) == 0)
        ShutdownDolHelpers();
    if (setjmp(connection->env->errorContext) == 0)
        remove_all_temp_relations();
    if (setjmp(connection->env->errorContext) == 0)
        RelationCacheShutdown();
    if (setjmp(connection->env->errorContext) == 0)
        ThreadReleaseLocks(false);
    if (setjmp(connection->env->errorContext) == 0)
        ThreadReleaseSpins(GetMyThread());
    if (setjmp(connection->env->errorContext) == 0)
        DestroyThread();
    if (setjmp(connection->env->errorContext) == 0)
        CallableCleanupInvalidationState();

    connection->validFlag = -1;
    SetEnv(NULL);
    return sqlError;
}

int64_t
WGetTransactionId(OpaqueWConn conn) {
    WConn connection = SETUP(conn);
    long err = 0;
    int64_t xid = -1;

    if (CheckThreadContext(connection)) {
        return GETERROR(connection);
    }
    READY(connection, err, false);

    if (CheckForCancel()) {
        elog(ERROR, "Query Cancelled");
    }

    xid = (int64_t) GetCurrentTransactionId();

    RELEASE(connection, false);

    return xid;
}

int64_t
WGetCommandId(OpaqueWConn conn) {
    WConn connection = SETUP(conn);
    long err = 0;
    int64_t cid = -1;

    if (CheckThreadContext(connection)) {
        return GETERROR(connection);
    }
    READY(connection, err, false);

    if (CheckForCancel()) {
        elog(ERROR, "Query Cancelled");
    }

    cid = (int64_t) GetCurrentCommandId();

    RELEASE(connection, false);

    return cid;
}

int64_t
WBeginProcedure(OpaqueWConn conn) {
    WConn connection = SETUP(conn);
    long err = 0;

    if (CheckThreadContext(connection)) {
        return GETERROR(connection);
    }

    READY(connection, err, false);

    if (CheckForCancel()) {
        elog(ERROR, "Query Cancelled");
    }

    TakeUserSnapshot();

    RELEASE(connection, false);

    return err;
}

int64_t
WEndProcedure(OpaqueWConn conn) {
    WConn connection = SETUP(conn);
    long err = 0;

    if (CheckThreadContext(connection)) {
        return GETERROR(connection);
    }
    READY(connection, err, false);

    if (CheckForCancel()) {
        elog(ERROR, "Query Cancelled");
    }
    if (connection->stage == TRAN_INVALID) {
        elog(ERROR, "no active transaction block");
    }

    DropUserSnapshot();

    RELEASE(connection, false);

    return err;
}

void*
WAllocConnectionMemory(OpaqueWConn conn, size_t size) {
    return AllocMemory(conn, CONNECTION_MEMORY, size);
}

void*
WAllocTransactionMemory(OpaqueWConn conn, size_t size) {
    return AllocMemory(conn, TRANSACTION_MEMORY, size);
}

void*
WAllocStatementMemory(OpaquePreparedStatement conn, size_t size) {
    WConn connection = SETUP(conn->owner);
    void* pointer = NULL;
    int err;

    READY(connection, err, false);

    if (CheckForCancel()) {
        elog(ERROR, "query cancelled");
    }

    pointer = MemoryContextAlloc(conn->plan_cxt, size);
    RELEASE(connection, false);
    return pointer;
}

void*
AllocMemory(WConn conn, mem_type type, size_t size) {
    WConn connection = SETUP(conn);
    void* pointer = NULL;
    MemoryContext cxt;
    int err;

    READY(connection, err, false);

    if (CheckForCancel()) {
        elog(ERROR, "query cancelled");
    }

    switch (type) {
        case TRANSACTION_MEMORY:
            cxt = MemoryContextGetEnv()->QueryContext;
            break;
        case STATEMENT_MEMORY:
            cxt = MemoryContextGetEnv()->TransactionCommandContext;
            break;
        case CONNECTION_MEMORY:
            cxt = connection->memory;
            break;
        default:
            elog(ERROR, "bad memory context");
    }

    pointer = MemoryContextAlloc(cxt, size);
    RELEASE(connection, false);
    return pointer;
}

void
WFreeMemory(OpaqueWConn conn, void* pointer) {
    WConn connection = SETUP(conn);
    int err;

    READY(connection, err, false);

    pfree(pointer);
    RELEASE(connection, false);
}


void
WCheckMemory(OpaqueWConn conn) {
    WConn connection = SETUP(conn);
    int err;

    READY(connection, err, false);
    fprintf(stdout, "memory of connection: %" PRIu64 "\n", (uint64_t) MemoryContextStats(conn->memory));
   
    RELEASE(connection, false);
}

int64_t
WUserLock(OpaqueWConn conn, const char *group, uint32_t val, char lockit) {
    WConn connection = SETUP(conn);
    Oid grouplockid = (Oid) - 3;
    long err = 0;

    READY(connection, err, false);

    char *trax;
    char gname[256];
    Relation rel;

    if (CheckForCancel()) {
        elog(ERROR, "query cancelled");
    }

    memset(gname,0x00,  255);

    trax = gname;
    while (*group != 0x00) {
        *trax++ = tolower(*group++);
    }
    *trax++ = '/';
    strcpy(trax, "ownerinfo");

    rel = RelationNameGetRelation(gname, GetDatabaseId());
    if (rel != NULL) {
        grouplockid = rel->rd_id;
        RelationDecrementReferenceCount(rel);
    } else {
        strncpy(connection->env->state, "USER", 39);
        coded_elog(ERROR, 502, "user unlock failed -- no relation");
    }

    int lockstate = 0;
    LOCKTAG tag;
    memset(&tag,0x00, sizeof (tag));

    tag.relId = grouplockid;
    tag.dbId = GetDatabaseId();
    tag.objId.blkno = (BlockNumber) val;
    if (lockit) {
        TransactionId xid = 0;
        if (LockAcquire(USER_LOCKMETHOD, &tag, xid, ExclusiveLock, true)) {
            lockstate = 0;
        } else {
            lockstate = 1;
        }
        elog(DEBUG, "user lock on group:%s item:%d result:%d", gname, val, lockstate);
    } else {
        TransactionId xid = 0;

        if (LockRelease(USER_LOCKMETHOD, &tag, xid, ExclusiveLock)) {
            lockstate = 0;
        } else {
            strncpy(connection->env->state, "USER", 39);
            coded_elog(ERROR, 501, "user unlock failed");
        }
        elog(DEBUG, "user unlock on group:%s item:%d result:%d", gname, val, lockstate);
    }

    RELEASE(connection, false);

    return err;
}

int64_t
WIsValidConnection(OpaqueWConn conn) {
    WConn connection = (WConn) conn;
    if ( connection == NULL ) return 0;
    if (connection->validFlag > 0) {
        return 1;
    }
    return 0;
}

int64_t
WGetErrorCode(OpaqueWConn conn) {
    WConn connection = (WConn) conn;
    if (connection == NULL)
        return -99;
    /*  int to long conversion */
    return (long) connection->CDA.rc;
}

const char *
WGetErrorText(OpaqueWConn conn) {
    WConn connection = (WConn) conn;
    if (connection == NULL)
        return "no connection";
    return connection->CDA.text;
}

const char *
WGetErrorState(OpaqueWConn conn) {
    WConn connection = (WConn) conn;
    if (connection == NULL)
        return "DISCONNECTED";
    return connection->CDA.state;
}

void
WConnectStdIO(OpaqueWConn conn, void* args, transferfunc in, transferfunc out) {
    WConn connection = SETUP(conn);
    long err;
    MemoryContext cxt;

    READY(connection, err, false);
    cxt = MemoryContextSwitchTo(GetEnvMemoryContext());
    ConnectIO(args, in, out);
    MemoryContextSwitchTo(cxt);
    RELEASE(connection, false);
}

void*
WDisconnectStdIO(OpaqueWConn conn) {
    WConn connection = SETUP(conn);
    long err;
    void* args = NULL;

    READY(connection, err, false);
    args = DisconnectIO();
    RELEASE(connection, false);

    return args;
}

int64_t
WStreamExec(OpaqueWConn conn, const char *statement) {
    WConn connection = SETUP(conn);
    long err = 0;

    if (!SetJavaEnv(connection->env)) {
        err = 454;
        SetError(connection, err, "CONTEXT", "could not attach connection to this thread");
        return err;
    }
    connection->env->canJump = true;

    err = setjmp(connection->env->errorContext);
    if (err != 0) {
        /*  cannot use READY/RELEASE b/c semantics for streamed connections is different */
        connection->env->canJump = false;
        SetAbortOnly();
        if (!WeaverIsPanicked())
            CommitTransactionCommand();
        WHandleError(connection, err);
    } else {
        connection->CDA.rc = 0;

        if (CheckForCancel()) {
            elog(ERROR, "query cancelled");
        }
        if (connection->inselect) {
            WResetExecutor(connection->inselect);
            connection->inselect = NULL;
        }
        StartTransactionCommand();
        weaver_exec_query_dest((char *) statement, Local, false);
        pq_flush();
        CommitTransactionCommand();
    }
    connection->env->canJump = false;
    connection->stage = TRAN_INVALID;
    SetEnv(NULL);
    return err;
}

static void
SetError(WConn connection, int sqlError, char* state, char* err) {
    connection->CDA.rc = sqlError;

    if (sqlError) {
        strncpy(connection->CDA.text, err, 255);
        strncpy(connection->CDA.state, state, 39);
    }
}

void
WHandleError(WConn connection, int sqlError) {
    if (connection == NULL) {
        return;
    }

    if (connection->env == NULL) {
        return;
    }
    
    memset(connection->CDA.state,0x00, 40);
    memset(connection->CDA.text,0x00, 256);

    SetError(connection, sqlError, connection->env->state, connection->env->errortext);
    clearerror(connection->env);
}

void
WResetQuery(WConn connection,bool err) {
    /*  if we are in abort don't worry about shutting down,
    abort cleanup will take care of it.  */
    OpaquePreparedStatement plan = connection->plan;
    while ( plan ) {
        if (err) {
            plan->stage = STMT_ABORT;
        }
        WResetExecutor(plan);
        ClearPlan(plan); 

        plan = plan->next;
    }
    connection->inselect = NULL;
    MemoryContextSwitchTo(MemoryContextGetEnv()->QueryContext);
#ifdef MEMORY_STATS
    fprintf(stderr, "memory at query: %" PRIu64 "\n", (uint64_t) MemoryContextStats(MemoryContextGetEnv()->QueryContext));
#endif
    MemoryContextResetAndDeleteChildren(MemoryContextGetEnv()->QueryContext);
}

void
WResetExecutor(PreparedPlan * plan) {
    if (plan == NULL) {
        return;
    }
    if (plan->stage == STMT_EXEC || plan->stage == STMT_FETCH) {
        Assert(plan->qdesc != NULL);
        Assert(plan->state != NULL);
        ExecutorEnd(plan->qdesc, plan->state);
        CommitTransactionCommand();
        plan->stage = STMT_EMPTY;
    }

    if ( plan->exec_cxt != NULL ) {
#ifdef MEMORY_STATS
        fprintf(stderr, "memory at exec: %" PRIu64 "\n", (uint64_t) MemoryContextStats(plan->exec_cxt));
#endif
        MemoryContextResetAndDeleteChildren(plan->exec_cxt);
    } else {
        plan->exec_cxt = AllocSetContextCreate(plan->plan_cxt,
            "ExecutorContext",
            ALLOCSET_DEFAULT_MINSIZE,
            ALLOCSET_DEFAULT_INITSIZE,
            ALLOCSET_DEFAULT_MAXSIZE);
    }

    MemoryContextSwitchTo(plan->exec_cxt);        

    plan->fetch_cxt = NULL;

    plan->tupdesc = NULL;
    plan->state = NULL;
    plan->qdesc = NULL;
}

static int
TransferExecArgs(PreparedPlan* plan) {
    int k = 0;
    int inputs = 0;
    MemoryContext old,bind_cxt;
    ParamListInfo paramLI;

    Assert(plan != NULL);

    bind_cxt = SubSetContextCreate(plan->exec_cxt, "StatementArgumentContext");
    old = MemoryContextSwitchTo(bind_cxt);

    paramLI = (ParamListInfo) palloc((plan->slots + 1) * sizeof (ParamListInfoData));

    plan->state->es_param_list_info = paramLI;
    for (k = 0; k < plan->slots; k++) {
        if (plan->slot[k].transferType == TINPUT) {
            inputs += 1;
            paramLI->kind = PARAM_NAMED;
            paramLI->name = plan->slot[k].name;
            paramLI->id = plan->slot[k].index;
            paramLI->isnull = false;
            paramLI->type = plan->slot[k].varType;

            switch (plan->slot[k].varType) {
                case CHAROID:
                case BOOLOID: {
                    char value;
                    int len = plan->slot[k].transfer(plan->slot[k].userargs, plan->slot[k].varType, &value,1);
                    paramLI->byval = true;
                    /* length is Size (unsigned); NULL_VALUE (-1) must not compare > 0. */
                    if (len > 0) {
                        paramLI->length = len;
                        paramLI->value = CharGetDatum(value);
                    } else {
                        paramLI->length = 0;
                        paramLI->isnull = true;
                    }
                    break;
                }
                case INT4OID: {
                    int32 value;
                    int len = plan->slot[k].transfer(plan->slot[k].userargs, plan->slot[k].varType, &value,4);
                    paramLI->byval = true;
                    if (len > 0) {
                        paramLI->length = len;
                        paramLI->value = Int32GetDatum(value);
                    } else {
                        paramLI->length = 0;
                        paramLI->isnull = true;
                    }
                    break;
                }
                case FLOAT4OID:{
                    int* value = palloc(4);
                    int len = plan->slot[k].transfer(plan->slot[k].userargs, plan->slot[k].varType, value,4);
                    paramLI->byval = false;
                    if (len > 0) {
                        paramLI->length = len;
                        paramLI->value = PointerGetDatum(value);
                    } else {
                        paramLI->length = 0;
                        paramLI->isnull = true;
                    }
                    break;
                }
                case TIMESTAMPOID:
                case FLOAT8OID:
                case INT8OID: {
                    long* value = palloc(8);
                    int len = plan->slot[k].transfer(plan->slot[k].userargs, plan->slot[k].varType, value,8);
                    paramLI->byval = false;
                    if (len > 0) {
                        paramLI->length = len;
                        paramLI->value = PointerGetDatum(value);
                    } else {
                        paramLI->length = 0;
                        paramLI->isnull = true;
                    }
                    break;
                }
                case STREAMINGOID: {
                    int nullcheck = plan->slot[k].transfer(plan->slot[k].userargs, plan->slot[k].varType, NULL, NULL_CHECK_OP);
                    paramLI->byval = false;
                    if (nullcheck > 0) {
                        CommBuffer* value = ConnectCommBuffer(plan->slot[k].userargs, plan->slot[k].transfer);
                        paramLI->length = sizeof(CommBuffer);
                        paramLI->value = PointerGetDatum(value);
                    } else {
                        paramLI->isnull = true;
                    }
                    break;
                }
                case VARCHAROID:
                case BYTEAOID:
                case TEXTOID:
                case BLOBOID:
                case JAVAOID:
                default: {
                    int len = plan->slot[k].transfer(plan->slot[k].userargs, plan->slot[k].varType, NULL,LENGTH_QUERY_OP);
                    paramLI->byval = false;
                    if (len >= 0) {
                        char* value = palloc(len + VARHDRSZ);
                        if (len != plan->slot[k].transfer(plan->slot[k].userargs, plan->slot[k].varType, VARDATA(value),len)) {
                            coded_elog(ERROR, 889, "binary truncation expected length: %d", len);
                            // should result in jump
                            return TRUNCATION_VALUE;
                        }
                        SETVARSIZE(value, len + VARHDRSZ);
                        paramLI->value = PointerGetDatum(value);
                        paramLI->length = len + VARHDRSZ;
                    } else {
                        paramLI->isnull = true;
                    }
                    break;
                }
            }
            paramLI++;
        }
    }
    paramLI->kind = PARAM_INVALID;
    MemoryContextSwitchTo(old);
    return inputs;
}

static PreparedPlan *
ParsePlan(PreparedPlan* plan) {
    List *querytree_list,*iterator;
    List* plantree_list = NULL;
    Oid*    targs = NULL;
    char**  names = NULL;
    int count = 0;

    MemoryContext old;
    /* parse out a new query and setup plan  */
    /* init for set type */
    if (!plan->node_cxt) {
        plan->node_cxt = AllocSetContextCreate(plan->plan_cxt, "ParseContext",
						    ALLOCSET_DEFAULT_MINSIZE,
						  ALLOCSET_DEFAULT_INITSIZE,
						  ALLOCSET_DEFAULT_MAXSIZE);
        old = MemoryContextSwitchTo(plan->node_cxt);
        if ( plan->slots > 0 ) {
            int k = 0;
            targs = palloc(sizeof(Oid) * plan->slots);
            names = palloc(sizeof(char*) * plan->slots);

            for (k=0;k<plan->slots;k++) {
                if (plan->slot[k].transferType == TINPUT) {
                    targs[count] = plan->slot[k].varType;
                    names[count] = plan->slot[k].name;
                    count += 1;
                }
            }
        }
        querytree_list = weaver_parse_and_rewrite(plan->statement, targs, names, count, FALSE);
        if (!querytree_list) {
            elog(ERROR, "parsing error");
        }  
        
        if ( targs ) pfree(targs);
        if ( names ) pfree(names);
        /*
         * should only be calling one statement at a time if not, you need to
         * do a foreach on the querytree_list to get a plan for each query
         */
        iterator = querytree_list;
        while (iterator) {
            plantree_list = lappend(plantree_list, weaver_plan_query(lfirst(iterator)));
            iterator = lnext(iterator);
        }
        
        plan->querytreelist = querytree_list;
        plan->plantreelist = plantree_list;
        plan->processed = -1;
        /* set the bind context to NULL until a memory context is created  */
        MemoryContextSwitchTo(old);
    }

    plan->stage = STMT_PARSED;
    return plan;
}

short CheckThreadContext(WConn connection) {
    long err;
    pthread_t self;
    if (connection == NULL || connection->env == NULL) {
        return 1;
    }
    self = pthread_self();
    /*
     * Java's DBReference guard keeps one Java thread. A virtual thread
     * may resume on a new carrier between calls. Record that carrier
     * when the env is not inside setjmp. Engine workers stay on the
     * pthread that created them.
     */
    if (connection->thread_owner != 0
        && !pthread_equal(connection->thread_owner, self)) {
        if (!EnvCarrierMayRebind(connection->env)) {
            err = 454;
            SetError(connection, err, "CONTEXT", "connection is owned by a different thread");
            return 1;
        }
        connection->thread_owner = self;
        if (connection->transaction_owner != 0)
            connection->transaction_owner = self;
        return 0;
    }
    if (connection->transaction_owner == 0) {
        return 0;
    } else if (!pthread_equal(connection->transaction_owner, self)) {
        if (EnvCarrierMayRebind(connection->env)) {
            connection->transaction_owner = self;
            return 0;
        }
        char msg[256];
        err = 454;
        snprintf(msg, 255, "transaction is owned by a different thread, cannot make call from this context");
        SetError(connection, err, "CONTEXT", msg);
        return 1;
    }
    return 0;
}

PreparedPlan* ClearPlan(PreparedPlan* plan) {
/*  if the input is now different, we need to re-parse the statement */
    if ( plan->node_cxt ) {
        MemoryContextDelete(plan->node_cxt);
        plan->node_cxt = NULL;
        plan->plantreelist = NULL;
        plan->querytreelist = NULL;
        plan->stage = STMT_NEW;
    }

    return plan;
}