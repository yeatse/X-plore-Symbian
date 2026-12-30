#include <e32std.h>
#include <random.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <smb2/smb2.h>
#include <smb2/libsmb2.h>
#include <SmartPtr.h>
#include <TimeDate.h>
#include "SmbDrive.h"
#include "WaitWindow.h"

extern "C" int XplSocketFailed(int fd);
extern "C" void XplWantAccessPoint(unsigned iap);
extern "C" unsigned XplUsedAccessPoint();
extern "C" int XplWaitSocket(int fd, int events, int timeout);

namespace smb{

enum{
   TIMEOUT = 8,            //seconds
   SHORT_TIMEOUT = 3,      //seconds for a server that may be gone
   IDLE_TIME = 15000,      //ms
   SHORT_IDLE_TIME = 1000, //ms, for calls that cannot be repeated
   RECONNECT_PAUSE = 5000, //ms, so that one action does not wait for a dead server several times
};

class C_share: public C_unknown{
public:
   smb2_context *ctx;
   char letter;
   Cstr_w label;
   S_address address;
   Cstr_w password;     //kept in memory only, to connect again
   dword used;          //time of the last call
   C_share(): ctx(NULL), letter(0), used(0){}
   ~C_share(){
      if(letter && Connected()){
         smb2_set_timeout(ctx, SHORT_TIMEOUT);
         smb2_disconnect_share(ctx);
      }
      if(ctx)
         smb2_destroy_context(ctx);
   }
   // Nothing after a timeout may wait again, the UI would freeze each time.
   bool Connected() const{
      return ctx && !XplSocketFailed(smb2_get_fd(ctx)) && smb2_get_nterror(ctx)!=int(SMB2_STATUS_IO_TIMEOUT);
   }
};

// Like the Symbian file session, this mount belongs to X-plore's main thread.
static C_share *mounted;
static bool scan_failed;
static bool connect_failed;
static dword connect_failed_time;

char Letter(){ return mounted ? mounted->letter : 0; }
bool IsDrive(char d){ return mounted && ToLower(d)==mounted->letter; }
bool IsPath(const wchar *p){ return p && *p && p[1]==':' && *p<128 && IsDrive(char(*p)); }
const wchar *Label(){ return mounted->label; }

bool S_address::Parse(const Cstr_w &address){
   Cstr_w path = address;
   while(path.Length() && path[0]==' ')
      path = path.Mid(1);
   while(path.Length() && path[path.Length()-1]==' ')
      path = path.Left(path.Length()-1);
   for(dword i=0; i<path.Length(); ++i)
      if(path[i]=='\\')
         path.At(i) = '/';
   Cstr_w scheme = path.Left(Min(path.Length(), 6UL));
   scheme.ToLower();
   if(scheme==L"smb://")
      path = path.Mid(6);
   else if(path.Length()>=2 && path.Left(2)==L"//")
      path = path.Mid(2);
   if(path.Length() && path[path.Length()-1]=='/')
      path = path.Left(path.Length()-1);
   int slash = path.Find('/');
   if(slash<1 || slash+1>=int(path.Length()) || slash!=path.FindReverse('/'))
      return false;
   Cstr_w host = path.Left(slash);
   share = path.Mid(slash+1).ToUtf8();
   int at = host.Find('@');
   if(at!=-1){
      Cstr_w login = host.Left(at);
      if(!at || login.Find(':')!=-1 || at!=host.FindReverse('@'))
         return false;
      int delim = login.Find(';');
      if(delim!=-1){
         domain = login.Left(delim).ToUtf8();
         login = login.Mid(delim+1);
      }
      if(!login.Length())
         return false;
      user = login.ToUtf8();
      host = host.Mid(at+1);
   }
   int colon = host.Find(':');
   if(colon!=-1){
      if(!colon || host.Length()-colon-1>5)
         return false;
      int port = 0;
      for(dword i=colon+1; i<host.Length(); ++i){
         if(host[i]<'0' || host[i]>'9')
            return false;
         port = port*10 + host[i]-'0';
      }
      if(!port || port>65535)
         return false;
   }
   server = host.ToUtf8();
   return server.Length() && host.Find(' ')==-1 && share.Length() && share!="." && share!="..";
}

static int RandomBytes(void *dest, size_t size){
   TPtr8 bytes((TUint8*)dest, size, size);
   TRAPD(err, TRandom::RandomL(bytes));
   return err ? EIO : 0;
}

char FreeLetter(){
   dword drives = C_dir::GetAvailableDrives();
   for(char letter='s'; letter>='g'; --letter)
      if(!(drives & (1UL<<(letter-'a'))))
         return letter;
   return 0;
}

static bool Connect(C_share &s, int timeout, Cstr_w &error){
   const S_address &a = s.address;
   smb2_set_random_provider(RandomBytes);
   smb2_context *ctx = s.ctx = smb2_init_context();
   if(!ctx)
      return false;
   smb2_set_timeout(ctx, timeout);
   smb2_set_security_mode(ctx, SMB2_NEGOTIATE_SIGNING_ENABLED);
   smb2_set_authentication(ctx, SMB2_SEC_NTLMSSP);
   if(a.domain.Length())
      smb2_set_domain(ctx, a.domain);
   smb2_set_password(ctx, s.password.ToUtf8());
   if(smb2_connect_share(ctx, a.server, a.share, a.user.Length() ? (const char*)a.user : "Guest")<0){
      error.FromUtf8(smb2_get_error(ctx));
      return false;
   }
   smb2_set_timeout(ctx, TIMEOUT);
   s.used = GetTickTime();
   return true;
}

char Mount(const S_address &a, const Cstr_w &password, Cstr_w &error, dword &access_point){
   char letter = FreeLetter();
   if(mounted || !letter)
      return 0;
   C_share *s = new(true) C_share;
   s->address = a;
   s->password = password;
   XplWantAccessPoint(access_point);
   XplWaitBegin();
   bool ok = Connect(*s, TIMEOUT, error);
   XplWaitEnd();
   if(!ok){
      s->Release();
      return 0;
   }
   s->letter = letter;
   s->label<<L"SMB  " <<a.share.FromUtf8() <<L" @ " <<a.server.FromUtf8();
   mounted = s;
   connect_failed = false;
   access_point = XplUsedAccessPoint();
   return letter;
}

// Open files keep the old share until they need the new one.
static bool Reconnect(){
   if(connect_failed && GetTickTime()-connect_failed_time<RECONNECT_PAUSE)
      return false;
   connect_failed = true;
   if(!XplWait(0)){
      smb2_close_context(mounted->ctx);
      C_share *s = new(true) C_share;
      s->address = mounted->address;
      s->password = mounted->password;
      XplWantAccessPoint(XplUsedAccessPoint());
      Cstr_w error;
      if(Connect(*s, SHORT_TIMEOUT, error)){
         s->letter = mounted->letter;
         s->label = mounted->label;
         mounted->Release();
         mounted = s;
         connect_failed = false;
         return true;
      }
      s->Release();
   }
   connect_failed_time = GetTickTime();
   return false;
}

// One use of the drive. Next() connects again when necessary. In a loop it allows a second attempt,
// but only after the connection was lost. What may not happen twice calls it once, and says so.
class C_call{
   int attempts;
   dword idle_time;
   bool CheckIdle(){
      if(!mounted->Connected())
         return false;
      if(GetTickTime()-mounted->used<idle_time)
         return true;
      smb2_set_timeout(mounted->ctx, SHORT_TIMEOUT);
      bool ok = !smb2_echo(mounted->ctx) && mounted->Connected();
      smb2_set_timeout(mounted->ctx, TIMEOUT);
      return ok;
   }
public:
   C_call(bool once = false): attempts(0), idle_time(once ? SHORT_IDLE_TIME : IDLE_TIME){ XplWaitBegin(); }
   ~C_call(){
      if(mounted)
         mounted->used = GetTickTime();
      if(XplWaitEnd()){
         connect_failed = true;
         connect_failed_time = GetTickTime();
      }
   }
   bool Next(){
      if(!mounted)
         return false;
      switch(attempts++){
      case 0: return CheckIdle() || Reconnect();
      case 1: return !mounted->Connected() && Reconnect();
      default: return false;
      }
   }
};

void Unmount(){
   if(mounted){
      XplWaitBegin();
      mounted->Release();
      mounted = NULL;
      XplWaitEnd();
   }
}

static bool ValidPath(const wchar *path){
   if(!IsPath(path) || (path[2] && path[2]!='\\'))
      return false;
   const wchar *part = path+2;
   if(*part)
      ++part;
   for(const wchar *p=part; ; ++p){
      if(*p==':' || *p=='/' || (*p && *p<' '))
         return false;
      if(!*p || *p=='\\'){
         if(p>part && (p[-1]=='.' || p[-1]==' '))
            return false;
         if(!*p)
            return true;
         part = p+1;
      }
   }
}

static Cstr_c Relative(const wchar *path){
   path += 2;
   if(*path=='\\')
      ++path;
   Cstr_w name(path);
   if(name.Length() && name[name.Length()-1]=='\\')
      name = name.Left(name.Length()-1);
   for(dword i=0; i<name.Length(); ++i)
      if(name[i]=='\\')
         name.At(i) = '/';
   return name.ToUtf8();
}

static void Metadata(const smb2_stat_64 &st, dword *atts, S_date_time *time){
   if(atts){
      *atts = st.smb2_type==SMB2_TYPE_DIRECTORY ? C_file::ATT_DIRECTORY : 0;
      if(st.smb2_attributes & SMB2_FILE_ATTRIBUTE_HIDDEN) *atts |= C_file::ATT_HIDDEN;
      if(st.smb2_attributes & SMB2_FILE_ATTRIBUTE_SYSTEM) *atts |= C_file::ATT_SYSTEM;
      if(st.smb2_attributes & SMB2_FILE_ATTRIBUTE_READONLY) *atts |= C_file::ATT_READ_ONLY;
   }
   if(time){
      longlong t = longlong(st.smb2_mtime)-315532800 + time->GetTimeZoneMinuteShift()*60;
      time->SetFromSeconds(t<0 || t>0xffffffffLL ? 0 : dword(t));
   }
}

class C_listing: public C_scan{
   C_smart_ptr<C_share> share;
   smb2dir *dir;
   Cstr_w name;
public:
   C_listing(smb2dir *d): share(mounted), dir(d){}
   ~C_listing(){ smb2_closedir(share->ctx, dir); }
   virtual const wchar *Next(dword *atts, dword *size, S_date_time *time){
      while(smb2dirent *entry = smb2_readdir(share->ctx, dir)){
         if(entry->st.smb2_type!=SMB2_TYPE_FILE && entry->st.smb2_type!=SMB2_TYPE_DIRECTORY)
            continue;
         name.FromUtf8(entry->name);
         if(!name.Length() || name[name.Length()-1]=='.' || name[name.Length()-1]==' ' ||
            name.Find('/')!=-1 || name.Find('\\')!=-1 || name.Find(':')!=-1)
            continue;
         if(size)
            *size = dword(Min(entry->st.smb2_size, uint64_t(0x7fffffff)));
         Metadata(entry->st, atts, time);
         return name;
      }
      return NULL;
   }
};

C_scan *Scan(const wchar *path){
   smb2dir *dir = NULL;
   if(ValidPath(path))
      for(C_call call; !dir && call.Next(); )
         dir = smb2_opendir(mounted->ctx, Relative(path));
   if(!dir){
      scan_failed = true;
      return NULL;
   }
   return new(true) C_listing(dir);
}

bool TakeScanError(){
   bool failed = scan_failed;
   scan_failed = false;
   return failed;
}

bool Connected(){ return mounted && mounted->Connected(); }

bool Stat(const wchar *path, dword *attributes, S_date_time *time){
   if(!ValidPath(path))
      return false;
   for(C_call call; call.Next(); ){
      smb2_stat_64 st;
      if(!smb2_stat(mounted->ctx, Relative(path), &st)){
         Metadata(st, attributes, time);
         return true;
      }
   }
   return false;
}

bool Delete(const wchar *path, bool directory){
   Cstr_c name = Relative(path);
   C_call call(true);
   if(!ValidPath(path) || !name.Length() || !call.Next())
      return false;
   return !(directory ? smb2_rmdir(mounted->ctx, name) : smb2_unlink(mounted->ctx, name));
}

bool Rename(const wchar *from, const wchar *to){
   C_call call(true);
   return ValidPath(from) && ValidPath(to) && call.Next() &&
      !smb2_rename(mounted->ctx, Relative(from), Relative(to));
}

bool MakeDirectory(const wchar *path, bool allow_existing){
   C_call call(true);
   if(!ValidPath(path) || !call.Next())
      return false;
   int result = smb2_mkdir(mounted->ctx, Relative(path));
   if(!result)
      return true;
   dword atts;
   return allow_existing && result==-EEXIST && Stat(path, &atts, NULL) && (atts&C_file::ATT_DIRECTORY);
}

bool MakeParents(const Cstr_w &path){
   for(dword i=3; i<path.Length(); ++i)
      if(path[i]=='\\' && !MakeDirectory(path.Left(i), true))
         return false;
   return true;
}

static void StoreSize(C_dir::S_size *size, uint64_t bytes){
   if(size){
      size->lo = dword(bytes);
      size->hi = dword(bytes>>32);
   }
}

bool Space(C_dir::S_size *total, C_dir::S_size *available){
   for(C_call call; call.Next(); ){
      struct smb2_statvfs st;
      if(!smb2_statvfs(mounted->ctx, "", &st)){
         StoreSize(total, st.f_blocks*st.f_bsize);
         StoreSize(available, st.f_bavail*st.f_bsize);
         return true;
      }
   }
   return false;
}

enum{
   SMALL_BLOCK = 16*1024,  //first read, enough for file headers
   BLOCK = 64*1024,        //what one SMB credit allows
   MAX_QUEUED = 4,
   EVENT_OUT = 4,          //POLLOUT
};

// Part of a file, with its data behind it. libsmb2 uses it until the callback, so while a request is
// pending on a lost connection, the block stays allocated until libsmb2 gives the request up.
struct S_block{
   dword offset, size;
   int result;
   bool done, orphan;
   byte *Data(){ return (byte*)(this+1); }
   dword End() const{ return offset+size; }

