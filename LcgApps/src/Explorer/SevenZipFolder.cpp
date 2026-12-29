#include <string.h>
#include "SevenZipFolder.h"
#include <CpuArch.h>
#include <Aes.h>
#include <Sha256.h>
#include <LzmaDec.h>
#include <Lzma2Dec.h>
#include <Ppmd7.h>
#include <Delta.h>
#include <Bra.h>

enum{
   METHOD_COPY = 0, METHOD_DELTA = 3, METHOD_ARM64 = 0xa, METHOD_RISCV = 0xb, METHOD_LZMA2 = 0x21,
   METHOD_LZMA = 0x30101, METHOD_BCJ = 0x3030103, METHOD_PPC = 0x3030205, METHOD_IA64 = 0x3030401,
   METHOD_ARM = 0x3030501, METHOD_ARMT = 0x3030701, METHOD_SPARC = 0x3030805,
   METHOD_PPMD = 0x30401, METHOD_AES = 0x6f10701,

   BUFFER_SIZE = 16384
};

//----------------------------

C_seven_key::~C_seven_key(){
   volatile Byte *p = password;
   for(unsigned i=0; i<sizeof(password); ++i) p[i] = 0;
   p = key;
   for(unsigned i=0; i<sizeof(key); ++i) p[i] = 0;
}

void C_seven_key::SetPassword(const UInt16 *text, unsigned length){
   if(length>MAX_PASSWORD/2)
      length = MAX_PASSWORD/2;
   for(unsigned i=0; i<length; ++i){
      password[i*2] = Byte(text[i]);
      password[i*2+1] = Byte(text[i]>>8);
   }
   password_size = length*2;
   valid = false;
}

SRes C_seven_key::Derive(unsigned num_cycles, const Byte *s, unsigned s_size, C_seven_host &host, const Byte *&result){
   result = key;
   if(valid && cycles==num_cycles && salt_size==s_size && !memcmp(salt, s, s_size))
      return SZ_OK;
   valid = false;
   if(num_cycles==0x3f){
      unsigned n = 0;
      memset(key, 0, sizeof(key));
      for(unsigned i=0; i<s_size && n<sizeof(key); ++i)
         key[n++] = s[i];
      for(unsigned i=0; i<password_size && n<sizeof(key); ++i)
         key[n++] = password[i];
   }else{
      if(num_cycles>24)
         return SZ_ERROR_UNSUPPORTED;
      // Each round hashes salt, password and a 64-bit counter.
      Byte round[MAX_SALT+MAX_PASSWORD+8];
      memcpy(round, s, s_size);
      memcpy(round+s_size, password, password_size);
      Byte *counter = round+s_size+password_size;
      memset(counter, 0, 8);
      Sha256Prepare();
      CSha256 sha;
      Sha256_Init(&sha);
      for(UInt32 i=0; i<(UInt32(1)<<num_cycles); ++i){
         if(!(i&4095) && host.Cancelled())
            return SZ_ERROR_PROGRESS;
         SetUi32(counter, i)
         Sha256_Update(&sha, round, s_size+password_size+8);
      }
      Sha256_Final(&sha, key);
   }
   memcpy(salt, s, s_size);
   salt_size = s_size;
   cycles = num_cycles;
   valid = true;
   return SZ_OK;
}

//----------------------------

struct S_ppmd_input{
   IByteIn vt;
   C_seven_folder *folder;
   C_seven_folder::S_stage *stage;
   int index;
   SRes res;
   static Byte Read(IByteInPtr p);
};

struct C_seven_folder::S_stage{
   UInt32 method;
   UInt64 left;         //bytes still to be produced
   size_t pos, ready, end;    //in buffer: next byte, end of converted data (filters), end of data
   bool input_end;

   CLzmaDec lzma;
   CLzma2Dec lzma2;
   CPpmd7 *ppmd;
   bool ppmd_started;
   S_ppmd_input ppmd_in;
   UInt32 aes[AES_NUM_IVMRK_WORDS+3];
   unsigned delta;
   Byte delta_state[DELTA_STATE_SIZE];
   UInt32 pc, x86_state;

