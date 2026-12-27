#ifndef WEAVER_WIN32_NETDB_H
#define WEAVER_WIN32_NETDB_H

#include <winsock2.h>
#include <ws2tcpip.h>

#ifdef GetCurrentTime
#undef GetCurrentTime
#endif
#ifdef CONST
#undef CONST
#endif
#ifdef DELETE
#undef DELETE
#endif
#ifdef ERROR
#undef ERROR
#endif
#ifndef ERROR
#define ERROR (-1)
#endif

#endif
