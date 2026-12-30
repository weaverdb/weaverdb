/*-------------------------------------------------------------------------
 *
 * connectionutil.c
 *     bootstrapping for embedded
 * 
 * Copyright (c) 2000-2024, Myron Scott  <myron@weaverdb.org>
 *
 *
 *
 * IDENTIFICATION
 *
 *-------------------------------------------------------------------------
 */
#include <unistd.h>
#include <signal.h>
#include <pthread.h>
#include <sys/shm.h>
#include <sys/stat.h>
#ifdef SUNOS
#include <sys/pset.h>
#endif
#include <sys/time.h>

#include <errno.h>
#include <fcntl.h>
#include <pwd.h>
#include <ctype.h>
#include <stdarg.h>
#include <dirent.h>


#include "weaverdb.h"  
#include "env/env.h"

#include "interface/connectionutil.h"
#include "env/properties.h"
//#include "env/timestamp.h"

#include "utils/builtins.h"
#include "utils/hsearch.h"

#include "env/freespace.h"
#include "env/poolsweep.h"
#include "storage/multithread.h"
#include "utils/tqual.h"
#include "utils/syscache.h"

#include "c.h"

#include "access/htup.h"
#include "access/hash.h"
#include "access/heapam.h"
#include "miscadmin.h"
#include "utils/exc.h"
#include "utils/portal.h"
#include "storage/smgr.h"
#include "storage/fd.h"
#include "storage/bufmgr.h"
#include "storage/sinvaladt.h"
#include "access/xlog.h"
#include "env/dbwriter.h"
#include "pgvector_module.h"
#include "env/dolhelper.h"
#include "commands/vacuum.h"
#include "utils/relcache.h"
#include "utils/java.h"
#include "env/delegatedscan.h"

#include "storage/bufpage.h"
#include "version.h"

#ifdef USEGC
#include "gc/gc.h"
#endif

static Env* 				env;
static IpcMemoryKey                     ipc_key;
static 	bool				master;
static  bool				isPrivate = true;

extern void					StartupXLOG(void);
extern void					ShutdownXLOG(void);

extern int 					DebugLvl;
static int 					MaxBackends = MAXBACKENDS;

extern bool             DelegatedIndexBuild;
extern bool             FastIndexBuild;

static int					exclusive_lock = -1;
static char					lock_name[MAXPGPATH];

static HTAB*        properties;

static bool initialized = false;
static volatile sig_atomic_t weaver_panicked = 0;
static volatile sig_atomic_t weaver_panic_reentered = 0;

static void CreateProperties(void);
static void DestroyProperties(void);
static void release_lockfile(void);

static char startup_error[4096];

static void set_startup_error(const char *fmt, ...);
static bool fail_startup(char *tofree, char *owned_datadir);
static bool validate_data_directory(void);
static bool checklockfile(void);

pthread_mutex_t    init_lock = PTHREAD_MUTEX_INITIALIZER;

