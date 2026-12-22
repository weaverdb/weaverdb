/*-------------------------------------------------------------------------
 *
 * BaseWeaverConnection.c
 *	  Base code to connect weaver to java
 *
 * Copyright (c) 2000-2024, Myron Scott  <myron@weaverdb.org>
 *
 *
 *
 *-------------------------------------------------------------------------
 */

#include <jni.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "connectionutil.h"

#include "WeaverStmtManager.h"
#include "WeaverValueExtractor.h"

#include "org_weaverdb_base_JniWeaverInitializer.h"
#include "org_weaverdb_base_BaseWeaverConnection.h"

#define BINDNULL  org_weaverdb_base_BaseWeaverConnection_bindNull
#define BINDSHORT  org_weaverdb_base_BaseWeaverConnection_bindShort
#define BINDINTEGER  org_weaverdb_base_BaseWeaverConnection_bindInteger
#define BINDSTRING  org_weaverdb_base_BaseWeaverConnection_bindString
#define BINDDOUBLE  org_weaverdb_base_BaseWeaverConnection_bindDouble
#define BINDFLOAT  org_weaverdb_base_BaseWeaverConnection_bindFloat
#define BINDCHARACTER  org_weaverdb_base_BaseWeaverConnection_bindCharacter
#define BINDBOOLEAN  org_weaverdb_base_BaseWeaverConnection_bindBoolean
#define BINDBINARY  org_weaverdb_base_BaseWeaverConnection_bindBinary
#define BINDBLOB  org_weaverdb_base_BaseWeaverConnection_bindBLOB
#define BINDDATE  org_weaverdb_base_BaseWeaverConnection_bindDate
#define BINDLONG  org_weaverdb_base_BaseWeaverConnection_bindLong
#define BINDFUNCTION  org_weaverdb_base_BaseWeaverConnection_bindFunction
#define BINDJAVA  org_weaverdb_base_BaseWeaverConnection_bindJava
#define BINDTEXT  org_weaverdb_base_BaseWeaverConnection_bindText
#define BINDSTREAM  org_weaverdb_base_BaseWeaverConnection_bindStream
#define BINDDIRECT  org_weaverdb_base_BaseWeaverConnection_bindDirect

static          javacache*      Cache;

static bool                     shuttingdown = false;

typedef struct commargs {
    JNIEnv*  env;
    jobject  target;
    int linkType;
} CommArgs;

static int transferin(void* arg,int type, void* buff,int run);
static int transferout(void* arg,int type, void* buff,int run);
static int pipeout(void* args,int type,void* buff,int run);
static int pipein(void* args,int type, void* buff,int run);
static int direct_pipeout(void* args,int type,void* buff,int run);
static int direct_pipein(void* args,int type, void* buff,int run);

#define GETSTMT(pointer) ((StmtMgr)(intptr_t)(pointer))

static ConnMgr getConnMgr(JNIEnv* env, jobject talker);
static jlong  checkError(JNIEnv* env, ConnMgr conn, jobject talker, StmtMgr link);
static jlong  reportErrorToJava(JNIEnv* env, jobject talker, jlong code, const char* text, const char* state);
static int   translateType(jint type);

static void setInputLink(JNIEnv* env, ConnMgr conn, jobject talkerObject, StmtMgr base, CommArgs* userspace);
static void setOutputLink(JNIEnv* env, ConnMgr conn, jobject talkerObject, StmtMgr base, CommArgs* userspace);

static ConnMgr allocateWeaver(JNIEnv* env,jstring username,jstring password,jstring database);

