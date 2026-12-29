/* estlib declares fd_set here, on Symbian^3 without the macros. Only libsmb2's server uses them. */
#include <sys/types.h>
#ifndef FD_ZERO
#define FD_ZERO(set) ((void)0)
#define FD_SET(fd, set) ((void)0)
#define FD_ISSET(fd, set) 0
#endif
