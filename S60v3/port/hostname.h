#ifndef XPL_HOSTNAME_H
#define XPL_HOSTNAME_H
#include <es_sock.h>
#include <in_sock.h>

typedef TInt (*TWait)(TRequestStatus &status, RTimer &timer, TInt ms);

// Asks the local network for a computer name by NetBIOS, LLMNR and mDNS, whichever answers first.
TInt FindLocalHost(RSocketServ &serv, RConnection &connection, RTimer &timer, TWait wait, const TDesC &name, TInetAddr &addr);
// Whether only the local network can know the name.
TBool IsLocalHostName(const TDesC &name);

#endif
