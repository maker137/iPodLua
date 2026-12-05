# iPod nano 7 Lua runner

NanoShell is a native NanoApps Lua runner for the 7th-generation iPod nano.
Its touch-friendly file picker browses `/Data/NanoShell` for Lua scripts and
displays their output after execution.

The app and its installable package are in [`apps/nanoshell`](apps/nanoshell).
Build and package it from a NanoApps checkout with:

```sh
./start build nanoshell
./start package nanoshell
```

Lua 5.4.8 scripts are confined to `/Data/NanoShell`. The runner does not expose
a command prompt, operating-system functions, or file-loading APIs to Lua.
