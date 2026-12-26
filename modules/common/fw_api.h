#ifndef ANXIETY_FW_API_H
#define ANXIETY_FW_API_H
#include <stdint.h>

// clang-format off
#define FW_ADDR(sym) ({ \
  uint32_t _a; \
  __asm__ volatile ( \
    "ldr %0, 1f\n\t" \
    "b 2f\n\t" \
    ".p2align 2\n\t" \
    "1: .word " #sym "\n\t" \
    "2:\n\t" \
    : "=r"(_a)); \
  _a; \
})
// clang-format on

#define FW_BYTE(sym) (*(volatile uint8_t *)FW_ADDR(sym))
#define FW_WORD(sym) (*(volatile uint32_t *)FW_ADDR(sym))

#define FW_PTR(type, sym) ((type)FW_ADDR(sym))

#define FW_CALL(ret, sig, sym, ...) (FW_PTR(ret(*) sig, sym)(__VA_ARGS__))

// basically just a persistant variable
#define _FW_RAM_SYM(name, bytes) __anxiety_ram_##name##_##bytes
#define FW_RAM_PTR(type, name, bytes) FW_PTR(type, _FW_RAM_SYM(name, bytes))

#endif