LIB_EXTERN bool initweaverbackend(const char* vars)
{    
        char*       dbname = NULL;
	char	   *reason;
	char	   datpath[MAXPGPATH],control[MAXPGPATH],xlogdir[MAXPGPATH];
        char       *tofree, *token, *cursor;
        char       *owned_datadir = NULL;
#ifdef USEGC
        GC_INIT();
#endif
        if (vars == NULL)
            vars = "";
        tofree = cursor = strdup(vars);

        pthread_mutex_lock(&init_lock);
        if (initialized) {
            pthread_mutex_unlock(&init_lock);
            free(tofree);
            return true;
        }
        startup_error[0] = '\0';

	char*  output = getenv("WEAVER_LOGFILE");
	char*  nofsync = getenv("WEAVER_NOFSYNC");
	char*  stdlog = getenv("WEAVER_STDLOG");
	char*  servertype = getenv("WEAVER_SERVERTYPE");
	DataDir = getenv("WEAVERDATA");

	struct timeval     timer;	
	
	long 	seed 		= 0;	
	int64_t 	sptime 		= 0;

        int start_delay = 0;
        
        CreateProperties();
        
        while ( (token = strsep(&cursor, "=")) != NULL ) {
            const char* key = token;
            char* val = strsep(&cursor, ";");
            /*
             * An empty property string, or a key with no value, used to
             * fall into the hash with a NULL value. That is the "no
             * datadir" startup, and it has to reach the directory check.
             */
            if (val == NULL)
                break;
            if (key[0] == '\0')
                continue;
            if ( strcmp(key,"logfile") == 0 ) {
                output = val;
            } else if ( strcmp(key,"nofsync") == 0 ) {
                nofsync = val;
            } else if ( strcmp(key,"stdlog") == 0 ) {
                stdlog = val;
            } else if ( strcmp(key,"servertype") == 0 ) {
                servertype = val;
            } else if ( strcmp(key,"objectloader") == 0 ) {
                SetJavaObjectLoader(val);
            } else if ( strcmp(key,"datadir") == 0 ) {
                if (owned_datadir != NULL)
                    free(owned_datadir);
                owned_datadir = strdup(val);
                DataDir = owned_datadir;
            } else if ( strcmp(key,"delegatedtransfermax") == 0 ) {
                DelegatedSetTransferMax(atoi(val));
            } else if ( strcmp(key,"fastindexbuild") == 0 ) {
		FastIndexBuild = (toupper(val[0]) == 'T') ? true : false;
            } else if ( strcmp(key,"delegatedindexbuild") == 0 ) {
		DelegatedIndexBuild = (toupper(val[0]) == 'T') ? true : false;
            } else if ( strcmp(key,"start_delay") == 0 ) {
		start_delay = atoi(val);
            } else {
                NameData nkey;
                Name nval;
                bool found;
                
                namestrcpy(&nkey,key);
                nval = hash_search(properties,(char*)&nkey,HASH_ENTER,&found);
                namestrcpy(nval + 1,val);
            }
        }

        if ( start_delay ) {
            printf("startup delay %d on pid:%d\n",start_delay,getpid());
            fflush(stdout);
            sleep(start_delay);
        }

	/*
	 * The directory has to be a database before the lock file is
	 * created. checklockfile() used to run first, and a missing
	 * directory (ENOENT) was reported as "in use" and exit()'d.
	 */
	if (!validate_data_directory())
		return fail_startup(tofree, owned_datadir);

	master = false;
/*  this is the only route to start multithreaded, multiuser  */	
	GoMultiuser();

    /*  Mac OSX does not have system global pthread structures so MacOSX is private */
	/*  memory space only  MKS 11.28.2001  */
        ipc_key = PrivateIPCKey;
    
/*  create an exclusive semaphore so only one backend is using the
        data dir at a time   */
        if ( ipc_key == PrivateIPCKey ) {
            if (!checklockfile())
                return fail_startup(tofree, owned_datadir);
	}    

	if ( PropertyIsValid("buffers") ) {
		NBuffers = GetIntProperty("buffers");
	} else if ( PropertyIsValid("page_buffers") ) {
                NBuffers = GetIntProperty("page_buffers");
        } else if ( PropertyIsValid("buffercount") ) {
                NBuffers = GetIntProperty("buffercount");
        }
    
        MaxBuffers = NBuffers;
        if ( PropertyIsValid("maxbuffers") ) {
		MaxBuffers = GetIntProperty("maxbuffers");
        }
    
	if ( PropertyIsValid("maxbackends") ) {
            MaxBackends = GetIntProperty("maxbackends");
            if ( MaxBackends > MAXBACKENDS ) MaxBackends = MAXBACKENDS;
	}
	if ( PropertyIsValid("sortmem") ) {
		int sortmem = GetIntProperty("sortmem");
		/* SortMem is kilobytes; require at least one page worth. */
		if (sortmem >= 4 * BLCKSZ / 1024)
			SortMem = sortmem;
	}
	disableFsync = false;
	if ( nofsync != NULL ) {
		disableFsync = (toupper(nofsync[0]) == 'T') ? true : false;
	}
	if ( PropertyIsValid("transcareful") ) {
            if (GetBoolProperty("transcareful")) {
                SetTransactionCommitType(CAREFUL_COMMIT);
            } else {
                SetTransactionCommitType(SOFT_COMMIT);
            }
	} else {
            SetTransactionCommitType(SOFT_COMMIT);
        }
        
        if ( PropertyIsValid("enable_softcommits") ) {
            if (GetBoolProperty("enable_softcommits")) {
                SetTransactionCommitType(SOFT_COMMIT);
            } else {
                SetTransactionCommitType(CAREFUL_COMMIT);
            }
        }
        //  default to no CRC
        DisableCRC(true);

        if ( PropertyIsValid("disable_crc") ) {
            DisableCRC(GetBoolProperty("disable_crc"));
        }
        
	gettimeofday(&timer,NULL);	

        if (IsShutdownProcessingMode())
            SetProcessingMode(InitProcessing);

	env = InitSystem(isPrivate);	
        
	if ( output != NULL && strlen(output) == 0 ) {
            output = NULL;
	}
	
	InitializeElog(output, output != NULL || (stdlog != NULL && toupper(stdlog[0]) == 'T'), false);
		
	SetProcessingMode(InitProcessing);   

        MemoryContextInit();
#ifndef ANDROID
	if ( shmget(IPCKeyGetBufferMemoryKey(ipc_key),0,0) < 0 ) {
		CreateSharedMemoryAndSemaphores(ipc_key, MaxBackends);
		master = true;
	} else {
                AttachSharedMemoryAndSemaphores(ipc_key); 
	}
#else
        CreateSharedMemoryAndSemaphores(ipc_key, MaxBackends);
        master = true;
#endif

/*  this code sets up the proper directory for the database 
	most of it is lifted from postinit
	but I hacked some of it.  If the database doesn't exist
	or the directory is wrong, it dumps core.  I need to fix this.
	
*/

	if ( dbname == NULL ) dbname = "template1";
	SetDatabaseName(dbname);    

/*  change to the database base   */
/*        chdir(DataDir);       */
	ValidateWeaverVersion(DataDir, &reason);
        if (reason != NULL) {
                set_startup_error("%s Run initdb to create a database for this version of WeaverDB.", reason);
                elog(NOTICE, "%s", startup_error);
                free(reason);
                release_lockfile();
                SetEnv(NULL);
                return fail_startup(tofree, owned_datadir);
        }

	GetRawDatabaseInfo(dbname,&GetEnv()->DatabaseId, datpath);
	elog(DEBUG,"Database id is %" PRIu64 "",GetEnv()->DatabaseId);
	elog(DEBUG,"Build date is %s", BUILDTIME);
	elog(DEBUG,"Build byte order is %d", BYTE_ORDER);

	memset(datpath,0,MAXPGPATH);

	/* Verify if DataDir is ok */
	if (DataDir == NULL || access(DataDir, F_OK) == -1) {
                set_startup_error("Database system not found. Data directory '%s' does not exist. Run initdb to create a database.",
                        DataDir != NULL ? DataDir : "(not set)");
                elog(NOTICE, "%s", startup_error);
                release_lockfile();
                SetEnv(NULL);
                return fail_startup(tofree, owned_datadir);
        }

	snprintf(datpath, sizeof(datpath), "%s%cbase%c%s",
				 DataDir, SEP_CHAR, SEP_CHAR, dbname);

	snprintf(control, MAXPGPATH, "%s%cweaver_control",
				 DataDir, SEP_CHAR);
	snprintf(xlogdir, MAXPGPATH, "%s%cweaver_xlog",
				 DataDir, SEP_CHAR);

	SetControlFilePath(control);
	SetXLogDir(xlogdir);

	if ( master ) StartupXLOG();

	LockDisable(true);
        smgrinit();
	RelationInitialize(); 
        DBWriterInit();	
        
	DBCreateWriterThread(LOG_MODE);
        InitializeTransactionSystem();		/* weaver_log,etc init/crash recovery here */
	InitFreespace();
        LockDisable(false);

	InitThread(DAEMON_THREAD);  

	/*
	 * Part of the initialization processing done here sets a read lock on
	 * weaver_log.	Since locking is disabled the set doesn't have intended
	 * effect of locking out writers, but this is ok, since we only lock
	 * it to examine AMI transaction status, and this is never written
	 * after initdb is done. -mer 15 June 1992
	 */
/*  we have to do this here to see if we want to recover from a crash in the 
transaction system  */

        InitializeDol();                              /* Division of Labor System init */

	InitCatalogCache();  

	if ( PropertyIsValid("usegc") && !GetBoolProperty("usegc") ) {
		
	} else {
		PoolsweepInit(0);
	}

	/*
	 * Initialize the access methods. Does not touch files (?) - thomas
	 * 1997-11-01
	 */
	initam();

	PgvectorModuleInit();

/*  if there are recovered pages are present,
 *  index pages need to be scanned and items 
 *  that point to unused heap items need to be 
 *  removed.
 */
#ifdef NOTUSED
        {
            List* dbids = smgrdbrecoverylist();
            List*  item;

            if ( dbids != NULL ) {
                foreach(item, dbids) {
                    AddRecoverRequest(smgrdbrecoveryname(lfirsti(item)), lfirsti(item));
                }
                foreach(item, dbids) {
                    AddWaitRequest(smgrdbrecoveryname(lfirsti(item)), lfirsti(item));
                }   
                
                smgrcompleterecovery();
            }
        }
#endif /* NOTUSED */
	dbname = NULL;

 	SetProcessingMode(NormalProcessing);   
        
    if ( DebugLvl > 1 ) {
	TransactionId  dd;	
	dd = GetNewTransactionId();
	elog(DEBUG,"Current Transaction %llu",(uint64)dd);
	elog(DEBUG,"BLCKSZ size %d",BLCKSZ);
    }
	
	
/*   only do this if you are the master process */
if ( master ) {
	char		un[255];
        uid_t		uid;
        struct passwd*		uinfo;
        const char*		uname = NULL;
        memset(un,0,sizeof(un));
#ifndef NOCUSERID
	cuserid(un);
#else
        if ( strlen(un) == 0 ) {
            uid = getuid();
            if ( uid > 0 ) {
                uinfo = getpwuid(uid);
                if ( uinfo != NULL && uinfo->pw_name != NULL && uinfo->pw_name[0] != '\0' )
                    uname = uinfo->pw_name;
            }
            if ( uname == NULL ) {
                const char *logname = getenv("LOGNAME");
                if ( logname != NULL && logname[0] != '\0' )
                    uname = logname;
            }
            if ( uname == NULL ) {
                uinfo = getpwuid(uid);
                if ( uinfo != NULL && uinfo->pw_name != NULL && uinfo->pw_name[0] != '\0' )
                    uname = uinfo->pw_name;
            }
            snprintf(un, sizeof(un), "%s", uname != NULL ? uname : "weaver");
        }
#endif

	SetPgUserName(un);
}
	sptime -= (( timer.tv_sec * 1000000 ) + timer.tv_usec);	
	seed = timer.tv_usec;
	gettimeofday(&timer,NULL);
	sptime += (( timer.tv_sec * 1000000 ) + timer.tv_usec);
	seed ^= timer.tv_usec;
	if ( DebugLvl > 1 ) {	
		elog(DEBUG,"startup time %.2f",(double)(sptime / 1000000.0));
	}
	sprandom(seed);
        
    initialized = true;
        
    pthread_mutex_unlock(&init_lock);
        
    SetEnv(NULL);

    free(tofree);
    startup_error[0] = '\0';

    return true;
}

