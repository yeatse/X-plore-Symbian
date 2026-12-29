#include <e32std.h>
#include "SevenZip.h"
#include "SevenZipFolder.h"
#include <WaitWindow.h>
#include <LzmaEnc.h>
#include <C_vector.h>
#include <TimeDate.h>
#include <7z.h>
#include <7zCrc.h>

namespace {

void *Allocate7z(ISzAllocPtr, size_t n){
   return n && n<=64*1024*1024 ? User::Alloc(n) : NULL;
}

void Free7z(ISzAllocPtr, void *p){
   User::Free(p);
}

const ISzAlloc allocator = { Allocate7z, Free7z };

// Lets the user stop what blocks the main thread.
class C_wait{
   dword start;
   bool ended;
public:
   C_wait(): start(GetTickTime()), ended(false){ XplWaitBegin(); }
   ~C_wait(){ End(); }
   bool Cancelled(){ return XplWait(GetTickTime()-start)!=0; }
   // Returns whether the user cancelled.
   bool End(){
      bool cancelled = !ended && XplWaitEnd();
      ended = true;
      return cancelled;
   }
};

struct S_input: public C_seven_host{
   ISeekInStream stream;
   C_file *file;
   C_seven_key key;
   C_wait *wait;

   S_input(): file(NULL), wait(NULL){}
   static S_input &From(const void *s){ return *(S_input*)((byte*)s-OffsetOf(S_input, stream)); }

   virtual bool ReadAt(UInt64 pos, void *buf, size_t size){
      return pos<=file->GetFileSize() && size<=file->GetFileSize()-pos && file->Seek(dword(pos)) && file->Read(buf, size);
   }
   virtual bool Cancelled(){ return wait && wait->Cancelled(); }

   static SRes Read(ISeekInStreamPtr stream, void *buf, size_t *size){
      C_file &f = *From(stream).file;
      if(f.Tell()>f.GetFileSize())
         return SZ_ERROR_READ;
      if(*size>f.GetFileSize()-f.Tell())
         *size = f.GetFileSize()-f.Tell();
      return !*size || f.Read(buf, *size) ? SZ_OK : SZ_ERROR_READ;
   }

   static SRes Seek(ISeekInStreamPtr stream, Int64 *pos, ESzSeek origin){
      C_file &f = *From(stream).file;
      Int64 base = origin==SZ_SEEK_END ? f.GetFileSize() : origin==SZ_SEEK_CUR ? f.Tell() : 0;
      if(*pos < -base || *pos > f.GetFileSize()-base || !f.Seek(dword(base+*pos)))
         return SZ_ERROR_READ;
      *pos += base;
      return SZ_OK;
   }
};

struct C_block: public C_unknown{
   Byte *data;
   size_t size;
   UInt32 index;
   C_block(): data(NULL), size(0), index((UInt32)-1){}
   ~C_block(){ Free7z(&allocator, data); }
};

}

extern "C" SRes SzAr_DecodeFolderSdk(const CSzAr *p, UInt32 folder, ILookInStreamPtr stream, UInt64 start,
   Byte *out, size_t size, ISzAllocPtr alloc);

// The SDK calls this for compressed headers and for solid blocks that are not read as a stream.
SRes SzAr_DecodeFolder(const CSzAr *p, UInt32 index, ILookInStreamPtr stream, UInt64 start,
   Byte *out, size_t size, ISzAllocPtr alloc){

   S_input &input = S_input::From(((const CLookToRead2*)stream)->realStream);
   C_seven_folder *folder;
   SRes res = C_seven_folder::Create(*p, index, start, input, input.key, &allocator, folder);
   if(res==SZ_ERROR_UNSUPPORTED)
      return SzAr_DecodeFolderSdk(p, index, stream, start, out, size, alloc);
   if(!res){
      res = folder->Read(out, size);
      C_seven_folder::Destroy(folder);
      if(!res && SzBitWithVals_Check(&p->FolderCRCs, index) && CrcCalc(out, size)!=p->FolderCRCs.Vals[index])
         res = SZ_ERROR_CRC;
   }
   return res;
}

