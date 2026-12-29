#ifndef XPL_SEVEN_ZIP_FOLDER_H
#define XPL_SEVEN_ZIP_FOLDER_H

#include <7z.h>
#ifdef __SYMBIAN32__
#include <e32std.h>
#include <Rules.h>
#include <Util.h>
#else
#include <new>
#endif

// What the decoder needs from the archive file.
class C_seven_host{
public:
   virtual ~C_seven_host(){}
   virtual bool ReadAt(UInt64 pos, void *buf, size_t size) = 0;
   // Called during long work. Returning true gives up.
   virtual bool Cancelled() = 0;
};

class C_seven_key{
   enum{ MAX_PASSWORD = 128*2, MAX_SALT = 16 };
   Byte password[MAX_PASSWORD], salt[MAX_SALT], key[32];
   unsigned password_size, salt_size, cycles;
   bool valid;
public:
   bool used, missing;     //set when an encrypted stream was met
   C_seven_key(): password_size(0), salt_size(0), cycles(0), valid(false), used(false), missing(false){}
   ~C_seven_key();
   void SetPassword(const UInt16 *text, unsigned length);
   bool HasPassword() const{ return password_size!=0; }
   SRes Derive(unsigned num_cycles, const Byte *s, unsigned s_size, C_seven_host &host, const Byte *&result);
};

// Decodes one folder (solid block) from its start without holding it in memory.
class C_seven_folder{
   struct S_stage;
   enum{ MAX_STAGES = 4 };
   S_stage *stages[MAX_STAGES];
   unsigned num_stages;
   C_seven_host &host;
   ISzAllocPtr alloc;
   UInt64 pack_pos, pack_left;
   UInt64 pos;

   C_seven_folder(C_seven_host &h, ISzAllocPtr a);
   SRes ReadStage(int stage, Byte *dst, size_t want, size_t &got);
   SRes FillInput(S_stage &s, int stage);
   SRes Init(const CSzAr &ar, UInt32 index, UInt64 start, C_seven_key &key);
   ~C_seven_folder();
public:
   // SZ_ERROR_UNSUPPORTED for BCJ2, which joins several streams and is left to the SDK's decoder.
   static SRes Create(const CSzAr &ar, UInt32 index, UInt64 start, C_seven_host &host, C_seven_key &key,
      ISzAllocPtr alloc, C_seven_folder *&result);
   static void Destroy(C_seven_folder *f);
   static bool IsEncrypted(const CSzAr &ar, UInt32 index);

   UInt64 Tell() const{ return pos; }
   SRes Read(Byte *dst, size_t size);
   SRes SkipTo(UInt64 to);
   friend struct S_ppmd_input;
};

#endif
