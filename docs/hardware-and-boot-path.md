# Hardware and boot-path research

Research snapshot: 2026-12-05.

## What is documented

The strongest device-specific source found is the third-party
[`freemyipod-linux` kernel tree](https://github.com/CE1CECL/freemyipod-linux),
whose description says it contains kernel sources for Apple iPod devices. At
commit
[`fadc840`](https://github.com/CE1CECL/freemyipod-linux/commit/fadc840b402ebbc3131020567600af46368c8674):

- Its [Nano 7 device tree](https://github.com/CE1CECL/freemyipod-linux/blob/fadc840b402ebbc3131020567600af46368c8674/arch/arm/boot/dts/samsung/s5l8740-n31.dts)
  identifies the product as iPod nano (7th generation), board N31, and SoC
  Samsung S5L8740; it declares an ARM Cortex-A5 CPU.
- A corresponding [S5L8740 LCD driver](https://github.com/CE1CECL/freemyipod-linux/blob/fadc840b402ebbc3131020567600af46368c8674/drivers/gpu/drm/tiny/s5l8740.c)
  is present in that tree.
- This is evidence of community kernel work, not proof that the tree builds
  for the device, that all board data is correct, or that a kernel boots on
  physical hardware. The DTS itself still labels I²C clock values “UPDATE ME”
  and disables several buttons due to reported I²C issues.

No Apple hardware programming manual or board schematic for this model was
identified during this research. Treat details in community sources as
unverified until checked against the device or a primary source.

## Boot path and security boundary

No documented, vendor-authorized path for loading an unsigned Linux kernel
was found. The publicly indexed
[`S5Late-8723` project](https://github.com/NyanSatan/S5Late-8723) describes
itself as a BootROM-exploit implementation that also supports the Nano 7.
This project will not use, reproduce, adapt, or provide operational
instructions for that or any other boot/security exploit.

A separate [Nano 7 custom-firmware project](https://github.com/weeeeeeeeees1/ipod-nano-7g-cfw)
advertises homebrew firmware, but that does not establish a supported way to
boot a Linux kernel. A homebrew firmware claim and device-tree source are not,
on their own, evidence of a safe Linux boot path.

## Scope and next evidence gate

The requested Linux-to-BusyBox milestone is **not reached**. Until an
authorized kernel-loading path is documented, this repository limits itself
to recording evidence and does not produce a boot image or instructions for
modifying the device's boot chain.

Before attempting a boot milestone, establish a documented authorized loader
path and independently validate the board information. If that path is
established, the next engineering work can be scoped to a reproducible ARM
kernel build and a minimal BusyBox initramfs, followed by device testing. No
target-specific memory map, console setup, or boot parameters should be
assumed from unvalidated third-party data.

## NanoApps command-console alternative

[`apps/nanoshell`](../apps/nanoshell) is a separate native NanoApps user-space
app with a touch keyboard and a small set of reimplemented shell applets. It
uses NanoApps file APIs and confines file operations to `/Data/NanoShell`.
It does not run BusyBox, provide Linux system calls, or change the device's
kernel or boot chain; it is not progress toward claiming the Linux boot
milestone.