JNIEXPORT void JNICALL Java_org_weaverdb_base_JniWeaverInitializer_init(JNIEnv *env,jobject talkerObject, jstring jd)
{
    const char*    variables;

    shuttingdown = false;

    if ( (*env)->IsSameObject(env, jd, NULL) ) {
        (*env)->ThrowNew(env,(*env)->FindClass(env,"java/lang/UnsatisfiedLinkError"),"environment setup is not valid");
        return;
    }

    variables = (*env)->GetStringUTFChars(env,jd,NULL);
    if (variables == NULL) {
        return;
    }

    bool valid = initweaverbackend(variables);

    (*env)->ReleaseStringUTFChars(env, jd, variables);
    if ( !valid ) {
        const char *msg = weaver_startup_error();
        if (msg == NULL || msg[0] == '\0')
            msg = "environment not valid, see db log";
        /*
         * IllegalStateException, not UnsatisfiedLinkError. The Java
         * initializer catches UnsatisfiedLinkError to load the library
         * and retry; a data-directory failure must not look like that.
         */
        (*env)->ThrowNew(env,(*env)->FindClass(env,"java/lang/IllegalStateException"), msg);
        return;
    }

    if (Cache != NULL) {
        DropCache(env);
    }
    Cache = CreateCache(env);
}

JNIEXPORT void JNICALL Java_org_weaverdb_base_JniWeaverInitializer_close(JNIEnv *env,jobject talkerObject)
{
/*  shutdown any threads resources still hanging around */
    if ( prepareforshutdown() ) {
        shuttingdown = true;
        wrapupweaverbackend();
    }
    if ( Cache != NULL ) {
        DropCache(env);
        Cache = NULL;
    }
}

JNIEXPORT jlong JNICALL Java_org_weaverdb_base_BaseWeaverConnection_grabConnection
  (JNIEnv * env, jobject talkerObject, jstring theName, jstring thePassword, jstring theConnect)
 {
    if ( shuttingdown ) {            
        (*env)->ThrowNew(env,(*env)->FindClass(env,"org/weaverdb/ExecutionException"),"shutting down");
        return 0;
    }

    ConnMgr mgr = allocateWeaver(env,theName,thePassword,theConnect);

    if ( mgr == NULL || !IsValid(mgr) ) {
        DestroyWeaverConnection(mgr);
        mgr = NULL;
        (*env)->ThrowNew(env,Cache->exception,"User not valid");
    }
//  done grabbing
//  logging the id and creating statement space if logon is valid

    return (*env)->ExceptionOccurred(env) ? 0 : (jlong)mgr;
}

JNIEXPORT jlong JNICALL Java_org_weaverdb_base_BaseWeaverConnection_connectSubConnection
  (JNIEnv * env, jobject talkerObject) {
        ConnMgr  cparent = getConnMgr(env,talkerObject);

        if ( shuttingdown ) {
            (*env)->ThrowNew(env,(*env)->FindClass(env,"org/weaverdb/ExecutionException"),"shutting down");
            return 0;
        }
        ConnMgr mgr = CreateSubConnection(cparent);

        if ( mgr == NULL ) {
            (*env)->ThrowNew(env,Cache->exception,"could not create sub connection");
        } 
        
        return (jlong)mgr;
}

JNIEXPORT void JNICALL Java_org_weaverdb_base_BaseWeaverConnection_dispose
  (JNIEnv *env, jobject talkerObject, jlong linkid)
{
	if ( (*env)->ExceptionOccurred(env) ) (*env)->ExceptionClear(env);

        ConnMgr conn = getConnMgr(env,talkerObject);
        
        if (linkid != 0L) {
            StmtMgr mgr = GETSTMT(linkid);
            DestroyWeaverStmtManager(conn, mgr);
        } else {
            DestroyWeaverConnection(conn); 
        }
}

JNIEXPORT void JNICALL Java_org_weaverdb_base_BaseWeaverConnection_disposeConnection
  (JNIEnv * env, jclass clazz, jlong connid) 
{
	if ( (*env)->ExceptionOccurred(env) ) (*env)->ExceptionClear(env);
        
        if (connid != 0L) {
            DestroyWeaverConnection((ConnMgr)connid); 
        }
}

