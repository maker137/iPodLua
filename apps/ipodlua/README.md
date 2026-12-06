# iPodLua

iPodLua is a NanoApps LVGL app that opens and runs Lua files through a
touch-friendly file picker. It starts in `/Data/iPodLua`, lets users browse
folders and Lua files, and displays script output with a Back button.
Files in the previous app data directory are not migrated automatically.

The app embeds Lua 5.4.8 and exposes its base, coroutine, debug, I/O, math,
operating-system, package, string, table, and UTF-8 libraries. `io.read()` and
line-format `io.read` pause a script and show an on-screen keyboard; `io.write()`
and `print()` append to the result view. File operations and `require` use the
NanoOS filesystem, rooted at `/Data/iPodLua` for relative paths. `io.popen`
captures read-only output for `pwd`, `uname`, and `uptime` without starting
external processes; other commands and write mode are rejected. For example:

```lua
local pipe = assert(io.popen("uname -a"))
print(pipe:read("*a"))
pipe:close()
```

Dynamic C modules, `os.execute`, and `os.exit` are unavailable on this
platform. Lua source files are read using available device memory rather than a
fixed 8191-byte buffer, while Lua's allocator remains capped at 256 KiB. The
built-in file viewer/editor retains its smaller 8191-byte editing limit.
Upstream Lua source and its license notice are in `lua/`.

## Build and package

NanoApps documents building on macOS or Ubuntu. Copy this directory to
`apps/ipodlua` in a NanoApps checkout, then run:

```sh
./start build ipodlua
./start package ipodlua
```

The package is `build/packages/ipodlua.zip`; copy its `iPodLua.nanoapp`
folder into the iPod's `Apps` folder, then eject. Alternatively, set
`NANOAPPS_ROOT` to a NanoApps checkout when invoking this app's Makefile.

The relocatable NanoApps loader supports 32-bit word relocations, so builds
that include runtime libraries must use archives rebuilt with
`-mword-relocations`. Set `WORD_RELOC_RUNTIME_DIR` to a directory containing
`libc.a`, `libm.a`, `libnosys.a`, `libsupc++.a`, and `libgcc.a` to compile the
app and link against those archives:

```sh
WORD_RELOC_RUNTIME_DIR=/path/to/runtime ./start package ipodlua
```
