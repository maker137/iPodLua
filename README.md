# iPod nano 7 Lua runner

iPodLua is a native NanoApps Lua runner for the 7th-generation iPod nano.
Its touch-friendly file picker browses `/Data/iPodLua` for Lua scripts and
displays their output after execution.

The app and its installable package are in [`apps/ipodlua`](apps/ipodlua).
Build and package it from a NanoApps checkout with:

```sh
./start build ipodlua
./start package ipodlua
```

Lua 5.4.8 scripts are confined to `/Data/iPodLua`. The runner does not expose
a command prompt, operating-system functions, or file-loading APIs to Lua.
