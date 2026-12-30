/*-------------------------------------------------------------------------
 *
 * database.c
 *	  miscellaneous initialization support stuff
 *
 * Portions Copyright (c) 2000-2024, Myron Scott  <myron@weaverdb.org>
 * Portions Copyright (c) 1996-2000, PostgreSQL, Inc
 * Portions Copyright (c) 1994, Regents of the University of California
 *
 *
 * IDENTIFICATION
 *
 *
 *-------------------------------------------------------------------------
 */
#include "weaverdb.h"
#include "env/env.h"
#include <errno.h>
#include <fcntl.h>


#include <unistd.h>

#include "access/xact.h"
#include "catalog/catname.h"
#include "catalog/weaver_database.h"
#include "miscadmin.h"
#include "utils/syscache.h"
#include "access/heapam.h"
#include "access/htup.h"
#include "access/skey.h"
#include "utils/varbit.h"

/*
 * ExpandDatabasePath resolves a proposed database path (obtained from
 * weaver_database.datpath) to a full absolute path for further consumption.
 * NULL means an error, which the caller should process. One reason for
 * such an error would be an absolute alternative path when no absolute
 * paths are alllowed.
 */

char *
ExpandDatabasePath(const char *dbpath)
{
	char		buf[MAXPGPATH];
	const char *cp;
	int			len;

	memset(buf,0,MAXPGPATH);
	AssertArg(dbpath);
	Assert(DataDir);

	if (strlen(dbpath) >= MAXPGPATH)
		return NULL;			/* ain't gonna fit nohow */

	/* leading path delimiter? then already absolute path */
#ifdef _WIN32
	if (dbpath[0] == '/' || dbpath[0] == '\\' ||
		(dbpath[0] != '\0' && dbpath[1] == ':' &&
		 (dbpath[2] == '\\' || dbpath[2] == '/')))
#else
	if (*dbpath == SEP_CHAR)
#endif
	{
#ifdef ALLOW_ABSOLUTE_DBPATHS
		cp = strrchr(dbpath, SEP_CHAR);
#ifdef _WIN32
		{
			const char *alt = strrchr(dbpath, '/');

			if (alt && (!cp || alt > cp))
				cp = alt;
		}
#endif
		len = cp - dbpath;
		strncpy(buf, dbpath, len);
		snprintf(&buf[len], MAXPGPATH - len, "%cbase%c%s",
				 SEP_CHAR, SEP_CHAR, (cp + 1));
#else
		return NULL;
#endif
	}
	/* path delimiter somewhere? then has leading environment variable */
	else if ((cp = strchr(dbpath, SEP_CHAR)) != NULL)
	{
		const char *envvar;

		len = cp - dbpath;
		strncpy(buf, dbpath, len);
		buf[len] = '\0';
		envvar = getenv(buf);
		if (envvar == NULL)
			return NULL;

		snprintf(buf, sizeof(buf), "%s%cbase%c%s",
				 envvar, SEP_CHAR, SEP_CHAR, (cp + 1));
	}
	else
	{
		/* no path delimiter? then add the default path prefix */
		snprintf(buf, sizeof(buf), "%s%cbase%c%s",
				 DataDir, SEP_CHAR, SEP_CHAR, dbpath);
	}

	/*
	 * check for illegal characters in dbpath these should really throw an
	 * error, shouldn't they? or else all callers need to test for NULL
	 */
	for (cp = buf; *cp; cp++)
	{

		/*
		 * The following characters will not be allowed anywhere in the
		 * database path. (Do not include the slash  or '.' here.)
		 */
		char		illegal_dbpath_chars[] =
		"\001\002\003\004\005\006\007\010"
		"\011\012\013\014\015\016\017\020"
		"\021\022\023\024\025\026\027\030"
		"\031\032\033\034\035\036\037"
		"'`";

		const char *cx;

		for (cx = illegal_dbpath_chars; *cx; cx++)
			if (*cp == *cx)
				return NULL;
		/* don't allow access to parent dirs */
		if (strncmp(cp, "/../", 4) == 0 || strncmp(cp, "\\..\\", 4) == 0 ||
			strncmp(cp, "/..\\", 4) == 0 || strncmp(cp, "\\../", 4) == 0)
			return NULL;
	}

	return pstrdup(buf);
}	/* ExpandDatabasePath() */

Oid 
GetDatabaseInfo(const char* name,char* path) {
	Relation dbrel;
	ScanKeyData   key;
	Name			dbname;
    HeapScanDesc  scan;
    HeapTuple 		tup;
        TupleDesc desc;
	Oid         dbid = InvalidOid;

	dbname = namein(name);
	dbrel = heap_openr(DatabaseRelationName,AccessShareLock);
	desc = RelationGetDescr(dbrel);

    ScanKeyEntryInitialize(&key,0,Anum_weaver_database_datname,F_NAMEEQ,NameGetDatum(dbname));
    scan = (HeapScanDesc)heap_beginscan(dbrel,SnapshotSelf,1,&key);
    tup = (HeapTuple)heap_getnext(scan);
        
    if ( HeapTupleIsValid(tup) ) {
    	bool isnull = false;
    	dbid = DatumGetObjectId(HeapGetAttr(tup,ObjectIdAttributeNumber,desc,&isnull));
    	strncpy(path,textout((struct varlena *)HeapGetAttr(tup,Anum_weaver_database_datpath,desc,&isnull)),255);
	}
	
	heap_endscan(scan);
	heap_close(dbrel,NoLock);
	
	return dbid;
}

