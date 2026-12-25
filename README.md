# Anxiety

A small C++ library and CLI for patching a decrypted Playdate firmware.

> [!NOTE]
> Due to rapid development this README will likely be outdated at times.

> [!WARNING]
> Anxiety does not work out of the box, it is intentionally missing the crypto
> system used to decrypt and re-encrypt the `pdfw` firmware file.
>
> You must either reimplement this system yourself or use Anxiety without the
> decryption and re-encryption features.

## Build

```sh
cmake -S . -B build
cmake --build build -j
```

## CLI

```sh
anxiety inspect <firmware.bin>
anxiety apply   <firmware.bin> <patch.anxp> -o <out.bin> [--base-va 0xADDR] [--header-size 0xN] [--free-space START:END]
anxiety pack    <manifest.lua> -o <out.anxp> [--blob name=path ...]
anxiety unpack  <patch.anxp> -o <dir>
anxiety decrypt <firmware.enc> -o <out.bin> --pdkey <path> --unlock-key <value>  # stub by default, see src/crypto_stub.cpp
anxiety encrypt <firmware.bin> -o <out.enc> --pdkey <path> --unlock-key <value> --original <original.enc>  # stub by default, see src/crypto_stub.cpp

anxiety pdos-extract <in.pdos> -o <out.bin> [--entry NAME]
anxiety pdos-replace <in.pdos> <new-entry-file> -o <out.pdos> [--entry NAME]
anxiety patch-pdos <in.pdos> <patch.anxp> -o <out.pdos> --pdkey <path> --unlock-key <value> [--entry NAME]
```

See [examples/enable_saved_toast](examples/enable_saved_toast) for a simple
example that NOPs two gating instructions in a real firmware function.

## Docs

- [docs/FORMAT.md](docs/FORMAT.md) — the `.anxp` container format
- [docs/PATCH_API.md](docs/PATCH_API.md) — the `pdfw.*` Lua API a manifest runs
  against
