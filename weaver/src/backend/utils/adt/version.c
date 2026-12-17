/*
 * Copyright (c) 2024 Myron Scott <myron@weaverdb.org> All rights reserved.
 * Use of this source code is governed by a BSD-style
 * license that can be found in the LICENSE file.
 */

/*-------------------------------------------------------------------------
 *
 * version.c
 *	 Returns the version string
 *
 * Portions Copyright (c) 2000-2024, Myron Scott  <myron@weaverdb.org>
 * IDENTIFICATION
 *
 *
 *
 *-------------------------------------------------------------------------
 */


#include "weaverdb.h"
#include "version.h"

text	   *version(void);

text *
version(void)
{
	int			n = strlen(WEAVER_VERSION_STR) + VARHDRSZ;
	text	   *ret = (text *) palloc(n);

	SETVARSIZE(ret,n);
	memcpy(VARDATA(ret), WEAVER_VERSION_STR, strlen(WEAVER_VERSION_STR));

	return ret;
}
