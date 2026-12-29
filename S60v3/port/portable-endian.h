#ifndef PORTABLE_ENDIAN_H__
#define PORTABLE_ENDIAN_H__
#include <stdint.h>
static __inline__ uint16_t XplSwap16(uint16_t x){ return (uint16_t)((x<<8) | (x>>8)); }
static __inline__ uint32_t XplSwap32(uint32_t x){
   return (x<<24) | ((x&0xff00)<<8) | ((x>>8)&0xff00) | (x>>24);
}
static __inline__ uint64_t XplSwap64(uint64_t x){
   return ((uint64_t)XplSwap32((uint32_t)x)<<32) | XplSwap32((uint32_t)(x>>32));
}
#define htobe16(x) XplSwap16(x)
#define be16toh(x) XplSwap16(x)
#define htobe32(x) XplSwap32(x)
#define be32toh(x) XplSwap32(x)
#define htobe64(x) XplSwap64(x)
#define be64toh(x) XplSwap64(x)
#define htole16(x) (x)
#define le16toh(x) (x)
#define htole32(x) (x)
#define le32toh(x) (x)
#define htole64(x) (x)
#define le64toh(x) (x)
#endif
