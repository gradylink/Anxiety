extern "C" {
#include <pd_api.h>
}

#include <cstring>

extern "C" int eventHandler(PlaydateAPI *playdate, PDSystemEvent event, uint32_t arg);

PlaydateAPI *se_pd = nullptr;

namespace {
void *(*pdrealloc)(void *ptr, size_t size) = nullptr;
}

extern "C" int eventHandlerShim(PlaydateAPI *playdate, PDSystemEvent event, uint32_t arg) {
  if (event == kEventInit) {
    se_pd = playdate;
    pdrealloc = playdate->system->realloc;
  }

  return eventHandler(playdate, event, arg);
}

extern "C" {

void *__wrap_malloc(size_t nbytes) { return pdrealloc(nullptr, nbytes); }
void *__wrap_realloc(void *ptr, size_t nbytes) { return pdrealloc(ptr, nbytes); }
void __wrap_free(void *ptr) {
  if (ptr != nullptr) pdrealloc(ptr, 0);
}
void *__wrap_calloc(size_t count, size_t size) {
  size_t nbytes = count * size;
  void *p = pdrealloc(nullptr, nbytes);
  if (p != nullptr) memset(p, 0, nbytes);
  return p;
}

void *__wrap__malloc_r(struct _reent *, size_t nbytes) { return __wrap_malloc(nbytes); }
void *__wrap__realloc_r(struct _reent *, void *ptr, size_t nbytes) { return __wrap_realloc(ptr, nbytes); }
void __wrap__free_r(struct _reent *, void *ptr) { __wrap_free(ptr); }
void *__wrap__calloc_r(struct _reent *, size_t count, size_t size) { return __wrap_calloc(count, size); }

} // extern "C"

extern "C" {

#include <sys/stat.h>

[[noreturn]] void _exit(int) {
  for (;;) {
  }
}

int _kill(int, int) { return -1; }
int _getpid(void) { return 1; }
int _close(int) { return -1; }
long _lseek(int, long, int) { return -1; }
long _read(int, void *, size_t) { return 0; }
long _write(int, const void *, size_t) { return -1; }
int _fstat(int, struct stat *st) {
  st->st_mode = S_IFCHR;
  return 0;
}
int _isatty(int) { return 1; }

} // extern "C"
