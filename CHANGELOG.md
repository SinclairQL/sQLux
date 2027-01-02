# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.0.0/), and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]
### Added
- `BOOT_DEVICE` works with the MG and any other ROM that has `mdv1_boot`, not only with Minerva and JS, and there is a warning if it can not be used
- `BOOT_DEVICE` with the Trump Card, QubIDE, QubATA and QUBSD: their ROMs are patched in memory, only if the system ROM was, to keep the names of their drives. `flp1_` or `win1_` were not found, as they were still called `MDV`, and QUBSD ignored the option
- `QSROM = file[,address]`: the address of the QSound card can be given, or `auto` (default), as in `QUBIDEROM`, so the QubIDE can go before it. With `C000` it is in the ROM port, and `ROMPORT` and the QIMSI and ICE mice are ignored
- `QSROM` and `QUBIDEROM` can also be at `10000` and `14000` (Minerva only), instead of `IOROM1` and `IOROM2`. The Trump Card has preference over them
- `JSEXTRARAM` option: patches the QDOS ROMs (JS and similar), that only look for expansion ROMs up to $100000, to find `QSROM` and `QUBIDEROM` above it when RAMTOP is over 1M
- `DEVICE = IDEn,file,qubide` (`IDE1` to `IDE32`): QubIDE hard disk interface emulated at hardware level, with its ROM (`QUBIDEROM = file[,address]`) running on the 68008. The card can be in the ROM port, at a given address (that ends the RAM) or, by default, in the first free 16K above the RAM, after QSound. There are up to 16 pairs of master and slave, and the disks are raw images, that the ROM can `FORMAT`; their partitions are the `WINn` drives, and any `DEVICE = WINn` is ignored
- `TRUMPROM` option: Miracle Systems Trump Card disk interface emulated at hardware level, with its ROM (tc219.rom) running on the 68008: paging of the ROM at $10000 and $C0000 with the two latches of the GAL, WD1770 at $1C000 with the index pulses, sector positions, spin-up, step rates and motor timeout, and the drive control latches at $1E000. `DEVICE = FLP1..FLP4` with `qdos-native` are its drives (`FLP4` fits the 74LS138 add-on for four drives, that the ROM detects); they read and write, and `FORMAT`, the same raw disk images as the host driver
- `QICTMODULE` option: 1K of RAM at $000000 that sees every write while reads still go to the ROM; a write to $3FE flips a T latch (cleared by reset) that pages the RAM over the ROM for reading
- `KBD = FI`: Finnish host keyboard with an English QL ROM. `å ä ö Å Ä Ö § °` are typed directly, Option (macOS) or AltGr gives `@ £ $ | \ [ ] { } ~`
- Sub-directories on the native disk images (`.img`, QL5A/QL5B) and on QXL.WIN files (`.win`) with TK2 or any level 2 driver: `MAKE_DIR` (FS.MKDIR), `RENAME` (FS.RENAME, also moving a file or a directory with its contents to another directory), and `DELETE` of empty directories. Files can be created in nested directories of floppies, which only worked in the root before, and the floppy file numbers are kept in the directory entry like a level 2 system does
- `MOUSE = THOR` option: CST Thor mouse port, an MC6821 PIA at $FE040 (registers every 4 bytes, repeated in every 256 byte page of the last 8K, so $FF40 as used by ICE works; PA6 = 1 is left, PA7 = 1 is down) with three buttons, pulse and direction signals for each axis and the ZX8302 external interrupt, following the Thor expansion board schematic. Only enabled if RAMTOP is below 1016
- `MOUSE = ICE` option: Eidersoft mICE bus mouse (3 buttons, quadrature signals) read at $FFFE/$FFFF of the ROM port cartridge. ROMPORT is kept; a warning is printed if the ROM is not the original mICE_21.rom
- `MOUSE = QIMI` option: QJump QIMI mouse interface (buttons $1BF9C, movement $1BFBC, interrupt enable $1BFBE), signalling each step with the ZX8302 external interrupt. Replaces the Pointer Environment mouse injection
- `MOUSE = QIMSI` option: QIMSI PS/2 mouse (with wheel) emulated through the read-only registers at $FED0-$FEDF, based on qimsi.js from QLRun. It replaces the Pointer Environment mouse injection and takes precedence over `ROMPORT`, which is disabled with a warning
- QSound with more than 768K of RAM: the 16K block (8K ROM + I/O) is moved to the first free block between RAMTOP and the end of the reserved memory above it, with a warning, instead of disabling the card
- `QLIONT_AY` option: AY-3-8910 sound chip of the QLIONT, the QSound emulation without ROM, with the control register at $80002A, the data register at $800028 and a 2.5 MHz clock
- Cycle counted CPU timing: every instruction charges its real 68008 cycle cost, and `SPEED = 1` is now the 7.5 MHz clock of an original QL
- Exact DIVU and DIVS timing when the divisor is a register, following the algorithm by Jorge Cwik
- `CPU_TIMING` option to use 68000 (16 bit bus) instruction timings
- `tools/validate_cycles.py` to check the 68000 timing table against the Tom Harte ProcessorTests
- Bit level microdrive emulation through the ZX8302 registers ($18020-$18023), translated from the MiSTer QL core. New options `MDV1`, `MDV2` (cartridge images) and `MDV_REVERSE`
- Beam position counted in emulated clock cycles from each vertical sync, with lines of 64 us (63.2 us NTSC), used by the line by line screen capture and the memory contention. The first visible line is 32 lines after the frame interrupt, measured on a real QL (`ZX8301_VSYNC_LINES` option)
- `ZX8301_CONTENTION` option: wait states for CPU accesses to the internal RAM while the ZX8301 fetches the screen or refreshes the DRAM, at `SPEED = 1`, following the MiSTer QL core timing by Marcel Kilgus and Daniele Terdina. The ZX8301 keeps 32 chunks of 12 cycles busy in a visible line and 8 in the others (DRAM refresh), measured on a real QL by timing a copy loop line by line through the frame. Reads of the peripheral registers wait for it too
- `NTSC` option: 60 Hz frame interrupt and 262 lines per frame
- `tools/timing_tests_bas`: SuperBASIC timing tests to compare a real QL with the emulator
- F12 resets the QL: the 68008 and the IPC start again and the ROM boots, with the files and channels of the emulator's devices closed and its drivers and BASIC extensions linked again
- `IPC_ROM` option: low level emulation of the IPC (Intel 8049) running its original firmware: keyboard matrix scanning, speaker output and the serial link with the ZX8302
- MCP server for automated testing: send key presses and chords, read QL memory and screen memory, and capture the screen as a PNG through the stdio launcher on Linux and macOS

