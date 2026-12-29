#ifdef XPLORE_BELLE
#include <ezconf.h>
#include_next <zlib.h>
#elif defined __SYMBIAN32__
                              //redirection to epoc's ezlib
#include <ezlib.h>
#else
#include <zlib\zlib.h>
#endif