namespace {

class C_member: public C_file{
   class C_reader: public C_file_base{
      C_smart_ptr<C_block> block;
      dword offset, length, pos;
   public:
      C_reader(C_block *b, dword off, dword len): block(b), offset(off), length(len), pos(0){}
      virtual E_FILE_MODE GetMode() const{ return FILE_READ; }
      virtual bool IsEof() const{ return pos==length; }
      virtual dword GetCurrPos() const{ return pos; }
      virtual dword GetFileSize() const{ return length; }
      virtual bool SetPos(dword p){
         if(p>length)
            return false;
         pos = p;
         return true;
      }
      virtual bool Read(void *buf, dword n){
         dword count = Min(n, length-pos);
         if(count)
            MemCpy(buf, block->data+offset+pos, count);
         pos += count;
         return count==n;
      }
      virtual bool ReadByte(byte &b){ return Read(&b, 1); }
   };
public:
   C_member(C_block *b, dword off, dword len){ imp = new(true) C_reader(b, off, len); }
};

bool NormalizeName(wchar *name, size_t length){
   size_t start = 0;
   for(size_t i=0; i<=length; ++i){
      if(i<length && (name[i]<' ' || name[i]==':' || name[i]=='*' || name[i]=='?' ||
         name[i]=='<' || name[i]=='>' || name[i]=='|' || name[i]=='"'))
         return false;
      if(i==length || name[i]=='/' || name[i]=='\\'){
         if(i==start || name[i-1]=='.' || name[i-1]==' ')
            return false;
         if(i<length)
            name[i]='\\';
         start = i+1;
      }
   }
   return true;
}

class C_seven_zip: public C_zip_package{
   Cstr_w filename;
   mutable S_input input;
   mutable CLookToRead2 look;
   Byte buffer[16384];
   CSzArEx db;
   C_vector<Cstr_w> names;
   mutable C_smart_ptr<C_block> cache;
   mutable C_seven_folder *folder;     //open solid block, reading goes on where the last file ended
   mutable UInt32 folder_index;

   int Find(const wchar *name) const{
      for(int i=0; i<names.size(); ++i)
         if(names[i]==name)
            return i;
      return -1;
   }

   SRes OpenFolder(UInt32 index, bool restart) const{
      if(folder && folder_index==index && !restart)
         return SZ_OK;
      C_seven_folder::Destroy(folder);
      folder = NULL;
      folder_index = index;
      return C_seven_folder::Create(db.db, index, db.dataPos, input, input.key, &allocator, folder);
   }

   UInt64 OffsetInFolder(UInt32 file) const{
      return db.UnpackPositions[file]-db.UnpackPositions[db.FolderToFile[db.FileToFolder[file]]];
   }

   // Reads the start of the smallest encrypted file, since the key itself has no check.
   SRes CheckPassword() const{
      UInt32 best = (UInt32)-1;
      for(UInt32 i=0; i<db.NumFiles; ++i){
         UInt32 f = db.FileToFolder[i];
         if(f!=(UInt32)-1 && C_seven_folder::IsEncrypted(db.db, f) && !OffsetInFolder(i) &&
            (best==(UInt32)-1 || SzArEx_GetFileSize(&db,i)<SzArEx_GetFileSize(&db,best)))
            best = i;
      }
      if(best==(UInt32)-1)
         return SZ_OK;
      Byte data[1024];
      UInt64 size = SzArEx_GetFileSize(&db, best);
      UInt32 left = size<0x20000 ? UInt32(size) : 0x20000, crc = CRC_INIT_VAL;
      bool whole = left==size;
      SRes res = OpenFolder(db.FileToFolder[best], true);
      while(!res && left){
         UInt32 n = Min(dword(left), dword(sizeof(data)));
         res = folder->Read(data, n);
         crc = CrcUpdate(crc, data, n);
         left -= n;
      }
      if(!res && whole && SzBitWithVals_Check(&db.CRCs, best) && CRC_GET_DIGEST(crc)!=db.CRCs.Vals[best])
         res = SZ_ERROR_CRC;
      return res;
   }

   // Seeking back starts the block again, so what small files and headers need stays in memory.
   class C_stream: public C_file{
      class C_reader: public C_file_base{
         enum{ WINDOW = 0x10000, WHOLE = 0x100000 };
         C_smart_ptr<C_seven_zip> archive;
         UInt32 index;
         dword length, pos, start, count, crc_pos;
         UInt32 crc;
         byte *window;

