# sQLux

**UQLX original Richard Zidlicky**
**sQLux alterations Graeme Gregory**
Copyright © 1996,1997,1998,1999 Richard Zidlicky
Copyright © 2020,2021 Graeme Gregory

## Contents

1. [Introduction](#1-Introduction)
2. [Compiling](#2-Compiling)
3. [Installation](#3-Installation)
4. [Customization](#4-Customization)
5. [Program Invocation](#5-Program-Invocation)
6. [Filesystems](#6-Filesystems)
7. [Other Devices](#7-Other-Devices)
8. [Printing](#8-Printing)
9. [SuperBasic Extensions](#9-SuperBasic-Extensions)

# 1 Introduction

sQLux is a fork of the UQLX Sinclair QL emulator, the original
Introduction is below.

sQLux has been moved for X11 to SDL2 for its graphics output which means it now is functional on Windows and MacOS (although Windows is feature reduced). It has also been extensively developed and tested on 64bit OSes preparing for the near future when CPUs no longer have 32bit instruction set (ARM has already moved in this direction in some devices).

---

UQLX is an software emulator emulating a Sinclair QL on UNIX and similar systems. It works by emulating the 68000 CPU and some hardware. It can handle original JS roms, Minerva roms and many nationalized roms. The focus is more on providing useful extensions than exact emulation of antique hardware. Nevertheless it works well enough even for most games.

UQLX is designed to cooperate neatly with the underlying OS, some of the features and possibilities are:

- don’t waste CPU time when not needed by QDOS programs. Can save you some trouble with the sysadmin if you start it on a Cray accidentally
- launch and control of UNIX programs by the use of the `pty` device
- support for use of QDOS in UNIX scripts, screen IO redirection
- the emulator can fork (clone) itself
- access to every unix file - long filenames
- TCP/IP device for QDOS
- simple GUI with pasting into QL keyboard buffer and some more exotic features

---

[1.1 System Requirements](#11-system-requirements)
[1.2 COPYRIGHT](#12-copyright)

## 1.1 System Requirements

Nearly any UNIX or similar system will do, provided you have gcc and SDL3 installed.

---

## 1.2 COPYRIGHT

New parts of sQLux are license under the zlib license, files are marked where appropriate. (SPDX: Zlib)

Make sure you read the copyright notice carefully before you use, modify or distribute this product or parts of it.

The copyright notice can be found in the file ‘`COPYRIGHT`’ – if not try to email me at `rdzidlic@geocities.com` [(1)](#FOOT1).

---

# 2 Compiling

Several machines/OS versions are directly supported.

So far the supported machines/OS are:

- Linux on x86, x86_64, arm, arm64
- Windows on x86. x86_64
- MacOS on x86_64, arm64

sQLux requires the SDL3 library, so make sure you have installed the development package for that on your distro or OS.
It also requires the kacl-cli and/or the git binary to generate correct build version.

To make it

```sh
make
```

Test the exe is compiled

```sh
./build/sqlux --version
```

Do not delete the directory where you compiled it unless you know what
you are doing.

The name of the executable will be ’sqlux’.

---

# 3 Installation

```sh
make install
```

This will install sqlux executable in your default prefix (normally /usr/local/bin).

---

# 4 Customization

sQLux will look for a configuration file in the following patches in order.

- $PWD/sqlux.ini (The current working directory)
- $HOME/.sqluxrc
- $HOME/.uqlxrc

It is possible to share configuration with uQLx but the ROMIN= format has changed.

---

# 4.1 About sqlux.ini files

The sqlux.ini options file uses a `KEY = VALUE` format. The ’`#`’ character can be used to start comments, rest of the line is not evaluated.

The keys available are:

`SYSROM`

The name of the QDOS ROM to boot.

```
SYSROM = js_rom
```

`ROMDIR`

The directory where `SYSROM` and other ROMs may be found. Use `~/` at the start of the path to refer to your home directory.

```
ROMDIR = /ql/ROMS/
```

`RAMTOP`
The upper limit of memory; usual QDOS rules apply. The value is in kB. Be warned that large values for this will cause long startup delays unless FAST_START is enabled. I have largely tested sQLux with 4MB, but at least Minerva should handle 16MB. Currently sQLux won’t allow more than 16MB, but this could be easily changed if you need more. If a larger screen size is used it has to fit into this value.

```
RAMTOP = 4096
```

`SER1`
The Unix device used for QDOS ser1.

```
SER1 = /dev/ttyS0
```

`SER2`
The Unix device used for QDOS ser2.

```
SER2 = /dev/ttyS1
```

`SER3`
The Unix device used for QDOS ser3.

```
SER3 = /dev/ttyS1
```

`SER4`
The Unix device used for QDOS ser4.

```
SER4 = /dev/ttyS1
```

`PRINT`
The Unix command used to queue print jobs, it used to output data sent to the PRT device. popen() is used to send the data, so you may specify options, flags etc.

```
         PRINT = lpr -Pmy_printer
```

`CPU_HOG`
Define it 0 to make UQLX try to behave multitasking friendly, it will go sleeping when it believes that QDOS is idle. The detection whether QDOS is idle usually works pretty well, but in some cases it may get fooled by very frequent IO, eg an high speed serial connection - in this case define it to 1 to get all time UNIX will give us. Alternatively the `-h` option can be used to enforce CPU_HOG mode.

```
CPU_HOG = 1
```

`FAST_STARTUP`
Set to 1 if you want to skip the usual RAM test(default), or set it to 0 if you want to enjoy the Ram test pattern. Has no effect with the Minerva ROM

```
FAST_STARTUP = 1
```

`SKIP_BOOT`
Skip the F1/F2 screen on boot. 1 to skip, 0 to show screen.

```
SKIP_BOOT = 0
```

`ROMPORT`
`ROMIM`
The ROMPORT/ROMIM specifies the rom to be loaded at 0xC000.

```
ROMPORT = tk2_rom
```

It is assumed that the ROM image can be found in the ROMDIR
directory.

`MOUSE`
Mouse emulation type: QIMSI, QIMI, ICE or THOR.

QIMSI: the host mouse is exposed as a QIMSI PS/2 mouse interface
(IntelliMouse with wheel) through read-only registers at 0xFED0-0xFEDF
(status 0xFEDF, byte 0xFEDD, acknowledge 0xFEDE) instead of being injected
into the Pointer Environment driver. The registers live in the ROM port, so
this option conflicts with ROMPORT/ROMIM: if both are set a warning is
printed and ROMPORT is ignored (QIMSI has preference).

```
MOUSE = QIMSI
```

QIMI: the host mouse is exposed as the QJump QIMI interface, which signals
each step with the ZX8302 external interrupt. Buttons are read at 0x1BF9C,
movement at 0x1BFBC, and reading or writing 0x1BFBE enables the interrupts.
It does not use the ROM port, so it can be combined with ROMPORT. The driver
(e.g. the one in the Pointer Environment ROM or SMSQ/E) must support QIMI.

```
MOUSE = QIMI
```

ICE: the Eidersoft mICE bus mouse (three buttons). The mouse is read in the
last two bytes of the ROM cartridge (0xFFFE and 0xFFFF): bits 0-2 are the
buttons, bits 4 and 7 the horizontal and bits 5 and 6 the vertical quadrature
signals. Load the mICE ROM with ROMPORT; a warning is printed if the ROM in
the port is not the original mICE_21.rom (checked by CRC32).

```
ROMPORT = mICE_21.rom
MOUSE = ICE
```

THOR: the mouse port of the CST Thor, an MC6821 PIA whose registers are at
0xFE040, 0xFE044, 0xFE048 and 0xFE04C (data/DDR A, control A, data/DDR B,
control B). The 68008 has no A20-A23 and the I/O decoding ignores A8-A12, so
the registers are repeated in every 256 byte page of the last 8K of the first
megabyte (0xFE140, ... 0xFFF40); ICE uses 0xFF40 and 0xFF44 (absolute short
addresses, sign extended). On the A side, bits 3-5 are the buttons (0 = pressed), and bits 6
and 7 the X and Y direction, latched when the pulse of the axis arrives at
CA1 (X) or CA2 (Y): PA6 = 1 is left and PA7 = 1 is down. IRQA is the ZX8302
external interrupt. The directions and the addresses were taken from the ICE
file manager, which works on a real Thor; which button is which is not known. As the I/O block
sits in the last 8K of the first megabyte, THOR is only enabled if RAMTOP is
below 1016 (KB); otherwise a warning is printed and the mouse is disabled.

```
MOUSE = THOR
```

`IOROM1`
The IOROM1 specifies the rom to be loaded at 0x10000.

```
IOROM1 = tk2_rom
```

It is assumed that the ROM image can be found in the ROMDIR
directory.

`IOROM2`
The IOROM2 specifies the rom to be loaded at 0x14000.

```
IOROM2 = tk2_rom
```

It is assumed that the ROM image can be found in the ROMDIR
directory.

`QSROM`
Fits a QSound card with this ROM, found in the ROMDIR directory. An address can follow the name: `QSROM = file[,address]`. The card takes 16K: 8K of ROM and 8K of registers. The file can have up to 16K, but only its first 8K are seen. The address is hexadecimal (`C4000`, `$C4000` or `0xC4000`) and multiple of $4000:

- `auto`, or no address: the first free 16K block above the RAM, from 0xC0000 (the usual one, with RAMTOP up to 768K) to the end of the memory reserved above it (1M, or RAMTOP + 256K if RAMTOP is above 1M, never crossing a 2M, 4M, 8M or 16M boundary). The addresses given to other cards are skipped. If there is none (e.g. RAMTOP of 2048K or 4096K), QSound is disabled, with a warning.
- `C000`: the ROM port. The QSound has preference: `ROMPORT`, `MOUSE = QIMSI` and `MOUSE = ICE` are ignored, with a warning.
- `10000` or `14000`: the place of `IOROM1` or `IOROM2`, that is ignored, with a warning. Only Minerva looks for ROMs there; with other ROMs there is a warning, as the QSound will not start.
- Any other one, from `40000` to `FFC000`. If RAMTOP is above it, the RAM ends there. It can not be the one of `QUBIDEROM`.

```
QSROM = qsound.rom
QSROM = qsound.rom,C000
QSROM = qsound.rom,$C4000
```

With both cards on `auto` QSound goes first and the QubIDE after it. To have the QubIDE first, with `RAMTOP = 768`, give the addresses:

```
QUBIDEROM = qubide.rom,$C0000
QSROM = qsound.rom,$C4000
```

When several options want the same addresses, the order of preference is:

1. The Trump Card (`TRUMPROM`), that can not be moved: $10000-$17FFF, $1C000-$1FFFF and, until its ROM starts, $C0000-$C7FFF. A card with one of those addresses is disabled, with a warning, and `auto` skips them, so the first card goes at $C8000.
2. The expansion cards, `QSROM` and `QUBIDEROM`. Two of them can not have the same address: it is an error.
3. `ROMPORT`, `IOROM1` and `IOROM2`, ignored with a warning if there is a card in their place.

`QUBIDEROM`
Fits a QubIDE hard disk interface with this ROM, found in the ROMDIR directory. An address can follow the name: `QUBIDEROM = file[,address]`. The card takes 16K: its ROM and, at $3F00 from the start, the registers of the disks (see `qubide` in `DEVICE`). The address is hexadecimal (`C0000`, `$C0000` or `0xC0000`) and multiple of $4000:

- `auto`, or no address: the first free 16K block above the RAM (not below $C0000), after QSound if it is fitted, as `QSROM` does. There must be room between RAMTOP and the end of the memory reserved above it, so RAMTOP can not be 1024, 2048 or 4096; e.g. with 4064 there are 32K for QSound and the QubIDE. If there is none the card is disabled, with a warning.
- `C000`: the ROM port. The QubIDE has preference: `ROMPORT`, `MOUSE = QIMSI` and `MOUSE = ICE` are ignored, with a warning.
- `10000` or `14000`: the place of `IOROM1` or `IOROM2`, that is ignored, with a warning. Only Minerva looks for ROMs there; with other ROMs there is a warning, as the QubIDE will not start.
- Any other one, from `40000` to `FFC000`. If RAMTOP is above it, the RAM ends there: with `RAMTOP = 1024` and the card at `C0000` there are 640K of RAM instead of 896K.

With JS and similar ROMs (not Minerva) the disks of the QubIDE only work if RAMTOP is a multiple of 64 up to 384, or of 32 above it: these ROMs do not align the free memory with other values, that a real QL with JS never has. sQLux prints a warning and does not change RAMTOP.

```
QUBIDEROM = qubide.rom
QUBIDEROM = qubide.rom,C000
QUBIDEROM = qubide.rom,$C0000
```

`JSEXTRARAM`
With more than 1M of RAM, `QSROM` and `QUBIDEROM` are placed above $100000. Minerva finds them there, but JS and the other QDOS ROMs stop their search for ROMs at $100000. When set to 1 (default 0) that limit is patched, in memory only, so that the search goes on up to the last card. With 0 the ROM is not patched and a warning is printed if there is a card out of its reach. It has no effect with Minerva, nor if there is no card above 1M.

```
JSEXTRARAM = 1
```

`QSFREQ`
The master clock frequency in Hz for the QSound (AY-3-8910 / YM2149) sound chip. Defaults to 750000 (750 kHz, matching physical Sinclair QL hardware).

```
QSFREQ = 750000
```

`QSSTEREO`
Selects the stereo output mode for QSound:
- `0`: Mono (channels A, B, and C are mixed equally to both Left and Right).
- `1`: Stereo ABC (Channel A = Left, B = Center, C = Right). Default.
- `2`: Stereo ACB (Channel A = Left, C = Center, B = Right).

```
QSSTEREO = 1
```

`QICTMODULE`
Fits a 1K RAM block at $000000 when set to 1 (default 0). Every write to the first 1K goes to this RAM, but after power up or a reset the reads still come from the ROM. A T type latch flips with any write to $3FE; while it is set the RAM is paged over the ROM for reading, so the first 1K is RAM. The reset clears the latch (the RAM keeps its data).

```ini
QICTMODULE = 1
```

`TRUMPROM`
Fits the Miracle Systems Trump Card disk interface, with the ROM that is named (the 32K `tc219.rom`, V2.19, that has Toolkit II inside), searched in `ROMDIR`. The ROM runs on the emulated 68008 and drives the same hardware as the real card, following the schematic of the Trump Card v2:

* the ROM is at `$10000-$17FFF`, and also at `$C0000-$C7FFF` until the first access to the first one, as the JS ROMs only look for expansions there. The two latches of the card are emulated: after a reset the first access to the ROM port (`$C000-$FFFF`) pages the ROM in at `$C0000`, and the first access to `$10000` pages it out again and locks it until the next reset. This works with Minerva and with the JS ROMs, with any combination of `FAST_STARTUP` and `SKIP_BOOT` (the ROM of the card starts before the F1/F2 screen, and the RAM test is over before the ROM scan).
* a WD1770 floppy controller at `$1C000` (status/command, track, sector and data in the first four bytes, repeated in the 8K) and the drive control latches at `$1E000` (write only: D0 = DS1, D1 = DS0, D2 = motor on, D3 = head, D4 = DS3, D5 = DS2). The index pulse, the position of every sector in the turn, the spin-up, the step rates and the motor timeout are emulated, in 68008 cycles, so a floppy takes the time it takes on the real thing at `SPEED = 1`. Read Sector, Write Sector, Read Address and Write Track (the format) are implemented; Read Track is not.
* the drives are the `DEVICE = FLP1` to `FLP4` that are disk images (`qdos-native`, see `DEVICE`); without `FLP4` they are the units 1, 2 and 3 of the plain card (DS0, DS1 and DS3). If `FLP4` is defined, the add-on for four drives is fitted: a 74LS138 that decodes D0 and D1 while the motor is on (units 1 to 4 are D1 D0 = 00, 10, 01 and 11). The ROM detects it when it starts, as TR00 is active with no drive selected, and changes to that way of selecting the drives. Any other `FLPn`, and the ones above 4, are ignored with a warning (the ROM of the card would answer for them, with a medium check, before the host driver). Only double density, 9 sectors per track images (`QL5A`, the same raw image files as the host driver, that can still be used without the card) are supported; a missing file is created empty, a blank disk that the card can `FORMAT`. A read only file is a write protected disk. The images are read and written sector by sector when the ROM asks, so they can be exchanged from outside while the drive is stopped.

The ROM of the card only starts if the RAM is more than 256K (it does not on a 128K + 128K QL), so set `RAMTOP` to at least 384.

As on the real card, if there is a disk in unit 1 when the QL starts, the ROM takes the name `MDV1_` for it (to boot from it); use `FLP_USE flp` to have `FLP1_`. The card is reset with the QL.

```
TRUMPROM = tc219.rom
RAMTOP = 768
DEVICE = FLP1,disks/boot.img,qdos-native
```

`TRUMP_TRACE=1` in the environment prints the accesses to the card (2 also the jumps into its ROM, 3 also the polling of the status register), for debugging.

`QLIONT_AY`
Fits the QLIONT AY-3-8910 sound chip when set to 1 (default 0). It is the QSound chip emulation without ROM: the control register (selects the AY register) is at $80002A and the data register (reads and writes it) at $800028. Unless `QSFREQ` is set, the chip clock is 2500000 Hz. `QSSTEREO` applies as in QSound. It is mutually exclusive with `QSROM` (QLIONT_AY has preference, with a warning), and it is disabled with a warning if the RAM reaches $800028. Like QSound, it needs the audio to be enabled (`SOUND`).

```
QLIONT_AY = 1
```

`MDV1` and `MDV2`
Microdrive cartridge images (`.mdv`, 255 sectors of 686 bytes, as used by the MiSTer QL core). When at least one image is configured, the microdrives are emulated at bit level through the ZX8302 registers ($18020-$18023) and the original microdrive driver of the ROM is used, with the real tape timing: a full revolution of the tape loop takes about 8.3 seconds at `SPEED = 1`. The microdrives are then not mapped to host directories.

```
MDV1 = games.mdv
```

`MDV_REVERSE`
Set to 1 for images whose sectors are stored in reverse order.

```
MDV_REVERSE = 1
```

`HW_TRACE`
Debugging aid. 1 prints once per second of emulated time the hardware activity: frame interrupts, interrupts accepted by the CPU by level, interrupts cleared in $18021 by source, accesses to the ZX8302 registers, IPC link traffic and notes started, the time of the IPC clock against the host clock, the 68008 cycles executed and the share lost to ZX8301 contention. 2 also prints the parameters of every sound order sent to the IPC. 3 also prints the share of cycles spent in supervisor mode and the 4K pages of memory where that code runs.

```
HW_TRACE = 1
```

`IPC_ROM`
Firmware of the IPC (the Intel 8049 that scans the keyboard, drives the speaker and talks to the ZX8302), as an Intel HEX file of 2K. When set, the 8049 is emulated at low level with its original firmware: the ROM talks to it through $18003 and $18020 exactly as on a real QL, the keyboard matrix is scanned by the firmware and BEEP is generated by toggling the speaker pin. The ROM patches of the high level IPC emulation are then not installed. Serial reception through the IPC is not emulated yet. When not set, the high level IPC emulation is used.

```
IPC_ROM = ipc8049.hex
```

The firmware file is resolved relative to `ROMDIR`.

`NO_PATCH`
disables patching the ROM, will make a lot of features not work and mainly a debugging feature. 1 to disable patching, 0 to enable patching.

```
NO_PATCH = 0
```

`DEVICE`
All directory devices may be defined in the options file. The format is

```
DEVICE = QDOS_name,  UNIX_pathname[,  flags]
```

`QDOS_name` is the name of the QDOS volume to be defined, eg `FLP1` `WIN6`, `QXL1`. Currently `RAMx` is the only name that receives special attention. UQLX does not enforce any further naming conventions, however most QDOS software requires a 3 chars name length.

`UNIX_pathname` refers to a file, directory or device used to
simulate the QDOS device.

The optional `flags` field supports this options.

`clean`

clean together with a "%x" in the unix pathname can be used to simulate RAMdisk. The "%x" is replaced with the process number at runtime so that multitasking QMs don’t disturb each other and after killing QM the directory is deleted.

`qdos-fs`
`native`

Both flags are synonyms. The qdos-fs option indicates that
`UNIX_pathname` is the name of a file or device in the QDOS
floppy disk or QXL.WIN formats; otherwise a Unix directory is
assumed.

`qdos-like`

applicable only to non-`qdos-fs`. Filenames are not case sensitive and (sub)directory creation mimics SMSQ behaviour.
Dots in filenames/directory names are converted to underscores "\_" on load and directory listing (but the converse is
not true). Be careful not to mix files with the same names on qdos side ie test.c and test_c in same directory.

`qubide`

Only for the names `IDE1` to `IDE32`: `UNIX_pathname` is the raw image of a hard disk connected to a QubIDE interface, that is emulated at hardware level. The driver is the ROM of the card, that is loaded with `QUBIDEROM`; it runs on the emulated 68008 and drives the registers of the disks. Tested with the QubIDE ROM V1.56 and with QubATA V3.11 (`driver_S_ROM`).

```
QUBIDEROM = qubide.rom
DEVICE = IDE1,disks/first.img,qubide
DEVICE = IDE2,disks/second.img,qubide
```

The number is the one that `WIN_DRIVE` uses for the disk. There are up to 16 pairs of master and slave, as with a drive expander: the odd numbers are the masters and the even ones their slaves, so `IDE1` and `IDE2` are the first pair, with its registers at `$3F00-$3F0F` from the start of the card (`$FF00-$FF0F` in the ROM port), `IDE3` and `IDE4` the second one at `$3F10-$3F1F`, up to `$3FFF`. The ROM does not look for a slave without its master, and it needs `IDE1`.

The disks are not QDOS devices: the ROM owns all the `WINn` drives and gives them to the partitions, so every `DEVICE = WINn` is ignored, with a warning. The first partition of `IDE1` is `WIN1_`, and `WIN_DRIVE n,disk,partition` links any other. The ROM V1.56 detects the 32 disks, but its `WIN_DRIVE` only takes the disks 1 to 16; QubATA takes all of them. As on the real card, the ROM takes the name `MDV` for its drives when it can boot from them; use `WIN_USE win` to have `WINn_` again.

The image is the raw contents of the disk, sector by sector, like the one that `dd` takes from a real hard disk or CompactFlash card, or the ones that `qxltool -q -w` makes. As in those, the two bytes of each word are swapped (it starts with `LQ1W`); an image that starts with `QLW1` is used in that order. The geometry comes from the header of the first partition (QLW1) if there is one; any other image is seen as a disk of 16 heads and 63 sectors per track. The disks are addressed by cylinder, head and sector or by LBA, as the ROM wants. To make a new disk, create an empty file (`truncate -s 32M disks/ide.img`); then use `FORMAT win1_name` with the QubIDE ROM (it only formats `IDE1`, so connect a new disk there first), or `WIN_FORMAT 1`, `WIN_DISK INIT,1`, `WIN_DISK CREATE,1,1,size`, `WIN_DRIVE 1,1,1` and `FORMAT win1_name` with QubATA. A read only file is a disk that can not be written. The commands take no time. `MOUSE = QIMSI` can not be used with the card, as it takes the ROM port. `QUBIDE_TRACE=1` in the environment prints the IDE commands.

`BDI1`
file that is exposed by the BDI interface, this is normally the file from an old style QL-SD device.

```
BDI1 = QL_BDI.bin
```

`BOOT_DEVICE`
changes the device the QDOS rom boots from, in rom the default is mdv1\_. Set this to any valid device from above, but it is limited to 4 characters. It works with any ROM that has the names `BOOT` and `mdv1_boot` together, as Minerva, JS, JM and MG do; with any other one there is a warning and nothing is changed.

It is only tested with Minerva, JS, MF, MG and AH; with other ROMs it may not work. It does not work with Tyche, that does not look for `mdv1_boot`: it boots from `FLP1`, its default device, and `BOOT_DEVICE` is ignored with a warning.

The ROMs of the disk interfaces do their own trick to boot from their drives: the Trump Card and the QubIDE / QubATA call themselves `MDV` until they are used for the first time, and QUBSD loads `win1_boot` before anything else. Without `BOOT_DEVICE` (or with `mdv1`) they work as the real ones. With other device their ROMs are patched as well, in memory only, so that they keep the names `FLP` and `WIN` and the QL boots from the device given here, whatever interfaces are fitted. `NO_PATCH = 1` disables all of it.

```
BOOT_DEVICE = FLP1
```

`WIN_SIZE`
1x, 2x, 3x, max, full, the zoom for the window. max is the maximum size window for the desktop, full is a fullscreen borderless window.

```
WIN_SIZE = max
```

`RESOLUTION`
The screen resolution for sQLux. The same as the -g option, normally used for creating the extended screen.

```
RESOLUTION = 512x512
```

`FILTER`
control the bilinear filtering in SDL when using zoomed screen, 1 enables filter, 0 disables filter. The can produce a smoother screen when zoom is not exact number of pixels, but also has a slight blur effect.

```
FILTER = 1
```

`FIXASPECT`
On BBQL the pixels are not square.  
0 Displays square pixels for Mode 4 (512x256)
1 enables sQLux to display a BBQL screen that will fill a 4:3 monitor at full screen.  
2 enables sQLux to display pixels at an aspect ratio matching that for a BBQL.
3 enables sQLux to display square pixels for Mode 8 (256x256) (ideal for BatmanQL)
Defaults to 0

```
FIXASPECT = 1
```

`KBD`
Select the keyboard language. Valid options are `GB`, `GB_ch`, `DE`, `ES`, `FI`, `IT`, `PT` and `US`. Defaults to `US`.

`FI` is for a Finnish host keyboard with an English QL ROM. `å`, `ä`, `ö`, `Å`, `Ä`, `Ö`, `§`
and `°` are typed directly, and the shifted number row and punctuation follow the Finnish
layout; shift 4 gives `$`. The dead keys `´` and `¨` give nothing on their own, shift `¨`
gives `^`. On macOS `@`, `£`, `$`, `|`, `[`, `]` and `~` are on Option 2, 3, 4, 7, 8, 9 and `¨`,
and `\`, `{` and `}` on Option shift 7, 8, 9, so these Option combinations do not reach the QL
as ALT. On Windows and Linux they are on AltGr 2, 3, 4, `<`, 8, 9 and `¨`, and `\`, `{` and
`}` on AltGr `+`, 7, 0.

`PT` is for a Portuguese host keyboard with a Portuguese QL ROM. The ROM starts in English
mode: press ALT CAPSLOCK (Option Caps Lock on macOS) to switch it to Portuguese mode, and again
to switch back. In Portuguese mode the ROM composes accented characters with its own dead keys,
so press the accent key followed by the letter, or by SPACE for the accent itself:

| Host key | QL key | Accent | Then a | e | i | o | u | c | SPACE |
|----------|--------|--------|--------|---|---|---|---|---|-------|
| `´` or `'` | `'` | acute | á | é | í | ó | ú | ç | `'` |
| `` ` `` (shift `´`) | `£` | grave | à | | | º | | | `£` |
| `~` | shift `£` | tilde | ã | | | õ | | | `~` |
| `^` (shift `~`) | shift `6` | circumflex | â | ê | | ô | | | `^` |

`ç`, `Ç`, `º`, `«`, `»` and `§` are typed directly. On macOS `@`, `[`, `]`, `{` and `}` are on
Option 2, 8, 9 and Option shift 8, 9; on Windows and Linux they are on AltGr 2, 8, 9, 7 and 0.

```
KBD = DE
```

`SPEED`
Sets the execution speed of the emulator. Useful when running software that was written for an original QL. A value of 1 runs the CPU at the 7.5 MHz clock of an original QL, charging each instruction its real cycle cost (see `CPU_TIMING`). Larger values map to multiples of the original QL speed. Specified as a floating point number, so small adjustments can be made if required. Defaults to 0.0 (maximum speed). When running at original speed a faster start-up is achieved by using the JS ROM and setting FAST_START to 1.

The frame interrupt always follows the real video signal: 50 Hz with PAL or 60 Hz with NTSC (see `NTSC`), whatever the speed. Within each frame the beam position is obtained by counting emulated clock cycles from the vertical sync, and the ZX8301 memory contention and the line by line screen capture follow it. The microdrive tape also follows the emulated clock, so at `SPEED = 2` it runs twice as fast.

```
SPEED = 1.5
```

`CPU_TIMING`
Selects the instruction timing model used to count CPU cycles. `68008` (the default) is the original QL CPU, with its 8 bit data bus: every word access costs two bus cycles. `68000` uses the timings of a 68000 with a 16 bit bus, which executes the same code roughly 1.5 to 2 times faster at the same clock, and is useful for software written for faster QL compatible hardware. The rest of the machine (microdrive, frame interrupt, screen) keeps the timing of the original QL.

```
CPU_TIMING = 68000
```

`ZX8301_CONTENTION`
Emulates the wait states the ZX8301 inserts in CPU accesses to the internal 128K of RAM. Each line is divided into 40 slots of 12 cycles, of which the ZX8301 keeps 32 busy in the visible lines and 8 in the other lines (DRAM refresh), measured on a real QL by timing a copy loop line by line through the frame, and the CPU can only start a RAM access at the beginning of a busy slot. Writes to RAM and to the peripheral registers always get at least one wait state. ROM, reads from the peripheral registers and expansion RAM are not affected. The slots last the same real time at any speed, so at other speeds they last more or fewer cycles of the CPU. It is not applied at unlimited speed (`SPEED = 0`) or with `CPU_TIMING = 68000`. The slot mechanism follows the `ql_timing` module of the MiSTer QL core by Marcel Kilgus and Daniele Terdina. Enabled by default (1); set to 0 to disable.

```
ZX8301_CONTENTION = 0
```

`NTSC`
Selects NTSC video timing: 60 Hz frame interrupt and 262 lines per frame. The default (0) is PAL: 50 Hz and 312 lines.

```
NTSC = 1
```

`ZX8301_VSYNC_LINES`
Advanced: number of lines from the frame interrupt to the first visible line, used by the line by line screen capture and the memory contention. It also moves the part of the frame where the memory contention is heaviest, so it affects CPU timing too. The default (-1) is 32 lines for PAL, measured on a real QL, and 4 for NTSC (not calibrated).

```
ZX8301_VSYNC_LINES = 32
```

`SOUND`
Output volume, from 0 (mute) to 10 (the default). It can have two values separated by a comma: the first one is for the speaker of the QL (with and without `IPC_ROM`) and the second one for the sound chip (`QSROM` or `QLIONT_AY`), with its three channels and its noise. With only one value, it is used for both. `SOUND = 0` disables the sound.

```
SOUND = 4
```

The sound chip at full volume and a quieter speaker:

```
SOUND = 3,10
```

`JOY1`
The index into SDL3 for a joystick to emulate connection to the QL through the CTL1 port. An integer in the range 1 to 8. 1 maps to the first joystick detected by SDL3.

```
JOY1 = 1
```

`JOY2`
The index into SDL3 for a joystick to emulate connection to the QL through the CTL2 port. An integer in the range 1 to 8. 1 maps to the first joystick detected by SDL3.

```
JOY2 = 1
```

`PALETTE`
0 to use saturated (BRIGHT) colours, 1 to use unsaturated (MUTED) colours, 2 to use a grayscale display. Set to 0 by default (so the display is in saturated colours).

```
PALETTE = 1
```

`SHADER` Selects the CRT shader. 0 disables it (default). 1 enables a "flat" shader. 2 enables a shader including emulated barrel distortion. Add 64, 128 or 192 for a grey, amber or green display. Needs sQLux built with SDL 3.4 or later. See the [Shader documentation](docs/shaders.md) for more details.

```
SHADER = 2
```

and here is the example of an actual sqlux.ini file. You will find more recent versions of it with every sQLux distribution.

```
SYSROM = MIN198.rom
ROMIM = TK232.rom
QSROM = qsound.rom
RAMTOP = 768
PRINT = lpr
CPU_HOG = 0
FAST_STARTUP = 1
DEVICE = MDV1,mdv1/,qdos-like
DEVICE = MDV2,mdv2/,qdos-like
DEVICE = WIN1,~
DEVICE = RAM1,/tmp/.ram1-%x,clean,qdos-like
DEVICE = RAM2,/tmp/.ram2-%x,clean,qdos-like
DEVICE = RAM8,/tmp/.ram8-%x,clean,qdos-like
WIN_SIZE = max
FILTER = 1
FIXASPECT = 1
SOUND = 2
QSFREQ = 750000
QSSTEREO = 1
SPEED = 0.8
KBD = GB
```

---

# 5 Program Invocation

UQLX often prints diagnostic messages to `stdout` and `stderr`, so start it in its own terminal.

During startup, the emulator will attempt to boot from ‘`mdv1_BOOT`’ (Case sensitive, and if not overridden by BOOTDEV) or read commands from the `BOOT` device if one was specified with the ’`-b`’ option.

It appears that in Minerva 1.98 the name of the default `BOOT` file
changed from ‘`mdv1_BOOT`’ to ‘`mdv1_boot`’!! To keep compatibility with other ROMS I would recommend a soft link like

```
ln -s BOOT boot         # in mdv1_
```

---

[5.1 Command Line options](#51-Command-Line-options)
[5.2 BOOT Files](#52-BOOT-Files)
[5.3 ROM Images](#53-ROM-Images)
[5.4 The big screen feature](#54-the-big-screen-feature)
[5.5 Keyboard](#55-Keyboard)

## 5.1 Command Line options

sqlux supports the following command line options; these override
settings in the config file.

```
sqlux [-r RAMTOP] [-f config_file] [-o romname]
      [-b boot_cmd] [-d boot_dev] [-g resolution]
      [-v verbosity_level] [-w windows_size] [-n]
      [-c configuration_line]
```

where:

`-r RAMTOP`

Defines the RAMTOP value in kB. Any enlarged screen also has to fit into this value.

`-c configuration_line`

Configuration line from in sqlux.ini format

```
-c "DEVICE = FLP1,/tmp/flp.img,qdos-native"
```

`-g resolution`

Start with screen size nXm, effective only with Minerva roms. **See big screen**

```
-g 512x512
```

`-f file`

Defines an alternative options file.

```
-f $TMP/sqlux.ini
```

`-h`

Force CPU_HOG mode, take all available CPU time for the emulator.

`-o romname`

Use romname instead of ROM defined in ‘`sqlux.ini`’ file

`-b boot_cmd`

Define commands to be executed when sQLux runs. This is a standard basic line without line number.

```
-b 'PRINT "HELLO WORLD"'
```

`-d boot_dev`

Define the QDOS device the rom will automatically load the BOOT file from. This is limited to 4 characters in ROM. The default in rom is MDV1.

```
-d FLP1
```

`-w window_size`

set the window size, 1x, 2x, 3x, max, full where max is a maximum sized window for the desktop and full is a borderless fullscreen window.

```
-w 2x
```

`-v verbosity_level`

set the verbosity level, so make sQLux quiet set to 0, level 1 is the default for level 2 with added messages.

```
-v 0
```

---

## 5.2 BOOT Files

Usually there are no special requirements for sQLux boot files, just remember to store it as ‘`mdv1_BOOT`’ (or other device if using BOOTDEV) - case will be significant in the default installation.

The below is from uQLx manual, but has not been seen in sQLux but may occur in same cases.

---

There seems to be a problem with some versions of `Ptr_gen`. If your boot file fails with random errors near the place where it is loaded, try inserting this after `LRESPR Ptr_gen`:

```
PAUSE#2,1
```

This will not work with JS ROMS, use a for loop or similar to cause the delay there..

You may query the UNIX environment variables and the startup parameters of the emulator from your bootfile - [SuperBasic
Extensions](#9-SuperBasic-Extensions)

---

## 5.3 ROM Images

Thanks to Tony Firshman, Minerva v1.89 onwards is now GPL and can be bundled with sQLux - it is ‘`roms/MIN198`’.

For various reasons you may run into some trouble when trying romimages other than the supplied MIN198, or Minerver1.89/JS. Roughly, the known causes are:

- rom image not supported by sQLux. Maybe some old, never tested QDOS roms
- rom image has been patched by GC, SGC or similar. All QL extensions that have something better than a 68008 CPU are likely to do this.
- some TK2 roms fail possibly because they get confused by the UQLX filesystem which is a mix of the basic and FS II. TK232.rom bundled seems to work ok.

    5.4 The big screen feature

---

If you choose to work with a screen bigger than 512x256, there are a few important points.

**Warning: it is possible to define screens bigger than the physical screen - make sure that you know how to move around by your virtual screen manager in this case. Beware that UQLX captures all key events.**

The maximum useable screen size depends on available RAM.

- because of Pointer Environment’s bad habits that the screen must fit with all RAM into 16 MB

Pointer Environment is patched when activated to recognise the new screen parameters - there are ’cleaner’ solutions, unfortunately with severe side effects. If you receive the warning "could not patch PE", you are in serious trouble..

Screen geometry may be slightly adapted to result in clean x-resolution/sd.linel ratio. Length of screen buffer must always be truncated nearest 32K boundary, therefore some screen sizes may result in a certain waste of memory.

## 5.4.1 Screen Switching (Double Buffering)

sQLux provides full hardware emulation for real-time video screen switching between Screen 0 (`$20000`) and Screen 1 (`$28000`) via bit 7 of the ZX8301 control register (`$18063`).

To prevent visual tearing and flicker, screen buffer transitions are synchronized with the ZX8301 vertical blanking (VBlank) interval (~2.63 ms / 41 scanlines between the frame interrupt at scanline 271 and the start of active display at scanline 0). This provides 100% flicker-free double buffering for demos, 3D graphics, and games.


## 5.5 Keyboard

By default sQLux uses scancodes in SDL3, this means the keymap is based on USA keyboard. This is very close to the QL layout and mainly the closest key in physical position is mapped to the equivalent QL key.

This scheme does not take into account international keyboard on the host of international versions of the rom in the emulator. See the `KBD` option to select a British or German keyboard

Alternatively get a USA keyboard or use stickers to give that genuine QL feel.

## 5.6 Sound

sQLux can optionally generate sound. It supports the SuperBASIC BEEP command. Note that the QL manual states that the length parameter in a BEEP command is in units of 72 microseconds. This is incorrect. The original QL uses a unit length of 43.64 microseconds. sQLux also uses this unit of length.

sQLux attempts to faithfully reproduce the behaviour of the original QL. This includes support for negative values of grd_y, including the correct behaviour for -8. Behaviour when either pitch or pitch_2 equals 255 is also correctly emulated.

All optional parameters, including Fuzzy and Random, are fully supported. The slight click that occurs in the original QL when a pitch change occurs (even for a pitch change of 0) is emulated.

Many thanks to Silvestor from the QLForum for his detailed disassembly of the QL 8049 sound code.

## 5.6.1 Known Issues

1. In extreme cases (typically low pitch values, or extensive use of Random and Fuzzy) the timing unit of length can increase from 43.64 microseconds. This can impact the length of sounds and decrease the frequency of notes. This is currently not emulated.
2. The original QL initially generates a square sound wave. This is smoothed by the QL sound hardware. Other resonant frequencies are introduced by the QL case. sQLux only emulates the original square waveform.
3. The SuperBASIC BEEPING command should return true if the QL is making sound. However, the call to the IPC8049 to check if it is making sound is only made every 50/60 Hz. Therefore a call to BEEPING immediately after a BEEP command is issued may return false. This is more likely at faster emulation speeds, but can be easily reproduced on an original QL. Use of the PAUSE command can workaround this issue.

## 5.6.2 QSound (AY-3-8910 / YM2149)

sQLux features full emulation of the QSound audio expansion card:
- **I/O Decoding:** Supports both MC6821 PIA bus access (ports `$C2000`–`$C2003`) and direct AY register access (ports `$C3000`–`$C3003`).
- **Sound Engine:** Accurate tone generators, 16-step DAC volume curve measured on a real AY-3-8910, and a 17-bit LFSR pseudo-random noise generator.
- **Stereo Panning:** Configurable via `QSSTEREO` (Mono, ABC, or ACB stereo panning).
- **Filtering:** Single-pole analog low-pass filtering simulating the physical output stage.

The same chip is also available as the QLIONT AY (`QLIONT_AY = 1`), without ROM, at `$80002A` (control) and `$800028` (data).

## 5.7 Joystick

SDL3 is used to provide Joystick support. Analogue or digital joysticks are supported. Axis 0 and axis 1 of the joystick are mapped. Moving the joystick generates key presses. All buttons on the joystick are mapped to the fire key.
As documented by [Sinclair](http://www.dilwyn.me.uk/docs/ebooks/olqlug/QL%20Manual%20-%20Concepts.htm#joystick), Joystick 1 (assumed connected through CTL1) maps to the cursor keys and spacebar. Joystick 2 (assumed connected through CTL2) maps to F1 through to F5.

## 5.7.1 Known limitations

Currently only devices that are detected by SDL3 as Joysticks are supported. Devices that are _only_ identified as Gamepads are not supported.

# 6 Filesystems

Both QDOS/SMSQ diskimages and the host filesystem can be accessed, for configuration details see the ‘`sqlux.ini`’ file.

It is also possible to use real QDOS floppies, but some care must be taken. Especially disk swaps will only be recognised when all files are closed.

There is no file locking, so try not to use the same file in two processes at same time.

The Host Filesystem can be accessed both translated and untranslated The translated version is used in the default configuration to host ’mdv1\_’ and some other devices.

The untranslated version is accessed as the uQVFSx Filesystem, see that section. The uQVFSx Filesystem is good if you want to access a Unix file of which you know the (Unix)filename or simply need very long pathnames.

It can be also used to access raw and special devices, eg the /proc filesystem.

---

[6.1 UNIX Filesystem Interface](#61-UNIX-Filesystem-Interface)
[6.2 QDOS floppy and QXL.WIN](#62-QDOS-floppy-and-QXL-WIN)

## 6.1 Host Filesystem Interface

The Host FS Interface provides access to the underlying UNIX (or similar) host filesystem. Standard QDOS and most QDOS-FS II file operations are mapped to UNIX calls, full (sub-)directory access is provided.

This means that whatever filesystems are accessible from Unix (CD, MSDOS, Amiga partitions, ZIP drives ....) are accessible to QDOS programs.

The filenames are translated to a QDOS like syntax, ‘`/`’ maps to ‘`_`’.

Unfortunately this means, that in very rare situations a file may shadow some subdirectory. UNIX names are therefore supported as well, this looks like ‘`mdv1_c68/INCLUDE/stdio_h`’.[(2)](#FOOT2)

The `qdos-like` flag selects whether the filenames are case-sensitive and whether (sub)directory creation will have Unix or SMSQ semantics.

Using the `qdos-like` flag should be restricted to directories reserved for UQLX. If programs other than UQLX create files with names that are not distinguishable in case-insensitive mode the results will be undefined.

The default Unix FS is case-sensitive which can be a real pain with SuperBasic, but works quite good with most other software. Beware that QDOS will attempt to boot from ‘`mdv1_BOOT`’ !

Another lovely source of confusion is using SuperBasic symbols as filenames – SB always remembers the case of the symbol when seen first time and converts to this case subsequently.

Thus

```
open#6,mdv1_BoOt
open#4,mdv1_BOOT      REM still accessing mdv1_BoOt !!
```

Data-type, -space and file version are stored in an one per directory ‘`.-UQLX-`’ file. This means that UNIX hard and soft links for QDOS executables, as well as moving or copying them around by `mv` will fail.

The UNIX directories are visible to QDOS like normal FileSystem II directories. Since QDOS doesn’t use a distinct directory separator, this resulted in a rather complex algorithm for finding files, and in pathologic cases may result in certain files being shadowed.

The ‘`.`’ and ‘`..`’ directories are accessible just like that in QDOS but aren’t listed in directories anymore.

---

## 6.2 QDOS floppy and QXL.WIN

QXL.WIN files are now supported as well as direct use of floppy/QXL.WIN
devices. Currently, `disk swaps are only recognised when all files on that device are closed!`

UQLX can use ‘`DD`’ or ‘`HD`’ diskimages.[(3)](#FOOT3){#DOCF3} It should be noted that UQLX does not yet work well with unusual floppy formats, even when the files are listed correctly caution is recommended.

Floppy-Diskimages can be taken by ’dd’.

```{.example}
dd if=/dev/fd0 of=DiskImagename
```

On Linux anything works, unless you have a very special floppy use `/dev/fd0` as filename.

Sub-directories work on both, with TK2 or any level 2 driver loaded: `MAKE_DIR`, `RENAME` (a file or a directory can be moved to another directory by giving the new complete name), `DELETE` (only empty directories) and `DIR dev_dir_`. As in all QDOS level 2 file systems the entries of a directory hold the complete name, `dir_file`, so the name of a file including its path is limited to 36 characters. Formatting a medium is not supported, use an existing image.

# 7 Other Devices

Here is a description of the `TCP/IP`,`pty`,`ser` and `prt` devices.

---

[7.1 TCP/IP](#71-TCPIP)
[7.2 pty device](#72-pty-device)
[7.3 ser device](#73-ser-device)

---

## 7.1 TCP/IP

The `TCP/IP` features are described in the files ‘`docs/socket.*`’ that came with this UQLX distribution or here:

## 7.2 pty device

`pty*j/t*_programname` _par1_ ....

_j_

job control options

`i`

don’t care if child process exits. Default behaviour is to indicate EOF on read after the child process exited and all buffers were read, but theoretically someone might reconnect the tty.

`k`

kill child job after closing the QDOS channel. Default is don’t care.

_t_

translation options

`c`

translate carriage returns

`z`

translate char 26 (`^Z`)as end of file

`t`

translate QDOS <–> ISO-8859-1 font

_program name_

name of program to be executed and parameters

_parm_

arguments to be passed to the invoked program. This can be
unix-style options, filenames etc.

```
10 open#6,pty_csh
20 print#6,"ls -al"
30 print#6,"exit"       rem otherwise we can't detect the end!
40 repeat xx
    if eof(#6) :exit xx
50  input#6,a$:print a$
60 end repeat xx
70 close#6
```

Connect to an NNTP server and post a test message. Most likely you will have to use another NNTP server and change the "From:" to contain a legal address.

```
100 PRINT "NNTP Posting software"
110 PRINT
120 OPEN#6,'pty_telnet  rznews.rrze.uni-erlangen.de 119'
130 get_resp
140 get_resp
150 get_resp
160 get_resp
170 PRINT "** Connected **"
180 PRINT#6,"post"
190 get_resp
200 PRINT#6,"Newsgroups: alt.test"
210 PRINT#6,"Subject: test"
220 PRINT#6,"From: test@alt.test"
230 PRINT#6
240 PRINT#6,"test"
250 PRINT#6,"test"
260 PRINT#6,"test"
270 PRINT#6
280 PRINT#6,"."
290 PRINT#6
300 get_resp
310 PRINT#6,"quit"
315 REPeat xx:get_resp:IF EOF(#6) :EXIT xx
320 CLOSE#6
330 DEFine PROCedure get_resp
340  INPUT#6,c$:PRINT c$
350 END DEFine
360 DEFine PROCedure sa
370 SAVE_O mdv1_script
380 END DEFine
```

## 7.3 ser device

`ser*npht*_*b*baudrate`

except for the `_baudrate`, the options have the same meaning as in QDOS where applicable.

_n_

unit number, currently 1,2

_p_

parity

`O`

`E`

`M`

`S`

_h_

handshake

`H`

use handshake

`I`

ignore handshake

_t_

translation

`R`

no translation

`Z`

recognise `^Z` as EOF

`C`

carriage return

Here is some documentation for `ser` and `pty` devices, originally compiled by Jonathan Hudson

```
ser2hr_b57600   (57600 baud)
```

The data transfer rate appears CPU bound, but 5100 cps TX and 4800 cps RX are achievable for QTPI/ZMODEM.

The serial device names should be specified in the ‘`sqlux.ini`’ file, good choice for Linux is ‘`/dev/ttyS0`’ and ‘`/dev/ttyS1`’.

---

# 8 Printing

The `prt` device can be used for printing. The data sent to `prt` is piped to the printer command specified in ‘`.~/.uqlxrc`’ which may be overridden or modified by providing additional arguments to the `prt` device.

`prt*ft*_*add_options*!*alt_command*`

_f_

ignore for QDOS compatibility

_t_

translation: use active TRA table

`add_options`

specify additional options to be passed to default printer
command

`alt_command`

specify alternative command to be executed

Data sent to the `prt` device is piped to the specified filter. If you
have QDOS printer drivers for the printer in use, try to send your
output to `lpr`. If this doesn’t work, try following definition in
‘`sqlux.ini`’:

```
PRINT = lpr -Praw
```

If your system doesn’t have a `-Praw` you can add it by editing ‘`/etc/printcap`’ or as a quick hack, just defining

```
PRINT = cat >/dev/lp0
```

For this to work you will probably need to change ‘`/dev/lp0`’ permissions. Obviously this should not be used together with a standard lpd..

_Some care must be used when specifying printer/filter commands: when closing the printer channel uqlx calls `pclose` which waits until the command(s) exits – in this situation uqlx may appear to hang._

If this happens, kill the filter process from another xterm.

---

# 9 SuperBasic Extensions

**Kill_UQLX** _result_

Kill the emulator returning result to the calling program

**UQLX_RELEASE$**

Returns release identification as string

**getXenv$** _name_

Returns value of the (UNIX) environment variable name as string

**getXargc**

Returns the number of arguments that were given to the emulator at startup, options or arguments that have been consumed by sqlux not counted.

```
qm -m -r 1024 arg1 arg2 arg3

PRINT getXargc          => 4   (arg0=qm !)
```

**getXarg$** _nth_

Returns the nth argument, continuing from above example

```
for i=0 to getXargc-1 : PRINT i, getXarg$(i)
```

results in

```
0       sqlux
1       arg1
2       arg2
3       arg3
```

**getXres**

Returns x-size of screen

**getYres**

Returns y-size of screen

**scr_xlim**

same as `getXres`

**scr_ylim**

same as `getYres`

**scr_base**

Returns the base address of the screen

**scr_llen**

Returns the number of bytes a line on the screen occupies

**emu_speed**

Change the emulation speed dynamically

```
emu_speed(1)
```

**emu_exit**

An alias for Kill_UQLX, exits the emulator

**emu_vers$**

An alias for UQLX_RELEASE$ returns the release string.

## Keys

- F10 toggles between the configured `SPEED` and unlimited speed (`SPEED = 0`).
- F11 toggles full screen.
- F12 resets the QL, as the reset button of the real machine. The files and channels that the QL had open are closed and the ROM boots again.