   UInt32 memory[BUFFER_SIZE/4+3];

   static void *Align(UInt32 *p){ return (Byte*)p + ((0-(size_t)p)&15); }
   Byte *Buffer(){ return (Byte*)Align(memory); }
   UInt32 *Aes(){ return (UInt32*)Align(aes); }
};

Byte S_ppmd_input::Read(IByteInPtr p){
   S_ppmd_input &in = *(S_ppmd_input*)p;
   C_seven_folder::S_stage &s = *in.stage;
   if(s.pos==s.end && !in.res){
      in.res = in.folder->FillInput(s, in.index);
      if(!in.res && s.input_end)
         in.res = SZ_ERROR_INPUT_EOF;
   }
   return in.res ? Byte(0) : s.Buffer()[s.pos++];
}

C_seven_folder::C_seven_folder(C_seven_host &h, ISzAllocPtr a):
   num_stages(0), host(h), alloc(a), pack_pos(0), pack_left(0), pos(0)
{}

C_seven_folder::~C_seven_folder(){
   while(num_stages){
      S_stage *s = stages[--num_stages];
      LzmaDec_Free(&s->lzma, alloc);
      Lzma2Dec_Free(&s->lzma2, alloc);
      if(s->ppmd){
         Ppmd7_Free(s->ppmd, alloc);
         ISzAlloc_Free(alloc, s->ppmd);
      }
      volatile UInt32 *p = s->aes;
      for(unsigned i=0; i<sizeof(s->aes)/4; ++i) p[i] = 0;
      ISzAlloc_Free(alloc, s);
   }
}

static SRes GetFolder(const CSzAr &ar, UInt32 index, CSzFolder &f, const Byte *&data){
   CSzData sd;
   data = sd.Data = ar.CodersData+ar.FoCodersOffsets[index];
   sd.Size = ar.FoCodersOffsets[index+1]-ar.FoCodersOffsets[index];
   RINOK(SzGetNextFolderItem(&f, &sd))
   return sd.Size ? SZ_ERROR_FAIL : SZ_OK;
}

bool C_seven_folder::IsEncrypted(const CSzAr &ar, UInt32 index){
   CSzFolder f;
   const Byte *data;
   if(GetFolder(ar, index, f, data))
      return false;
   for(UInt32 i=0; i<f.NumCoders; ++i)
      if(f.Coders[i].MethodID==METHOD_AES)
         return true;
   return false;
}

SRes C_seven_folder::Create(const CSzAr &ar, UInt32 index, UInt64 start, C_seven_host &host, C_seven_key &key,
   ISzAllocPtr alloc, C_seven_folder *&result){

   result = NULL;
   void *mem = ISzAlloc_Alloc(alloc, sizeof(C_seven_folder));
   if(!mem)
      return SZ_ERROR_MEM;
   C_seven_folder *f = new(mem) C_seven_folder(host, alloc);
   SRes res = f->Init(ar, index, start, key);
   if(res){
      Destroy(f);
      return res;
   }
   result = f;
   return SZ_OK;
}

void C_seven_folder::Destroy(C_seven_folder *f){
   if(f){
      ISzAllocPtr a = f->alloc;
      f->~C_seven_folder();
      ISzAlloc_Free(a, f);
   }
}

