#ifndef XPL_SEVEN_ZIP_H
#define XPL_SEVEN_ZIP_H

#include <ZipRead.h>

C_zip_package *CreateSevenZipPackage(const wchar *name, C_file *file);

class C_seven_writer: public C_unknown{
public:
   static C_seven_writer *Create();
   virtual bool Add(C_file &dest, const Cstr_w &path, const Cstr_w &relative, dword &size) = 0;
   virtual bool Finish(C_file &dest) = 0;
};

#endif
