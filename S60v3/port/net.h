#ifndef XPL_NET_H
#define XPL_NET_H
/* The part of the BSD socket API that libsmb2's client uses, over RSocket. */
#include <stddef.h>
#include <stdarg.h>
#include <stdint.h>
#include <sys/types.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>

#ifdef __cplusplus
extern "C" {
#endif

/* values estlib does not define */
#define EWOULDBLOCK EAGAIN
#define EINPROGRESS 2001
#define ECONNRESET 2002
#define ENOTCONN 2003
#define ENOBUFS 2004
#define ECONNABORTED 2005
#define ENETRESET 2006
#define ELOOP 2007

typedef long ssize_t;
typedef unsigned int socklen_t;

#define AF_UNSPEC 0
#define AF_INET 2
#define SOCK_STREAM 1
#define INADDR_ANY 0
#define SOL_SOCKET 1
#define SOL_TCP 6
#define SO_ERROR 1
#define SO_REUSEADDR 2
#define SO_LINGER 3
#define TCP_NODELAY 1

struct in_addr { uint32_t s_addr; };
struct sockaddr { uint16_t sa_family; uint8_t sa_data[14]; };
struct sockaddr_in { uint16_t sin_family, sin_port; struct in_addr sin_addr; uint8_t sin_zero[8]; };
struct sockaddr_storage { uint16_t ss_family; uint8_t data[14]; };
struct linger { int l_onoff, l_linger; };
struct iovec { void *iov_base; size_t iov_len; };

struct addrinfo {
   int ai_flags, ai_family, ai_socktype, ai_protocol;
   size_t ai_addrlen;
   struct sockaddr *ai_addr;
   char *ai_canonname;
   struct addrinfo *ai_next;
};
#define EAI_AGAIN 1
#define EAI_FAIL 2
#define EAI_MEMORY 3
#define EAI_NONAME 4
#define EAI_SERVICE 5

#define POLLIN 1
#define POLLOUT 4
#define POLLERR 8
#define POLLHUP 16
#define POLLNVAL 32
struct pollfd { int fd; short events, revents; };

/* estlib exports some of these names with other semantics */
#define socket XplSocket
#define connect XplConnect
#define close XplClose
#define poll XplPoll
#define readv XplReadv
#define writev XplWritev
#define getsockopt XplGetSockOpt
#define getaddrinfo XplGetAddrInfo
#define freeaddrinfo free
#define snprintf XplSnprintf
#define vsnprintf XplVsnprintf
#define asprintf XplAsprintf

int socket(int family, int type, int protocol);
int connect(int fd, const struct sockaddr *addr, socklen_t len);
int close(int fd);
int poll(struct pollfd *p, unsigned count, int timeout);
ssize_t readv(int fd, const struct iovec *iov, int count);
ssize_t writev(int fd, const struct iovec *iov, int count);
int getsockopt(int fd, int level, int name, void *value, socklen_t *len);
int getaddrinfo(const char *host, const char *port, const struct addrinfo *hints, struct addrinfo **result);
int snprintf(char *buf, size_t size, const char *format, ...);
int vsnprintf(char *buf, size_t size, const char *format, va_list args);
int asprintf(char **result, const char *format, ...);

/* RSocket is asynchronous already and gets TCP_NODELAY when opened */
#define fcntl(fd, cmd, value) 0
#define setsockopt(fd, level, name, value, len) 0
#define htons(x) ((uint16_t)((((x)&0xff)<<8) | (((x)>>8)&0xff)))
#define ntohs(x) htons(x)

/* server side, unused */
#define bind(fd, addr, len) (-1)
#define listen(fd, backlog) (-1)
#define accept(fd, addr, len) (-1)
#define select(count, rd, wr, err, timeout) (-1)

#ifdef __cplusplus
}
#endif
#endif
