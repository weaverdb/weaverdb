#ifndef WEAVER_WIN32_ARPA_INET_H
#define WEAVER_WIN32_ARPA_INET_H

#include <winsock2.h>
#include <ws2tcpip.h>

#ifdef GetCurrentTime
#undef GetCurrentTime
#endif
#ifdef IGNORE
#undef IGNORE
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
