# NanoShell

NanoShell is a NanoApps LVGL app with a small, Bash-like command interpreter
and an on-screen QWERTY keyboard. It runs as a NanoOS homebrew app; it is not
Bash, BusyBox, or a Linux environment.

The app implements `help`, `clear`, `echo`, `pwd`, `cd`, `ls`, `cat`, `head`,
`tail`, `mkdir`, `touch`, `rm`, `rmdir`, `cp`, `mv`, `history`, `uname`,
`uptime`, `selftest`, and `exit`. It supports single/double quotes, command
separators (`;`), and `echo` output redirection (`>` and `>>`). Pipes, shell
variables, globbing, scripts, and external executables are not implemented.

All paths are confined to `/Data/NanoShell`; `/` in the prompt is this sandbox
root. `rm` only removes a single file, `rmdir` only removes empty directories,
and `cp`/`mv` refuse to overwrite existing files. File reads and copies are
capped at 2047 bytes. Run `selftest` on the device to exercise tokenization,
path confinement, copy overwrite protection, and temporary file operations.

## Build and package

NanoApps currently documents building on macOS or Linux. Copy this directory
to `apps/nanoshell` in a NanoApps checkout, then run:

```sh
./start build nanoshell
./start package nanoshell
```

The package is `build/packages/nanoshell.zip`; unzip it and copy
`NanoShell.nanoapp` into the iPod's `Apps` folder, then eject. Alternatively,
set `NANOAPPS_ROOT` to a NanoApps checkout when invoking the app's Makefile.