JNIEXPORT jlong JNICALL Java_org_weaverdb_base_BaseWeaverConnection_beginTransaction(JNIEnv *env, jobject talkerObject)
{
    ConnMgr ref = getConnMgr(env,talkerObject);
//	mark the beginning of the transaction
    if ( Begin(ref) ) {
        checkError(env, ref, talkerObject, NULL);
        return 0;
    } else {
        return GetTransactionId(ref);
    }
}

JNIEXPORT jlong JNICALL Java_org_weaverdb_base_BaseWeaverConnection_prepareStatement(JNIEnv *env, jobject talkerObject, jstring statement)
{
	const char* 	pass_stmt;	

        ConnMgr conn = getConnMgr(env,talkerObject);

        if (conn == NULL) {
            return 0;
        }

        if ( statement == NULL ) {
            (*env)->ThrowNew(env,Cache->exception,"no statement");
            return 0;
        }

        StmtMgr base = CreateWeaverStmtManager(conn);

        if (base != NULL) {
            pass_stmt = (*env)->GetStringUTFChars(env,statement,NULL);
            short result = ParseStatement(conn, base,pass_stmt);
            (*env)->ReleaseStringUTFChars(env,statement,pass_stmt);
            if (result) {
                checkError(env, conn, talkerObject, base);
                DestroyWeaverStmtManager(conn, base);
                base = NULL;
            }
        } else {
            (*env)->ThrowNew(env,Cache->exception,"statement space exhusted");
        }
        return (jlong)(intptr_t)base;
}

static void setInputLink(JNIEnv* env, ConnMgr conn, jobject talkerObject, StmtMgr base, CommArgs* userspace)
{
    const char*        varname;

    jstring theVar = (*env)->GetObjectField(env, userspace->target, Cache->iname);
    if ((*env)->ExceptionCheck(env)) {
        return;
    }
    jboolean direct = (*env)->IsInstanceOf(env, userspace->target, Cache->boundinchannel);

    if ((*env)->IsSameObject(env, theVar, NULL)) {
        if (!(*env)->ExceptionCheck(env))
            (*env)->ThrowNew(env, Cache->exception, "bind name is null");
        return;
    } else if ((*env)->GetStringUTFLength(env, theVar) > 63) {
        (*env)->DeleteLocalRef(env, theVar);
        if (!(*env)->ExceptionCheck(env))
            (*env)->ThrowNew(env, Cache->exception, "bind name is too long");
        return;
    }

    varname = (*env)->GetStringUTFChars(env, theVar, NULL);
    if (varname == NULL) {
        (*env)->DeleteLocalRef(env, theVar);
        return;
    }

    LinkInput(conn, base, varname, userspace->linkType, userspace, direct ? direct_pipein : transferin);

    (*env)->ReleaseStringUTFChars(env, theVar, varname);
    (*env)->DeleteLocalRef(env, theVar);
//  report errors
    checkError(env, conn, talkerObject, base);
}

static void setOutputLink(JNIEnv* env, ConnMgr conn, jobject talkerObject, StmtMgr base, CommArgs* userspace)
{
    jint index = (*env)->GetIntField(env, userspace->target, Cache->oindex);
    jboolean direct = (*env)->IsInstanceOf(env, userspace->target, Cache->boundoutchannel) || 
        (*env)->IsInstanceOf(env, userspace->target, Cache->boundoutreceiver);

    LinkOutput(conn, base, index, userspace->linkType, userspace, direct ? direct_pipeout : transferout);

//  report errors
    checkError(env, conn, talkerObject, base);
}

#define COMM_STACK_CAPACITY 32

