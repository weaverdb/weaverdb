/*
 * Copyright (c) 2024 Myron Scott <myron@weaverdb.org> All rights reserved.
 * Use of this source code is governed by a BSD-style
 * license that can be found in the LICENSE file.
 */

/*
 * conversion functions between weaver_wchar and multi-byte streams.
 * Tatsuo Ishii
 *
 *
 * WIN1250 client encoding updated by Pavel Behal
 *
 */

#include "mb/weaver_wchar.h"

/*
 * conversion to weaver_wchar is done by "table driven."
 * to add an encoding support, define mb2wchar_with_len(), mblen()
 * for the particular encoding. Note that if the encoding is only
 * supported in the client, you don't need to define
 * mb2wchar_with_len() function (SJIS is the case).
 */

/*
 * SQL/ASCII
 */
static void weaver_ascii2wchar_with_len
			(const unsigned char *from, weaver_wchar * to, int len)
{
	while (*from && len > 0)
	{
		*to++ = *from++;
		len--;
	}
	*to = 0;
}

static int
weaver_ascii_mblen(const unsigned char *s)
{
	return (1);
}

/*
 * EUC
 */

static void weaver_euc2wchar_with_len
			(const unsigned char *from, weaver_wchar * to, int len)
{
	while (*from && len > 0)
	{
		if (*from == SS2)
		{
			from++;
			len--;
			*to = 0xff & *from++;
			len--;
		}
		else if (*from == SS3)
		{
			from++;
			*to = *from++ << 8;
			*to |= 0x3f & *from++;
			len -= 3;
		}
		else if (*from & 0x80)
		{
			*to = *from++ << 8;
			*to |= *from++;
			len -= 2;
		}
		else
		{
			*to = *from++;
			len--;
		}
		to++;
	}
	*to = 0;
}

static int
weaver_euc_mblen(const unsigned char *s)
{
	int			len;

	if (*s == SS2)
		len = 2;
	else if (*s == SS3)
		len = 3;
	else if (*s & 0x80)
		len = 2;
	else
		len = 1;
	return (len);
}

/*
 * EUC_JP
 */
static void weaver_eucjp2wchar_with_len
			(const unsigned char *from, weaver_wchar * to, int len)
{
	weaver_euc2wchar_with_len(from, to, len);
}

static int
weaver_eucjp_mblen(const unsigned char *s)
{
	return (weaver_euc_mblen(s));
}

/*
 * EUC_KR
 */
static void weaver_euckr2wchar_with_len
			(const unsigned char *from, weaver_wchar * to, int len)
{
	weaver_euc2wchar_with_len(from, to, len);
}

static int
weaver_euckr_mblen(const unsigned char *s)
{
	return (weaver_euc_mblen(s));
}

/*
 * EUC_CN
 */
static void weaver_euccn2wchar_with_len
			(const unsigned char *from, weaver_wchar * to, int len)
{
	while (*from && len > 0)
	{
		if (*from == SS2)
		{
			from++;
			len--;
			*to = 0x3f00 & (*from++ << 8);
			*to = *from++;
			len -= 2;
		}
		else if (*from == SS3)
		{
			from++;
			*to = *from++ << 8;
			*to |= 0x3f & *from++;
			len -= 3;
		}
		else if (*from & 0x80)
		{
			*to = *from++ << 8;
			*to |= *from++;
			len -= 2;
		}
		else
		{
			*to = *from++;
			len--;
		}
		to++;
	}
	*to = 0;
}

static int
weaver_euccn_mblen(const unsigned char *s)
{
	int			len;

	/* if the first byte > 0x80, then second byte must be > 0x80, also,
	 * according to the EUC-CN standard. But in reality there are
	 * so many broken EUC-CN data violating the rule. Sigh.
	 */
	if ((*s & 0x80) && (*(s+1) & 0x80))
		len = 2;
	else
		len = 1;
	return (len);
}

/*
 * EUC_TW
 */
