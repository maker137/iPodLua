# NanoShell

NanoShell is a NanoApps LVGL app that opens and runs Lua files through a
touch-friendly file picker. It starts in `/Data/NanoShell`, lets users browse
folders and Lua files, and displays script output with a Back button.

The app embeds Lua 5.4.8. It provides the base, coroutine, math, string, table,
and UTF-8 libraries. File and operating-system libraries, dynamic module
loading, an interactive REPL, and a command prompt are not exposed. Scripts
are limited to 8191 bytes and Lua allocations to 256 KiB. Upstream Lua source
and its license notice are in `lua/`.

## Build and package

NanoApps documents building on macOS or Ubuntu. Copy this directory to
`apps/nanoshell` in a NanoApps checkout, then run:

```sh
./start build nanoshell
./start package nanoshell
```

The package is `build/packages/nanoshell.zip`; copy its `NanoShell.nanoapp`
folder into the iPod's `Apps` folder, then eject. Alternatively, set
`NANOAPPS_ROOT` to a NanoApps checkout when invoking this app's Makefile.