SRes C_seven_folder::Init(const CSzAr &ar, UInt32 index, UInt64 start, C_seven_key &key){
   CSzFolder f;
   const Byte *data;
   RINOK(GetFolder(ar, index, f, data))
   if(f.NumPackStreams!=1 || !f.NumCoders || f.NumCoders>MAX_STAGES || f.NumBonds!=f.NumCoders-1)
      return SZ_ERROR_UNSUPPORTED;
   const UInt64 *sizes = ar.CoderUnpackSizes+ar.FoToCoderUnpackSizes[index];
   const UInt64 *packs = ar.PackPositions+ar.FoStartPackStreamIndex[index];
   pack_pos = start+packs[0];
   pack_left = packs[1]-packs[0];

   // Follow the data from the packed stream. Every coder has one input, so input and coder indexes are the same.
   UInt32 ci = f.PackStreams[0];
   for(UInt32 n=0; n<f.NumCoders; ++n){
      if(ci>=f.NumCoders || f.Coders[ci].NumStreams!=1)
         return SZ_ERROR_UNSUPPORTED;
      const CSzCoderInfo &c = f.Coders[ci];
      const Byte *props = data+c.PropsOffset;

      S_stage *s = (S_stage*)ISzAlloc_Alloc(alloc, sizeof(S_stage));
      if(!s)
         return SZ_ERROR_MEM;
      memset(s, 0, sizeof(S_stage));
      LzmaDec_CONSTRUCT(&s->lzma)
      Lzma2Dec_CONSTRUCT(&s->lzma2)
      s->method = c.MethodID;
      s->left = sizes[ci];
      stages[num_stages++] = s;

      switch(s->method){
      case METHOD_COPY:
         break;
      case METHOD_LZMA:
         {
            // A distance never exceeds the size of the data, so a small folder needs no large dictionary.
            Byte p[LZMA_PROPS_SIZE];
            if(c.PropsSize!=LZMA_PROPS_SIZE)
               return SZ_ERROR_UNSUPPORTED;
            memcpy(p, props, sizeof(p));
            if(GetUi32(p+1)>s->left)
               SetUi32(p+1, UInt32(s->left))
            RINOK(LzmaDec_Allocate(&s->lzma, p, sizeof(p), alloc))
            LzmaDec_Init(&s->lzma);
         }
         break;
      case METHOD_LZMA2:
         {
            if(c.PropsSize!=1 || props[0]>40)
               return SZ_ERROR_UNSUPPORTED;
            Byte p = props[0];
            while(p && (UInt64(2|((p-1)&1))<<((p-1)/2+11))>=s->left)
               --p;
            RINOK(Lzma2Dec_Allocate(&s->lzma2, p, alloc))
            Lzma2Dec_Init(&s->lzma2);
         }
         break;
      case METHOD_PPMD:
         {
            if(c.PropsSize!=5)
               return SZ_ERROR_UNSUPPORTED;
            UInt32 size = GetUi32(props+1);
            if(props[0]<PPMD7_MIN_ORDER || props[0]>PPMD7_MAX_ORDER || size<PPMD7_MIN_MEM_SIZE || size>PPMD7_MAX_MEM_SIZE)
               return SZ_ERROR_UNSUPPORTED;
            s->ppmd = (CPpmd7*)ISzAlloc_Alloc(alloc, sizeof(CPpmd7));
            if(!s->ppmd)
               return SZ_ERROR_MEM;
            Ppmd7_Construct(s->ppmd);
            if(!Ppmd7_Alloc(s->ppmd, size, alloc))
               return SZ_ERROR_MEM;
            Ppmd7_Init(s->ppmd, props[0]);
            s->ppmd_in.vt.Read = S_ppmd_input::Read;
            s->ppmd_in.folder = this;
            s->ppmd_in.stage = s;
            s->ppmd_in.index = n;
            s->ppmd->rc.dec.Stream = &s->ppmd_in.vt;
         }
         break;
      case METHOD_AES:
         {
            key.used = true;
            if(!key.HasPassword()){
               key.missing = true;
               return SZ_ERROR_PARAM;
            }
            if(!c.PropsSize)
               return SZ_ERROR_UNSUPPORTED;
            unsigned salt_size = 0, iv_size = 0, used = 1;
            if(props[0]&0xc0){
               if(c.PropsSize<2)
                  return SZ_ERROR_UNSUPPORTED;
               salt_size = (props[0]>>7)+(props[1]>>4);
               iv_size = ((props[0]>>6)&1)+(props[1]&15);
               used = 2;
            }
            if(c.PropsSize!=used+salt_size+iv_size)
               return SZ_ERROR_UNSUPPORTED;
            Byte iv[AES_BLOCK_SIZE];
            memset(iv, 0, sizeof(iv));
            memcpy(iv, props+used+salt_size, iv_size);
            const Byte *k;
            RINOK(key.Derive(props[0]&0x3f, props+used, salt_size, host, k))
            AesGenTables();
            Aes_SetKey_Dec(s->Aes()+4, k, 32);
            AesCbc_Init(s->Aes(), iv);
         }
         break;
      case METHOD_DELTA:
         if(c.PropsSize!=1)
            return SZ_ERROR_UNSUPPORTED;
         s->delta = props[0]+1;
         Delta_Init(s->delta_state);
         break;
      case METHOD_ARM64:
      case METHOD_RISCV:
         if(c.PropsSize==4)
            s->pc = GetUi32(props);
         else if(c.PropsSize)
            return SZ_ERROR_UNSUPPORTED;
         if(s->pc&(s->method==METHOD_ARM64 ? 3 : 1))
            return SZ_ERROR_UNSUPPORTED;
         break;
      case METHOD_BCJ:
         s->x86_state = Z7_BRANCH_CONV_ST_X86_STATE_INIT_VAL;
      case METHOD_PPC:
      case METHOD_IA64:
      case METHOD_ARM:
      case METHOD_ARMT:
      case METHOD_SPARC:
         if(c.PropsSize)
            return SZ_ERROR_UNSUPPORTED;
         break;
      default:
         return SZ_ERROR_UNSUPPORTED;
      }

      if(n+1==f.NumCoders)
         return ci==f.UnpackStream ? SZ_OK : SZ_ERROR_UNSUPPORTED;
      UInt32 b = 0;
      while(b<f.NumBonds && f.Bonds[b].OutIndex!=ci)
         ++b;
      if(b==f.NumBonds)
         return SZ_ERROR_UNSUPPORTED;
      ci = f.Bonds[b].InIndex;
   }
   return SZ_ERROR_UNSUPPORTED;
}