JNIEXPORT jlong JNICALL Java_org_weaverdb_base_BaseWeaverConnection_executeStatement
  (JNIEnv *env, jobject talkerObject, jlong linkid, jobjectArray inputs)
{
    int x;
    jlong result = 0;
    ConnMgr conn = getConnMgr(env, talkerObject);
    StmtMgr ref = GETSTMT(linkid);
    if (conn == NULL || ref == NULL) {
        return 0;
    }

    jsize inSize = inputs != NULL ? (*env)->GetArrayLength(env, inputs) : 0;
    CommArgs stackData[COMM_STACK_CAPACITY];
    CommArgs *callData = stackData;
    jsize populated = 0;
    if (inSize > COMM_STACK_CAPACITY) {
        callData = (CommArgs *) calloc((size_t) inSize, sizeof(CommArgs));
        if (callData == NULL) {
            (*env)->ThrowNew(env, Cache->exception, "out of memory allocating input bindings");
            return 0;
        }
    }

    for (x = 0; x < inSize; x++) {
        jobject instep = (*env)->GetObjectArrayElement(env, inputs, x);
        if ((*env)->ExceptionCheck(env)) {
            goto cleanup;
        }
        callData[x].env = env;
        callData[x].target = instep;
        populated = x + 1;
        jint typeId = (*env)->CallIntMethod(env, instep, Cache->itypeid);
        if ((*env)->ExceptionCheck(env)) {
            goto cleanup;
        }
        callData[x].linkType = translateType(typeId);
        setInputLink(env, conn, talkerObject, ref, &callData[x]);
        if ((*env)->ExceptionCheck(env)) {
            goto cleanup;
        }
    }
// exec
    if ( Exec(conn, ref) ) {
// report errors
        checkError(env, conn, talkerObject, ref);
        result = 0;
    } else {
        result = Count(ref);
    }

cleanup:
    for (x = 0; x < populated; x++) {
        if (callData[x].target != NULL) {
            (*env)->DeleteLocalRef(env, callData[x].target);
        }
    }
    if (callData != stackData) {
        free(callData);
    }
    return result;
}

JNIEXPORT jboolean JNICALL Java_org_weaverdb_base_BaseWeaverConnection_fetchResults
  (JNIEnv *env, jobject talkerObject,jlong linkid, jobjectArray outputs)
{
    int x;
    jboolean result = JNI_FALSE;
    ConnMgr conn = getConnMgr(env, talkerObject);
    StmtMgr ref = GETSTMT(linkid);
    if (conn == NULL || ref == NULL) {
        return JNI_FALSE;
    }

    jsize inSize = outputs != NULL ? (*env)->GetArrayLength(env, outputs) : 0;
    CommArgs stackData[COMM_STACK_CAPACITY];
    CommArgs *callData = stackData;
    jsize populated = 0;
    if (inSize > COMM_STACK_CAPACITY) {
        callData = (CommArgs *) calloc((size_t) inSize, sizeof(CommArgs));
        if (callData == NULL) {
            (*env)->ThrowNew(env, Cache->exception, "out of memory allocating output bindings");
            return JNI_FALSE;
        }
    }

    for (x = 0; x < inSize; x++) {
        jobject instep = (*env)->GetObjectArrayElement(env, outputs, x);
        if ((*env)->ExceptionCheck(env)) {
            goto cleanup;
        }
        callData[x].env = env;
        callData[x].target = instep;
        populated = x + 1;
        jint typeId = (*env)->CallIntMethod(env, instep, Cache->otypeid);
        if ((*env)->ExceptionCheck(env)) {
            goto cleanup;
        }
        callData[x].linkType = translateType(typeId);
        setOutputLink(env, conn, talkerObject, ref, &callData[x]);
        if ((*env)->ExceptionCheck(env)) {
            goto cleanup;
        }
    }
//	fetch
//  pass results to java if there are no errors
    if ( Fetch(conn, ref) ) {
// report errors
        checkError(env, conn, talkerObject, ref);
        result = JNI_FALSE;
    } else {
        result = JNI_TRUE;
    }

cleanup:
    for (x = 0; x < populated; x++) {
        if (callData[x].target != NULL) {
            (*env)->DeleteLocalRef(env, callData[x].target);
        }
    }
    if (callData != stackData) {
        free(callData);
    }
    return result;
}