### Changed
- `SOUND = speaker[,chip]` sets the volume of every source: also the speaker with `IPC_ROM`, that had a fixed level, and the QSound chip, that can have its own volume after a comma. The default is now 10; the sound was disabled without the option. With the same value, the speaker has the same level with and without `IPC_ROM`. The peak of the speaker and the one of the QSound chip (its three channels together) are 8192 with `SOUND = 10`, so they do not saturate when they play together; the speaker is quieter than before
- The speed limiter counts the emulated clock cycles actually executed instead of fixed chunks of instructions
- The emulator waits for the host clock at the end of the last visible line instead of at the frame interrupt, so the keys pressed while it waits are seen in the next frame interrupt: one frame less of input lag (from a key press to the picture, 9.4 ms on average instead of 14.7 ms). The speed of the QL does not change
- `IPC_ROM`: the keyboard matrix holds the keys really held, and changes that reach the 8049 together are kept 10 ms apart, so that fast typing does not lose keys that a QL would accept
- `IPC_ROM`: SHIFT, CTRL and ALT follow the physical keys while another key is held (a game can read them together with a direction); only a symbol that the host keymap translates to a QL key with other modifiers changes them
- `ZX8301_CONTENTION`: the bus accesses of every instruction (program words, data and the internal cycles between them) follow the order of the 68000, as in the Tom Harte 68000 tests, so each access waits for the ZX8301 at the cycle it starts on a real QL. Before, all the program words were fetched at the start of the instruction. A `DBcc` that leaves its loop reads three program words, and the words read after a jump wait or not depending on where it lands. Loops with their code and data in the internal RAM now take the same time as on a real QL
- CPU: `MULU` and `MULS` with the operand in memory take their exact time (2 cycles per bit, as with a register operand) instead of an average, and `JMP (d8,An,Xn)` and `JMP (d8,PC,Xn)` take 22 cycles on the 68008 (two program reads and 6 internal cycles, as in the Tom Harte 68000 tests)
- `ZX8301_CONTENTION`: an interrupt makes its bus accesses in the order of the 68000 (PC low word, IACK cycle, SR, PC high word, vector, first program words of the handler) with its internal cycles between them, so the stack writes wait for the ZX8301 at their real time
- `ZX8301_CONTENTION`: `TRAP` makes its bus accesses in the order of the 68000 (PC low word, SR, PC high word, vector, first program words of the handler), so the stack writes wait for the ZX8301 at their real time, and the program words of the handler wait only if the handler is in the internal RAM, not the `TRAP`
- `ZX8301_CONTENTION`: the interrupt acknowledge cycle (autovector, VPA) waits for the E clock, so it takes 9 to 18 cycles instead of 4, depending on where it falls in the E period, as measured on a real QL
- `ZX8301_CONTENTION`: writes to the peripheral registers wait for the ZX8301 as RAM writes do, with at least one wait state, as measured on a real QL
- `ZX8301_CONTENTION`: the frame interrupt is taken after the running instruction only if it arrives before the last prefetch of that instruction; otherwise one more instruction runs first, as measured on a real QL

