#include "fw_api.h"
#include <stdarg.h>
#include <stddef.h>

#define puts FW_PTR(void (*)(const char *), puts)

#define strlen FW_PTR(size_t (*)(const char *), strlen)
#define strcmp FW_PTR(int (*)(const char *, const char *), strcmp)
#define strcat FW_PTR(char *(*)(char *, const char *), strcat)
#define strcpy FW_PTR(char *(*)(char *, const char *), strcpy)
#define strncmp FW_PTR(int (*)(const char *, const char *, size_t), strncmp)
#define strncpy FW_PTR(char *(*)(char *, const char *, size_t), strncpy)
#define strchr FW_PTR(char *(*)(const char *, int), strchr)
#define strrchr FW_PTR(char *(*)(const char *, int), strrchr)
#define strstr FW_PTR(char *(*)(const char *, const char *), strstr)
#define strpbrk FW_PTR(char *(*)(const char *, const char *), strpbrk)
#define strspn FW_PTR(size_t (*)(const char *, const char *), strspn)
#define strdup FW_PTR(char *(*)(const char *), strdup)
#define strtol FW_PTR(long (*)(const char *, char **, int), strtol)
#define atoi FW_PTR(int (*)(const char *), atoi)
#define atof FW_PTR(double (*)(const char *), atof)

#define memset FW_PTR(void *(*)(void *, int, size_t), memset)
#define memmove FW_PTR(void *(*)(void *, const void *, size_t), memmove)
#define memcmp FW_PTR(int (*)(const void *, const void *, size_t), memcmp)

static inline void *memcpy(void *dest, const void *src, size_t n) {
  typedef void (*ZMemcpyFn)(void *, const void *, size_t);
  FW_PTR(ZMemcpyFn, zmemcpy)(dest, src, n);
  return dest;
}

#define rand FW_PTR(int (*)(void), rand)
#define srand FW_PTR(void (*)(unsigned int), srand)
#define qsort FW_PTR(void (*)(void *, size_t, size_t, int (*)(const void *, const void *)), qsort)

#define malloc FW_PTR(void *(*)(size_t), malloc)
#define free FW_PTR(void (*)(void *), free)
#define realloc FW_PTR(void *(*)(void *, size_t), realloc)
#define calloc FW_PTR(void *(*)(size_t, size_t), calloc)

#define sprintf FW_PTR(int (*)(char *, const char *, ...), sprintf)
#define snprintf FW_PTR(int (*)(char *, size_t, const char *, ...), snprintf)
#define vsnprintf FW_PTR(int (*)(char *, size_t, const char *, va_list), vsnprintf)