         bool Fill(){
            C_wait wait;
            start = pos;
            count = 0;
            dword n = Min(length-pos, dword(length<=WHOLE ? WHOLE : WINDOW));
            bool ok = archive->ReadFile(index, pos, window, n, wait);
            if(wait.End() || !ok)
               return false;
            if(crc_pos==pos){
               crc = CrcUpdate(crc, window, n);
               crc_pos += n;
               if(crc_pos==length && SzBitWithVals_Check(&archive->db.CRCs, index) &&
                  CRC_GET_DIGEST(crc)!=archive->db.CRCs.Vals[index])
                  return false;
            }
            count = n;
            return true;
         }
      public:
         C_reader(C_seven_zip *a, UInt32 i): archive(a), index(i), length(dword(SzArEx_GetFileSize(&a->db, i))),
            pos(0), start(0), count(0), crc_pos(0), crc(CRC_INIT_VAL)
         {
            window = (byte*)User::Alloc(Min(length, dword(length<=WHOLE ? WHOLE : WINDOW)));
         }
         ~C_reader(){ User::Free(window); }
         bool IsValid() const{ return window!=NULL; }
         virtual E_FILE_MODE GetMode() const{ return FILE_READ; }
         virtual bool IsEof() const{ return pos==length; }
         virtual dword GetCurrPos() const{ return pos; }
         virtual dword GetFileSize() const{ return length; }
         virtual bool SetPos(dword p){
            if(p>length)
               return false;
            pos = p;
            return true;
         }
         virtual bool Read(void *dst, dword n){
            while(n){
               if(pos==length || ((pos<start || pos-start>=count) && !Fill()))
                  return false;
               dword take = Min(count-(pos-start), n);
               MemCpy(dst, window+(pos-start), take);
               pos += take;
               n -= take;
               dst = (byte*)dst+take;
            }
            return true;
         }
         virtual bool ReadByte(byte &b){ return Read(&b, 1); }
      };
   public:
      C_stream(C_seven_zip *a, UInt32 i){
         C_reader *r = new(true) C_reader(a, i);
         imp = r;
         if(!r->IsValid())
            Close();
      }
      bool IsValid() const{ return imp!=NULL; }
   };
   friend class C_stream;

   bool ReadFile(UInt32 file, dword pos, void *dst, dword size, C_wait &wait) const{
      UInt64 at = OffsetInFolder(file)+pos;
      UInt32 index = db.FileToFolder[file];
      input.wait = &wait;
      SRes res = OpenFolder(index, folder && folder_index==index && folder->Tell()>at);
      if(!res)
         res = folder->SkipTo(at);
      if(!res)
         res = folder->Read((Byte*)dst, size);
      input.wait = NULL;
      if(res){
         C_seven_folder::Destroy(folder);
         folder = NULL;
      }
      return !res;
   }

public:
   C_seven_zip(const wchar *fn, C_file *fp): filename(fn), folder(NULL), folder_index(0){
      SzArEx_Init(&db);
      input.file = fp;
      input.stream.Read = S_input::Read;
      input.stream.Seek = S_input::Seek;
      LookToRead2_CreateVTable(&look, False);
      look.realStream = &input.stream;
      look.buf = buffer;
      look.bufSize = sizeof(buffer);
      LookToRead2_INIT(&look)
   }
   ~C_seven_zip(){
      C_seven_folder::Destroy(folder);
      SzArEx_Free(&db, &allocator);
      delete input.file;
   }

   E_SEVEN_RESULT Open(const Cstr_w &password){
      C_wait wait;
      input.wait = &wait;
      input.key.SetPassword((const UInt16*)(const wchar*)password, password.Length());
      CrcGenerateTable();
      SRes res = SzArEx_Open(&db, &look.vt, &allocator, &allocator);
      bool opened = !res;
      if(opened)
         res = CheckPassword();
      input.wait = NULL;
      if(wait.End())
         return SEVEN_CANCELLED;
      // A wrong key gives random data, which fails in many ways.
      if(res && input.key.used && (input.key.missing || res==SZ_ERROR_DATA || res==SZ_ERROR_CRC || res==SZ_ERROR_INPUT_EOF ||
         (!opened && res!=SZ_ERROR_MEM && res!=SZ_ERROR_READ)))
         return SEVEN_PASSWORD;
      // An unsupported block does not matter until it is read.
      if((res && !(opened && res==SZ_ERROR_UNSUPPORTED)) || db.NumFiles>32768)
         return SEVEN_ERROR;
      names.reserve(db.NumFiles);
      for(UInt32 i=0; i<db.NumFiles; ++i){
         size_t n = SzArEx_GetFileNameUtf16(&db, i, NULL);
         if(n<2 || n>256 || SzArEx_GetFileSize(&db,i)>0x7fffffff)
            return SEVEN_ERROR;
         wchar name[257];
         SzArEx_GetFileNameUtf16(&db, i, (UInt16*)name);
         if(!NormalizeName(name, n-1))
            return SEVEN_ERROR;
         if(SzArEx_IsDir(&db, i)){
            name[n-1] = '\\';
            name[n] = 0;
         }
         names.push_back(name);
      }
      return SEVEN_OK;
   }