/* --------------------------------
 *	GetRawDatabaseInfo() -- Find the OID and path of the database.
 *
 *		The database's oid forms half of the unique key for the system
 *		caches and lock tables.  We therefore want it initialized before
 *		we open any relations, since opening relations puts things in the
 *		cache.	To get around this problem, this code opens and scans the
 *		weaver_database relation by hand.
 *
 *		This code knows way more than it should about the layout of
 *		tuples on disk, but there seems to be no help for that.
 *		We're pulling ourselves up by the bootstraps here...
 * --------------------------------
 */
void
GetRawDatabaseInfo(const char *name, Oid *db_id, char *path)
{
	File			dbfd;
	int			nbytes;
	int			max,
				i;
	HeapTupleData tup;
	Page		pg;
	PageHeader	ph;
	char	   *dbfname;
	Form_weaver_database tup_db;

	dbfname = (char *) palloc(strlen(DataDir) + strlen(DatabaseRelationName) + 2);
	memset(dbfname,0,strlen(DataDir) + strlen(DatabaseRelationName) + 2);
	strncpy(dbfname,DataDir,strlen(DataDir));
	memset(dbfname+strlen(DataDir),SEP_CHAR,1);
	strncpy(dbfname+strlen(DataDir)+1,DatabaseRelationName,strlen(DatabaseRelationName));
 
/*	elog(DEBUG,"database home %s", dbfname);    */

#ifndef __CYGWIN32__
	if ((dbfd = PathNameOpenFile(dbfname, O_RDONLY, 0)) < 0) {
#else
	if ((dbfd = PathNameOpenFile(dbfname, O_RDONLY | O_BINARY, 0)) < 0) {
#endif
		elog(DEBUG, "cannot open %s: %s", dbfname, strerror(errno));
		GetEnv()->DatabaseId = InvalidOid;
		return;
	}
	pfree(dbfname);

	/* ----------------
	 *	read and examine every page in weaver_database
	 *
	 *	Raw I/O! Read those tuples the hard way! Yow!
	 *
	 *	Why don't we use the access methods or move this code
	 *	someplace else?  This is really weaver_database schema dependent
	 *	code.  Perhaps it should go in lib/catalog/weaver_database?
	 *	-cim 10/3/90
	 *
	 *	mao replies 4 apr 91:  yeah, maybe this should be moved to
	 *	lib/catalog.  however, we CANNOT use the access methods since
	 *	those use the buffer cache, which uses the relation cache, which
	 *	requires that the dbid be set, which is what we're trying to do
	 *	here.
	 * ----------------
	 */
	pg = (Page) palloc(BLCKSZ);
	ph = (PageHeader) pg;

        FilePin(dbfd,0);
	while ((nbytes = FileRead(dbfd, pg, BLCKSZ)) == BLCKSZ)
	{
                FileUnpin(dbfd,0);
		max = PageGetMaxOffsetNumber(pg);

		/* look at each tuple on the page */
		for (i = 0; i <= max; i++)
		{
			int			offset;

			/* if it's a freed tuple, ignore it */
			if (!(ph->pd_linp[i].lp_flags & LP_USED))
				continue;

			/* get a pointer to the tuple itself */
			offset = (int) ph->pd_linp[i].lp_off;
			tup.t_datamcxt = NULL;
			tup.t_data = (HeapTupleHeader) (((char *) pg) + offset);

			/*
			 * if the tuple has been deleted (the database was destroyed),
			 * skip this tuple.  XXX warning, will robinson:  violation of
			 * transaction semantics happens right here.  we should check
			 * to be sure that the xact that deleted this tuple actually
			 * committed.  Only way to do that at init time is to paw over
			 * the log relation by hand, too.  Instead we take the
			 * conservative assumption that if someone tried to delete it,
			 * it's gone.  The other side of the coin is that we might
			 * accept a tuple that was stored and never committed.	All in
			 * all, this code is pretty shaky.	We will cross-check our
			 * result in ReverifyMyDatabase() in postinit.c.
			 *
			 * NOTE: if a bogus tuple in weaver_database prevents connection to a
			 * valid database, a fix is to connect to another database and
			 * do "select * from weaver_database".	That should cause
			 * committed and dead tuples to be marked with correct states.
			 *
			 * XXX wouldn't it be better to let new backends read the
			 * database OID from a flat file, handled the same way we
			 * handle the password relation?
			 */
			if (TransactionIdIsValid(tup.t_data->t_xmax))
				continue;

			/*
			 * Okay, see if this is the one we want.
			 */
			tup_db = (Form_weaver_database) GETSTRUCT(&tup);
			if (strcmp(name, NameStr(tup_db->datname)) == 0)
			{
				/* Found it; extract the OID and the database path. */
				*db_id = tup.t_data->t_oid;
				GetEnv()->DatabaseOwner = tup_db->datdba;
                                if (path != NULL) {
                                    strncpy(path, VARDATA(&(tup_db->datpath)),
						(VARSIZE(&(tup_db->datpath)) - VARHDRSZ));
                                    *(path + VARSIZE(&(tup_db->datpath)) - VARHDRSZ) = '\0';
                                }
				goto done;
			}
		}
                FilePin(dbfd,0);
	}
        FileUnpin(dbfd,0);
done:
	FileClose(dbfd);
	pfree(pg);
}	/* GetRawDatabaseInfo() */
