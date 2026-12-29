#ifndef XPL_SMB_CONFIG_H
#define XPL_SMB_CONFIG_H
/* libsmb2 on estlib, which is in every S60 3rd Edition ROM. Open C is not. */
#define _U_ __attribute__((unused))
#define HAVE_ERRNO_H 1
#define HAVE_FCNTL_H 1
#define HAVE_LINGER 1
#define HAVE_SOCKADDR_STORAGE 1
#define HAVE_STDINT_H 1
#define HAVE_STDIO_H 1
#define HAVE_STDLIB_H 1
#define HAVE_STRING_H 1
#define HAVE_SYS_TIME_H 1
#define HAVE_SYS_TYPES_H 1
#define HAVE_TIME_H 1
#include "net.h"
#define getlogin_r(buf, size) ENOSYS
#define getenv(name) ((char*)NULL)
#endif
