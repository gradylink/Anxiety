# `.anxp` patch container format

## Header

| offset | size | field    | value    |
| -----: | ---: | -------- | -------- |
|      0 |    4 | magic    | `"ANXP"` |
|      4 |    2 | version  | `1`      |
|      6 |    2 | reserved | `0`      |

## Records

Immediately after the header, a sequence of records runs to end of file. Each
record starts with a 1-byte kind tag:

**Manifest (kind `1`)** — exactly one must be present:

|   size | field            |
| -----: | ---------------- |
|      4 | length           |
| length | UTF-8 Lua source |

**Blob (kind `2`)** — zero or more:

|     size | field                           |
| -------: | ------------------------------- |
|        2 | name_len                        |
| name_len | UTF-8 name (not NUL-terminated) |
|        4 | data_len                        |
| data_len | raw bytes                       |

**Metadata (kind `3`)** — zero or one. A length-prefixed UTF-8 string below
(`id`, `name`, `description`, `version`, each dependency) is a 4-byte
little-endian length followed by that many bytes, not NUL-terminated:

| size | field                                   |
| ---: | --------------------------------------- |
|    — | `id` (length-prefixed UTF-8 string)     |
|    — | `name` (length-prefixed UTF-8 string)   |
|    — | `description` (length-prefixed string)  |
|    — | `version` (length-prefixed string)      |
|    2 | dependency_count                        |
|    — | `dependency_count` × length-prefixed id |

`id`, `name`, `description` and `version` are free-form; `version` is an opaque
string (e.g. `"1.0.0"`), not parsed by this format. Each dependency is another
patch's `id` only — never a path or a resolved address.

All integers are little-endian. A package with no manifest record fails to load.
Blob names only need to be unique within one package.