bool 
isinitialized() {
        bool check = false;
        if (weaver_panicked)
            return false;
        pthread_mutex_lock(&init_lock);
         check = initialized;
        pthread_mutex_unlock(&init_lock);
        
        return check;
}

bool
WeaverIsPanicked(void)
{
    return weaver_panicked != 0;
}

void
WeaverPanicShutdown(const char *msg)
{
    Env *penv;

    if (weaver_panic_reentered) {
        if (IsDBWriter() || IsPoolsweep())
            pthread_exit(NULL);
        abort();
    }
    weaver_panic_reentered = 1;
    weaver_panicked = 1;

    initialized = false;
    SetProcessingMode(ShutdownProcessing);
    PanicStopDBWriter();
    CancelAllEnvs();

    penv = GetEnv();
    if (penv != NULL && msg != NULL) {
        strncpy(penv->errortext, msg, 255);
        penv->errortext[255] = '\0';
        strncpy(penv->state, "PANIC", 39);
        penv->InError = true;
        if (penv->errorcode == 0)
            penv->errorcode = 250;
    }

    /* Background threads: leave without flushing. Do not join. */
    if (IsDBWriter() || IsPoolsweep())
        pthread_exit(NULL);

    if (penv != NULL && penv->canJump) {
        if (penv->errorcode != 0)
            longjmp(penv->errorContext, penv->errorcode);
        longjmp(penv->errorContext, 250);
    }

    /* Init / no setjmp: keep previous process-abort behavior. */
    abort();
}

