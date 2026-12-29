#include <e32std.h>
#include <es_sock.h>
#include <in_sock.h>
#include <commdbconnpref.h>
#include <stdlib.h>
#include <string.h>
#include "net.h"
#include "hostname.h"
#include "WaitWindow.h"

namespace {

const TInt BUFFER_SIZE = 32*1024;
const TInt WRITE_TIMEOUT = 8000;
const TInt RESOLVE_TIMEOUT = 15000;
const TInt START_TIMEOUT = 20000;

const TInt WAIT_SLICE = 200;

TInt waited;   //time since the network last answered

// Waits only for its own requests, so it can be called under an active scheduler.
// Fails with KErrTimedOut, or with KErrCancel from the user. The request is then still pending.
TInt WaitFor(TRequestStatus &status, RTimer &timer, TInt ms){
   while(ms>0){
      TInt slice = Min(ms, WAIT_SLICE);
      TRequestStatus expired;
      timer.After(expired, slice*1000);
      User::WaitForRequest(status, expired);
      if(status!=KRequestPending){
         timer.Cancel();
         User::WaitForRequest(expired);
         waited = 0;
         return KErrNone;
      }
      ms -= slice;
      waited += slice;
      if(XplWait(waited))
         return KErrCancel;
   }
   return KErrTimedOut;
}

struct S_socket{
   RSocket sock;
   RTimer timer;
   TRequestStatus status;
   TBool connecting, eof;
   TInt error;
   TInt pos, count;
   TUint8 *in, *out;

   TInt Wait(TInt ms){ return WaitFor(status, timer, ms<0 ? KMaxTInt : ms); }
};

S_socket *sockets[4];

// Allocated, since RConnection has a destructor on Symbian^3 and an EXE cannot register global ones.
struct S_network{
   RSocketServ serv;
   RConnection connection;
};
S_network *network;
TUint32 used_iap, wanted_iap;    //0 = unknown, or chosen by the system

void CloseNetworkIfUnused(){
   for(TUint i=0; i<sizeof(sockets)/sizeof(*sockets); ++i)
      if(sockets[i])
         return;
   if(network){
      if(network->connection.SubSessionHandle())
         network->connection.Close();
      network->serv.Close();
      delete network;
      network = NULL;
   }
}

TInt StartWantedAccessPoint(){
   RTimer timer;
   TInt err = timer.CreateLocal();
   if(err)
      return err;
   TCommDbConnPref pref;
   pref.SetIapId(wanted_iap);
   pref.SetDialogPreference(ECommDbDialogPrefDoNotPrompt);
   pref.SetDirection(ECommDbConnectionDirectionOutgoing);
   TRequestStatus status;
   network->connection.Start(pref, status);
   err = WaitFor(status, timer, START_TIMEOUT);
   if(err){
      network->connection.Stop();
      User::WaitForRequest(status);
   }else
      err = status.Int();
   timer.Close();
   return err;
}

// Starts the connection explicitly: choosing an access point must not count as connect time.
TInt OpenNetwork(){
   if(network)
      return KErrNone;
   network = new S_network;
   if(!network)
      return KErrNoMemory;
   TInt err = network->serv.Connect();
   if(!err && !network->connection.Open(network->serv)){
      err = wanted_iap ? StartWantedAccessPoint() : network->connection.Start();
      if(err || network->connection.GetIntSetting(_L("IAP\\Id"), used_iap))
         used_iap = 0;
      if(err)
         network->connection.Close();
      if(!wanted_iap && err!=KErrCancel)
         err = KErrNone;   //sockets select a connection themselves
   }
   if(err)
      CloseNetworkIfUnused();
   return err;
}

S_socket *Get(int fd){
   if(fd>=0 && fd<int(sizeof(sockets)/sizeof(*sockets)) && sockets[fd])
      return sockets[fd];
   errno = EBADF;
   return NULL;
}

int MapError(TInt err){
   switch(err){
   case KErrNone: return 0;
   case KErrNoMemory: return ENOMEM;
   case KErrTimedOut: return ETIMEDOUT;
   case KErrCouldNotConnect: return ECONNREFUSED;
   case KErrNotReady: return ENOTCONN;
   case KErrEof:
   case KErrDisconnected: return ECONNRESET;
   case KErrPermissionDenied: return EACCES;
   default: return EIO;
   }
}

TInt Resolve(const THostName &name, TInetAddr &addr){
   RTimer timer;
   TInt err = timer.CreateLocal();
   if(err)
      return err;
   if(IsLocalHostName(name)){
      err = FindLocalHost(network->serv, network->connection, timer, WaitFor, name, addr);
      if(!err || err==KErrCancel){
         timer.Close();
         return err;
      }
   }
   RHostResolver resolver;
   err = network->connection.SubSessionHandle() ?
      resolver.Open(network->serv, KAfInet, KProtocolInetUdp, network->connection) :
      resolver.Open(network->serv, KAfInet, KProtocolInetUdp);
   if(!err){
      TNameEntry entry;
      TRequestStatus status;
      resolver.GetByName(name, entry, status);
      if(WaitFor(status, timer, RESOLVE_TIMEOUT)){
         resolver.Cancel();
         User::WaitForRequest(status);
      }
      for(err = status.Int(); !err; err = resolver.Next(entry)){
         addr = TInetAddr(entry().iAddr);
         if(addr.IsV4Mapped())
            addr.ConvertToV4();
         if(addr.Family()==KAfInet)
            break;
      }
      resolver.Close();
   }
   timer.Close();
   return err;
}

void Destroy(S_socket *s){
   if(s->sock.SubSessionHandle())
      s->sock.Close();
   s->timer.Close();
   User::Free(s->in);
   delete s;
}

}

