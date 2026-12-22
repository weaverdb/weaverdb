/*-------------------------------------------------------------------------
 *
 *	WeaverValueExtractor.c

 *
 * Copyright (c) 2000-2024, Myron Scott  <myron@weaverdb.org>
 *
 *
 *
 *-------------------------------------------------------------------------
 */
#include <jni.h>
#include <stdio.h>
#include <string.h>

#include "WeaverStmtManager.h"
#include "WeaverValueExtractor.h"
#include "WeaverInterface.h"


static javacache CachedClasses;

static javacache*  Cache = &CachedClasses;

static int ExtractShortValue(JNIEnv* env, jobject target, void* data, int len);
static int ExtractIntValue(JNIEnv* env, jobject target, void* data, int len);
static int ExtractStringValue(JNIEnv* env,   jobject target, void* data, int len);
static int ExtractCharacterValue(JNIEnv* env,   jobject target, void* data, int len);
static int ExtractBooleanValue(JNIEnv* env,   jobject target, void* data, int len);
static int ExtractFloatValue(JNIEnv* env,   jobject target, void* data, int len);
static int ExtractDoubleValue(JNIEnv* env,   jobject target, void* data, int len);
static int ExtractLongValue(JNIEnv* env,   jobject target, void* data, int len);
static int ExtractDateValue(JNIEnv* env,   jobject target, void* data, int len);
static int ExtractByteArrayValue(JNIEnv* env,   jobject target, void* data, int len);
static int ExtractBytes(JNIEnv* env,jbyteArray target, void* data, int len);
static int MoveData(void* dest, const void* src, int len);

static jclass
findGlobalClass(JNIEnv* env, const char* name) {
    jclass local = (*env)->FindClass(env, name);
    if (local == NULL) {
        return NULL;
    }
    jclass global = (*env)->NewGlobalRef(env, local);
    (*env)->DeleteLocalRef(env, local);
    return global;
}

static void
deleteGlobalRefIfSet(JNIEnv* env, jobject* ref) {
    if (*ref != NULL) {
        (*env)->DeleteGlobalRef(env, *ref);
        *ref = NULL;
    }
}