int
GetMaxBackends() {
    return MaxBackends;
}

int
GetProcessorCount() {
    int procs = 1;
    char* prop = NULL;
    
    if ( initialized ) prop = GetProperty("processors");
    if ( prop != NULL ) {
        procs = atoi(prop);
    } else {
        long online = sysconf(_SC_NPROCESSORS_ONLN);
        if (online > 0) {
            procs = (int) online;
        }
#ifdef SUNOS
        {
            psetid_t  pset;
            if (pset_bind(PS_QUERY, P_PID, getpid(), &pset) == 0) {
                if (pset != PS_NONE) {
                    uint_t pset_cpus;
                    if (pset_info(pset, NULL, &pset_cpus, NULL) == 0 && pset_cpus > 0) {
                        procs = pset_cpus;
                    }
                }
            }
        }
#endif
    }

    if (procs < 1) {
        procs = 1;
    }

    return procs;
}

static void
set_startup_error(const char *fmt, ...)
{
	va_list		ap;

	va_start(ap, fmt);
	vsnprintf(startup_error, sizeof(startup_error), fmt, ap);
	va_end(ap);
	fprintf(stderr, "%s\n", startup_error);
}

LIB_EXTERN const char *
weaver_startup_error(void)
{
	if (startup_error[0] == '\0')
		return NULL;
	return startup_error;
}

