/*
 * Copyright (c) 2024 Myron Scott <myron@weaverdb.org> All rights reserved.
 * Use of this source code is governed by a BSD-style
 * license that can be found in the LICENSE file.
 */

/*
 * This file contains some public functions
 * usable for both the backend and the frontend.
 * Tatsuo Ishii
 */



#ifdef WIN32
#include "win32.h"
#else
#include <unistd.h>
#endif

#include "weaverdb.h"
#include "miscadmin.h"
#include "mb/weaver_wchar.h"

/*
 * convert encoding char to encoding symbol value.
 * case is ignored.
 * if there's no valid encoding, returns -1
 */
int
weaver_char_to_encoding(const char *s)
{
	weaver_encoding_conv_tbl *p = weaver_conv_tbl;

	if (!s)
		return (-1);

	for (; p->encoding >= 0; p++)
	{
		if (!strcasecmp(s, p->name))
			break;
	}
	return (p->encoding);
}

/*
 * check to see if encoding name is valid
 */
int
weaver_valid_client_encoding(const char *name)
{
	return (weaver_char_to_encoding(name));
}

/*
 * find encoding table entry by encoding
 */
weaver_encoding_conv_tbl *
weaver_get_encent_by_encoding(int encoding)
{
	weaver_encoding_conv_tbl *p = weaver_conv_tbl;

	for (; p->encoding >= 0; p++)
	{
		if (p->encoding == encoding)
			return (p);
	}
	return (0);
}

/*
 * convert encoding symbol to encoding char.
 * if there's no valid encoding symbol, returns ""
 */
const char *
weaver_encoding_to_char(int encoding)
{
	weaver_encoding_conv_tbl *p = weaver_get_encent_by_encoding(encoding);

	if (!p)
		return ("");
	return (p->name);
}

/* returns the byte length of a multi-byte word for an encoding */
int
weaver_encoding_mblen(int encoding, const unsigned char *mbstr)
{
	return ((*weaver_wchar_table[encoding].mblen) (mbstr));
}