extern "C" {

int socket(int, int, int){
   int fd = 0;
   while(fd<int(sizeof(sockets)/sizeof(*sockets)) && sockets[fd])
      ++fd;
   if(fd==int(sizeof(sockets)/sizeof(*sockets))){
      errno = EMFILE;
      return -1;
   }
   S_socket *s = new S_socket;
   if(!s){
      errno = ENOMEM;
      return -1;
   }
   s->connecting = s->eof = EFalse;
   s->error = s->pos = s->count = 0;
   s->in = (TUint8*)User::Alloc(BUFFER_SIZE*2);
   s->out = s->in+BUFFER_SIZE;
   TInt err = s->in ? s->timer.CreateLocal() : KErrNoMemory;
   if(!err)
      err = OpenNetwork();
   if(!err)
      err = network->connection.SubSessionHandle() ?
         s->sock.Open(network->serv, KAfInet, KSockStream, KProtocolInetTcp, network->connection) :
         s->sock.Open(network->serv, KAfInet, KSockStream, KProtocolInetTcp);
   if(err){
      Destroy(s);
      CloseNetworkIfUnused();
      errno = MapError(err);
      return -1;
   }
   s->sock.SetOpt(KSoTcpNoDelay, KSolInetTcp, 1);
   sockets[fd] = s;
   return fd;
}

int connect(int fd, const struct sockaddr *addr, socklen_t){
   S_socket *s = Get(fd);
   if(!s)
      return -1;
   const sockaddr_in &sin = *(const sockaddr_in*)addr;
   TInetAddr to(ByteOrder::Swap32(sin.sin_addr.s_addr), ntohs(sin.sin_port));
   s->sock.Connect(to, s->status);
   s->connecting = ETrue;
   errno = EINPROGRESS;
   return -1;
}

int close(int fd){
   S_socket *s = Get(fd);
   if(!s)
      return -1;
   if(s->connecting){
      s->sock.CancelConnect();
      User::WaitForRequest(s->status);
   }
   Destroy(s);
   sockets[fd] = NULL;
   CloseNetworkIfUnused();
   return 0;
}

int poll(struct pollfd *p, unsigned count, int timeout){
   S_socket *s = count==1 ? Get(p->fd) : NULL;
   if(!s){
      errno = EINVAL;
      return -1;
   }
   p->revents = 0;
   if(s->connecting){
      TInt wait = s->Wait(timeout);
      if(wait==KErrTimedOut)
         return 0;
      if(wait){
         s->sock.CancelConnect();
         User::WaitForRequest(s->status);
         s->status = wait;
      }
      s->connecting = EFalse;
      s->error = MapError(s->status.Int());
   }
   if(!s->error && s->pos==s->count && !s->eof && (p->events&(POLLIN|POLLOUT))==POLLIN){
      TPtr8 data(s->in, BUFFER_SIZE);
      TSockXfrLength len;
      s->sock.RecvOneOrMore(data, 0, s->status, len);
      TInt wait = s->Wait(timeout);
      if(wait){
         // A request left behind would complete into the active scheduler.
         s->sock.CancelRecv();
         User::WaitForRequest(s->status);
      }
      TInt err = s->status.Int();
      s->pos = 0;
      s->count = data.Length();
      if(err==KErrEof)
         s->eof = ETrue;
      else if(err && err!=KErrCancel)
         s->error = MapError(err);
      if(wait==KErrCancel)
         s->error = MapError(wait);
   }
   if(s->error)
      p->revents |= POLLERR;
   else if(p->events&POLLOUT)
      p->revents |= POLLOUT;
   if((p->events&POLLIN) && (s->pos<s->count || s->eof))
      p->revents |= POLLIN;
   return p->revents ? 1 : 0;
}

ssize_t readv(int fd, const struct iovec *iov, int count){
   S_socket *s = Get(fd);
   if(!s)
      return -1;
   ssize_t done = 0;
   for(int i=0; i<count && s->pos<s->count; ++i){
      TInt n = Min(TInt(iov[i].iov_len), s->count-s->pos);
      Mem::Copy(iov[i].iov_base, s->in+s->pos, n);
      s->pos += n;
      done += n;
   }
   if(!done && !s->eof){
      errno = s->error ? s->error : EAGAIN;
      return -1;
   }
   return done;
}

ssize_t writev(int fd, const struct iovec *iov, int count){
   S_socket *s = Get(fd);
   if(!s)
      return -1;
   TInt total = 0;
   for(int i=0; i<count && total<BUFFER_SIZE; ++i){
      TInt n = Min(TInt(iov[i].iov_len), BUFFER_SIZE-total);
      Mem::Copy(s->out+total, iov[i].iov_base, n);
      total += n;
   }
   if(!s->error && total){
      s->sock.Write(TPtrC8(s->out, total), s->status);
      if(s->Wait(WRITE_TIMEOUT)){
         s->sock.CancelWrite();
         User::WaitForRequest(s->status);
         if(s->status!=KErrNone)
            s->status = KErrTimedOut;
      }
      s->error = MapError(s->status.Int());
   }
   if(s->error){
      errno = s->error;
      return -1;
   }
   return total;
}

int XplSocketFailed(int fd){
   return fd<0 || fd>=int(sizeof(sockets)/sizeof(*sockets)) || !sockets[fd] || sockets[fd]->error || sockets[fd]->eof;
}

// 0 lets the system or the user choose.
void XplWantAccessPoint(unsigned iap){ wanted_iap = iap; }
unsigned XplUsedAccessPoint(){ return used_iap; }

int getsockopt(int fd, int, int, void *value, socklen_t*){
   S_socket *s = Get(fd);
   if(!s)
      return -1;
   *(int*)value = s->error;
   return 0;
}

int getaddrinfo(const char *host, const char *port, const struct addrinfo*, struct addrinfo **result){
   char *end;
   long number = strtol(port, &end, 10);
   if(*end || number<1 || number>65535)
      return EAI_SERVICE;
   TInt length = strlen(host);
   THostName name;
   if(length>name.MaxLength())
      return EAI_NONAME;
   name.Copy(TPtrC8((const TUint8*)host, length));
   if(OpenNetwork())
      return EAI_FAIL;
   TInetAddr addr;
   if((addr.Input(name) || addr.Family()!=KAfInet) && Resolve(name, addr)){
      CloseNetworkIfUnused();
      return EAI_NONAME;
   }
   addrinfo *ai = (addrinfo*)calloc(1, sizeof(addrinfo)+sizeof(sockaddr_in));
   if(!ai){
      CloseNetworkIfUnused();
      return EAI_MEMORY;
   }
   sockaddr_in *sin = (sockaddr_in*)(ai+1);
   sin->sin_family = AF_INET;
   sin->sin_addr.s_addr = ByteOrder::Swap32(addr.Address());
   sin->sin_port = htons(number);
   ai->ai_family = AF_INET;
   ai->ai_socktype = SOCK_STREAM;
   ai->ai_addr = (sockaddr*)sin;
   ai->ai_addrlen = sizeof(*sin);
   *result = ai;
   return 0;
}

}
