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

All integers are little-endian. A package with no manifest record fails to load.
Blob names only need to be unique within one package.