static bool
fail_startup(char *tofree, char *owned_datadir)
{
	DestroyProperties();
	if (owned_datadir != NULL)
	{
		free(owned_datadir);
		if (DataDir == owned_datadir)
			DataDir = NULL;
	}
	free(tofree);
	pthread_mutex_unlock(&init_lock);
	return false;
}

/*
 * 1 when the directory has no entries besides . and .., 0 when it has
 * some, -1 when it cannot be read.
 */
static int
directory_is_empty(const char *path)
{
	DIR		   *dir;
	struct dirent *de;

	dir = opendir(path);
	if (dir == NULL)
		return -1;
	while ((de = readdir(dir)) != NULL)
	{
		if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0)
			continue;
		closedir(dir);
		return 0;
	}
	closedir(dir);
	return 1;
}

static bool
validate_data_directory(void)
{
	struct stat st;
	char		verpath[MAXPGPATH];
	char		catpath[MAXPGPATH];
	char	   *reason = NULL;
	int			empty;
	int			n;

	if (DataDir == NULL || DataDir[0] == '\0')
	{
		set_startup_error("No data directory is set. Set the datadir property or the WEAVERDATA environment variable, then run initdb to create a database.");
		return false;
	}

	if (stat(DataDir, &st) != 0)
	{
		if (errno == ENOENT)
			set_startup_error("Data directory '%s' does not exist. Run initdb to create a database.", DataDir);
		else if (errno == ENOTDIR)
			set_startup_error("Data directory '%s' is not a directory. Run initdb to create a database.", DataDir);
		else
			set_startup_error("Data directory '%s' cannot be accessed: %s.", DataDir, strerror(errno));
		return false;
	}
	if (!S_ISDIR(st.st_mode))
	{
		set_startup_error("Data directory '%s' is not a directory. Run initdb to create a database.", DataDir);
		return false;
	}

	empty = directory_is_empty(DataDir);
	if (empty < 0)
	{
		set_startup_error("Data directory '%s' cannot be read: %s.", DataDir, strerror(errno));
		return false;
	}
	if (empty)
	{
		set_startup_error("Data directory '%s' is empty and is not an initialized database. Run initdb to create a database.", DataDir);
		return false;
	}

	n = snprintf(verpath, sizeof(verpath), "%s%c%s", DataDir, SEP_CHAR, WEAVER_VERFILE);
	if (n < 0 || n >= (int) sizeof(verpath))
	{
		set_startup_error("Data directory '%s' is not a WeaverDB database (path is too long). Run initdb to create a database.", DataDir);
		return false;
	}
	if (access(verpath, F_OK) != 0)
	{
		set_startup_error("Data directory '%s' is not a WeaverDB database (%s is missing). Run initdb to create a database.", DataDir, WEAVER_VERFILE);
		return false;
	}

	ValidateWeaverVersion(DataDir, &reason);
	if (reason != NULL)
	{
		set_startup_error("%s Run initdb to create a database for this version of WeaverDB.", reason);
		free(reason);
		return false;
	}

	n = snprintf(catpath, sizeof(catpath), "%s%cbase%ctemplate1%cweaver_class",
				 DataDir, SEP_CHAR, SEP_CHAR, SEP_CHAR);
	if (n < 0 || n >= (int) sizeof(catpath) || access(catpath, R_OK) != 0)
	{
		set_startup_error("Data directory '%s' is not a WeaverDB database (missing base/template1/weaver_class). Run initdb to create a database.", DataDir);
		return false;
	}
	return true;
}