JNIEXPORT void JNICALL Java_org_weaverdb_base_BaseWeaverConnection_cancelTransaction
  (JNIEnv *env, jobject talkerObject)
{
    //	get proper agent	
    ConnMgr ref = getConnMgr(env, talkerObject);

    Cancel(ref);
}

JNIEXPORT void JNICALL Java_org_weaverdb_base_BaseWeaverConnection_prepareTransaction(JNIEnv *env, jobject talkerObject)
{
    ConnMgr base = getConnMgr(env,talkerObject);
	
    /* prepare transaction for commit */
	if ( Prepare(base) ) {
	    checkError(env, base, talkerObject, NULL);
	}
}


JNIEXPORT void JNICALL Java_org_weaverdb_base_BaseWeaverConnection_commitTransaction
  (JNIEnv *env, jobject talkerObject)
{
    ConnMgr base = getConnMgr(env,talkerObject);
        
    /* commit the current transaction */
	if ( Commit(base) ) {
        checkError(env, base, talkerObject, NULL);
	}
}

JNIEXPORT void JNICALL Java_org_weaverdb_base_BaseWeaverConnection_abortTransaction
  (JNIEnv *env, jobject talkerObject)
{
    ConnMgr base = getConnMgr(env,talkerObject);

    /* abort the current transaction */
	if ( Rollback(base) ) {
		checkError(env, base, talkerObject, NULL);
	}
}


JNIEXPORT void JNICALL Java_org_weaverdb_base_BaseWeaverConnection_beginProcedure
  (JNIEnv *env, jobject talkerObject)
{
    ConnMgr base = getConnMgr(env,talkerObject);

    /* begin procedure block */
	if ( BeginProcedure(base) ) {
		checkError(env, base, talkerObject, NULL);
	}
}


JNIEXPORT void JNICALL Java_org_weaverdb_base_BaseWeaverConnection_endProcedure
  (JNIEnv *env, jobject talkerObject)
{
    ConnMgr base = getConnMgr(env,talkerObject);

    /* end procedure block */
	if ( EndProcedure(base) ) {
		checkError(env, base, talkerObject, NULL);
	}
}

JNIEXPORT jlong JNICALL Java_org_weaverdb_base_BaseWeaverConnection_getCommandId
  (JNIEnv *env, jobject talkerObject, jlong link)
{
    //	get proper agent	
        StmtMgr base = GETSTMT(link);

	return GetCommandId(base);
}

JNIEXPORT jlong JNICALL Java_org_weaverdb_base_BaseWeaverConnection_getTransactionId
  (JNIEnv *env, jobject talkerObject)
{
    //	get proper agent	
    ConnMgr base = getConnMgr(env,talkerObject);

    return GetTransactionId(base);
}

JNIEXPORT void JNICALL Java_org_weaverdb_base_BaseWeaverConnection_streamExec
  (JNIEnv * env, jobject talkerObject, jstring statement)
{
    const char*  state;
    CommArgs     commenv;

    commenv.env = env;
    commenv.target = talkerObject;
    //	get proper agent
    ConnMgr base = getConnMgr(env, talkerObject);
    if (base == NULL) {
        return;
    }
    if (statement == NULL) {
        (*env)->ThrowNew(env, Cache->exception, "no statement");
        return;
    }

    state = (*env)->GetStringUTFChars(env, statement, NULL);
    if (state == NULL) {
        return;
    }

    ConnectStdIO(base, &commenv, pipein, pipeout);

    /*
     * StreamExec returns 0 when the statement ran, and non-zero when it
     * failed. The failure is already on the connection; surface it.
     */
    short rc = StreamExec(base, (char*) state);

    (*env)->ReleaseStringUTFChars(env, statement, state);

    if (rc != 0) {
        checkError(env, base, talkerObject, NULL);
    }

    DisconnectStdIO(base);
}

