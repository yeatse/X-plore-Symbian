#include <stdlib.h>
#include <string.h>
#include "net.h"

/* estlib has no bounded printf. This one covers the conversions libsmb2 uses. */
int vsnprintf(char *buf, size_t size, const char *f, va_list args){
   size_t len = 0;
#define PUT(c) do{ char ch = (c); if(len+1<size) buf[len] = ch; ++len; }while(0)
   while(*f){
      char digits[24], pad = ' ';
      const char *s = digits;
      int width = 0, longs = 0, neg = 0, n;
      if(*f!='%'){
         PUT(*f++);
         continue;
      }
      if(*++f=='0'){
         pad = '0';
         ++f;
      }
      while(*f>='0' && *f<='9')
         width = width*10 + *f++-'0';
      for(; *f=='l' || *f=='z' || *f=='j'; ++f)
         longs += *f=='j' ? 2 : *f=='l';
      switch(*f){
      case 0:
         continue;
      case 's':
         s = va_arg(args, const char*);
         if(!s)
            s = "(null)";
         n = strlen(s);
         break;
      case 'c':
         digits[0] = (char)va_arg(args, int);
         n = 1;
         break;
      case 'd': case 'i': case 'u': case 'x': case 'X': case 'p':
         {
            unsigned base = *f=='d' || *f=='i' || *f=='u' ? 10 : 16;
            unsigned long long v;
            char *p = digits+sizeof(digits);
            if(longs>1)
               v = va_arg(args, unsigned long long);
            else if(*f=='d' || *f=='i')
               v = (unsigned long long)(long long)va_arg(args, int);
            else
               v = va_arg(args, unsigned);
            if((*f=='d' || *f=='i') && (long long)v<0){
               neg = 1;
               v = 0-v;
            }
            do{
               *--p = (*f=='X' ? "0123456789ABCDEF" : "0123456789abcdef")[v%base];
               v /= base;
            }while(v);
            s = p;
            n = digits+sizeof(digits)-p;
         }
         break;
      default:
         digits[0] = *f;
         n = 1;
      }
      ++f;
      if(neg && pad=='0')
         PUT('-');
      for(width -= n+neg; width>0; --width)
         PUT(pad);
      if(neg && pad!='0')
         PUT('-');
      while(n--)
         PUT(*s++);
   }
   if(size)
      buf[len<size ? len : size-1] = 0;
   return (int)len;
}

int snprintf(char *buf, size_t size, const char *format, ...){
   va_list args;
   int n;
   va_start(args, format);
   n = vsnprintf(buf, size, format, args);
   va_end(args);
   return n;
}

int asprintf(char **result, const char *format, ...){
   va_list args;
   int n;
   va_start(args, format);
   n = vsnprintf(NULL, 0, format, args);
   va_end(args);
   *result = malloc(n+1);
   if(!*result)
      return -1;
   va_start(args, format);
   vsnprintf(*result, n+1, format, args);
   va_end(args);
   return n;
}