static bool
checklockfile(void)
{
	char		pid[64];
	char		check[255];
	int			saved;

	if (DataDir == NULL || DataDir[0] == '\0')
	{
		set_startup_error("No data directory is set. Set the datadir property or the WEAVERDATA environment variable, then run initdb to create a database.");
		return false;
	}

	snprintf(pid, sizeof(pid), "%d", (int) getpid());
	snprintf(lock_name, sizeof(lock_name), "%s%cLOCK", DataDir, SEP_CHAR);

	while (exclusive_lock < 0)
	{
		exclusive_lock = open(lock_name, (O_WRONLY | O_EXCL | O_CREAT | O_BINARY), 0600);
		if (exclusive_lock < 0)
		{
			saved = errno;
			/*
			 * O_EXCL fails with EEXIST only when LOCK is already there.
			 * ENOENT and ENOTDIR mean the directory is missing; that is
			 * not another process holding the data directory.
			 */
			if (saved != EEXIST)
			{
				exclusive_lock = -1;
				lock_name[0] = '\0';
				if (saved == ENOENT || saved == ENOTDIR)
					set_startup_error("Data directory '%s' does not exist. Run initdb to create a database.", DataDir);
				else
					set_startup_error("Data directory '%s' cannot be locked: %s.", DataDir, strerror(saved));
				return false;
			}

			exclusive_lock = open(lock_name, O_RDONLY);
			if (exclusive_lock < 0)
			{
				saved = errno;
				exclusive_lock = -1;
				lock_name[0] = '\0';
				set_startup_error("Data directory lock cannot be read (%s).", strerror(saved));
				return false;
			}

			memset(check, 0, sizeof(check));
			if (read(exclusive_lock, check, sizeof(check) - 1) < 0)
			{
				saved = errno;
				close(exclusive_lock);
				exclusive_lock = -1;
				lock_name[0] = '\0';
				set_startup_error("Data directory lock cannot be read (%s).", strerror(saved));
				return false;
			}

			{
				pid_t		owner = (pid_t) atoi(check);
				pid_t		group;

				/*
				 * An empty or truncated LOCK file parses as 0, and
				 * getpgid(0) returns this process's own group. Treat
				 * non-positive PIDs as stale rather than self-blocking.
				 */
				if (owner <= 0)
				{
					close(exclusive_lock);
					unlink(lock_name);
					exclusive_lock = -1;
					continue;
				}

				group = getpgid(owner);

				if (group < 0 && errno == ESRCH)
				{
					close(exclusive_lock);
					unlink(lock_name);
					exclusive_lock = -1;
					continue;
				}
				if (group < 0 && errno == EPERM)
				{
					close(exclusive_lock);
					exclusive_lock = -1;
					lock_name[0] = '\0';
					set_startup_error("Permissions for group lookup are not allowed. Delete %s%cLOCK to force startup.",
									  DataDir, SEP_CHAR);
					return false;
				}
				if (group < 0)
				{
					saved = errno;
					close(exclusive_lock);
					exclusive_lock = -1;
					lock_name[0] = '\0';
					set_startup_error("Data directory lock could not be checked: %s.", strerror(saved));
					return false;
				}

				close(exclusive_lock);
				exclusive_lock = -1;
				/* Do not unlink a lock this process does not hold. */
				lock_name[0] = '\0';
				set_startup_error("Data directory is in use by process %d. Delete %s%cLOCK to force startup.",
								  (int) owner, DataDir, SEP_CHAR);
				return false;
			}
		}
		else
		{
			ssize_t		wrote = write(exclusive_lock, pid, strlen(pid));

			if (wrote < 0 || (size_t) wrote != strlen(pid))
			{
				saved = errno;
				close(exclusive_lock);
				unlink(lock_name);
				exclusive_lock = -1;
				lock_name[0] = '\0';
				set_startup_error("Data directory lock could not be written: %s.", strerror(saved));
				return false;
			}
			fsync(exclusive_lock);
			close(exclusive_lock);
			/* Closed fd number stays >= 0 as the "held" flag. */
		}
	}
	return true;
}