   static S_block *Create(dword offset, dword size, dword capacity){
      S_block *b = (S_block*)User::Alloc(sizeof(S_block)+capacity);
      if(b){
         b->offset = offset;
         b->size = size;
         b->result = 0;
         b->done = b->orphan = false;
      }
      return b;
   }
   static void Release(S_block *b, bool pending){
      if(pending && !b->done)
         b->orphan = true;
      else
         User::Free(b);
   }
   static void Done(smb2_context*, int status, void*, void *context){
      S_block *b = (S_block*)context;
      b->result = status;
      b->done = true;
      if(b->orphan)
         User::Free(b);
   }
};

// Requests sent ahead have no timeout of their own, since their replies may wait while the program is busy.
class C_no_timeout{
   smb2_context *ctx;
public:
   C_no_timeout(smb2_context *c): ctx(c){ smb2_set_timeout(ctx, 0); }
   ~C_no_timeout(){ smb2_set_timeout(ctx, TIMEOUT); }
};

// Waits until the block is done, or with NULL only until all requests are sent. Closes the connection on failure.
static bool Exchange(C_share &s, const S_block *b){
   C_no_timeout nt(s.ctx);
   dword last = GetTickTime();
   while(b ? !b->done : (smb2_which_events(s.ctx)&EVENT_OUT)!=0){
      int result = -1;
      if(s.Connected()){
         result = XplWaitSocket(smb2_get_fd(s.ctx), smb2_which_events(s.ctx), 1000);
         if(result>0){
            last = GetTickTime();
            result = smb2_service(s.ctx, result);
         }else if(!result && GetTickTime()-last>=TIMEOUT*1000)
            result = -1;
      }
      if(result<0){
         smb2_close_context(s.ctx);
         return false;
      }
   }
   return true;
}

class C_remote_file: public C_file::C_file_base{
   C_smart_ptr<C_share> share;
   smb2fh *handle;
   Cstr_w path;
   bool time_known;     //only for files that need more than one read
   uint64_t mtime, mtime_nsec;
   C_file::E_FILE_MODE mode;
   dword length, pos;
   S_block *block;                  //data being read, or not sent yet
   S_block *queue[MAX_QUEUED];      //requests in order of their offsets
   int queued, ahead;               //ahead = how many requests to keep when reading
   dword sent;                      //end of the last block that was written
   C_file::E_WRITE_STATUS status;