static ConnMgr getConnMgr(JNIEnv* env, jobject talker) {
    ConnMgr ref = NULL;
    if ( shuttingdown ) {
        ref = NULL;
    } else {
        jlong pointer = (*env)->GetLongField(env,talker,Cache->nativePointer);
        ref = (ConnMgr)(intptr_t)pointer;

        if ( !IsValid(ref) ) {
            if (!(*env)->ExceptionCheck(env) ) {
                (*env)->ThrowNew(env,Cache->exception,"agent not valid");   
            }
            ref = NULL;
        }
    }
    return ref;
}

static jlong checkError(JNIEnv* env, ConnMgr conn, jobject talkerObject, StmtMgr base)
{
        const char* errtxt;
        const char* statetxt;
        jlong code = ReportError(conn, base, &errtxt, &statetxt);
        return reportErrorToJava(env, talkerObject, code, errtxt, statetxt);
}

static jlong reportErrorToJava(JNIEnv* env,jobject talkerObject,jlong code, const char* errtxt, const char* statetxt)
{
    if (code != 0 ) {
        jthrowable existing = (*env)->ExceptionOccurred(env);
        char combo[255];

        if ( !errtxt ) errtxt = "no error text";
        if ( !statetxt ) statetxt = "NOSTATE";

        snprintf(combo, sizeof(combo), "%s: %s -- err: %d", statetxt, errtxt, (int)code);
        if ((*env)->IsSameObject(env, existing, NULL)) {
            (*env)->ThrowNew(env, Cache->exception, combo);
        } else {
            /* Clear the pending exception before calling any JNI constructors or methods. */
            (*env)->ExceptionClear(env);
            jstring jmsg = (*env)->NewStringUTF(env, combo);
            if (jmsg != NULL) {
                jthrowable throwObj = (*env)->NewObject(env, Cache->exception, Cache->ecstor, jmsg);
                (*env)->DeleteLocalRef(env, jmsg);
                if (throwObj != NULL) {
                    (*env)->CallVoidMethod(env, throwObj, Cache->suppressed, existing);
                    if ((*env)->ExceptionCheck(env)) {
                        (*env)->ExceptionClear(env);
                    }
                    (*env)->Throw(env, throwObj);
                    (*env)->DeleteLocalRef(env, throwObj);
                } else {
                    if ((*env)->ExceptionCheck(env)) {
                        (*env)->ExceptionClear(env);
                    }
                    (*env)->Throw(env, existing);
                }
            } else {
                if ((*env)->ExceptionCheck(env)) {
                    (*env)->ExceptionClear(env);
                }
                (*env)->Throw(env, existing);
            }
            (*env)->DeleteLocalRef(env, existing);
        }
    }

    return code;
}

static int transferin(void* arg,int type, void* buff,int run)
{
    CommArgs* comm = arg;
    JNIEnv*  env = comm->env;
    jobject target = comm->target;

    if ((*env)->IsSameObject(env,target,NULL)) {
        return PIPING_ERROR;
    }
    jobject value = (*env)->GetObjectField(env, target, Cache->ivalue);
    if ((*env)->ExceptionCheck(env)) {
        return PIPING_ERROR;
    }

    if ((*env)->IsSameObject(env,value,NULL)) {
        return NULL_VALUE;
    }

    int checkTrunc = PassInValue(env,type,value,buff,run);
    (*env)->DeleteLocalRef(env, value);
    if (checkTrunc == TRUNCATION_VALUE && !(*env)->ExceptionCheck(env)) {
        (*env)->ThrowNew(env,Cache->truncation,"binary truncation");
    }

    return checkTrunc;
}

static int transferout(void* arg,int type, void* buff,int run)
{
    CommArgs* comm = arg;
    JNIEnv*  env = comm->env;
    jobject target = comm->target;
                
    if ((*env)->IsSameObject(env,target,NULL)) {
        return NULL_VALUE;
    }

    return PassOutValue(env,type,target, buff, run);
}

