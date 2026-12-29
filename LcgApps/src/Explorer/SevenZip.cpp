#include <e32std.h>
#include "SevenZip.h"
#include <LzmaEnc.h>
#include <C_vector.h>
#include <TimeDate.h>
#include <7z.h>
#include <7zCrc.h>

namespace {

void *Allocate7z(ISzAllocPtr, size_t n){
   // The SDK unpacks an entire solid block into one contiguous buffer.
   return n && n<=32*1024*1024 ? User::Alloc(n) : NULL;
}

void Free7z(ISzAllocPtr, void *p){
   User::Free(p);
}

const ISzAlloc allocator = { Allocate7z, Free7z };

struct S_input{
   ISeekInStream stream;
   C_file *file;

   static SRes Read(ISeekInStreamPtr stream, void *buf, size_t *size){
      C_file &f = *((const S_input*)stream)->file;
      if(f.Tell()>f.GetFileSize())
         return SZ_ERROR_READ;
      if(*size>f.GetFileSize()-f.Tell())
         *size = f.GetFileSize()-f.Tell();
      return !*size || f.Read(buf, *size) ? SZ_OK : SZ_ERROR_READ;
   }

   static SRes Seek(ISeekInStreamPtr stream, Int64 *pos, ESzSeek origin){
      C_file &f = *((const S_input*)stream)->file;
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
   S_input input;
   mutable CLookToRead2 look;
   Byte buffer[16384];
   CSzArEx db;
   C_vector<Cstr_w> names;
   mutable C_smart_ptr<C_block> cache;

   int Find(const wchar *name) const{
      for(int i=0; i<names.size(); ++i)
         if(names[i]==name)
            return i;
      return -1;
   }

public:
   C_seven_zip(const wchar *fn, C_file *fp): filename(fn){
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
      SzArEx_Free(&db, &allocator);
      delete input.file;
   }

   bool Open(){
      CrcGenerateTable();
      if(SzArEx_Open(&db, &look.vt, &allocator, &allocator)!=SZ_OK || db.NumFiles>32768)
         return false;
      names.reserve(db.NumFiles);
      for(UInt32 i=0; i<db.NumFiles; ++i){
         size_t n = SzArEx_GetFileNameUtf16(&db, i, NULL);
         if(n<2 || n>256 || SzArEx_GetFileSize(&db,i)>0x7fffffff)
            return false;
         wchar name[257];
         SzArEx_GetFileNameUtf16(&db, i, (UInt16*)name);
         if(!NormalizeName(name, n-1))
            return false;
         if(SzArEx_IsDir(&db, i)){
            name[n-1] = '\\';
            name[n] = 0;
         }
         names.push_back(name);
      }
      return true;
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

}

C_zip_package *CreateSevenZipPackage(const wchar *name, C_file *file){
   C_seven_zip *archive = new(true) C_seven_zip(name, file);
   if(archive->Open())
      return archive;
   archive->Release();
   return NULL;
}

namespace {

struct S_source{
   ISeqInStream stream;
   C_file file;
   UInt32 crc;

   static SRes Read(ISeqInStreamPtr in, void *buf, size_t *size){
      S_source &s = *(S_source*)in;
      dword left = s.file.GetFileSize()-s.file.Tell();
      if(*size>left)
         *size = left;
      if(*size && !s.file.Read(buf, *size))
         return SZ_ERROR_READ;
      s.crc = CrcUpdate(s.crc, buf, *size);
      return SZ_OK;
   }
};

struct S_dest{
   ISeqOutStream stream;
   C_file *file;

   static size_t Write(ISeqOutStreamPtr out, const void *buf, size_t size){
      C_file &f = *((const S_dest*)out)->file;
      return size<=0x7fffffff-f.Tell() && !f.Write(buf, size) ? size : 0;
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

   bool Encode(S_source &src, C_file &dest, S_entry &e){
      CLzmaEncHandle enc = LzmaEnc_Create(&allocator);
      if(!enc)
         return false;
      src.stream.Read = S_source::Read;
      src.crc = CRC_INIT_VAL;
      S_dest out;
      out.stream.Write = S_dest::Write;
      out.file = &dest;
      CLzmaEncProps props;
      LzmaEncProps_Init(&props);
      props.level = 1;
      props.dictSize = 1<<18;
      props.reduceSize = e.size;
      size_t n = sizeof(e.props);
      dword start = dest.Tell();
      bool ok = LzmaEnc_SetProps(enc, &props)==SZ_OK &&
         LzmaEnc_WriteProperties(enc, e.props, &n)==SZ_OK && n==sizeof(e.props) &&
         LzmaEnc_Encode(enc, &out.stream, &src.stream, NULL, &allocator, &allocator)==SZ_OK &&
         src.file.Tell()==e.size;
      LzmaEnc_Destroy(enc, &allocator, &allocator);
      e.packed = dest.Tell()-start;
      e.crc = CRC_GET_DIGEST(src.crc);
      return ok;
   }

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
   C_writer(): streams(0){ CrcGenerateTable(); }

   virtual bool Add(C_file &dest, const Cstr_w &path, const Cstr_w &relative, dword &size){
      if(!relative.Length() || relative.Length()>255 || files.size()>=32768)
         return false;
      if(!files.size()){
         static const byte placeholder[32] = {0};
         if(dest.Write(placeholder, sizeof(placeholder)))
            return false;
      }
      S_entry e;
      e.name = relative;
      if(!NormalizeName(&e.name.At(0), e.name.Length()))
         return false;
      e.directory = path[path.Length()-1]=='\\';
      if(!e.directory){
         S_source src;
         if(!src.file.Open(path))
            return false;
         e.size = src.file.GetFileSize();
         if(e.size){
            if(e.size>32*1024*1024 || !Encode(src, dest, e))
               return false;
            ++streams;
         }
      }
      files.push_back(e);
      size = e.size;
      return true;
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
