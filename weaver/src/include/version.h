/*------------------------------------------------------------------------- 
 *
 * version.h.in
 *	  this file contains the interface to version.c.
 *	  Also some parameters.
 *
 * Portions Copyright (c) 2000-2024, Myron Scott  <myron@weaverdb.org>
 *
 *
 *-------------------------------------------------------------------------
 */
#ifndef VERSION_H
#define VERSION_H
#ifdef __cplusplus
extern "C" {
#endif

void ValidateWeaverVersion(const char *path, char **reason_p);
void SetWeaverVersion(const char *path, char **reason_p);
#ifdef __cplusplus
}
#endif

#define WEAVER_RELEASE		"7"
#define WEAVER_VERSION		"0"
#define WEAVER_SUBVERSION		"5"
#define WEAVER_DEVVERSION		"20070222-01"
#define WEAVER_VERFILE		"WEAVER_VERSION"

#define WEAVER_VERSION_STR  "WeaverDB " WEAVER_RELEASE "." WEAVER_VERSION "." WEAVER_SUBVERSION " multithreaded variant "

#endif