   virtual E_TYPE GetArchiveType() const{ return TYPE_7Z; }
   virtual const wchar *GetFileName() const{ return filename; }
   virtual dword NumFiles() const{ return db.NumFiles; }
   virtual void *GetFirstEntry(const wchar *&name, dword &len) const{
      return GetNextEntry(NULL, name, len);
   }
   virtual void *GetNextEntry(void *handle, const wchar *&name, dword &len) const{
      dword i = (dword)handle;
      if(i>=db.NumFiles)
         return NULL;
      name = names[i];
      len = dword(SzArEx_GetFileSize(&db, i));
      return (void*)(i+1);
   }
   virtual bool GetFileWriteTime(const wchar *name, S_date_time &td) const{
      int i = Find(name);
      if(i<0 || !SzBitWithVals_Check(&db.MTime, i))
         return false;
      const CNtfsFileTime &t = db.MTime.Vals[i];
      Int64 seconds = ((UInt64(t.High)<<32) | t.Low)/10000000;
      seconds += td.GetTimeZoneMinuteShift()*60 - 11960006400LL;
      if(seconds<0 || seconds>0xffffffffLL)
         return false;
      td.SetFromSeconds(dword(seconds));
      return true;
   }
   virtual C_file *OpenFile(const wchar *name) const{
      int i = Find(name);
      if(i<0 || SzArEx_IsDir(&db,i))
         return NULL;
      if(SzArEx_GetFileSize(&db,i)){
         C_wait wait;
         input.wait = &wait;
         SRes res = OpenFolder(db.FileToFolder[i], false);
         input.wait = NULL;
         if(wait.End())
            return NULL;
         if(!res){
            C_stream *s = new(true) C_stream(const_cast<C_seven_zip*>(this), i);
            if(s->IsValid())
               return s;
            delete s;
            return NULL;
         }
         if(res!=SZ_ERROR_UNSUPPORTED)
            return NULL;
      }
      // Readers keep their own reference when a later read replaces the cached block.
      if(!cache || cache->index!=db.FileToFolder[i]){
         cache = new(true) C_block;
         cache->Release();
      }
      size_t off, len;
      if(SzArEx_Extract(&db, &look.vt, i, &cache->index, &cache->data, &cache->size,
         &off, &len, &allocator, &allocator)!=SZ_OK || off>cache->size || len>cache->size-off){
         cache = NULL;
         return NULL;
      }
      return new(true) C_member(cache, off, len);
   }
};

class C_volumes: public C_file{
   class C_reader: public C_file_base{
      C_vector<C_file*> parts;
      dword length, pos;
   public:
      C_reader(): length(0), pos(0){}
      ~C_reader(){
         for(int i=0; i<parts.size(); ++i)
            delete parts[i];
      }
      bool Add(C_file *fp){
         parts.push_back(fp);
         if(fp->GetFileSize()>0x7fffffff-length)
            return false;
         length += fp->GetFileSize();
         return true;
      }
      virtual E_FILE_MODE GetMode() const{ return FILE_READ; }
      virtual bool IsEof() const{ return pos==length; }
      virtual dword GetCurrPos() const{ return pos; }
      virtual dword GetFileSize() const{ return length; }
      virtual bool SetPos(dword p){
         if(p>length)
            return false;
         pos = p;
         return true;
      }
      virtual bool Read(void *dst, dword n){
         if(n>length-pos)
            return false;
         dword at = pos;
         for(int i=0; n; ++i){
            C_file &f = *parts[i];
            dword size = f.GetFileSize();
            if(at>=size){
               at -= size;
               continue;
            }
            dword take = Min(n, size-at);
            if(!f.Seek(at) || !f.Read(dst, take))
               return false;
            dst = (byte*)dst+take;
            pos += take;
            n -= take;
            at = 0;
         }
         return true;
      }
      virtual bool ReadByte(byte &b){ return Read(&b, 1); }
   };
public:
   bool Open(const wchar *name, const C_zip_package *in_archive){
      C_reader *r = new(true) C_reader;
      imp = r;
      Cstr_w base = name;
      base = base.Left(base.Length()-3);
      for(int i=1; i<1000; ++i){
         Cstr_w part = base;
         part<<wchar('0'+i/100) <<wchar('0'+i/10%10) <<wchar('0'+i%10);
         C_file *fp = in_archive ? in_archive->OpenFile(part) : new(true) C_file;
         if(!fp || (!in_archive && !fp->Open(part))){
            delete fp;
            break;
         }
         if(!r->Add(fp))
            return false;
      }
      byte signature[k7zSignatureSize];
      return Read(signature, sizeof(signature)) && !MemCmp(signature, k7zSignature, sizeof(signature)) && Seek(0);
   }
};

}