static void weaver_euctw2wchar_with_len
			(const unsigned char *from, weaver_wchar * to, int len)
{
	while (*from && len > 0)
	{
		if (*from == SS2)
		{
			from++;
			len--;
			*to = *from++ << 16;
			*to |= *from++ << 8;
			*to |= *from++;
			len -= 3;
		}
		else if (*from == SS3)
		{
			from++;
			*to = *from++ << 8;
			*to |= 0x3f & *from++;
			len -= 3;
		}
		else if (*from & 0x80)
		{
			*to = *from++ << 8;
			*to |= *from++;
			len -= 2;
		}
		else
		{
			*to = *from++;
			len--;
		}
		to++;
	}
	*to = 0;
}

static int
weaver_euctw_mblen(const unsigned char *s)
{
	int			len;

	if (*s == SS2)
		len = 4;
	else if (*s == SS3)
		len = 3;
	else if (*s & 0x80)
		len = 2;
	else
		len = 1;
	return (len);
}

/*
 * convert UTF-8 to weaver_wchar (UCS-2)
 * caller should allocate enough space for "to"
 * len: length of from.
 * "from" not necessarily null terminated.
 */
static void
weaver_utf2wchar_with_len(const unsigned char *from, weaver_wchar * to, int len)
{
	unsigned char c1,
				c2,
				c3;

	while (*from && len > 0)
	{
		if ((*from & 0x80) == 0)
		{
			*to = *from++;
			len--;
		}
		else if ((*from & 0xe0) == 0xc0)
		{
			c1 = *from++ & 0x1f;
			c2 = *from++ & 0x3f;
			len -= 2;
			*to = c1 << 6;
			*to |= c2;
		}
		else if ((*from & 0xe0) == 0xe0)
		{
			c1 = *from++ & 0x0f;
			c2 = *from++ & 0x3f;
			c3 = *from++ & 0x3f;
			len -= 3;
			*to = c1 << 12;
			*to |= c2 << 6;
			*to |= c3;
		}
		else
		{
			*to = *from++;
			len--;
		}
		to++;
	}
	*to = 0;
}

static int
weaver_utf_mblen(const unsigned char *s)
{
	int			len = 1;

	if ((*s & 0x80) == 0)
		len = 1;
	else if ((*s & 0xe0) == 0xc0)
		len = 2;
	else if ((*s & 0xe0) == 0xe0)
		len = 3;
	return (len);
}

/*
 * convert mule internal code to weaver_wchar
 * caller should allocate enough space for "to"
 * len: length of from.
 * "from" not necessarily null terminated.
 */
static void
weaver_mule2wchar_with_len(const unsigned char *from, weaver_wchar * to, int len)
{
	while (*from && len > 0)
	{
		if (IS_LC1(*from))
		{
			*to = *from++ << 16;
			*to |= *from++;
			len -= 2;
		}
		else if (IS_LCPRV1(*from))
		{
			from++;
			*to = *from++ << 16;
			*to |= *from++;
			len -= 3;
		}
		else if (IS_LC2(*from))
		{
			*to = *from++ << 16;
			*to |= *from++ << 8;
			*to |= *from++;
			len -= 3;
		}
		else if (IS_LCPRV2(*from))
		{
			from++;
			*to = *from++ << 16;
			*to |= *from++ << 8;
			*to |= *from++;
			len -= 4;
		}
		else
		{						/* assume ASCII */
			*to = (unsigned char) *from++;
			len--;
		}
		to++;
	}
	*to = 0;
}

int
weaver_mule_mblen(const unsigned char *s)
{
	int			len;

	if (IS_LC1(*s))
		len = 2;
	else if (IS_LCPRV1(*s))
		len = 3;
	else if (IS_LC2(*s))
		len = 3;
	else if (IS_LCPRV2(*s))
		len = 4;
	else
	{							/* assume ASCII */
		len = 1;
	}
	return (len);
}

/*
 * ISO8859-1
 */
static void
weaver_latin12wchar_with_len(const unsigned char *from, weaver_wchar * to, int len)
{
	while (*from && len-- > 0)
		*to++ = *from++;
	*to = 0;
}

static int
weaver_latin1_mblen(const unsigned char *s)
{
	return (1);
}

/*
 * SJIS
 */