### Fixed
- The drives of `DEVICE` and the BASIC extensions were not installed with the Tyche ROM: the place to do it was only searched in a part of the ROM. Now it is searched in the whole ROM, in the same way for all of them
- The vectored routines of the ROM to read and write microdrive sectors were replaced with instructions that nothing handled, so the QL crashed when they were used: by programs that call them, or by the ROM itself if the `DEVICE` drives could not be installed. Now the ROM keeps its routines, and without a cartridge image they find an empty microdrive
- Without `IPC_ROM`, the ROM was patched at the address found in $BFF2, that only some ROMs have there: the emulator crashed at start with the Tyche ROM, and the first word of the AH ROM was overwritten. The patch had no use any more, the ROM always translates the keys, and it has been removed
- QSound: the volumes follow the levels measured on a real AY-3-8910 (table by Hacker KAY). Volume 1 was mute, 2 to 4 had the same level (and were mute in mono and in the centre channel), and 14 was the same as 15
- ZX8302: bit 5 of $18021 is the 65536 Hz clock bit of a real QL; it was always 0, and programs that time a delay with it waited until their own limit
- `MOUSE = QIMI` and `THOR`: the movement is taken by the thread of the CPU, once per frame. The thread of the window changed the interrupt state, and could leave an interrupt pending that was never requested, so the mouse and the frame interrupt stopped
- CPU: `STOP` with an interrupt already pending stopped the CPU inside the handler of that interrupt, with the mask raised, and nothing could wake it up
- QXL.WIN: a file created in a directory that already existed (made by a real QL) was put in the root, and was not found afterwards when it came after the directory in the root
- With TK2, `DELETE` of a file that does not exist hung the emulator: TK2 reads A2 after the failed trap and the OS left there the pointer to the device driver, whose first word is never zero. A2 now comes back pointing at a zero word
- Host directories (`DEVICE` without `qdos-fs`): `DELETE` removes empty directories and reports a directory with files in it as in use instead of ignoring the error
- The main thread waits for SDL events instead of polling them in a busy loop, which kept a whole CPU core busy
- CPU: exact flags, checked against the 68000 tests: undocumented V flag of ABCD, SBCD and NBCD; undocumented Z, V and C of CHK; DIVS and DIVU on overflow and division by zero; ASL.b with a count of 8; ROXL and ROXR with a count of 0 and in .l; LINK A7 and UNLK A7
- CPU: word and long accesses to odd addresses raise an address error, as on the 68000, and the PC stacked is the one after the instruction, so that QDOS goes on (the Quantum Leap demo froze at the end of its wipe effect). The rest of the exception frame is not exact yet
- The ZX8301 starts each frame at its exact cycle instead of at the end of the instruction during which the frame interrupt arrives, so its lines and chunks do not move from frame to frame with respect to the CPU
- The frame interrupt no longer writes to $280A0, a QDOS system variable that is also on screen 1 (a 2 byte glitch in demos that draw on screen 1)
- QSound: tone and noise generators follow jt49: a null period mutes the generator instead of producing the highest frequency, and the noise output has the polarity of the real chip
- Microdrives: an empty drive, or none selected, keeps the GAP line of the ZX8302 high, and the gap interrupt is raised by the rising edge of GAP and its mask bit, as in zx8302.v. QDOS can tell that a drive is empty: a program that looked into an empty `mdv2_` (La Abadia del Crimen) hung waiting for a gap
- Minerva: F3 at the boot menu (dual screen, soft reset) no longer loses the drivers, the WIN_ units and the keyboard. The system variables move (to $30000) and the ROM init hook was already consumed: it is armed again by the `reset` instruction, and the base of the system variables is taken from MT.INF instead of being fixed at $28000
- Mode 8: FLASH changes every 16 frames, as on a real QL (it changed every 32 redraws of the window, so half as fast at 50 Hz and not tied to the QL frames)
- Keyboard: a key released after the modifiers had changed (1, then SHIFT, then 1 released, with a keymap where SHIFT+1 is another QL key) released that other key instead, and the first one stayed pressed: it repeated without end or, with `IPC_ROM`, the keyboard stopped answering. The release now frees the QL key sent when the key went down
- `KBD = ES`: after a dead key (`^` or `¨`), the key sent in place of the next one stayed pressed when that one was not a vowel, so the keyboard got stuck, and with `IPC_ROM` the accented vowels were sent without their modifiers. The key sent is now released with its key and keeps its modifiers
- `IPC_ROM`: a keypad key released with NUM LOCK off was not converted like its press, so the key it stands for (END for 1, a cursor key for 2, 4, 6 and 8...) stayed pressed
- Keyboard without `IPC_ROM`: when the QL did not read the keyboard for a while, the 50th key pressed emptied the queue of keys and all of them were lost. Now the IPC keeps the first 7 keys and loses the ones after them, as the 8049 does on a QL
- `IPC_ROM`: bit 6 of the IPC status (pin P2.6 of the 8049) reads 1, as on a real QL with nothing connected to the serial ports, so the IPC answers the status request with the same bits and timing as on the QL (it read 0)
- A write to the IPC link ($18003) raises the interface interrupt (bit 1 of $18021), as on a real QL. Minerva finds it pending after the frame interrupt and polls the IPC a second time, so it makes two transactions with the IPC in every frame, as on a real QL
- AltGr (right Alt) with `KBD = IT`, `ES`, `PT` and `DE`: SDL3 reports the physical AltGr key as `SDLK_MODE` and not as `SDLK_RALT` as SDL2 did, so the AltGr state was never set and `#`, `@`, `[`, `]`, `{`, `}` and `|` were sent as the mapping of the key without it. The AltGr key is now handled with either keycode; for a keymap without AltGr mappings it sets ALT again, as with SDL2