static int direct_pipeout(void* arg,int type, void* buff,int run)
{
    CommArgs* comm = arg;
    JNIEnv*  env = comm->env;
    jobject target = comm->target;
    
    if ((*env)->IsSameObject(env,target,NULL)) {
        return PIPING_ERROR;
    }

    if (type == METANAMETYPE) {
        return PassOutValue(env,type,target, buff, run);
    } else if (buff == NULL) {
        int res = (*env)->CallIntMethod(env,target,Cache->pipeout,NULL);
        return (*env)->ExceptionCheck(env) ? PIPING_ERROR : res;
    } else {
        jobject jb = (*env)->NewDirectByteBuffer(env,buff,run);

        if ( jb != NULL ) {
            int len = (*env)->CallIntMethod(env,target,Cache->pipeout,jb);
            (*env)->DeleteLocalRef(env, jb);
            if ( (*env)->ExceptionCheck(env) ) {
                return PIPING_ERROR;
            }
            return len;
        } else {
            if ( (*env)->ExceptionCheck(env) ) {
                return PIPING_ERROR;
            }
            return -1;
        }
    }
}

static int direct_pipein(void* arg,int type, void* buff,int run)
{
    CommArgs* comm = arg;
    JNIEnv*  env = comm->env;
    jobject target = comm->target;
        
    if ((*env)->IsSameObject(env,target,NULL)) {
        return PIPING_ERROR;
    }

    if (buff == NULL) {
        int res = (*env)->CallIntMethod(env,target,Cache->pipein,NULL);
        return (*env)->ExceptionCheck(env) ? PIPING_ERROR : res;
    }

    jobject jb = (*env)->NewDirectByteBuffer(env,buff,run);

    if ( jb != NULL ) {
        jint count = (*env)->CallIntMethod(env,target,Cache->pipein,jb);
        (*env)->DeleteLocalRef(env, jb);

        if ( (*env)->ExceptionCheck(env) ) {
            return PIPING_ERROR;
        }

        return count;
    } else {
        if ( (*env)->ExceptionCheck(env) ) {
            return PIPING_ERROR;
        }
        return -1;
    }
}

static int pipeout(void* args,int type, void* buff,int run)
{
    CommArgs*  commargs = args;
    JNIEnv*    env = commargs->env;
    jobject    target = commargs->target;
    
    if ((*env)->IsSameObject(env,target,NULL)) {
        return PIPING_ERROR;
    }

    if (buff == NULL) {
        int res = (*env)->CallIntMethod(env,target,Cache->infoout,NULL);
        return (*env)->ExceptionCheck(env) ? PIPING_ERROR : res;
    }

    if (run < 0) {
        return PIPING_ERROR;
    }

    jbyteArray jb = (*env)->NewByteArray(env,run);

    if ( jb != NULL ) {
        if (run > 0) {
            (*env)->SetByteArrayRegion(env,jb,0,run,(jbyte*)(buff));
        }
        int len = (*env)->CallIntMethod(env,target,Cache->infoout,jb);
        (*env)->DeleteLocalRef(env, jb);
        if ( (*env)->ExceptionCheck(env) ) {
            return PIPING_ERROR;
        }
        return len;
    } else {
        if ( (*env)->ExceptionCheck(env) ) {
            return PIPING_ERROR;
        }
        return -1;
    }
}

