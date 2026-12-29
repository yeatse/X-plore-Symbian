#ifndef XPL_SEVEN_ZIP_H
#define XPL_SEVEN_ZIP_H

#include <ZipRead.h>

// Joins the parts name.001, name.002... Returns NULL without the first part or when they are no 7z archive.
C_file *OpenSevenZipVolumes(const wchar *name, const C_zip_package *in_archive);

enum E_SEVEN_RESULT{
   SEVEN_OK,
   SEVEN_ERROR,
   SEVEN_PASSWORD,      //needed, or the given one is wrong
   SEVEN_CANCELLED,
};
// Takes the file in any case.
C_zip_package *CreateSevenZipPackage(const wchar *name, C_file *file, const Cstr_w &password, E_SEVEN_RESULT &result);

class C_seven_writer: public C_unknown{
public:
   static C_seven_writer *Create();
   enum E_STATUS{ FAILED, MORE, DONE };
   // Works for a short time. Call again with the same entry while it returns MORE.
   virtual E_STATUS Add(C_file &dest, const Cstr_w &path, const Cstr_w &relative, dword &size, dword &pos) = 0;
   virtual bool Finish(C_file &dest) = 0;
};

#endif