javacache*  CreateCache(JNIEnv* env) {
    memset(&CachedClasses, 0, sizeof(CachedClasses));
	/* exceptions  */
    CachedClasses.exception = findGlobalClass(env, "org/weaverdb/ExecutionException");
    CachedClasses.ecstor = (*env)->GetMethodID(env, CachedClasses.exception, "<init>", "(Ljava/lang/String;)V");
    CachedClasses.suppressed = (*env)->GetMethodID(env, CachedClasses.exception, "addSuppressed", "(Ljava/lang/Throwable;)V");
    CachedClasses.truncation = findGlobalClass(env, "org/weaverdb/base/BinaryTruncation");
    /*  boundary objects */
    jclass talker = (*env)->FindClass(env, "org/weaverdb/base/BaseWeaverConnection");
    jclass boundin = (*env)->FindClass(env, "org/weaverdb/base/BoundInput");
    CachedClasses.boundinchannel = findGlobalClass(env, "org/weaverdb/base/BoundInputChannel");
    jclass boundout = (*env)->FindClass(env, "org/weaverdb/base/BoundOutput");
    CachedClasses.boundoutchannel = findGlobalClass(env, "org/weaverdb/base/BoundOutputChannel");
    CachedClasses.boundoutreceiver = findGlobalClass(env, "org/weaverdb/base/BoundOutputReceiver");
    /*  field ids  */
    CachedClasses.nativePointer = (*env)->GetFieldID(env, talker, "nativePointer", "J");

    CachedClasses.oindex = (*env)->GetFieldID(env, boundout, "index", "I");
    CachedClasses.oname = (*env)->GetFieldID(env, boundout, "columnName", "Ljava/lang/String;");
    CachedClasses.ovalue = (*env)->GetFieldID(env, boundout, "value", "Ljava/lang/Object;");

    CachedClasses.iname = (*env)->GetFieldID(env, boundin, "name", "Ljava/lang/String;");
    CachedClasses.ivalue = (*env)->GetFieldID(env, boundin, "value", "Ljava/lang/Object;");

    CachedClasses.pipein = (*env)->GetMethodID(env, boundin, "pipeIn", "(Ljava/nio/ByteBuffer;)I");
    CachedClasses.pipeout = (*env)->GetMethodID(env, boundout, "pipeOut", "(Ljava/nio/ByteBuffer;)I");
    CachedClasses.infoin = (*env)->GetMethodID(env, talker, "pipeIn", "([B)I");
    CachedClasses.infoout = (*env)->GetMethodID(env, talker, "pipeOut", "([B)I");
    CachedClasses.itypeid = (*env)->GetMethodID(env, boundin, "getTypeId", "()I");
    CachedClasses.otypeid = (*env)->GetMethodID(env, boundout, "getTypeId", "()I");
    (*env)->DeleteLocalRef(env, talker);
    (*env)->DeleteLocalRef(env, boundin);
    (*env)->DeleteLocalRef(env, boundout);
    /*  output types */
    CachedClasses.floattype = findGlobalClass(env, "java/lang/Float");
    CachedClasses.floatvalue = (*env)->GetMethodID(env, CachedClasses.floattype, "floatValue", "()F");
    CachedClasses.createfloat = (*env)->GetMethodID(env, CachedClasses.floattype, "<init>", "(F)V");

    CachedClasses.doubletype = findGlobalClass(env, "java/lang/Double");
    CachedClasses.doublevalue = (*env)->GetMethodID(env, CachedClasses.doubletype, "doubleValue", "()D");
    CachedClasses.createdouble = (*env)->GetMethodID(env, CachedClasses.doubletype, "<init>", "(D)V");

    CachedClasses.booltype = findGlobalClass(env, "java/lang/Boolean");
    CachedClasses.boolvalue = (*env)->GetMethodID(env, CachedClasses.booltype, "booleanValue", "()Z");
    CachedClasses.createbool = (*env)->GetMethodID(env, CachedClasses.booltype, "<init>", "(Z)V");

    CachedClasses.shorttype = findGlobalClass(env, "java/lang/Short");
    CachedClasses.shortvalue = (*env)->GetMethodID(env, CachedClasses.shorttype, "shortValue", "()S");
    CachedClasses.createshort = (*env)->GetMethodID(env, CachedClasses.shorttype, "<init>", "(S)V");

    CachedClasses.inttype = findGlobalClass(env, "java/lang/Integer");
    CachedClasses.intvalue = (*env)->GetMethodID(env, CachedClasses.inttype, "intValue", "()I");
    CachedClasses.createint = (*env)->GetMethodID(env, CachedClasses.inttype, "<init>", "(I)V");

    CachedClasses.chartype = findGlobalClass(env, "java/lang/Character");
    CachedClasses.charvalue = (*env)->GetMethodID(env, CachedClasses.chartype, "charValue", "()C");
    CachedClasses.createchar = (*env)->GetMethodID(env, CachedClasses.chartype, "<init>", "(C)V");

    CachedClasses.longtype = findGlobalClass(env, "java/lang/Long");
    CachedClasses.longvalue = (*env)->GetMethodID(env, CachedClasses.longtype, "longValue", "()J");
    CachedClasses.createlong = (*env)->GetMethodID(env, CachedClasses.longtype, "<init>", "(J)V");

    CachedClasses.datetype = findGlobalClass(env, "java/util/Date");
    CachedClasses.datevalue = (*env)->GetMethodID(env, CachedClasses.datetype, "getTime", "()J");
    CachedClasses.createdate = (*env)->GetMethodID(env, CachedClasses.datetype, "<init>", "(J)V");

    CachedClasses.stringtype = findGlobalClass(env, "java/lang/String");
    CachedClasses.createstring = (*env)->GetMethodID(env, CachedClasses.stringtype, "<init>", "([BLjava/nio/charset/Charset;)V");
    CachedClasses.stringgetbytes = (*env)->GetMethodID(env, CachedClasses.stringtype, "getBytes", "(Ljava/nio/charset/Charset;)[B");

    jclass charsets = (*env)->FindClass(env, "java/nio/charset/StandardCharsets");
    if (charsets != NULL) {
        jfieldID utf8Field = (*env)->GetStaticFieldID(env, charsets, "UTF_8", "Ljava/nio/charset/Charset;");
        if (utf8Field != NULL) {
            jobject utf8Local = (*env)->GetStaticObjectField(env, charsets, utf8Field);
            if (utf8Local != NULL) {
                CachedClasses.utf8charset = (*env)->NewGlobalRef(env, utf8Local);
                (*env)->DeleteLocalRef(env, utf8Local);
            }
        }
        (*env)->DeleteLocalRef(env, charsets);
    }

    return &CachedClasses;
}