static int pipein(void* args,int type, void* buff,int run)
{
    CommArgs*  commargs = args;
    JNIEnv*    env = commargs->env;
    jobject    target = commargs->target;

    if ((*env)->IsSameObject(env,target,NULL)) {
        return PIPING_ERROR;
    }

    if (buff == NULL || run <= 0) {
        return 0;
    }
    
    jbyteArray jb = (*env)->NewByteArray(env,run);

    if ( jb != NULL ) {
        jint count = (*env)->CallIntMethod(env,target,Cache->infoin,jb);
        if ( (*env)->ExceptionCheck(env) ) {
            (*env)->DeleteLocalRef(env, jb);
            return PIPING_ERROR;
        }
        if ( count > run ) {
            (*env)->DeleteLocalRef(env, jb);
            return PIPING_ERROR;
        }
        if ( count > 0 ) {
            (*env)->GetByteArrayRegion(env,jb,0,count,(jbyte*)(buff));
            if ( (*env)->ExceptionCheck(env) ) {
                (*env)->DeleteLocalRef(env, jb);
                return PIPING_ERROR;
            }
        }
        (*env)->DeleteLocalRef(env, jb);
        return count;
    } else {
        if ( (*env)->ExceptionCheck(env) ) {
            return PIPING_ERROR;
        }
        return -1;
    }
}

static ConnMgr allocateWeaver(JNIEnv* env, jstring username,jstring password,jstring connection) {
    char pass[256];
    char name[256];
    char conn[256];
    const char* errMsg = NULL;

    pass[0] = '\0';
    name[0] = '\0';
    conn[0] = '\0';

    if (!(*env)->IsSameObject(env, username, NULL) && !(*env)->IsSameObject(env, password, NULL)) {
        jsize passUtflen = (*env)->GetStringUTFLength(env, password);
        jsize nameUtflen = (*env)->GetStringUTFLength(env, username);
        if (passUtflen >= 0 && passUtflen < (jsize)(sizeof(pass) - 1)
                && nameUtflen >= 0 && nameUtflen < (jsize)(sizeof(name) - 1)) {
            jsize passChars = (*env)->GetStringLength(env, password);
            jsize nameChars = (*env)->GetStringLength(env, username);
            (*env)->GetStringUTFRegion(env, password, 0, passChars, pass);
            (*env)->GetStringUTFRegion(env, username, 0, nameChars, name);
            pass[passUtflen] = '\0';
            name[nameUtflen] = '\0';
        } else {
            errMsg = "Invalid username or password - too many characters";
        }
    }

    if (!(*env)->IsSameObject(env, connection, NULL)) {
        jsize connUtflen = (*env)->GetStringUTFLength(env, connection);
        if (connUtflen >= 0 && connUtflen < (jsize)(sizeof(conn) - 1)) {
            jsize connChars = (*env)->GetStringLength(env, connection);
            (*env)->GetStringUTFRegion(env, connection, 0, connChars, conn);
            conn[connUtflen] = '\0';
        } else {
            errMsg = "Invalid database - too many characters";
        }
    }

    if (errMsg != NULL) {
        if (!(*env)->ExceptionCheck(env)) {
            (*env)->ThrowNew(env, Cache->exception, errMsg);
        }
        return NULL;
    }

    return CreateWeaverConnection(name, pass, conn);
}

static int translateType(jint type) {
      switch(type)
        {
            case BINDSHORT:
                return INT2TYPE;
            case BINDINTEGER:
                return INT4TYPE;
            case BINDSTRING:
                return VARCHARTYPE;
            case BINDCHARACTER:
                return CHARTYPE;                   
            case BINDBOOLEAN:
                return  BOOLTYPE;     
            case BINDBINARY:
                return  BYTEATYPE;  
            case BINDJAVA:
                return  JAVATYPE;
            case BINDBLOB:
                return  BLOBTYPE;
            case BINDTEXT:
                return  TEXTTYPE;
            case BINDDATE:
                return  TIMESTAMPTYPE;                   
            case BINDDOUBLE:
                return  DOUBLETYPE;
            case BINDFLOAT:
                return  FLOATTYPE;
            case BINDLONG:
                return  LONGTYPE;
            case BINDFUNCTION:
                return  FUNCTIONTYPE;                             
            case BINDSTREAM:
            case BINDDIRECT:
                return  STREAMTYPE;
            default:
                return BINDNULL;
        }    
}

