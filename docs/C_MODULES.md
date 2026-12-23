# C modules

A way to write patch logic in C instead of hand-written ARM/Thumb trampolines,
while keeping all firmware-version-specific address knowledge in the Lua
manifest, not the C source. Useful once a hook needs real logic (branches,
loops, more than a couple of registers' worth of state) rather than a small
surgical instruction patch.

## The mechanism

`anxiety compile-c` compiles one or more freestanding C sources into a flat,
position-independent blob (no globals/statics/string literals/const array
initializers — only function arguments, locals, and `FW_ADDR`/`FW_PTR`/
`FW_CALL` references). Alongside the blob it writes a `--symbols` Lua file
with two tables:

- `exports`: every exported (non-`static`) function's byte offset into the
  blob, to add to wherever the blob ends up loaded (`module_va`).
- `imports`: every `FW_ADDR`/`FW_CALL` reference in the C source, as
  `{ symbol, offset }` — a named placeholder and where in the blob it needs
  patching with a real address.

The C source never contains a real address. `modules/common/fw_api.h`
provides the macros:

```c
#include "fw_api.h"

uint8_t scroll = FW_BYTE(g_scroll_offset);          // read an external byte
FW_WORD(some_flag) = 1;                             // write an external word
uint8_t *p = FW_PTR(uint8_t*, g_scroll_offset);      // typed pointer, no deref
FW_CALL(void, (int, int), SomeFwFunction, 1, 2);     // call an FW function
```

`FW_ADDR(sym)` forces a single literal-pool load (one `R_ARM_ABS32`
relocation) regardless of what the compiler would otherwise pick, so every
reference produces exactly one clean `{symbol, offset}` import entry.
`FW_CALL` calls through an indirect, runtime-resolved function pointer (cast
via `FW_PTR`) rather than a direct `bl symbol` — this is deliberate: it means
there's only one relocation kind to support (a plain address load), and
calling any FW function needs no extern prototype maintained anywhere, for
any number of functions. `sym` is just a bare identifier — a name, not a C
declaration — so nothing needs to be added to `fw_api.h` as more FW internals
get used from C; that file is stable forever.

`modules/common/c_module.lua` loads a compiled blob into the patch: it
`pdfw.alloc`s space for it, patches every import to a real address (supplied
by the manifest's own `resolve` function), writes the patched bytes, and
returns a table of `exports` mapped to absolute VAs ready to
`bl 0x<addr>`/`b.w 0x<addr>` into from a hook trampoline (plain, even
addresses — the same convention `pdfw.alloc`/`pdfw.assemble` use everywhere
else in this project; no thumb bit).

`resolve` is where FW addresses get supplied — and, same as every hook site
in this project, those addresses are found by instruction-shape pattern
matching (`pdfw.find_instructions`), never a hardcoded literal: a firmware
update that shifts code around still gets found, where a baked-in address
would silently resolve to the wrong place or fault outright.
`modules/common/fw_symbols.lua` is the shared, growing place for this: one
`resolve(symbol)` function that pattern-matches each known FW symbol by name,
analogous to `docs/KNOWN_ADDRESSES.md`'s documentation of the same
addresses, but directly consumable from Lua. Add to it as more FW internals
get used from C, instead of writing a resolve table per manifest.

One convention to get right: a value returned for something called via
`FW_CALL`/`FW_PTR` needs the thumb bit set (`| 1`) — Cortex-M has no ARM
state, and an indirect call through a register needs bit0 set to stay in
Thumb, unlike a direct `bl`/`b.w` immediate (confirmed by a real crash when
this was missed once). A value used as plain data (`FW_BYTE`/`FW_WORD`)
stays plain/even.

Caveat: `FW_ADDR`'s inline-asm expression isn't a compile-time constant, so
it only works inside a function body — it can't initialize a real C
global/static, and compile-c still forbids non-empty `.data`/`.bss`
regardless. Private mutable state for a C module (not just referencing
existing FW globals) needs a confirmed free/safe RAM range to back it, which
doesn't exist yet in this project — out of scope for now.

## Build + manifest workflow

```bash
anxiety compile-c my_module.c -o my_module.bin --symbols my_module_symbols.lua \
  --include-dir modules/common
anxiety pack my_manifest/manifest.lua -o out.anxp \
  --blob my_module.bin=my_module.bin \
  --blob my_module_symbols.lua=my_module_symbols.lua \
  --blob common/c_module.lua=modules/common/c_module.lua
```

In the manifest, prefer auto-discovered free space over a fixed range:

```lua
local free_runs = pdfw.find_free_space(256)
if #free_runs == 0 then error("no free-space run found") end
pdfw.set_free_space_range(free_runs[1].va, free_runs[1].va + free_runs[1].length)

local c_module = load(pdfw.get_blob("common/c_module.lua"))()
local fw_symbols = load(pdfw.get_blob("common/fw_symbols.lua"))()

local blob = pdfw.get_blob("my_module.bin")
local syms = load(pdfw.get_blob("my_module_symbols.lua"))()
local my_module = c_module.load_c_module(blob, syms, fw_symbols.resolve)

-- my_module.my_exported_fn is now an absolute VA -- bl/b.w into it from a
-- trampoline exactly like any other hook in this project.
```

A new FW symbol needed from C goes into `modules/common/fw_symbols.lua`,
found via `pdfw.find_instructions` (possibly filtered by checking what its
call targets or callers look like too, the same way any other ambiguous
hook site in this project gets disambiguated) — never added as a literal in
the manifest itself.

## Worked example: `examples/basic_c_module`

First real test of this mechanism, confirmed working on real hardware:
hooks the real `SystemMenu_DecrementCounter` (found via
`pdfw.find_instructions`, matching its `push {r3, lr}` / `ldr r3, [pc, #?]`
/ `ldrb r3, [r3]` / `subs r0, r3, #1` entry — the vertical menu list's
kButtonUp handler) and calls a compiled C function,
`on_counter_decremented()`, every time it fires. That function calls the
firmware's own `Debug_LogSerial` purely through `FW_CALL`, logging a short
string built byte-by-byte (compile-c forbids `.rodata`, so no string
literals) — `basic.c` contains zero hardcoded addresses.
`Debug_LogSerial`'s real address is found in `modules/common/fw_symbols.lua`
by pattern: its own thin-wrapper shape alone isn't unique in this firmware
(7 matches), so the match is filtered down to the one whose call target
also has the real stream-writer's own distinctive prologue.

Two things that only showed up once this ran on a real device, not in a
static dry-run `apply`: resolving a `FW_CALL` target needs its thumb bit set
(see above), and the trampoline must reload any register the hook's resumed
stock code still needs (here, `r3` — reconstructed via `movw`/`movt` from a
literal the trampoline resolved at patch time, since the original
`ldr r3, [pc, #?]` was PC-relative and can't just be copied to a different
address) *after* calling into the C module, not before — `bl` is free to
clobber `r0`-`r3` under the calling convention, and did.

Isolated from `menu_button` entirely — chains onto the base `.pdos` alone.

See `examples/basic_c_module/basic.c` and
`examples/basic_c_module/manifest.lua` for the complete, runnable version of
everything above.