javacache*  DropCache(JNIEnv* env) {
	/* exceptions and boundary classes */
    deleteGlobalRefIfSet(env, (jobject*)&CachedClasses.exception);
    deleteGlobalRefIfSet(env, (jobject*)&CachedClasses.truncation);
    deleteGlobalRefIfSet(env, (jobject*)&CachedClasses.boundinchannel);
    deleteGlobalRefIfSet(env, (jobject*)&CachedClasses.boundoutchannel);
    deleteGlobalRefIfSet(env, (jobject*)&CachedClasses.boundoutreceiver);
    /*  output types */
    deleteGlobalRefIfSet(env, (jobject*)&CachedClasses.floattype);
    deleteGlobalRefIfSet(env, (jobject*)&CachedClasses.doubletype);
    deleteGlobalRefIfSet(env, (jobject*)&CachedClasses.booltype);
    deleteGlobalRefIfSet(env, (jobject*)&CachedClasses.shorttype);
    deleteGlobalRefIfSet(env, (jobject*)&CachedClasses.inttype);
    deleteGlobalRefIfSet(env, (jobject*)&CachedClasses.chartype);
    deleteGlobalRefIfSet(env, (jobject*)&CachedClasses.longtype);
    deleteGlobalRefIfSet(env, (jobject*)&CachedClasses.datetype);
    deleteGlobalRefIfSet(env, (jobject*)&CachedClasses.stringtype);
    deleteGlobalRefIfSet(env, &CachedClasses.utf8charset);

    memset(&CachedClasses, 0, sizeof(CachedClasses));
    return &CachedClasses;
}

int PassInValue(JNIEnv* env,int passType,jobject object,void* data, int length) {
    if ( (*env)->IsSameObject(env,NULL,object) ) {
        return NULL_VALUE;
    } else {
	switch( passType )
	{
            case INT2TYPE:
                return ExtractShortValue(env,object,data,length);
            case INT4TYPE:
                return ExtractIntValue(env,object,data,length);
            case VARCHARTYPE:
                return ExtractStringValue(env,object,data,length);
            case CHARTYPE:
                return ExtractCharacterValue(env,object,data,length);
            case BOOLTYPE:
                return ExtractBooleanValue(env,object,data,length);
            case BYTEATYPE:
                return ExtractByteArrayValue(env,object,data,length);
            case TIMESTAMPTYPE:
                return ExtractDateValue(env,object,data,length);
            case DOUBLETYPE:
                return ExtractDoubleValue(env,object,data,length);
            case FLOATTYPE:
                return ExtractFloatValue(env,object,data,length);
            case LONGTYPE:
                return ExtractLongValue(env,object,data,length);
            case BLOBTYPE:
            case TEXTTYPE:
            case SLOTTYPE:
            case JAVATYPE:
                return ExtractByteArrayValue(env,object,data,length);
            case STREAMTYPE:
                /* should not get here */
                break;
            default:
                break;
	    }
    }
    return 0;
}

int
ExtractShortValue(JNIEnv* env, jobject target, void* data, int len) {
    if ((*env)->IsInstanceOf(env,target,Cache->shorttype)) {
        union {
            char    buffer[2];
            jshort    val;
        }   convert;
        convert.val = (*env)->CallShortMethod(env,target,Cache->shortvalue);
        MoveData(data,convert.buffer,2);
        return 2;
    } else if (!(*env)->ExceptionOccurred(env) ) {
        (*env)->ThrowNew(env,Cache->exception,"passed in value is not a Number");    
    }
    return 0;
}

int
ExtractIntValue(JNIEnv* env, jobject target, void* data, int len) {
    if ((*env)->IsInstanceOf(env,target,Cache->inttype)) {
        union {
            char    buffer[4];
            jint    val;
        }   convert;
        convert.val = (*env)->CallIntMethod(env,target,Cache->intvalue);
        MoveData(data,convert.buffer,4);
        return 4;
    } else if (!(*env)->ExceptionOccurred(env) ) {
        (*env)->ThrowNew(env,Cache->exception,"passed in value is not a Number");    
    }
    return 0;
}

int
ExtractStringValue(JNIEnv* env, jobject target, void* data, int max) {
    if ((*env)->IsInstanceOf(env, target, Cache->stringtype)) {
        jbyteArray utf8 = (jbyteArray)(*env)->CallObjectMethod(
                env, target, Cache->stringgetbytes, Cache->utf8charset);
        if (utf8 == NULL || (*env)->ExceptionCheck(env)) {
            if (utf8 != NULL) {
                (*env)->DeleteLocalRef(env, utf8);
            }
            return PIPING_ERROR;
        }
        jsize len = (*env)->GetArrayLength(env, utf8);
        if (data != NULL) {
            if (len > max) {
                (*env)->DeleteLocalRef(env, utf8);
                return TRUNCATION_VALUE;
            }
            if (len > 0) {
                (*env)->GetByteArrayRegion(env, utf8, 0, len, (jbyte*) data);
            }
        }
        (*env)->DeleteLocalRef(env, utf8);
        return len;
    } else if (!(*env)->ExceptionCheck(env)) {
        (*env)->ThrowNew(env, Cache->exception, "passed in value is not a String");
    }
    return 0;
}

