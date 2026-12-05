# iPod nano 7 Linux

This project investigates a Linux and BusyBox port for the 2012 iPod nano
(7th generation). The initial milestone is a Linux boot that reaches a
BusyBox shell.

**Status:** boot not verified. No kernel, root filesystem, or device image is
provided. Public Linux sources contain preliminary Nano 7 board support, but
the evidence gathered so far does not establish a vendor-authorized way to
load an unsigned Linux kernel. See [hardware and boot-path research](docs/hardware-and-boot-path.md).

This project will not bypass secure boot, develop or operationalize bootloader
exploits, or weaken device security. Work toward the boot milestone is gated
on finding a documented, authorized kernel-loading path.

The separate [NanoShell app](apps/nanoshell) is a native NanoApps command
console with a restricted set of filesystem applets. It runs inside NanoOS
and is not a Linux or BusyBox port.