static int
weaver_sjis_mblen(const unsigned char *s)
{
	int			len;

	if (*s >= 0xa1 && *s <= 0xdf)
	{							/* 1 byte kana? */
		len = 1;
	}
	else if (*s > 0x7f)
	{							/* kanji? */
		len = 2;
	}
	else
	{							/* should be ASCII */
		len = 1;
	}
	return (len);
}

/*
 * Big5
 */
static int
weaver_big5_mblen(const unsigned char *s)
{
	int			len;

	if (*s > 0x7f)
	{							/* kanji? */
		len = 2;
	}
	else
	{							/* should be ASCII */
		len = 1;
	}
	return (len);
}

weaver_wchar_tbl weaver_wchar_table[] = {
	{weaver_ascii2wchar_with_len, weaver_ascii_mblen},	/* 0 */
	{weaver_eucjp2wchar_with_len, weaver_eucjp_mblen},	/* 1 */
	{weaver_euccn2wchar_with_len, weaver_euccn_mblen},	/* 2 */
	{weaver_euckr2wchar_with_len, weaver_euckr_mblen},	/* 3 */
	{weaver_euctw2wchar_with_len, weaver_euctw_mblen},	/* 4 */
	{weaver_utf2wchar_with_len, weaver_utf_mblen},		/* 5 */
	{weaver_mule2wchar_with_len, weaver_mule_mblen},	/* 6 */
	{weaver_latin12wchar_with_len, weaver_latin1_mblen},		/* 7 */
	{weaver_latin12wchar_with_len, weaver_latin1_mblen},		/* 8 */
	{weaver_latin12wchar_with_len, weaver_latin1_mblen},		/* 9 */
	{weaver_latin12wchar_with_len, weaver_latin1_mblen},		/* 10 */
	{weaver_latin12wchar_with_len, weaver_latin1_mblen},		/* 11 */
	{weaver_latin12wchar_with_len, weaver_latin1_mblen},		/* 12 */
	{weaver_latin12wchar_with_len, weaver_latin1_mblen},		/* 13 */
	{weaver_latin12wchar_with_len, weaver_latin1_mblen},		/* 14 */
	{weaver_latin12wchar_with_len, weaver_latin1_mblen},		/* 15 */
	{weaver_latin12wchar_with_len, weaver_latin1_mblen},		/* 16 */
	{weaver_latin12wchar_with_len, weaver_latin1_mblen},		/* 17 */
	{weaver_latin12wchar_with_len, weaver_latin1_mblen},		/* 18 */
	{weaver_latin12wchar_with_len, weaver_latin1_mblen},		/* 19 */
	{weaver_latin12wchar_with_len, weaver_latin1_mblen},		/* 20 */
	{weaver_latin12wchar_with_len, weaver_latin1_mblen},		/* 21 */
	{weaver_latin12wchar_with_len, weaver_latin1_mblen},		/* 22 */
	{weaver_latin12wchar_with_len, weaver_latin1_mblen},		/* 23 */
	{weaver_latin12wchar_with_len, weaver_latin1_mblen},		/* 24 */
	{weaver_latin12wchar_with_len, weaver_latin1_mblen},		/* 25 */
	{weaver_latin12wchar_with_len, weaver_latin1_mblen},		/* 26 */
	{weaver_latin12wchar_with_len, weaver_latin1_mblen},		/* 27 */
	{weaver_latin12wchar_with_len, weaver_latin1_mblen},		/* 28 */
	{weaver_latin12wchar_with_len, weaver_latin1_mblen},		/* 29 */
	{weaver_latin12wchar_with_len, weaver_latin1_mblen},		/* 30 */
	{weaver_latin12wchar_with_len, weaver_latin1_mblen},		/* 31 */
	{0, weaver_sjis_mblen},			/* 32 */
	{0, weaver_big5_mblen},			/* 33 */
	{weaver_latin12wchar_with_len, weaver_latin1_mblen} /* 34 */
};

/* returns the byte length of a word for mule internal code */
int
weaver_mic_mblen(const unsigned char *mbstr)
{
	return (weaver_mule_mblen(mbstr));
}