int
ExtractCharacterValue(JNIEnv* env, jobject target, void* data, int len) {
    if ( (*env)->IsInstanceOf(env,target,Cache->chartype) ) {
        jchar val = (*env)->CallCharMethod(env,target,Cache->charvalue);
        unsigned char c = (unsigned char) (val & 0xFF);
        MoveData(data, &c, 1);
        return 1;
    } else if (!(*env)->ExceptionCheck(env) ) {
        (*env)->ThrowNew(env,Cache->exception,"passed in value is not a Character");    
    }
    return 0;
}

int
ExtractBooleanValue(JNIEnv* env, jobject target, void* data, int len) {
    if ( (*env)->IsInstanceOf(env,target,Cache->booltype) ) {
        union {
            char    buffer[1];
            jboolean    val;
        }   convert;
        convert.val = (*env)->CallBooleanMethod(env,target,Cache->boolvalue);
        MoveData(data,convert.buffer,1);
        return 1;
    } else if (!(*env)->ExceptionCheck(env) ) {
        (*env)->ThrowNew(env,Cache->exception,"passed in value is not a Boolean");    
    }
    return 0;
}

int
ExtractFloatValue(JNIEnv* env, jobject target, void* data, int len) {
    if ( (*env)->IsInstanceOf(env,target,Cache->floattype) ) {
        union {
            char    buffer[4];
            jfloat  val;
        }   convert;

        convert.val = (*env)->CallFloatMethod(env,target,Cache->floatvalue);            
        MoveData(data,convert.buffer,4);
        return 4;
    } else if (!(*env)->ExceptionCheck(env) ) {
        (*env)->ThrowNew(env,Cache->exception,"passed in value is not a Float");    
    }
    return 0;
}

int
ExtractDoubleValue(JNIEnv* env, jobject target, void* data, int len) {
    if ( (*env)->IsInstanceOf(env,target,Cache->doubletype) ) {
        union {
            char    buffer[8];
            jdouble  val;
        }   convert;

        convert.val = (*env)->CallDoubleMethod(env,target,Cache->doublevalue);            
        MoveData(data,convert.buffer,8);
        return 8;
    } else if (!(*env)->ExceptionCheck(env) ) {
        (*env)->ThrowNew(env,Cache->exception,"passed in value is not a Double");    
    }
    return 0;
}

int
ExtractLongValue(JNIEnv* env, jobject target, void* data, int len) {
    if ( (*env)->IsInstanceOf(env,target,Cache->longtype) ) {
        union {
            char    buffer[8];
            jlong   val;
        }   convert;
        convert.val = (*env)->CallLongMethod(env,target,Cache->longvalue);
        MoveData(data,convert.buffer,8);
        return 8;
    } else if (!(*env)->ExceptionCheck(env) ) {
        (*env)->ThrowNew(env,Cache->exception,"passed in value is not a Long");    
    }
    return 0;
}


int
ExtractDateValue(JNIEnv* env, jobject target, void* data, int len) {
    if ( (*env)->IsInstanceOf(env,target,Cache->datetype) ) {
        union {
            char    buffer[8];
            jdouble  val;
        }   convert;

        convert.val = (jdouble)(*env)->CallLongMethod(env,target,Cache->datevalue);
        convert.val /= 1000;
        convert.val -= (10957 * 86400);

        MoveData(data,convert.buffer,8);
        return 8;
    } else if (!(*env)->ExceptionCheck(env) ) {
            (*env)->ThrowNew(env,Cache->exception,"passed in value is not a Date");    
    }
    return 0;
}


int
ExtractByteArrayValue(JNIEnv* env, jobject target, void* data, int len) {
    return ExtractBytes(env,(jbyteArray)target,data,len);
}

static int ExtractBytes(JNIEnv* env,jbyteArray target,void* data, int len) {
    jsize       length = (*env)->GetArrayLength(env,target);
    if (data != NULL) {
        if (len < length) {
            return TRUNCATION_VALUE;
        }
        (*env)->GetByteArrayRegion(env, target, 0, length, (jbyte*) data);
    }
    return length;
}

static int MoveData(void* dest, const void* src, int len) {
    if (src == NULL || dest == NULL) return 0;
    memmove(dest, src, len);
    return len;
}

static jobject CreateShortField(const jshort* var, JNIEnv* env) {
    return (*env)->NewObject(env,Cache->shorttype,Cache->createshort,*var);
}

