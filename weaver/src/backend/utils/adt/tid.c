/*-------------------------------------------------------------------------
 *
 * tid.c
 *	  Functions for the built-in type tuple id
 *
 * Portions Copyright (c) 2000-2024, Myron Scott  <myron@weaverdb.org>
 * Portions Copyright (c) 1996-2000, PostgreSQL, Inc
 * Portions Copyright (c) 1994, Regents of the University of California
 *
 *
 * IDENTIFICATION
 *
 *
 * NOTES
 *	  input routine largely stolen from boxin().
 *
 *-------------------------------------------------------------------------
 */



#include "weaverdb.h"

#include "utils/builtins.h"
#define LDELIM			'('
#define RDELIM			')'
#define DELIM			','
#define NTIDARGS		2

/* ----------------------------------------------------------------
 *		tidin
 * ----------------------------------------------------------------
 */
ItemPointer
tidin(const char *str)
{
	const char *p,
			   *coord[NTIDARGS];
	int			i;
	ItemPointer result;

	BlockNumber blockNumber;
	OffsetNumber offsetNumber;

	if (str == NULL)
		return NULL;

	for (i = 0, p = str; *p && i < NTIDARGS && *p != RDELIM; p++)
		if (*p == DELIM || (*p == LDELIM && !i))
			coord[i++] = p + 1;

	/* if (i < NTIDARGS - 1) */
	if (i < NTIDARGS)
	{
		elog(ERROR, "%s invalid tid format", str);
		return NULL;
	}

	blockNumber = (BlockNumber) strtoull(coord[0], NULL, 10);
	offsetNumber = (OffsetNumber) atoi(coord[1]);

	result = (ItemPointer) palloc(sizeof(ItemPointerData));
	ItemPointerSet(result, blockNumber, offsetNumber);

	return result;
}

/* ----------------------------------------------------------------
 *		tidout
 * ----------------------------------------------------------------
 */
char *
tidout(ItemPointer itemPtr)
{
	BlockNumber blockNumber;
	OffsetNumber offsetNumber;
	char		buf[32];
	char	   *str;
	static char *invalidTid = "()";

	if (!itemPtr || !ItemPointerIsValid(itemPtr))
	{
		str = palloc(strlen(invalidTid) + 1);
		strcpy(str, invalidTid);
		return str;
	}

	blockNumber = ItemPointerGetBlockNumber(itemPtr);
	offsetNumber = ItemPointerGetOffsetNumber(itemPtr);

	sprintf(buf, "(%" PRIu64 ",%d)", blockNumber, offsetNumber);

	str = (char *) palloc(strlen(buf) + 1);
	strcpy(str, buf);

	return str;
}

bytea* tidtobytes(ItemPointer itemPtr) {
	bytea            *array = palloc(sizeof(ItemPointerData) + VARHDRSZ);
            
    memset(array,0x00,sizeof(ItemPointerData) + VARHDRSZ);
    *(int32_t*)array = sizeof(ItemPointerData) + VARHDRSZ;

	if (itemPtr && ItemPointerIsValid(itemPtr))
	{
	    memcpy(VARDATA(array),itemPtr,sizeof(ItemPointerData));
        return array;
	} else {
		pfree(array);
	}

	return NULL;
}


ItemPointer bytestotid(bytea* itemPtr) {
	ItemPointerData            *array = palloc(sizeof(ItemPointerData));
            
        memcpy(array,VARDATA(itemPtr),sizeof(ItemPointerData));
        *(int32_t*)array = sizeof(ItemPointerData) + VARHDRSZ;

        return array;
}

/*****************************************************************************
 *	 PUBLIC ROUTINES														 *
 *****************************************************************************/

bool
tideq(ItemPointer arg1, ItemPointer arg2)
{
	if ((!arg1) || (!arg2))
		return false;

	return ( (ItemPointerGetBlockNumber(arg1) ==
			  ItemPointerGetBlockNumber(arg2)) &&
			 (ItemPointerGetOffsetNumber(arg1) == 
              ItemPointerGetOffsetNumber(arg2)) );
}

bool
tidne(ItemPointer arg1, ItemPointer arg2)
{
	if ((!arg1) || (!arg2))
		return false;
	return (ItemPointerGetBlockNumber(arg1) !=
			ItemPointerGetBlockNumber(arg2) ||
			ItemPointerGetOffsetNumber(arg1) != 
                        ItemPointerGetOffsetNumber(arg2));
}

text *
tid_text(ItemPointer tid)
{
	char	   *str;

	if (!tid)
		return (text *) NULL;
	str = tidout(tid);

	return textin(str);
}	/* tid_text() */

ItemPointer
text_tid(const text *string)
{
	ItemPointer result;
	char	   *str;

	if (!string)
		return (ItemPointer) 0;

	str = textout((text *) string);
	result = tidin(str);
	pfree(str);

	return result;
}	/* text_tid() */


/*
 *	Functions to get latest tid of a specified tuple.
 *	Maybe these implementations is moved
 *	to another place
*/
#include <utils/relcache.h>
ItemPointer
currtid_byreloid(Oid reloid, ItemPointer tid)
{
	ItemPointer result = NULL;
	ItemPointerData      ret;
	Relation             rel;

	result = (ItemPointer) palloc(sizeof(ItemPointerData));
	ItemPointerSetInvalid(result);
	if (rel = heap_open(reloid, AccessShareLock), rel)
	{
		ret = heap_get_latest_tid(rel, SnapshotNow, tid);
		if ( ItemPointerIsValid(&ret) )
			ItemPointerCopy(&ret, result);
		heap_close(rel, AccessShareLock);
	}
	else
		elog(ERROR, "Relation %" PRIu64 " not found", reloid);

	return result;
}	/* currtid_byreloid() */

ItemPointer
currtid_byrelname(const text *relname, ItemPointer tid)
{
	ItemPointer result = NULL;
	ItemPointerData      ret;
	char	   *str;
	Relation	rel;

	if (!relname)
		return result;

	str = textout((text *) relname);

	result = (ItemPointer) palloc(sizeof(ItemPointerData));
	ItemPointerSetInvalid(result);
	if (rel = heap_openr(str, AccessShareLock), rel)
	{
		ret = heap_get_latest_tid(rel, SnapshotNow, tid);
		if ( ItemPointerIsValid(&ret) )
			ItemPointerCopy(&ret, result);
		heap_close(rel, AccessShareLock);
	}
	else
		elog(ERROR, "Relation %s not found", textout((text *) relname));
	pfree(str);

	return result;
}	/* currtid_byrelname() */