C_file *OpenSevenZipVolumes(const wchar *name, const C_zip_package *in_archive){
   C_volumes *v = new(true) C_volumes;
   if(v->Open(name, in_archive))
      return v;
   delete v;
   return NULL;
}

C_zip_package *CreateSevenZipPackage(const wchar *name, C_file *file, const Cstr_w &password, E_SEVEN_RESULT &result){
   C_seven_zip *archive = new(true) C_seven_zip(name, file);
   result = archive->Open(password);
   if(result==SEVEN_OK)
      return archive;
   archive->Release();
   return NULL;
}

namespace {

// The encoder only runs to completion, so it gets a thread of its own. The threads take turns and never
// run together. All file access stays in the main thread, which owns the files.
class C_encoder{
   enum E_REQUEST{ NOTHING, READ, WRITE };

   ISeqInStream in;
   ISeqOutStream out;
   ICompressProgress progress;
   CLzmaEncHandle enc;
   RThread thread;
   RSemaphore go, back;
   TRequestStatus died;
   bool running, finished, abort, ok;
   E_REQUEST request;
   void *data;
   size_t size;
   UInt32 crc;

   // In the encoder's thread: hands over to the main thread.
   bool Ask(E_REQUEST r, void *d, size_t n){
      if(abort)
         return false;
      request = r;
      data = d;
      size = n;
      back.Signal();
      go.Wait();
      return !abort && ok;
   }
   static SRes ReadIn(ISeqInStreamPtr p, void *buf, size_t *n){
      C_encoder &e = *(C_encoder*)((byte*)p-OffsetOf(C_encoder, in));
      if(!e.Ask(READ, buf, *n))
         return SZ_ERROR_READ;
      *n = e.size;
      return SZ_OK;
   }
   static size_t WriteOut(ISeqOutStreamPtr p, const void *buf, size_t n){
      C_encoder &e = *(C_encoder*)((byte*)p-OffsetOf(C_encoder, out));
      return e.Ask(WRITE, (void*)buf, n) ? n : 0;
   }
   static SRes Progress(ICompressProgressPtr p, UInt64, UInt64){
      C_encoder &e = *(C_encoder*)((byte*)p-OffsetOf(C_encoder, progress));
      return e.Ask(NOTHING, NULL, 0) ? SZ_OK : SZ_ERROR_PROGRESS;
   }
   static TInt Main(TAny *p){
      C_encoder &e = *(C_encoder*)p;
      e.go.Wait();
      e.ok = !e.abort && LzmaEnc_Encode(e.enc, &e.out, &e.in, &e.progress, &allocator, &allocator)==SZ_OK;
      e.finished = true;
      e.back.Signal();
      return 0;
   }
   void Stop(){
      if(running){
         abort = true;
         if(!finished){
            go.Signal();
            back.Wait();
         }
         User::WaitForRequest(died);
         thread.Close();
         running = false;
      }
      if(enc)
         LzmaEnc_Destroy(enc, &allocator, &allocator);
      enc = NULL;
   }
public:
   C_file src;