## 1.1.1 - 2025-03-12
### Changed
- Updated German keypmap for MacOS and windows/linux

### Added
- Add EMU_EXIT and EMU_VER$ extensions
- Support for the keypad on PC keyboards
- Support for loading ROMs that are shorter than allocated space

## 1.1.0 - 2024-12-22
### Added
- Zip the complete source on release including submodules
- Use kacl-cli to generate version if git doesnt work
- Add install target to Makefile

### Fixed
- Fix the build instructions in the doc

## 1.0.10 - 2024-12-21
### Added
- workflows now generate a PDF manual
- workflows add an aarch64 macos build

## 1.0.9 - 2024-12-21
### Changed
- Rewrote CI (Github actions)
  See [README.md](README.md#releases-anchor)
  Creates automatically Github Releases for:
  - Linux (x86-64, armv7, aarch) on Ubuntu and Debian
  - MacOS (x86-64 Intel)
  - Windows (MSYS2 based on x86-64 and i686)
- Removed `.vscode`

### Added
- CHANGELOG.md
- Renamed/added some `cmake` arch. specific `Toolchain*` definitions
- .gitkeep to keep `build/` folder
- QL SW content included in artifacts:
  - `mdv*` folders (moved to `examples/`)
  - New `examples/sqlux.ini`
  - New `examples/mdv3` : SQLMISE_TestChart2.zip from Dilwyn SW repo
- Added `cmake` spec files `Toolchain-*.cmake` for `arm64` and `armhf` (used in CI scripts)

### Fixed
- Build was failing on `arm` due to missing CC flag `-lm` on `SDL2`

## [1.0.6] - 2022-11-22

## [1.0.5] - 2022-05-02

## [Unreleased]
### Added
- Cycle counted CPU timing: every instruction charges its real 68008 cycle cost, and `SPEED = 1` is now the 7.5 MHz clock of an original QL
- Exact DIVU and DIVS timing when the divisor is a register, following the algorithm by Jorge Cwik
- `CPU_TIMING` option to use 68000 (16 bit bus) instruction timings
- `tools/validate_cycles.py` to check the 68000 timing table against the Tom Harte ProcessorTests
- Bit level microdrive emulation through the ZX8302 registers ($18020-$18023), translated from the MiSTer QL core. New options `MDV1`, `MDV2` (cartridge images) and `MDV_REVERSE`
- Beam position counted in emulated clock cycles from each vertical sync, with lines of 64 us (63.2 us NTSC), used by the line by line screen capture and the memory contention. The first visible line is 41 lines after the frame interrupt, 6 lines of vertical sync and 35 of top border (`ZX8301_VSYNC_LINES` option)
- `ZX8301_CONTENTION` option: wait states for CPU accesses to the internal RAM while the ZX8301 fetches the screen or refreshes the DRAM, following the slot mechanism of the MiSTer QL core by Marcel Kilgus and Daniele Terdina, calibrated against a real QL (28 busy slots of 40 in the visible lines, 27 in the others). It applies at any speed except unlimited, scaled to the real time of the ZX8301
- `NTSC` option: 262 lines per frame (60.39 Hz)
- `tools/timing_tests_bas`: SuperBASIC timing tests to compare a real QL with the emulator
- `IPC_ROM` option: low level emulation of the IPC (Intel 8049) running its original firmware (Intel HEX or raw 2K binary): keyboard matrix scanning, speaker output, the serial link with the ZX8302 and BAUDx4, with its own 11 MHz clock, independent of `SPEED`
- F10 toggles between the configured speed and unlimited speed
- `HW_TRACE` option: hardware activity per second, to debug timing problems

### Changed
- The speed limiter counts the emulated clock cycles actually executed instead of fixed chunks of instructions
- A frame is a whole number of lines: 312 lines of 480 cycles (50.08 Hz) with PAL, 262 lines of 474 cycles (60.39 Hz) with NTSC
- Interrupt lines are levels, as on the ZX8302: an interrupt stays pending until its bit in $18021 is cleared, and it is taken right after the instruction that lowers the mask
- The display mode and blank bit are stored for each screen line, so mode changes in the middle of the screen are shown

### Fixed
- The main thread waits for SDL events instead of polling them in a busy loop, which kept a whole CPU core busy
- QSound: tone and noise generators follow jt49: a null period mutes the generator instead of producing the highest frequency, and the noise output has the polarity of the real chip
- The frame interrupt is raised at the cycle of the vertical sync: it was raised up to one chunk of 300 instructions late, and frames could be cut short when the host was late
- `CLR` reads its operand before writing it, and `MOVEM` from memory reads one more word, as on a 68000, so both pay their memory contention
- CPU writes to the screen line being scanned are shown in the same frame if the ZX8301 has not fetched those words yet
- With `CPU_HOG = 0` the emulated time no longer stops while QDOS is idle
- QSound is only mapped when `QSROM` is set, and it is disabled with a warning if the RAM overlaps its address space at $C0000: with more than 768K the RAM test of the JS ROM failed (white screen)
- With `IPC_ROM`, a key press delivered late by the host (seen with sdl2-compat on Wayland) could be missed by the IPC firmware: every key now stays in the keyboard matrix for at least 40 ms
- With Minerva and `IPC_ROM`, each key was delivered twice: by the 8049 and by the keyboard of the high level IPC emulation
