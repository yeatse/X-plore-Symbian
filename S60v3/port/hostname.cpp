#include <e32std.h>
#include <e32math.h>
#include <utf.h>
#include "hostname.h"

namespace {

const TInt ATTEMPTS = 3;
const TInt ATTEMPT_TIME = 700;   //ms
const TInt SEND_TIME = 500;
const TInt HEADER_SIZE = 12;
const TInt NETBIOS_NAME_LENGTH = 15;
const TInt MAX_BROADCASTS = 4;
enum{ TYPE_A = 1, TYPE_NB = 0x20, CLASS_IN = 1 };
enum{ NETBIOS_PORT = 137, LLMNR_PORT = 5355, MDNS_PORT = 5353 };

typedef TBuf8<300> TPacket;

void Append16(TDes8 &p, TUint value){
   p.Append(value>>8);
   p.Append(value&0xff);
}

TUint Read16(const TDesC8 &p, TInt pos){ return (p[pos]<<8) | p[pos+1]; }

void Begin(TPacket &p, TUint id, TUint flags){
   p.Zero();
   Append16(p, id);
   Append16(p, flags);
   Append16(p, 1);         //one question
   p.AppendFill(0, 6);
}

// RFC 1002: 16 bytes padded with spaces, each as two letters. The last one names the file server service.
TBool MakeNetBiosQuery(TPacket &p, TUint id, const TDesC8 &name){
   if(name.Length()>NETBIOS_NAME_LENGTH)
      return EFalse;
   Begin(p, id, 0x0110);   //recursion desired, broadcast
   p.Append(32);
   for(TInt i=0; i<=NETBIOS_NAME_LENGTH; ++i){
      TUint c = i<name.Length() ? name[i] : ' ';
      if(c>='a' && c<='z')
         c -= 'a'-'A';
      p.Append('A'+(c>>4));
      p.Append('A'+(c&15));
   }
   p.Append(0);
   Append16(p, TYPE_NB);
   Append16(p, CLASS_IN);
   return ETrue;
}

TBool MakeDnsQuery(TPacket &p, TUint id, const TDesC8 &name){
   Begin(p, id, 0);
   TPtrC8 rest(name);
   while(rest.Length()){
      TInt length = rest.Locate('.');
      if(length==KErrNotFound)
         length = rest.Length();
      if(length<1 || length>63 || p.Length()+length+6>p.MaxLength())
         return EFalse;
      p.Append(length);
      p.Append(rest.Left(length));
      rest.Set(rest.Mid(Min(length+1, rest.Length())));
   }
   p.Append(0);
   Append16(p, TYPE_A);
   Append16(p, CLASS_IN);
   return ETrue;
}

// Returns the position behind a name, or an error.
TInt SkipName(const TDesC8 &p, TInt pos){
   while(pos<p.Length()){
      TInt length = p[pos];
      if(length>=0xc0)
         return pos+2;
      if(!length)
         return pos+1;
      pos += length+1;
   }
   return KErrCorrupt;
}

// The three protocols share this format.
TBool ParseReply(const TDesC8 &p, TUint id, TInetAddr &addr){
   if(p.Length()<HEADER_SIZE || Read16(p, 0)!=id || (Read16(p, 2)&0x800f)!=0x8000)
      return EFalse;
   TInt pos = HEADER_SIZE;
   for(TInt i=Read16(p, 4); i--; ){
      pos = SkipName(p, pos);
      if(pos<0)
         return EFalse;
      pos += 4;
   }
   for(TInt i=Read16(p, 6); i--; ){
      pos = SkipName(p, pos);
      if(pos<0 || pos+10>p.Length())
         return EFalse;
      TUint type = Read16(p, pos);
      TInt size = Read16(p, pos+8);
      pos += 10;
      if(pos+size>p.Length())
         return EFalse;
      TInt at = type==TYPE_A && size>=4 ? pos : type==TYPE_NB && size>=6 ? pos+2 : 0;
      if(at){
         TUint32 ip = (Read16(p, at)<<16) | Read16(p, at+2);
         if(ip && ip!=KInetAddrBroadcast){
            addr.SetAddress(ip);
            return ETrue;
         }
      }
      pos += size;
   }
   return EFalse;
}

TInt CollectBroadcasts(RSocket &sock, TUint32 *list){
   TInt count = 0;
   list[count++] = KInetAddrBroadcast;
   if(!sock.SetOpt(KSoInetEnumInterfaces, KSolInetIfCtrl)){
      TPckgBuf<TSoInetInterfaceInfo> info;
      while(count<MAX_BROADCASTS && !sock.GetOpt(KSoInetNextInterface, KSolInetIfCtrl, info)){
         TInetAddr ip(info().iAddress), mask(info().iNetMask);
         if(ip.IsV4Mapped())
            ip.ConvertToV4();
         if(info().iState!=EIfUp || ip.Family()!=KAfInet || mask.Family()!=KAfInet || !ip.Address() || !mask.Address() ||
            ip.IsLoopback())
            continue;
         TUint32 broadcast = ip.Address() | ~mask.Address();
         if(broadcast!=ip.Address())
            list[count++] = broadcast;
      }
   }
   return count;
}

}