   C_encoder(): enc(NULL), running(false){
      in.Read = ReadIn;
      out.Write = WriteOut;
      progress.Progress = Progress;
      go.CreateLocal(0);
      back.CreateLocal(0);
   }
   ~C_encoder(){
      Stop();
      go.Close();
      back.Close();
   }
   bool Active() const{ return running; }
   dword Crc() const{ return CRC_GET_DIGEST(crc); }

   bool Start(byte *properties){
      enc = LzmaEnc_Create(&allocator);
      if(!enc)
         return false;
      CLzmaEncProps props;
      LzmaEncProps_Init(&props);
      props.level = 1;
      props.dictSize = 1<<18;
      props.reduceSize = src.GetFileSize();
      size_t n = LZMA_PROPS_SIZE;
      if(LzmaEnc_SetProps(enc, &props) || LzmaEnc_WriteProperties(enc, properties, &n) || n!=LZMA_PROPS_SIZE)
         return false;
      finished = abort = false;
      ok = true;
      crc = CRC_INIT_VAL;
      static TUint number;
      TBuf<16> name;
      name.Format(_L("Lzma%u"), ++number);
      if(thread.Create(name, Main, 0x8000, (RAllocator*)NULL, this))
         return false;
      running = true;
      thread.Logon(died);
      thread.Resume();
      return true;
   }

   C_seven_writer::E_STATUS Step(C_file &dest){
      dword end = GetTickTime()+50;
      do{
         go.Signal();
         back.Wait();
         if(finished){
            bool success = ok && src.Tell()==src.GetFileSize();
            Stop();
            src.Close();
            return success ? C_seven_writer::DONE : C_seven_writer::FAILED;
         }
         ok = true;
         if(request==READ){
            size = Min(dword(size), src.GetFileSize()-src.Tell());
            ok = !size || src.Read(data, size);
            if(ok)
               crc = CrcUpdate(crc, data, size);
         }else if(request==WRITE)
            ok = size<=0x7fffffff-dest.Tell() && !dest.Write(data, size);
      }while(int(end-GetTickTime())>0);
      return C_seven_writer::MORE;
   }
};

struct S_header: public C_vector<byte>{
   void Put32(dword v){
      for(int i=0; i<4; ++i, v>>=8)
         push_back(byte(v));
   }
   // 7z NUMBER prefixes the high bits with one set bit per extra octet.
   void Number(dword v){
      int extra = 0;
      while(extra<4 && v>=(1UL<<(7*(extra+1))))
         ++extra;
      byte first = byte(0xff00>>extra);
      if(extra<4)
         first |= byte(v>>(8*extra));
      push_back(first);
      for(int i=0; i<extra; ++i, v>>=8)
         push_back(byte(v));
   }
};

class C_writer: public C_seven_writer{
   struct S_entry{
      Cstr_w name;
      dword size, packed, crc;
      byte props[LZMA_PROPS_SIZE];
      bool directory;
      S_entry(): size(0), packed(0), crc(0), directory(false){ MemSet(props, 0, sizeof(props)); }
   };
   C_vector<S_entry> files;
   dword streams;

   C_encoder encoder;
   dword start;      //of the entry being written

   enum{
      END=0, HEADER=1, MAIN_STREAMS=4, FILES=5, PACK=6, UNPACK=7, SUBSTREAMS=8,
      SIZE=9, CRC=10, FOLDER=11, UNPACK_SIZE=12, EMPTY_STREAM=14, EMPTY_FILE=15, NAME=17
   };

   void Streams(S_header &h) const{
      h.push_back(MAIN_STREAMS);
      h.push_back(PACK);
      h.Number(0);
      h.Number(streams);
      h.push_back(SIZE);
      for(int i=0; i<files.size(); ++i)
         if(files[i].size)
            h.Number(files[i].packed);
      h.push_back(END);

      // One independent LZMA folder per file keeps random access bounded.
      h.push_back(UNPACK);
      h.push_back(FOLDER);
      h.Number(streams);
      h.push_back(0);
      for(int i=0; i<files.size(); ++i){
         const S_entry &e = files[i];
         if(!e.size)
            continue;
         static const byte coder[] = { 1, 0x23, 3, 1, 1, LZMA_PROPS_SIZE };
         h.insert(h.end(), coder, coder+sizeof(coder));
         h.insert(h.end(), e.props, e.props+sizeof(e.props));
      }
      h.push_back(UNPACK_SIZE);
      for(int i=0; i<files.size(); ++i)
         if(files[i].size)
            h.Number(files[i].size);
      h.push_back(CRC);
      h.push_back(1);
      for(int i=0; i<files.size(); ++i)
         if(files[i].size)
            h.Put32(files[i].crc);
      h.push_back(END);
      h.push_back(SUBSTREAMS);
      h.push_back(END);
      h.push_back(END);
   }

