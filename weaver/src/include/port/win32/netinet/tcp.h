#ifndef WEAVER_WIN32_NETINET_TCP_H
#define WEAVER_WIN32_NETINET_TCP_H

#include <winsock2.h>
#ifdef ERROR
#undef ERROR
#endif

#ifndef TCP_NODELAY
#define TCP_NODELAY 0x0001
#endif

#endif
