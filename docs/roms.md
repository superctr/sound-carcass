# ROM images

scemu needs the ROMs of the machine it emulates, as plain dumps of the chips: its program, its wave ROMs and,
where it has them, its CPU's own ROM and the SC-8850's tone flash.  You need your own; none are shipped.

## How they are found

- **By contents**: an image is known by its CRC32 and size, so file and zip entry names do not matter.
- **Where**, the first place holding an image winning:
  1. the ROM sets' folder in the settings (MACHINE › ROM SETS, `roms` in `settings.conf`), or a profile's own;
  2. the `roms` folder beside the settings (`~/.config/scemu/roms`, `%APPDATA%\scemu\roms` on Windows), the ROM
     sets' folder where the settings name none, made when it is first looked in;
  3. `~/.mame/roms` (under the user's folder on Windows).
- **What is read**: every `*.zip` and loose file in those folders and one level of subfolders (an unpacked `sc88pro/`
  beside the zips).  Zips by their central directory, unpacking only what is used; loose files only at a size listed
  below.
- **Remembered**: scgui and the plugin keep where a set was found (`rom_found` in `settings.conf`, the plugin's
  project) and reuse those files while their size and time are unchanged.  The folders are searched again the first
  time the MACHINE page or the profiles' dialog opens; an image added since is taken at the machine's next start.
- **Spread out**: a set may come from several places (`sc88vl.zip`, the control ROM, with `sc88.zip`'s waves).
- **Versions**: the newest program ROM found is taken unless the profile names another (MACHINE › Program ROM version).

## Descrambled wave ROMs

A whole wave set as **one file**, joined in the order the sound chip addresses it: what a dump read through the sound
chip over MIDI gives.  Descrambled chips kept as separate files are not recognised; where a machine's own chips are
there too, the chips are taken.

| machine | size | CRC32 | notes |
|---|---|---|---|
| SC-55 | 3 MiB | `067aa3e4` | the chips back to back, without the board's mirrors |
| SC-55mkII | 3 MiB | `91b58f99` | as the SC-55's |
| SC-88, SC-88VL | 8 MiB | `efcf0d43` | |
| SC-88Pro | 20 MiB | `c5db4bad` | |
| SC-8820 | 24 MiB | `aacf3ad8` | |
| SC-8850 | 32 MiB | `35c212ee` | |
| XV-3080, XV-5080, Fantom | 32 MiB | `34e32c1a` | the Roland Cloud XV plugins hold an exact copy |
| SD-80, SD-90 | 32 MiB | `69b9d8fd` | |

## Files of your own

A file stands in for one image of a set whatever its CRC (a modified firmware, a CPU ROM of your own build, a wave
dump not listed); only its size is checked.  A missing file or one of the wrong size stops the machine with its name
in the message.  scgui and the plugin keep them as `file_MODEL_ROLE` in `settings.conf`
(`file_sc88vl_program = "/home/me/roms/sc88vl.bin"`) or a profile's `file_ROLE`.

| role | the image |
|---|---|
| `program` | the program ROM or flash, in the byte order of the newest dump listed |
| `cpu` | the CPU's internal ROM (the SC-55s, SC-8820, SC-8850, JVs, XVs); the SP-700's boot EPROM |
| `even`, `odd` | the two halves of a program in two EPROMs (the M1R, the 01R/W, the Wavestation A/D and SR) |
| `wave1` and on | the wave chips, in the tables' order |
| `wave` | the whole wave set in one file: descrambled and joined, or a JV's chips end to end |
| `tone` | the SC-8850's tone flash; the M1R's table ROM |

## Images from a system update

The XV-3080, XV-5080, JV-2080, SD-90 and Fantom rewrite their program flash from a system update, so their program
images can be built from one:

    python3 tools/roms_from_update.py -o ROMDIR UPDATE...

UPDATE is an archive, a folder or its files, packed or not, known by its contents.  Each image goes under ROMDIR in a
folder named for its machine (`xv5080/`, `sd90/`, ...).  The tool needs Python 3 alone and says what the set still
lacks (the XVs' CPU ROMs, the wave ROMs); an unlisted version still gives an image, taken as a file of your own.

## SC-55

| image | size | CRC32 |
|---|---|---|
| control ROM 1.21, IC23 | 256 KiB | `2dc58549` |
| CPU ROM, IC30 | 32 KiB | `4ed0d171` |
| wave ROM GSS A, IC28 | 1 MiB | `1ac774d3` |
| wave ROM GSS B, IC27 | 1 MiB | `8dcc592a` |
| wave ROM GSS C, IC26 | 1 MiB | `e21ebc04` |

- The control ROM and CPU ROM go together: a version of one needs the same of the other.
- A blank battery SRAM needs nothing: the firmware writes its settings itself.

## SC-55mkII

| image | size | CRC32 |
|---|---|---|
| control ROM 1.01, IC30 | 512 KiB | `fcee1e8e` |
| CPU ROM, IC21 | 32 KiB | `9b66631f` |
| wave ROM IC15 | 2 MiB | `1519d3b3` |
| wave ROM IC16 | 1 MiB | `0f826c7f` |

## SC-88 and SC-88VL

| image | size | CRC32 |
|---|---|---|
| SC-88 control ROM 1.02, IC17 | 512 KiB | `9e9c56f9` |
| SC-88 control ROM 1.03, IC17 | 512 KiB | `cf953f71` |
| SC-88 control ROM 1.04, IC17 | 512 KiB | `979b6c09` |
| SC-88VL control ROM 1.04, IC29 | 512 KiB | `66aa5762` |
| wave ROM IC14 | 2 MiB | `f9dd9e49` |
| wave ROM IC8 | 2 MiB | `05f939f2` |
| wave ROM IC7 | 2 MiB | `a6fc7393` |
| wave ROM IC6 | 2 MiB | `7bc514aa` |

- The SC-88VL plays the SC-88's wave ROMs (its own are not dumped).
- The 1.02 and 1.03 dumps have each 16-bit word's bytes swapped against 1.04's; the loader puts them right.  1.04 also
  circulates labelled "Version 1.01".

## SC-88Pro

| image | size | CRC32 |
|---|---|---|
| control ROM 1.02, IC26 | 1 MiB | `7b0d392d` |
| control ROM 1.04, IC26 | 1 MiB | `820824d2` |
| wave ROM IC20 | 4 MiB | `84dfea65` |
| wave ROM IC21 | 4 MiB | `60210227` |
| wave ROM IC22 | 4 MiB | `5f883ddd` |
| wave ROM IC23 | 4 MiB | `ecb4dd39` |
| wave ROM IC24 | 4 MiB | `93541e95` |

- The wave images are rebuilt from the VE-GS Pro's dumps (the same samples on wider chips).
- It also plays from the SC-8850's or SC-8820's waves, whose first 20 MB are its own; taken in the order: its own
  chips, its own descrambled file, the SC-8850's set, the SC-8820's.  (The SC-88's samples are there too, at other
  addresses: the SC-88 and SC-88VL need their own.)

## SC-8850 and SC-8820

| image | size | CRC32 |
|---|---|---|
| SC-8850 CPU ROM, IC1 | 64 KiB | `4b2f36e3` |
| SC-8850 program flash 1.00, IC9 | 1 MiB | `3ef69f93` |
| SC-8850 tone flash, IC10 | 2 MiB | `390faa62` |
| SC-8850 wave ROM IC53 (the SC-8820's IC7) | 16 MiB | `2cfe5aa2` |
| SC-8850 wave ROM IC54 | 16 MiB | `623015b6` |
| SC-8820 CPU ROM, IC1 | 64 KiB | `11b3f772` |
| SC-8820 program flash 1.03 (program and tone parameters), IC5 | 2 MiB | `352ad418` |
| SC-8820 wave ROM IC8 | 8 MiB | `38908222` |

- The USB controller's mask ROM is not dumped and not needed: its mailboxes are emulated, so the boot says "USB On
  Line" with COMPUTER on USB, and the four port groups A-D (64 parts) go through it.

## The panel sub-CPU

Not needed on any machine: the 88 family's 8 KiB ROM (not dumped) and the SC-55mkII's 4 KiB one are emulated at a
high level.  The SC-8850 has no sub-CPU.

## XV-3080, XV-5080 and Fantom

| image | size | CRC32 |
|---|---|---|
| XV-3080 program flash 1.11, IC1 | 2 MiB | `4d5b2473` |
| XV-3080 CPU ROM, IC3 | 256 KiB | `b9f76b27` |
| XV-5080 program flash 1.30, IC1 | 2 MiB | `598f5c14` |
| XV-5080 program flash 1.28, IC1 | 2 MiB | `91da248e` |
| XV-5080 CPU ROM, IC3 | 256 KiB | `f749a5bd` |
| Fantom program flash 1.20, IC5 | 4 MiB | `318821c0` |
| Fantom program flash 1.18, IC5 | 4 MiB | `f9fae390` |
| wave ROM IC26 (the Fantom's IC48), all three | 16 MiB | `528aad5b` |
| wave ROM IC29 (the Fantom's IC51), all three | 16 MiB | `17163f60` |

- The two wave ROMs are wired as an SRX board is; the descrambled file above is the same set.

## JV-880 and JV-1080

| image | size | CRC32 |
|---|---|---|
| JV-880 program ROM 1.01, IC17 | 256 KiB | `5f19c95f` |
| JV-880 program ROM 1.00, IC17 | 256 KiB | `b266efe9` |
| JV-880 CPU ROM, IC16 | 32 KiB | `b3d611b1` |
| JV-880 wave ROM A, IC27 | 2 MiB | `1348c0dc` |
| JV-880 wave ROM B, IC25 | 2 MiB | `d55fcf90` |
| JV-1080 program ROM | 1 MiB | `0e26e075` |
| JV-1080 CPU ROM, IC15 | 64 KiB | `609c8b8d` |
| JV-1080 wave ROMs 1 to 4 | 2 MiB each | `f965d95f` `78c3b1d8` `edb5f1aa` `4a877d28` |

## JD-990

| image | size | CRC32 |
|---|---|---|
| program ROM 1.05, IC31 (each word's low byte first, as usually dumped) | 512 KiB | `2555146f` |
| wave ROM A, IC15 | 2 MiB | `ac55642d` |
| wave ROM B, IC14 | 2 MiB | `63a2f96e` |
| wave ROM C, IC13 | 2 MiB | `2b5e790c` |

- **Slots**: an SR-JV80 board; a PCM card, SO-PCM1 (1 or 2 MiB) or SO-JD80 (1 MiB), as dumped; a 32 KiB M-256E DATA
  card (a new file is a blank card: UTILITY › Card › Format).
- A board or PCM card put in or taken out restarts the machine; the DATA card changes while it runs.
- A board's patches load one at a time (UTILITY › Card › Ld PRM), or from the editor's LIBRARY (VIEW CONTENTS, then
  a double click).

## SD-80 and SD-90

| image | size | CRC32 |
|---|---|---|
| SD-80 program flash 1.01, IC3 | 2 MiB | `e0cfce2e` |
| SD-90 program flash 1.03 | 3 MiB | `e44fb343` |
| wave ROM IC28, both | 16 MiB | `bb778083` |
| wave ROM IC29, both | 16 MiB | `dbbdc726` |

- The wave ROMs are wired as an SRX board's; these two are the descrambled set put back through that wiring.

## SP-700

| image | size | CRC32 |
|---|---|---|
| EPROM IC55 1.12 (`program`) | 128 KiB | `476eac70` |
| EPROM IC54 1.12, with the boot block (`cpu`) | 256 KiB | `0b25f092` |

- No wave ROM: volumes load into 8 MB on the board plus up to three 8 MB SIM-8 boards (`--simm A=8`, `B`, `C`;
  `simm_a` to `simm_c`), from an S-7xx CD-ROM (`--scsi 4=cd:IMAGE`).
- The 128 KiB flash is the system backup memory, its NVRAM.

## S-760

| image | size | CRC32 |
|---|---|---|
| boot ROM IC15 1.11 (`program`) | 32 KiB | `026a8e85` |
| boot ROM IC15 1.01 (`program_version = 1.01`) | 32 KiB | `ac9d8be1` |

- **System**: disk 2.24, a 1.44 MB image, boots from the floppy (`--floppy`, `floppy`) in about 50 s, or at once as
  the system disk (`--system-disk`, `system_disk`), leaving the drive free.
- **Wave memory**: 2 MB, and two SIMM sockets of 8 or 16 MB (`--simm A=16`, `B`).
- **OP-760-1** (`--option-board`; in a profile fitted unless `option_board = no`): the CRT (`--video-every SECONDS
  --video-png PREFIX`) and the EXT CTRL port; its digital input is not emulated.
- **EEPROM** (the NVRAM, 128 bytes): a fresh one has Controller at Mouse+CRT with the board, Panel+LCD without.  MODE
  held at power-on opens the setup menu.

## S-770 and S-750

| image | size | CRC32 |
|---|---|---|
| S-770 monitor ROM 1.12 (`program`) | 16 KiB | `ca5f8352` |
| S-770 monitor ROM 1.00 | 16 KiB | `d1ed0a5b` |
| S-750 monitor ROM 1.02 (two identical halves) | 32 KiB | `29d9ed2d` |
| S-750 Turbo Kit ROM 1.50 (`program_version = 1.50`: the kit's 16 MHz clock with it) | 16 KiB | `4f4dcaec` |

- **Versions**: the S-770 takes the newest, the S-750 its 1.02; `program_version` picks another.
- **System**: SYS-772 2.25, a 720 KB image, from the floppy in about 50 s or at once as the system disk.
- **Wave memory**: 2 MB, and up to 14 MB more on the S-770, 16 MB on the S-750, in steps of 2 (`--simm A=14`).
- **I/O**: the S-770 a stereo pair, three individual pairs, digital out, analog and digital in; the S-750 no digital.
  Pages on the CRT and the LCD.
- **EEPROM** (128 bytes): a fresh one has the mouse; F1, F2 or F3 at power-on sets the panel, the mouse, or the mouse
  and RC-100.  The panel works with every setting.

## M1R

| image | size | CRC32 |
|---|---|---|
| program ROM 1.06, the low EPROM (ic32; `even`) | 64 KiB | `ad3d3c21` |
| program ROM 1.06, the high EPROM (ic23; `odd`) | 64 KiB | `c8b09803` |
| EX program ROM 1.12, the low EPROM (ic32) | 64 KiB | `056112b2` |
| EX program ROM 1.12, the high EPROM (ic23) | 64 KiB | `67059dc6` |
| table ROM (ic20, ic26 and ic30, one part; `tone`) | 64 KiB | `8b23ba0f` |
| wave ROMs ic36 to ic43 (`wave1` to `wave8`) | 512 KiB each | `5a3adc4c` `fe15f7ca` `14554a91` `ef8324c4` `77ac122b` `e0dce6ad` `bf404899` `77c39278` |
| factory memory for 1.06, optional | 64 KiB | `9cf3e341` |
| factory memory for EX 1.12, optional | 64 KiB | `d7983ab0` |

- **Versions**: 1.06 where both are there; EX 1.12 by the profile's Program ROM version.
- **Sounds**: none in the ROMs.  The factory memory fills a new machine and is what a factory reset puts back;
  without it every program is *Init Prog*.  Others come as a battery memory file (64 KiB, `--nvram`) or as system
  exclusive (GLOBAL › MIDI FILTERING, EXCL:ENA).  Load a dump into the version that made it: its drum kits point
  into the program ROM.
- **Slots**: a 32 KiB memory card (MCR-03), a PCM card up to 1 MiB (plain or `.m1`).
- **Panel and outputs**: the VALUE knob; outputs 1/L and 2/R, 3 and 4.

## 01R/W

| image | size | CRC32 |
|---|---|---|
| program ROM 62, the low EPROM (ic31; `even`) | 256 KiB | `d9d2b9b0` |
| program ROM 62, the high EPROM (ic32; `odd`) | 256 KiB | `e62f608e` |
| program ROM 37, the low EPROM (ic31) | 256 KiB | `cdfbe53f` |
| program ROM 37, the high EPROM (ic32) | 128 KiB | `843435b0` |
| 01/W Pro wave ROMs ic5 to ic9 (`wave1` to `wave5`) | 2 MiB each | `3d6b7302` `3f595643` `22bf402e` `81b657ea` `500ea098` |
| the display's character ROM, optional | 1 KiB | `547d118b` |
| factory memory, optional | 64 KiB | `835226b7` |
| factory sequencer memory, optional | 64 KiB | `6693f170` |

- **Waves**: the 01/W Pro's five are the set to supply.  The rack holds the same waves on smaller chips (banks 3 and 4
  eight bits wide, the fifth left out), and scemu makes that from the Pro's; the option *01/W Pro wave ROMs* (MACHINE
  page, `--option-board`) plays them whole.  The rack's own chips have not been dumped; images of them made from the
  Pro's (`6f9f9c80` `d835f5f5` `abc372d8` `7d90be09` `b8839a69` `3b083769`, 1 MiB each) are taken too, without the
  option.
- **Waveshaper**: its table ROM (ic43) is not dumped; scemu has its own, made from recordings.
- **Sounds**: without the factory memory, a blank memory is filled by the panel's factory reset (GLOBAL page 7: the
  program ROM's own set).  A battery memory file is 96 KiB, the system's 64 then the sequencer's 32.
- **SysEx**: the factory setting refuses it (GLOBAL › MIDI Filter, EXCL); scemu turns it on at each start.
- **Slots**: a memory card of 32 or 64 KiB (SRC-512), a PCM card up to 16 MiB.
- **Panel and outputs**: the VALUE slider; outputs 1/L and 2/R, 3 and 4.

## Wavestation A/D

| image | size | CRC32 |
|---|---|---|
| program ROM 1.25, the high EPROM (ic41; `even`) | 128 KiB | `22e5631e` |
| program ROM 1.25, the low EPROM (ic40; `odd`) | 128 KiB | `6a201cbe` |
| program ROM 1.18, the high EPROM (ic204) | 128 KiB | `ee3fd19e` |
| program ROM 1.18, the low EPROM (ic304) | 128 KiB | `4ad559a6` |
| base wave ROMs ic8, ic7, ic6, ic5 (`wave1` to `wave4`) | 512 KiB each | `7d2bc4dc` `5b7d4bed` `bdf3420f` `94c1b15a` |
| EX wave ROMs ic3, ic2, ic4, ic1 (`wave5` to `wave8`) | 512 KiB each | `ac2e21e3` `7480bacf` `80a23b7b` `adf239cf` |
| the display's character ROM, optional | 1 KiB | `547d118b` |

- **Program**: 1.25 is taken where both are found; a profile's version picks 1.18.
- **Sounds**: a blank memory is filled by the program at its first start; the battery
  memory file is the whole 128 KiB of RAM.
- **Slots**: a PROG card of 32 KiB; a PCM card up to 512 KiB, of the M1's form (the Wavestation's own cards, and the
  M1's, which its program takes too).
- **Panel, inputs and outputs**: the VALUE dial, the joystick; INPUT 1 and 2, the pair `in`, which the program plays as
  waves or through GLOBAL's ANALOG INPUT ASSIGN; outputs 1/L and 2/R, 3 and 4.

## Wavestation SR

| image | size | CRC32 |
|---|---|---|
| program ROM 1.15, the high EPROM (ic22; `even`) | 256 KiB | `8307a5da` |
| program ROM 1.15, the low EPROM (ic23; `odd`) | 256 KiB | `2d367253` |
| wave ROMs 814 (ic1), 815 (ic2), 816 (ic3), 817 (ic4) (`wave1` to `wave4`) | 1 MiB each | `b41506f3` `9acf8ed1` `6c5987b3` `78765e22` |

- **Sounds**: a blank memory is filled by the program at its first start; the battery memory file is the whole
  128 KiB of RAM.
- **Slots**: a PROG card of 32 KiB; a PCM card up to 16 MiB, the 01/W's.
- **Panel and outputs**: its fourteen keys and five lamps; outputs 1/L and 2/R, 3 and 4.  VOLUME is the output
  stage's alone.

## 03R/W

| image | size | CRC32 |
|---|---|---|
| program EPROM 17 (ic29, labelled 912017) | 256 KiB | `1940d2eb` |
| program EPROM 13 (ic29, labelled X-144) | 256 KiB | `df9185f1` |
| wave ROMs 2B9 (ic1), 2B8 (ic2), 3B0 (ic3), 3B1 (ic6), 3B2 (ic7) (`wave1` to `wave5`) | 1 MiB each | `b6c879ff` `6ca535e2` `02660088` `b470a651` `5f71b8a5` |

- **Program**: 17 is taken where both are found; a profile's version picks 13.
- **Waves**: the chips have not been read on their own.  The five images are rebuilt from a unit's reads of its three
  wave banks through the tone generator, split as the board wires them; 3B2's lowest bit reaches no pin and is 0.
- **Sounds**: a blank memory boots to InitCombi and InitProg.  The factory reset clears the memory and runs the
  program's test mode to its end, the way the unit itself puts the factory sounds back: the display shows the tests
  (T0:SW/LED to T6:LEVEL) going by, then the logo, then combination A00, MIDI Piano (about 17 s of the machine's
  time, no file needed).  A battery memory file is 64 KiB, the SRAM at 00000 then the one at 10000.
- **Slots**: a memory card of 32, 64 or 128 KiB (in 32 KiB windows), a PCM card up to 16 MiB, the 01/W's.
- **Panel and outputs**: its ten keys, six lamps and the sixteen MIDI channel dots; outputs 1/L and 2/R, 3 and 4.
  VOLUME is the output stage's alone.  The analog stage is the 01R/W's, its own not having been drawn.

## The mouse and the RC-100 (S-760, S-770, S-750)

- **The port**: EXT CTRL (the S-760's on its OP-760-1) holds the MU-1 mouse at first; `--ext-port
  none|mouse|rc100|rc100+mouse` (`ext_port`) unplugs it or puts the RC-100 there, alone or with the mouse in its jack.
  Each may be plugged in while the machine runs.
- **Which the firmware reads**: the S-760's Controller (Mouse+CRT, RC100+CRT), the S-770's F2 or F3.
- **From `scemu-cli`**, by time beside `--press`; with `--video-every` the CRT's line gives the pointer's place:

| option | does |
|---|---|
| `--mouse SECONDS DX DY` | moves the mouse by counts |
| `--click SECONDS left\|right [HOLD]` | clicks |
| `--pointer SECONDS X Y` | puts the pointer on a dot of the CRT's 640 × 200, without the firmware's acceleration |
| `--remote SECONDS KEY [HOLD]` | presses an RC-100 key (`edit`, `menu`, `sub-menu`, `execute`, `f1`, `inc`, `0`, ...) |
| `--remote-dial SECONDS STEPS` | turns its dial |
