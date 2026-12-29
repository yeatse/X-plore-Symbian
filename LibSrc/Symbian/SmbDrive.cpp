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

namespace smb{

class C_share: public C_unknown{
public:
   smb2_context *ctx;
   char letter;
   Cstr_w label;
   C_share(): ctx(smb2_init_context()), letter(0){}
   ~C_share(){
      if(letter && Connected())
         smb2_disconnect_share(ctx);
      if(ctx)
         smb2_destroy_context(ctx);
   }
   // Nothing after a timeout may wait again, the UI would freeze each time.
   bool Connected() const{
      return ctx && smb2_get_fd(ctx)>=0 && smb2_get_nterror(ctx)!=int(SMB2_STATUS_IO_TIMEOUT);
   }
};

// Like the Symbian file session, this mount belongs to X-plore's main thread.
static C_share *mounted;
static bool scan_failed;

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

char Mount(const S_address &a, const Cstr_w &password, Cstr_w &error){
   char letter = FreeLetter();
   if(mounted || !letter)
      return 0;
   smb2_set_random_provider(RandomBytes);
   C_share *s = new(true) C_share;
   smb2_context *ctx = s->ctx;
   if(!ctx){
      s->Release();
      return 0;
   }
   smb2_set_timeout(ctx, 8);
   smb2_set_security_mode(ctx, SMB2_NEGOTIATE_SIGNING_ENABLED);
   smb2_set_authentication(ctx, SMB2_SEC_NTLMSSP);
   if(a.domain.Length())
      smb2_set_domain(ctx, a.domain);
   smb2_set_password(ctx, password.ToUtf8());
   if(smb2_connect_share(ctx, a.server, a.share, a.user.Length() ? (const char*)a.user : "Guest")<0){
      error.FromUtf8(smb2_get_error(ctx));
      s->Release();
      return 0;
   }
   s->letter = letter;
   s->label<<L"SMB  " <<a.share.FromUtf8() <<L" @ " <<a.server.FromUtf8();
   mounted = s;
   return letter;
}

void Unmount(){
   if(mounted){
      mounted->Release();
      mounted = NULL;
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
   smb2dir *dir = mounted->Connected() && ValidPath(path) ? smb2_opendir(mounted->ctx, Relative(path)) : NULL;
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
   smb2_stat_64 st;
   if(!mounted->Connected() || !ValidPath(path) || smb2_stat(mounted->ctx, Relative(path), &st))
      return false;
   Metadata(st, attributes, time);
   return true;
}

bool Delete(const wchar *path, bool directory){
   Cstr_c name = Relative(path);
   if(!mounted->Connected() || !ValidPath(path) || !name.Length())
      return false;
   return !(directory ? smb2_rmdir(mounted->ctx, name) : smb2_unlink(mounted->ctx, name));
}

bool Rename(const wchar *from, const wchar *to){
   return mounted->Connected() && ValidPath(from) && ValidPath(to) &&
      !smb2_rename(mounted->ctx, Relative(from), Relative(to));
}

bool MakeDirectory(const wchar *path, bool allow_existing){
   if(!mounted->Connected() || !ValidPath(path))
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
   struct smb2_statvfs st;
   if(!mounted->Connected() || smb2_statvfs(mounted->ctx, "", &st))
      return false;
   StoreSize(total, st.f_blocks*st.f_bsize);
   StoreSize(available, st.f_bavail*st.f_bsize);
   return true;
}

class C_remote_file: public C_file::C_file_base{
   C_smart_ptr<C_share> share;
   smb2fh *handle;
   C_file::E_FILE_MODE mode;
   dword length, pos, start, count;   //start and count of bytes in buffer, read ahead or not written yet
   C_file::E_WRITE_STATUS status;
   byte buffer[16384];

   // A failure is final, since later data may depend on the lost part.
   C_file::E_WRITE_STATUS Send(const byte *src, dword n, dword offset){
      while(n && !status){
         int written = share->Connected() ? smb2_pwrite(share->ctx, handle, src, Min(n, 65536UL), offset) : -EIO;
         if(written<=0)
            status = written==-ENOSPC ? C_file::WRITE_DISK_FULL : C_file::WRITE_FAIL;
         else{
            src += written;
            n -= written;
            offset += written;
         }
      }
      return status;
   }
   C_file::E_WRITE_STATUS SendBuffer(){
      dword n = count;
      count = 0;
      return Send(buffer, n, start);
   }
public:
   C_remote_file(smb2fh *fh, C_file::E_FILE_MODE m, dword size):
      share(mounted), handle(fh), mode(m), length(size), pos(0), start(0), count(0), status(C_file::WRITE_OK){}
   ~C_remote_file(){
      if(mode==C_file::FILE_WRITE)
         SendBuffer();
      if(share->Connected())
         smb2_close(share->ctx, handle);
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
         if(pos<start || pos-start>=count){
            if(!share->Connected())
               return false;
            int got = smb2_pread(share->ctx, handle, buffer, Min(length-pos, dword(sizeof(buffer))), pos);
            if(got<=0)
               return false;
            start = pos;
            count = got;
         }
         dword take = Min(count-(pos-start), n);
         MemCpy(dst, buffer+(pos-start), take);
         pos += take;
         n -= take;
         dst = (byte*)dst+take;
      }
      return true;
   }
   virtual C_file::E_WRITE_STATUS Write(const void *src, dword n){
      if(mode!=C_file::FILE_WRITE || n>0x7fffffff-pos)
         return C_file::WRITE_FAIL;
      if(pos!=start+count || n>sizeof(buffer)-count)
         SendBuffer();
      if(n>=sizeof(buffer))
         Send((const byte*)src, n, pos);
      else{
         if(!count)
            start = pos;
         MemCpy(buffer+count, src, n);
         count += n;
      }
      if(!status){
         pos += n;
         length = Max(length, pos);
      }
      return status;
   }
   virtual C_file::E_WRITE_STATUS WriteFlush(){
      if(!SendBuffer() && (!share->Connected() || smb2_fsync(share->ctx, handle)))
         status = C_file::WRITE_FAIL;
      return status;
   }
};

C_file::C_file_base *Open(const wchar *path, dword flags){
   if(!mounted->Connected() || !ValidPath(path))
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
   smb2_context *ctx = mounted->ctx;
   smb2fh *fh = smb2_open(ctx, Relative(path), access);
   if(!fh)
      return NULL;
   dword length = 0;
   if(!(access&O_TRUNC)){
      // SEEK_END uses the length from SMB CREATE. Reads use explicit offsets.
      int64_t end = smb2_lseek(ctx, fh, 0, SEEK_END, NULL);
      if(end<0 || end>0x7fffffff){
         if(mounted->Connected())
            smb2_close(ctx, fh);
         return NULL;
      }
      length = dword(end);
   }
   return new(true) C_remote_file(fh, mode, length);
}

}
