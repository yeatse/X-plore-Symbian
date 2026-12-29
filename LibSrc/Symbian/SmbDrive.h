#ifndef XPL_SMB_DRIVE_H
#define XPL_SMB_DRIVE_H

#include <Directory.h>

namespace smb{

struct S_address{
   Cstr_c server, share, domain, user;
   bool Parse(const Cstr_w &address);
};

char FreeLetter();
// Returns 0 on failure. The error stays empty without a free letter or memory.
// With access_point 0 the system chooses one. It returns the one in use.
char Mount(const S_address &address, const Cstr_w &password, Cstr_w &error, dword &access_point);
void Unmount();
bool IsDrive(char letter);
bool IsPath(const wchar *path);
char Letter();
const wchar *Label();

class C_scan{
public:
   virtual ~C_scan(){}
   virtual const wchar *Next(dword *attributes, dword *size, S_date_time *time) = 0;
};
C_scan *Scan(const wchar *path);
// Tells whether a directory could not be listed since the last call.
bool TakeScanError();
bool Connected();
C_file::C_file_base *Open(const wchar *path, dword flags);
bool Stat(const wchar *path, dword *attributes, S_date_time *time);
bool Delete(const wchar *path, bool directory);
bool Rename(const wchar *from, const wchar *to);
bool MakeDirectory(const wchar *path, bool allow_existing);
bool MakeParents(const Cstr_w &path);
bool Space(C_dir::S_size *total, C_dir::S_size *available);

}

#endif
