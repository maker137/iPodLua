# Embedded Lua source

The Lua 5.4.8 core and selected standard-library files are from the
`lua/lua` repository, tag `v5.4.8` (commit
`6e22fedb74cf0c9b6656e9fce8b7331db847c605`). Lua is Copyright (C) 1994-2025
Lua.org, PUC-Rio. The MIT license notice is retained in `lua.h`.

NanoShell supplies a bounded NanoOS-heap allocator and redirects Lua output to
the app console. It opens only the base, coroutine, math, string, table, and
UTF-8 libraries; file loading is performed by NanoShell through its sandbox.