SRes C_seven_folder::FillInput(S_stage &s, int stage){
   s.pos = s.end = 0;
   RINOK(ReadStage(stage-1, s.Buffer(), BUFFER_SIZE, s.end))
   if(!s.end)
      s.input_end = true;
   return SZ_OK;
}

static Byte *Unfilter(UInt32 method, Byte *data, size_t size, UInt32 pc, UInt32 &x86_state){
   switch(method){
   case METHOD_BCJ: return z7_BranchConvSt_X86_Dec(data, size, pc, &x86_state);
   case METHOD_ARM64: return z7_BranchConv_ARM64_Dec(data, size, pc);
   case METHOD_RISCV: return z7_BranchConv_RISCV_Dec(data, size, pc);
   case METHOD_PPC: return z7_BranchConv_PPC_Dec(data, size, pc);
   case METHOD_IA64: return z7_BranchConv_IA64_Dec(data, size, pc);
   case METHOD_ARM: return z7_BranchConv_ARM_Dec(data, size, pc);
   case METHOD_ARMT: return z7_BranchConv_ARMT_Dec(data, size, pc);
   default: return z7_BranchConv_SPARC_Dec(data, size, pc);
   }
}

// Gives at least one byte, or none at the end of the stage's data.
SRes C_seven_folder::ReadStage(int stage, Byte *dst, size_t want, size_t &got){
   got = 0;
   if(stage<0){
      if(want>pack_left)
         want = size_t(pack_left);
      if(want && !host.ReadAt(pack_pos, dst, want))
         return SZ_ERROR_READ;
      pack_pos += want;
      pack_left -= want;
      got = want;
      return SZ_OK;
   }
   S_stage &s = *stages[stage];
   if(want>s.left)
      want = size_t(s.left);
   if(!want)
      return SZ_OK;
   Byte *buf = s.Buffer();

   switch(s.method){
   case METHOD_COPY:
      RINOK(ReadStage(stage-1, dst, want, got))
      break;

   case METHOD_DELTA:
      RINOK(ReadStage(stage-1, dst, want, got))
      Delta_Decode(s.delta_state, s.delta, dst, got);
      break;

   case METHOD_AES:
      if(s.pos==s.end){
         s.pos = s.end = 0;
         while(s.end<BUFFER_SIZE){
            size_t n;
            RINOK(ReadStage(stage-1, buf+s.end, BUFFER_SIZE-s.end, n))
            if(!n)
               break;
            s.end += n;
         }
         if(s.end&(AES_BLOCK_SIZE-1))
            return SZ_ERROR_DATA;
         g_AesCbc_Decode(s.Aes(), buf, s.end/AES_BLOCK_SIZE);
      }
      got = s.end-s.pos;
      if(got>want)
         got = want;
      memcpy(dst, buf+s.pos, got);
      s.pos += got;
      break;

   case METHOD_LZMA:
   case METHOD_LZMA2:
      while(!got){
         if(s.pos==s.end && !s.input_end)
            RINOK(FillInput(s, stage))
         SizeT out = want, in = s.end-s.pos;
         ELzmaStatus status;
         RINOK(s.method==METHOD_LZMA ?
            LzmaDec_DecodeToBuf(&s.lzma, dst, &out, buf+s.pos, &in, LZMA_FINISH_ANY, &status) :
            Lzma2Dec_DecodeToBuf(&s.lzma2, dst, &out, buf+s.pos, &in, LZMA_FINISH_ANY, &status))
         s.pos += in;
         got = out;
         if(!got && (status==LZMA_STATUS_FINISHED_WITH_MARK || (!in && s.input_end)))
            break;
      }
      break;

   case METHOD_PPMD:
      if(!s.ppmd_started){
         if(!Ppmd7z_RangeDec_Init(&s.ppmd->rc.dec))
            return SZ_ERROR_DATA;
         s.ppmd_started = true;
      }
      while(got<want){
         int sym = Ppmd7z_DecodeSymbol(s.ppmd);
         RINOK(s.ppmd_in.res)
         if(sym<0)
            return SZ_ERROR_DATA;
         dst[got++] = Byte(sym);
      }
      break;

   default:
      // Branch filters look ahead, so the last bytes wait for more input.
      while(s.pos==s.ready){
         memmove(buf, buf+s.ready, s.end-s.ready);
         s.end -= s.ready;
         s.pos = s.ready = 0;
         size_t n = 0;
         if(!s.input_end){
            RINOK(ReadStage(stage-1, buf+s.end, BUFFER_SIZE-s.end, n))
            if(!n)
               s.input_end = true;
         }
         s.end += n;
         if(!s.end)
            return SZ_ERROR_INPUT_EOF;
         s.ready = Unfilter(s.method, buf, s.end, s.pc, s.x86_state)-buf;
         s.pc += UInt32(s.ready);
         if(!s.ready && s.input_end)
            s.ready = s.end;
      }
      got = s.ready-s.pos;
      if(got>want)
         got = want;
      memcpy(dst, buf+s.pos, got);
      s.pos += got;
   }
   if(!got)
      return SZ_ERROR_INPUT_EOF;
   s.left -= got;
   return SZ_OK;
}

SRes C_seven_folder::Read(Byte *dst, size_t size){
   while(size){
      size_t got;
      RINOK(ReadStage(num_stages-1, dst, size, got))
      if(!got)
         return SZ_ERROR_INPUT_EOF;
      dst += got;
      size -= got;
      pos += got;
   }
   return SZ_OK;
}

SRes C_seven_folder::SkipTo(UInt64 to){
   Byte buf[1024];
   for(UInt32 i=0; pos<to; ++i){
      if(!(i&31) && host.Cancelled())
         return SZ_ERROR_PROGRESS;
      RINOK(Read(buf, to-pos>sizeof(buf) ? sizeof(buf) : size_t(to-pos)))
   }
   return SZ_OK;
}