   void EmptyFlags(S_header &h, byte type) const{
      h.push_back(type);
      h.Number(((type==EMPTY_STREAM ? files.size() : files.size()-streams)+7)/8);
      int bit = 0;
      for(int i=0; i<files.size(); ++i){
         const S_entry &e = files[i];
         if(type==EMPTY_FILE && e.size)
            continue;
         if(!bit)
            h.push_back(0);
         if(type==EMPTY_STREAM ? !e.size : !e.directory)
            h.back() |= 0x80>>bit;
         bit = (bit+1)&7;
      }
   }

public:
   C_writer(): streams(0), start(0){ CrcGenerateTable(); }

   virtual E_STATUS Add(C_file &dest, const Cstr_w &path, const Cstr_w &relative, dword &size, dword &pos){
      if(!encoder.Active()){
         size = pos = 0;
         if(!relative.Length() || relative.Length()>255 || files.size()>=32768)
            return FAILED;
         if(!files.size()){
            static const byte placeholder[32] = {0};
            if(dest.Write(placeholder, sizeof(placeholder)))
               return FAILED;
         }
         S_entry e;
         e.name = relative;
         if(!NormalizeName(&e.name.At(0), e.name.Length()))
            return FAILED;
         e.directory = path[path.Length()-1]=='\\';
         if(!e.directory){
            if(!encoder.src.Open(path))
               return FAILED;
            size = e.size = encoder.src.GetFileSize();
            if(e.size>0x7fffffff || (e.size && !encoder.Start(e.props)))
               return FAILED;
         }
         files.push_back(e);
         if(!e.size){
            encoder.src.Close();
            return DONE;
         }
         start = dest.Tell();
         ++streams;
      }
      S_entry &e = files.back();
      size = e.size;
      E_STATUS status = encoder.Step(dest);
      pos = status==MORE ? encoder.src.Tell() : size;
      if(status==DONE){
         e.packed = dest.Tell()-start;
         e.crc = encoder.Crc();
      }
      return status;
   }

   virtual bool Finish(C_file &dest){
      S_header h;
      h.push_back(HEADER);
      if(streams)
         Streams(h);
      h.push_back(FILES);
      h.Number(files.size());
      if(streams<dword(files.size())){
         EmptyFlags(h, EMPTY_STREAM);
         EmptyFlags(h, EMPTY_FILE);
      }
      dword bytes = 1;
      for(int i=0; i<files.size(); ++i)
         bytes += (files[i].name.Length()+1)*2;
      h.push_back(NAME);
      h.Number(bytes);
      h.push_back(0);
      for(int i=0; i<files.size(); ++i){
         const Cstr_w &s = files[i].name;
         for(dword j=0; j<s.Length(); ++j){
            wchar c = s[j]=='\\' ? '/' : s[j];
            h.push_back(byte(c));
            h.push_back(byte(c>>8));
         }
         h.push_back(0);
         h.push_back(0);
      }
      h.push_back(END);
      h.push_back(END);

      static const byte signature[] = {0x37, 0x7a, 0xbc, 0xaf, 0x27, 0x1c, 0, 4};
      S_header start;
      start.Put32(dest.Tell()-32);
      start.Put32(0);
      start.Put32(h.size());
      start.Put32(0);
      start.Put32(CrcCalc(h.begin(), h.size()));
      return dword(h.size())<=0x7fffffff-dest.Tell() &&
         !dest.Write(h.begin(), h.size()) && !dest.WriteFlush() && dest.Seek(0) &&
         !dest.Write(signature, sizeof(signature)) &&
         !dest.WriteDword(CrcCalc(start.begin(), start.size())) &&
         !dest.Write(start.begin(), start.size()) && !dest.WriteFlush();
   }
};

}

C_seven_writer *C_seven_writer::Create(){
   return new(true) C_writer;
}