TBool IsLocalHostName(const TDesC &name){
   _LIT(LOCAL, ".local");
   return name.Locate('.')==KErrNotFound || !name.Right(Min(name.Length(), 6)).CompareF(LOCAL);
}

TInt FindLocalHost(RSocketServ &serv, RConnection &connection, RTimer &timer, TWait wait, const TDesC &name, TInetAddr &addr){
   _LIT8(LOCAL, ".local");
   TBuf8<200> host;
   if(name.Length()>60 || CnvUtfConverter::ConvertFromUnicodeToUtf8(host, name))
      return KErrNotFound;
   TBool plain = host.Locate('.')==KErrNotFound;

   RSocket sock;
   TInt err = connection.SubSessionHandle() ?
      sock.Open(serv, KAfInet, KSockDatagram, KProtocolInetUdp, connection) :
      sock.Open(serv, KAfInet, KSockDatagram, KProtocolInetUdp);
   if(err)
      return err;
   sock.SetLocalPort(0);
   TUint32 broadcasts[MAX_BROADCASTS];
   TInt num_broadcasts = CollectBroadcasts(sock, broadcasts);
   TUint id = (Math::Random()&0xffff) | 1;

   TPacket netbios, llmnr, mdns;
   if(plain){
      if(!MakeNetBiosQuery(netbios, id, host))
         netbios.Zero();
      if(!MakeDnsQuery(llmnr, id, host))
         llmnr.Zero();
      host.Append(LOCAL);
   }
   if(!MakeDnsQuery(mdns, id, host))
      mdns.Zero();

   err = KErrNotFound;
   for(TInt attempt=0; attempt<ATTEMPTS && err==KErrNotFound; ++attempt){
      for(TInt i=0; i<num_broadcasts+2 && err==KErrNotFound; ++i){
         TPacket &packet = i<num_broadcasts ? netbios : i==num_broadcasts ? llmnr : mdns;
         if(!packet.Length())
            continue;
         TInetAddr to = i<num_broadcasts ? TInetAddr(broadcasts[i], NETBIOS_PORT) :
            i==num_broadcasts ? TInetAddr(INET_ADDR(224,0,0,252), LLMNR_PORT) : TInetAddr(INET_ADDR(224,0,0,251), MDNS_PORT);
         TRequestStatus status;
         sock.SendTo(packet, to, 0, status);
         TInt waited = wait(status, timer, SEND_TIME);
         if(waited){
            sock.CancelSend();
            User::WaitForRequest(status);
            if(waited==KErrCancel)
               err = KErrCancel;
         }
      }
      TTime end;
      end.HomeTime();
      end += TTimeIntervalMicroSeconds32(ATTEMPT_TIME*1000);
      while(err==KErrNotFound){
         TTime now;
         now.HomeTime();
         TInt left = I64INT(end.MicroSecondsFrom(now).Int64())/1000;
         if(left<=0 || left>ATTEMPT_TIME)
            break;
         TBuf8<600> reply;
         TInetAddr from;
         TRequestStatus status;
         sock.RecvFrom(reply, from, 0, status);
         TInt waited = wait(status, timer, left);
         if(waited){
            sock.CancelRecv();
            User::WaitForRequest(status);
            if(waited==KErrCancel)
               err = KErrCancel;
            break;
         }
         if(status!=KErrNone){
            User::After(50000);  //an unreachable port is reported here
            continue;
         }
         if(ParseReply(reply, id, addr))
            err = KErrNone;
      }
   }
   sock.Close();
   return err;
}