LIB_EXTERN bool
prepareforshutdown()
{
    if ( !isinitialized() ) return false;
	        
    pthread_mutex_lock(&init_lock);
    initialized = false;
    pthread_mutex_unlock(&init_lock);

    SetEnv(env);
        
    SetProcessingMode(ShutdownProcessing);
/*  stop the poolsweep processing */
  
    PoolsweepDestroy();	
/*  wait for client threads to reach a safe spot to 
    exit */
    MasterWriteLock(); 
        
    SetEnv(NULL);
    
    return true;
}

static void
release_lockfile(void)
{
	if (lock_name[0] != '\0')
		unlink(lock_name);
	lock_name[0] = '\0';
	/*
	 * checklockfile() keeps the closed fd number as a "held" flag.
	 * Leave it set and the next boot skips the lock file entirely.
	 */
	exclusive_lock = -1;
}

LIB_EXTERN void
wrapupweaverbackend()
{
	if (env == NULL)
		return;

	pthread_mutex_lock(&init_lock);
	initialized = false;
	pthread_mutex_unlock(&init_lock);

	SetEnv(env);
	SetProcessingMode(ShutdownProcessing);

	/*
	 * JNI already stopped sweeps in prepareforshutdown. FFM calls
	 * wrapup directly, and a sweep still running faults in
	 * MemoryContextGetEnv once this env is destroyed.
	 */
	PoolsweepDestroy();

	/*
	 * prepareforshutdown already holds this. Taking it again is a no-op
	 * while the flag is set. The unlock has to happen before proc_exit
	 * frees the shared-memory segment masterlock lives in.
	 */
	MasterWriteLock();

	ShutdownDBWriter();

	RelationCacheShutdown();
	RelationBootstrapCacheShutdown();
	smgrshutdown();

	ShutdownProcess(master);
	if (master)
		ShutdownXLOG();

	ThreadReleaseLocks(false);
	ThreadReleaseSpins(GetMyThread());

	DestroyThread();
	MasterUnLock();
	if (masterlock != NULL) {
		pthread_mutex_destroy(&masterlock->guard);
		pthread_cond_destroy(&masterlock->gate);
	}

	/*
	 * -1 returns. proc_exit still runs shmem_exit, which frees the
	 * private shared-memory slots the next boot has to reuse.
	 * masterlock lives in that segment, so it is already unlocked.
	 */
	proc_exit(-1);
	masterlock = NULL;
	master = false;

	ShutdownFreespace();
	ShutdownBufferPool();
	ShutdownVirtualFileSystem();

	elog(DEBUG, "system shutdown successful");

	SetEnv(NULL);
	DestroyEnv(env);
	env = NULL;
	RelationBootstrapCacheRelease();
	DestroySystem();
	DestroyProperties();
	release_lockfile();
}