   S_block *TakeFirst(){
      S_block *b = queue[0];
      --queued;
      for(int i=0; i<queued; ++i)
         queue[i] = queue[i+1];
      return b;
   }
   void SetError(int err){
      if(!status)
         status = err==-ENOSPC ? C_file::WRITE_DISK_FULL : C_file::WRITE_FAIL;
   }
   void WaitFirstWrite(){
      Exchange(*share, queue[0]);
      S_block *b = TakeFirst();
      int n = b->done ? b->result : -EIO;
      while(n>0 && dword(n)<b->size){
         int more = share->Connected() ? smb2_pwrite(share->ctx, handle, b->Data()+n, b->size-n, b->offset+n) : -EIO;
         n = more>0 ? n+more : more ? more : -EIO;
      }
      if(n<=0)
         SetError(n);
      S_block::Release(b, true);
   }
   // A failure is final, since later data may depend on the lost part.
   void SendBlock(){
      if(!block)
         return;
      S_block *b = block;
      block = NULL;
      if(queued==MAX_QUEUED)
         WaitFirstWrite();
      int err = -EIO;
      if(!status && share->Connected()){
         C_no_timeout nt(share->ctx);
         err = smb2_pwrite_async(share->ctx, handle, b->Data(), b->size, b->offset, S_block::Done, b);
      }
      if(err<0){
         SetError(err);
         User::Free(b);
      }else{
         queue[queued++] = b;
         sent = b->End();
         Exchange(*share, NULL);
      }
   }
   void WaitWrites(){
      while(queued)
         WaitFirstWrite();
   }
   // Replies use the handle, so they must come before it is closed.
   void DropReads(){
      while(queued){
         Exchange(*share, queue[0]);
         S_block::Release(TakeFirst(), true);
      }
   }
   void RequestReads(dword offset, dword size){
      C_no_timeout nt(share->ctx);
      if(queued)
         offset = queue[queued-1]->End();
      while(queued<ahead && offset<length){
         dword n = Min(length-offset, size);
         S_block *b = S_block::Create(offset, n, n);
         if(!b)
            break;
         if(smb2_pread_async(share->ctx, handle, b->Data(), n, offset, S_block::Done, b)<0){
            User::Free(b);
            break;
         }
         queue[queued++] = b;
         offset += n;
      }
   }
   void CloseHandle(){
      if(handle && share->Connected())
         smb2_close(share->ctx, handle);
      handle = NULL;
   }
   // Continues on a new connection, unless the file has changed.
   bool Reopen(){
      DropReads();
      CloseHandle();
      share = mounted;
      handle = smb2_open(share->ctx, Relative(path), O_RDONLY);
      smb2_stat_64 st;
      if(!handle || smb2_fstat(share->ctx, handle, &st))
         return false;
      if(st.smb2_size==length && (!time_known || (st.smb2_mtime==mtime && st.smb2_mtime_nsec==mtime_nsec)))
         return true;
      CloseHandle();
      return false;
   }
   bool Fill(){
      dword size = SMALL_BLOCK;
      if(block && pos==block->End()){
         ahead = Min(ahead+1, int(MAX_QUEUED));
         size = BLOCK;
      }else
         ahead = 1;
      User::Free(block);
      block = NULL;
      for(C_call call; call.Next(); ){
         if((&*share==mounted && handle) || Reopen()){
            smb2_stat_64 st;
            if(!time_known && length>SMALL_BLOCK && !smb2_fstat(share->ctx, handle, &st)){
               mtime = st.smb2_mtime;
               mtime_nsec = st.smb2_mtime_nsec;
               time_known = true;
            }
            if(queued && queue[0]->offset!=pos)
               DropReads();
            size = Min(size, dword(smb2_get_max_read_size(share->ctx)));
            RequestReads(pos, size);
            if(queued){
               Exchange(*share, queue[0]);
               S_block *b = TakeFirst();
               if(b->done && b->result>0){
                  b->size = Min(b->size, dword(b->result));
                  block = b;
                  if(ahead>1){
                     RequestReads(b->End(), size);
                     Exchange(*share, NULL);
                  }
                  return true;
               }
               S_block::Release(b, true);
            }
            DropReads();
         }
      }
      return false;
   }
public:
   C_remote_file(smb2fh *fh, const wchar *p, C_file::E_FILE_MODE m, dword size):
      share(mounted), handle(fh), path(p), time_known(false), mtime(0), mtime_nsec(0), mode(m), length(size), pos(0),
      block(NULL), queued(0), ahead(1), sent(0), status(C_file::WRITE_OK){}
   ~C_remote_file(){
      C_call call;
      if(mode==C_file::FILE_WRITE){
         SendBlock();
         WaitWrites();
      }else
         DropReads();
      User::Free(block);
      CloseHandle();
   }
   virtual C_file::E_FILE_MODE GetMode() const{ return mode; }
   virtual dword GetFileSize() const{ return length; }
   virtual dword GetCurrPos() const{ return pos; }
   virtual bool IsEof() const{ return pos==length; }
   virtual bool SetPos(dword p){
      if(p>length)
         return false;
      pos = p;
      return true;
   }
   virtual bool ReadByte(byte &b){ return Read(&b, 1); }
   virtual bool Read(void *dst, dword n){
      if(mode!=C_file::FILE_READ)
         return false;
      while(n){
         if(pos==length)
            return false;
         if((!block || pos<block->offset || pos>=block->End()) && !Fill())
            return false;
         dword take = Min(block->End()-pos, n);
         MemCpy(dst, block->Data()+(pos-block->offset), take);
         pos += take;
         n -= take;
         dst = (byte*)dst+take;
      }
      return true;
   }
   // Errors of the last blocks are known only after WriteFlush.
   virtual C_file::E_WRITE_STATUS Write(const void *src, dword n){
      if(mode!=C_file::FILE_WRITE || n>0x7fffffff-pos)
         return C_file::WRITE_FAIL;
      C_call call;
      if(pos!=(block ? block->End() : sent)){
                              //the server may process requests in any order, don't let them overlap
         SendBlock();
         WaitWrites();
      }
      const dword capacity = Min(dword(BLOCK), dword(smb2_get_max_write_size(share->ctx)));
      while(n && !status){
         if(!block && (block=S_block::Create(pos, 0, capacity), !block)){
            SetError(-ENOMEM);
            break;
         }
         dword take = Min(capacity-block->size, n);
         MemCpy(block->Data()+block->size, src, take);
         block->size += take;
         pos += take;
         n -= take;
         src = (const byte*)src+take;
         if(block->size==capacity)
            SendBlock();
      }
      length = Max(length, pos);
      return status;
   }
   virtual C_file::E_WRITE_STATUS WriteFlush(){
      C_call call;
      SendBlock();
      WaitWrites();
      if(!status && (!share->Connected() || smb2_fsync(share->ctx, handle)))
         status = C_file::WRITE_FAIL;
      return status;
   }
};

C_file::C_file_base *Open(const wchar *path, dword flags){
   if(!ValidPath(path))
      return NULL;
   C_file::E_FILE_MODE mode = C_file::E_FILE_MODE(flags&0xff);
   int access = O_RDONLY;
   if(mode==C_file::FILE_WRITE){
      if((flags&C_file::FILE_WRITE_CREATE_PATH) && !MakeParents(path))
         return NULL;
      access = O_WRONLY;
      if(!(flags&C_file::FILE_WRITE_NOREPLACE))
         access |= O_CREAT|O_TRUNC;
   }else if(mode!=C_file::FILE_READ)
      return NULL;
   for(C_call call; call.Next(); ){
      smb2_context *ctx = mounted->ctx;
      smb2fh *fh = smb2_open(ctx, Relative(path), access);
      if(!fh)
         continue;
      // SEEK_END uses the length from SMB CREATE. Reads use explicit offsets.
      int64_t length = access&O_TRUNC ? 0 : smb2_lseek(ctx, fh, 0, SEEK_END, NULL);
      if(length>=0 && length<=0x7fffffff)
         return new(true) C_remote_file(fh, path, mode, dword(length));
      if(mounted->Connected())
         smb2_close(ctx, fh);
   }
   return NULL;
}

}
