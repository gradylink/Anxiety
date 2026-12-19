# The `pdfw.*` Lua API

All addresses are firmware virtual addresses (e.g. `0x240634b0`), not file
offsets.

## Constants

- `pdfw.base_va` — the image's base VA (default `0x24000000`)
- `pdfw.header_size` — bytes of container header before the VA-mapped body
  (default `0x20`)
- `pdfw.image_size` — size of the loaded image in bytes

## Reading

- `pdfw.read_u8(addr)`, `pdfw.read_u16(addr)`, `pdfw.read_u32(addr)` → integer
- `pdfw.read_bytes(addr, length)` → string
- `pdfw.read_cstring(addr, [max_length])` → string, up to and excluding the
  first NUL (default max 4096 bytes)

## Writing

- `pdfw.write_u8(addr, value)`, `pdfw.write_u16(addr, value)`,
  `pdfw.write_u32(addr, value)`
- `pdfw.write_bytes(addr, data)` — `data` is a Lua string of raw bytes
- `pdfw.nop_thumb16(addr)` — writes the 2-byte Thumb16 NOP encoding (`0x46C0`)
  at `addr`

## Free space / new data

- `pdfw.set_free_space_range(start_addr, end_addr)` — declares a VA range the
  allocator may hand out (also settable from the CLI via `apply --free-space`)
- `pdfw.alloc(size, [align])` → addr — bump-allocates `size` bytes from that
  range (default align 4)

## Blobs

A package's binary blobs (see [FORMAT.md](FORMAT.md)) are opaque data the
manifest decides what to do with — typically new code/data to drop into a
freshly allocated slot.

- `pdfw.get_blob(name)` → string — raw bytes of a blob packed into this `.anxp`
- `pdfw.put_blob(addr, name)` → length — writes that blob's bytes at `addr`

## Safety

- `pdfw.assert_u32(addr, expected, [message])` — throws (aborting the whole
  `apply` with no output written) if the u32 at `addr` isn't `expected`. Put one
  of these at the top of every manifest that depends on specific code being at a
  specific address.

## Logging

- `pdfw.log(message)` — the CLI prints this prefixed with `[patch]`; a host app
  passes its own callback to `PatchVm`'s constructor instead.
