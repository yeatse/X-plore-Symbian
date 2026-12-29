// The SDK decodes folders into memory. SevenZip.cpp replaces that where it can and falls back to this.
#define SzAr_DecodeFolder SzAr_DecodeFolderSdk
#include <7zDec.c>