static void* PropertiesAlloc(Size size,void* cxt)
{
    return os_malloc(size);
}

static void PropertiesFree(void* pointer,void* cxt)
{
    os_free(pointer);   
}

static void
DestroyProperties(void)
{
	if (properties == NULL)
		return;
	hash_destroy(properties);
	properties = NULL;
}

void CreateProperties(void)
{
    HASHCTL		ctl;

    DestroyProperties();

    MemSet(&ctl, 0, (int) sizeof(ctl));
    ctl.keysize = sizeof(NameData);
    ctl.entrysize = sizeof(NameData) * 2;
    ctl.alloc = PropertiesAlloc;
    ctl.free = PropertiesFree;
    ctl.hcxt = NULL;
    properties = hash_create("system properties",100, &ctl, HASH_ELEM | HASH_ALLOC | HASH_CONTEXT);
}

char* GetProperty(char* key) {
    NameData   data;
    Name   val;
    bool found;
    
    if ( properties == NULL ) return NULL;
    namestrcpy(&data,key);
    
    val = hash_search(properties,(char*)&data,HASH_FIND,&found);
    
    if ( !found ) return NULL;
    
    return (char*)(val + 1);
}

int GetIntProperty(char* key) {
    char* val = GetProperty(key);
    if ( val == NULL ) return 0;
    if ( toupper(val[0]) == 'T') return 1;
    return atoi(val);
}

double GetFloatProperty(char* key) {
    char* val = GetProperty(key);
    if ( val == NULL ) return 0;
    return atof(val);
}

bool GetBoolProperty(char* key) {
    char* val = GetProperty(key);
    if ( val == NULL) return false;
    if ( toupper(val[0]) == 'T') return true;
    return false;
}

bool PropertyIsValid(char* key) {
    return ( GetProperty(key) != NULL );
}

void 
singleusershutdown(int code) {
        
        ShutdownDBWriter();
        smgrshutdown();
        ShutdownVirtualFileSystem();
        DestroyEnv(GetEnv());
        DestroySystem();
        
        exit(code);
}