static jobject CreateIntField(const jint* var, JNIEnv* env) {
    return (*env)->NewObject(env,Cache->inttype,Cache->createint,*var);
}
static jobject CreateCharField(const unsigned char* var, JNIEnv* env) {
    jchar ch = (jchar)(*var);
    return (*env)->NewObject(env,Cache->chartype,Cache->createchar,ch);
}

static jobject CreateBooleanField(const char* var, JNIEnv* env) {
    jboolean flag = ( *var ) ? JNI_TRUE : JNI_FALSE;
    return (*env)->NewObject(env,Cache->booltype,Cache->createbool,flag);
}

static jobject CreateStringField(const char* var, int length, JNIEnv* env) {
    if (length < 0) {
        return NULL;
    }
    jbyteArray bytes = (*env)->NewByteArray(env, length);
    if (bytes == NULL) {
        return NULL;
    }
    if (length > 0) {
        (*env)->SetByteArrayRegion(env, bytes, 0, length, (const jbyte*) var);
        if ((*env)->ExceptionCheck(env)) {
            (*env)->DeleteLocalRef(env, bytes);
            return NULL;
        }
    }
    jobject str = (*env)->NewObject(env, Cache->stringtype, Cache->createstring, bytes, Cache->utf8charset);
    (*env)->DeleteLocalRef(env, bytes);
    return str;
}
static jobject CreateBinaryField(const char* var, int length, JNIEnv* env) {
    jbyteArray jb = (*env)->NewByteArray(env,length);
    if ( jb == NULL ) {
        if ( !(*env)->ExceptionCheck(env) ) {
            (*env)->ThrowNew(env,Cache->exception,"binary fetch");
        }
        return NULL;
    }
    if (length > 0) {
        (*env)->SetByteArrayRegion(env,jb,0,length,(const jbyte*)var);
    }
    return (jobject)jb;
}
static jobject CreateDoubleField(const jdouble* var, JNIEnv* env) {
    return (*env)->NewObject(env,Cache->doubletype,Cache->createdouble,*var);
}

static jobject CreateFloatField(const jfloat* var, JNIEnv* env) {
    return (*env)->NewObject(env,Cache->floattype,Cache->createfloat,*var);
}

static jobject CreateDateField(const jdouble* var, JNIEnv* env) {
    jdouble ms = (*var + (10957.0 * 86400.0)) * 1000.0;
    return (*env)->NewObject(env,Cache->datetype,Cache->createdate,(jlong)ms);
}

static jobject CreateLongField(const jlong* var, JNIEnv* env) {
    return (*env)->NewObject(env,Cache->longtype,Cache->createlong,*var);
}

int PassOutValue(JNIEnv* env,int passType, jobject target, void* data, int length) {
    jobject setval = NULL;

    if (target == NULL ) return 0;
    if ( (*env)->IsSameObject(env,target,NULL)) return 0;


    if ( data == NULL || length == NULL_VALUE ) {
        (*env)->SetObjectField(env,target,Cache->ovalue,NULL);
        return 0;
    } else if (passType == METANAMETYPE) {
        setval = CreateStringField(data,length,env);
        (*env)->SetObjectField(env,target,Cache->oname,setval);
        (*env)->DeleteLocalRef(env,setval);
         return length;
    } else {
        switch(passType) {
            case INT2TYPE:
                setval = CreateShortField(data,env);
                break;
            case INT4TYPE:
                setval = CreateIntField(data,env);
                break;
            case VARCHARTYPE:
                setval = CreateStringField(data,length,env);
                break;
            case CHARTYPE:
                setval = CreateCharField(data,env);
                break;
            case BOOLTYPE:
                setval = CreateBooleanField(data,env);
                break;
            case DOUBLETYPE:
                setval = CreateDoubleField(data,env);
                break;
            case FLOATTYPE:
                setval = CreateFloatField(data,env);
                break;
            case BYTEATYPE:
            case BLOBTYPE:
            case TEXTTYPE:
            case JAVATYPE:
                setval = CreateBinaryField(data,length,env);
                break;
            case TIMESTAMPTYPE:
                setval = CreateDateField(data,env);
                break;
            case LONGTYPE:
                setval = CreateLongField(data,env);
                break;
            case STREAMTYPE:
                /* should never get here */
                break;
            default: {
                char err[256];
                snprintf(err,256,"unable to understand type:%d",passType);
                (*env)->ThrowNew(env,Cache->exception,err);    
                return 745;
            }
        }

        if ( setval != NULL ) {
            (*env)->SetObjectField(env,target,Cache->ovalue,setval);
            (*env)->DeleteLocalRef(env,setval);
        }
    }
    return length;
}
