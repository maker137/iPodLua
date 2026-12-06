# Embedded Lua source

The Lua 5.4.8 core and selected standard-library files are from the
`lua/lua` repository, tag `v5.4.8` (commit
`6e22fedb74cf0c9b6656e9fce8b7331db847c605`). Lua is Copyright (C) 1994-2025
Lua.org, PUC-Rio. The MIT license notice is retained in `lua.h`.

iPodLua supplies a bounded Lua allocator and redirects script output to the
app's result view. It opens the Lua standard libraries and routes file access
through NanoOS filesystem calls, rooted at `/Data/iPodLua` for relative
paths. `io.read` line input yields to the on-screen keyboard. `io.popen` captures
read-only output from `pwd`, `uname`, and `uptime`; it does not start processes.
Dynamic C module loading, process creation, and app termination are not available
on NanoOS.
