# ROM images

scemu needs the ROMs of the machine it emulates, as plain dumps of the chips: its program, its wave ROMs and,
where it has them, its CPU's own ROM and the SC-8850's tone flash.  You need your own; none are shipped.

## How they are found

Images are recognised by their contents — the CRC32 and the size of the dump — so **names do not
matter**, neither the file's nor a zip entry's.  A MAME ROM collection is found as it stands, and so is
a folder of files called anything at all.  The places looked at, in order:

1. the ROM sets' folder in the settings (the MACHINE page's ROM SETS, `roms` in `settings.conf`), or a profile's
   own;
2. `~/.mame/roms` (under the user's folder on Windows).

This holds for every model, the Sound Canvases and the others alike.  In each directory every `*.zip` and every
loose file is examined, and so is one level of subdirectories, so an unpacked `sc88pro/` or `xv3080/` next to the
zips is read too.  Zips are matched from their
central directory alone; only the images actually used are unpacked.  A loose file is read only when
its size is one of the sizes below.  The first place holding an image wins, so the settings' folder overrides
`~/.mame/roms` and can supply an image it lacks.

scgui and the plugin remember where the set they played was found (`rom_found` in `settings.conf`, and in the
plugin's project) and start from those files without looking through the folders, as long as each file still has the
size and the time it had; otherwise the folders are looked through as above.  They are looked through in any case
the first time the MACHINE page or the profiles' dialog is opened, and a machine started after that is made of
what they hold then: an image added since (a newer program ROM, say) is taken once the page has been opened and the
machine started again.

A set may be spread over several places: the SC-88VL's own wave ROMs have never been dumped and it
plays the SC-88's, so `sc88vl.zip` (the control ROM alone) and `sc88.zip` (the waves) together make a
complete SC-88VL.

Where several versions of a program ROM are there, the newest is taken unless the profile names another (the
MACHINE page's Program ROM version).

## Descrambled wave ROMs

A machine's wave ROMs may also be given already descrambled, as **one file**: the whole set joined in
the order the sound chip addresses it.  That is how a dump made from a working unit usually arrives:
rather than coming off the chips, it is read through the sound chip with a modified control ROM that
answers memory requests over MIDI system exclusive, so it comes out descrambled and in one piece.  The
earlier models' control ROMs are socketed, and the SC-8820 and SC-8850 take theirs as an update over
MIDI.  Descrambled chips kept as separate files are not recognised.
Where both a machine's own chips and a descrambled file are there, the chips are taken.

| machine | size | CRC32 |
|---|---|---|
| SC-55 | 3 MiB | `067aa3e4` |
| SC-55mkII | 3 MiB | `91b58f99` |
| SC-88, SC-88VL | 8 MiB | `efcf0d43` |
| SC-88Pro | 20 MiB | `c5db4bad` |
| SC-8820 | 24 MiB | `aacf3ad8` |
| SC-8850 | 32 MiB | `35c212ee` |
| XV-3080, XV-5080, Fantom | 32 MiB | `34e32c1a` |
| SD-80, SD-90 | 32 MiB | `69b9d8fd` |

The SC-55 and SC-55mkII files are their chips back to back, without the mirrors the boards make of them.  The Roland
Cloud XV plugins contain an exact copy of the XV-5080's waveforms, the XV file above.

## Files of your own

A file can stand in for one of a set's images whatever its CRC: a modified firmware, a CPU ROM of your own build, a
wave dump not in the tables below.  Only its size is checked.  The roles are `program`, `cpu` (the CPU's internal
ROM, on the machines that have one: the SC-55s, the SC-8820, the SC-8850, the JVs and the XVs), `wave1` and on (the
wave chips, in the tables' order), `wave` (the whole wave set in one file: a Sound Canvas's, an XV's, a Fantom's or
an SD's descrambled and joined, a JV's chips end to end) and `tone` (the SC-8850's tone flash).  A program ROM is taken in the byte order
of the newest dump listed.  A file that is missing or of the wrong size stops that machine with its name in the
message, rather than falling back on the images found.

scgui and the plugin take them from the MACHINE page's ROM SETS, kept as `file_MODEL_ROLE` in `settings.conf`
(`file_sc88vl_program = "/home/me/roms/sc88vl.bin"`) or as a profile's `file_ROLE`.

## Images from a system update

Some machines rewrite their program flash from a system update, and their program images can be built from that
update rather than read off the chips: the XV-3080, XV-5080, JV-2080, SD-90 and Fantom.

    python3 tools/roms_from_update.py -o ~/.mame/roms UPDATE...

UPDATE is the update as you have it: an archive, a folder or its files, packed or not.  It is recognised by its
contents, and each image is written under its set's folder with MAME's name for it, where scemu finds it as any other.
The tool needs Python 3 and nothing else, and says what the set still lacks: the XVs' CPU ROMs, the wave ROMs.  An
update of a version scemu does not list still makes an image, which scemu takes as a file of your own.

## SC-55

Five images: the control program, the main CPU's own internal ROM and the three wave ROMs.  The control
ROM and the CPU ROM belong together, a version of one needing the same version of the other.

| image | size | CRC32 |
|---|---|---|
| control ROM 1.21, IC23 | 256 KiB | `2dc58549` |
| CPU ROM, IC30 | 32 KiB | `4ed0d171` |
| wave ROM GSS A, IC28 | 1 MiB | `1ac774d3` |
| wave ROM GSS B, IC27 | 1 MiB | `8dcc592a` |
| wave ROM GSS C, IC26 | 1 MiB | `e21ebc04` |

These are MAME's `sc55` set.  A blank battery SRAM needs nothing: the firmware notices its signature is
missing and writes the settings itself.

## SC-55mkII

Four images: the control program, the main CPU's own internal ROM and the two wave ROMs.

| image | size | CRC32 |
|---|---|---|
| control ROM 1.01, IC30 | 512 KiB | `fcee1e8e` |
| CPU ROM, IC21 | 32 KiB | `9b66631f` |
| wave ROM IC15 | 2 MiB | `1519d3b3` |
| wave ROM IC16 | 1 MiB | `0f826c7f` |

## SC-88

| image | size | CRC32 |
|---|---|---|
| control ROM 1.02, IC17 | 512 KiB | `9e9c56f9` |
| control ROM 1.03, IC17 | 512 KiB | `cf953f71` |
| control ROM 1.04, IC17 | 512 KiB | `979b6c09` |
| wave ROM IC14 | 2 MiB | `f9dd9e49` |
| wave ROM IC8 | 2 MiB | `05f939f2` |
| wave ROM IC7 | 2 MiB | `a6fc7393` |
| wave ROM IC6 | 2 MiB | `7bc514aa` |

The 1.02 and 1.03 dumps in circulation have the bytes of every 16-bit word the other way round from the
1.04 dump; that is a property of the dump, not of the chip, and the loader puts it right.  (The 1.04
image is also circulated labelled "Version 1.01"; it is 1.04.)

## SC-88VL

| image | size | CRC32 |
|---|---|---|
| control ROM 1.04, IC29 | 512 KiB | `66aa5762` |
| the four SC-88 wave ROMs above | | |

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

The SC-88Pro's wave images are reconstructed from the vegspro dumps — the same sample data, on wider
chips there.

The SC-88Pro also plays from a later machine's wave set, whose first 20 MB is the SC-88Pro's own: the
SC-8850's two wave ROMs or its descrambled file, or the SC-8820's.  Its own chips are taken first, then
its own descrambled file, then the SC-8850's set, then the SC-8820's.  The SC-88's samples are in those
sets too, but at other addresses, so the SC-88 and SC-88VL need their own.

## SC-8850

Five images: the CPU's internal boot ROM, the program flash the firmware itself lives in, the tone
flash (its parameter and drum tables) and two 16 MB wave ROMs.

| image | size | CRC32 |
|---|---|---|
| CPU ROM, IC1 | 64 KiB | `4b2f36e3` |
| program flash 1.00, IC9 | 1 MiB | `3ef69f93` |
| tone flash, IC10 | 2 MiB | `390faa62` |
| wave ROM IC53 | 16 MiB | `2cfe5aa2` |
| wave ROM IC54 | 16 MiB | `623015b6` |

The USB controller's mask ROM has never been dumped and is not needed: what the controller says on
its two mailboxes is emulated at a high level, so the machine comes up as one with the controller
fitted — the boot's box reads "USB On Line" when the rear COMPUTER switch is on USB, and the four
MIDI port groups A-D, 64 parts, go through it.

## SC-8820

Four images: the CPU's internal ROM, the one 2 MB flash the program and the tone parameters share, and
the two wave ROMs, 16 MB and 8 MB.

| image | size | CRC32 |
|---|---|---|
| CPU ROM, IC1 | 64 KiB | `11b3f772` |
| program flash 1.03, IC5 | 2 MiB | `352ad418` |
| wave ROM IC7 | 16 MiB | `2cfe5aa2` (the SC-8850's IC53, the same chip) |
| wave ROM IC8 | 8 MiB | `38908222` |

The USB controller's ROM is not dumped either and is not needed, as on the SC-8850.

## The sub-CPU

The panel sub-CPU's internal 8 KiB ROM is not dumped on any of the 88-family machines and is not
needed: its behaviour is emulated at a high level.  The SC-55mkII's own 4 KiB one is dumped, but it is not
needed either, for the same reason.  The SC-8850 has no
sub-CPU — its panel and display hang on the main CPU's own bus.

## The XV-3080, XV-5080 and Fantom

| image | size | CRC32 |
|---|---|---|
| XV-3080 program flash 1.11, IC1 | 2 MiB | `4d5b2473` |
| XV-3080 CPU ROM, IC3 | 256 KiB | `b9f76b27` |
| XV-5080 program flash 1.30, IC1 | 2 MiB | `598f5c14` |
| XV-5080 program flash 1.28, IC1 | 2 MiB | `91da248e` |
| XV-5080 CPU ROM, IC3 | 256 KiB | `f749a5bd` |
| Fantom program flash 1.20, IC5 | 4 MiB | `318821c0` |
| Fantom program flash 1.18, IC5 | 4 MiB | `f9fae390` |
| wave ROM IC26 (the Fantom's IC48), the three machines' | 16 MiB | `528aad5b` |
| wave ROM IC29 (the Fantom's IC51), the three machines' | 16 MiB | `17163f60` |

These are MAME's `xv3080`, `xv5080` and `fantom` sets.  The three machines carry the same two wave ROM parts, wired as
an SRX board is; the descrambled file above is the same set.

## The JV-880 and JV-1080

| image | size | CRC32 |
|---|---|---|
| JV-880 program ROM 1.01, IC17 | 256 KiB | `5f19c95f` |
| JV-880 program ROM 1.00, IC17 | 256 KiB | `b266efe9` |
| JV-880 CPU ROM, IC16 | 32 KiB | `b3d611b1` |
| JV-880 wave ROM A, IC27 | 2 MiB | `1348c0dc` |
| JV-880 wave ROM B, IC25 | 2 MiB | `d55fcf90` |
| JV-1080 program ROM | 1 MiB | `0e26e075` |
| JV-1080 CPU ROM, IC15 | 64 KiB | `609c8b8d` |
| JV-1080 wave ROMs 1 to 4 | 2 MiB each | `f965d95f`, `78c3b1d8`, `edb5f1aa`, `4a877d28` |

These are MAME's `jv880` and `jv1080` sets.

## The JD-990

| image | size | CRC32 |
|---|---|---|
| program ROM 1.05, IC31 | 512 KiB | `2555146f` |
| wave ROM A, IC15 | 2 MiB | `ac55642d` |
| wave ROM B, IC14 | 2 MiB | `63a2f96e` |
| wave ROM C, IC13 | 2 MiB | `2b5e790c` |

This is MAME's `jd990` set.  The program ROM is the dump as MAME takes it, each 16-bit word with its low byte first.

The JD-990 takes one SR-JV80 board, a PCM card and a DATA card.  The PCM card is an SO-PCM1 (the JV-80's, 1 or 2 MiB)
or an SO-JD80 (the JD-800's, 1 MiB), each as dumped.  The DATA card is an M-256E, 32 KiB: a file that is not there
yet is a blank card, which the unit formats from UTILITY, Card, Format.  The machine looks for a board and a PCM card
when it is switched on, so putting one in or taking it out starts the machine again; the DATA card goes in and out
while it runs.  A board's patches are not chosen but loaded, one at a time, from UTILITY, Card, Ld PRM.

## The SD-80 and SD-90

| image | size | CRC32 |
|---|---|---|
| SD-80 program flash 1.01, IC3 | 2 MiB | `e0cfce2e` |
| SD-90 program flash 1.03 | 3 MiB | `e44fb343` |
| wave ROM IC28, the two machines' | 16 MiB | `bb778083` |
| wave ROM IC29, the two machines' | 16 MiB | `dbbdc726` |

These are MAME's `sd80` and `sd90` sets.  The wave ROMs are wired as an SRX board's, as the XVs' are; these two are
the descrambled set put back through that wiring.

## The SP-700

| image | size | CRC32 |
|---|---|---|
| EPROM IC55 1.12 (the `program` role) | 128 KiB | `476eac70` |
| EPROM IC54 1.12, with the boot block (the `cpu` role) | 256 KiB | `0b25f092` |

These are MAME's `sp700` set.  The sampler has no wave ROM: it plays volumes loaded into its wave memory, 8 MB on the
board and up to three 8 MB SIM-8 boards (`--simm A=8`, `B`, `C`; `simm_a` to `simm_c` in a profile), from an S-7xx
CD-ROM at a SCSI ID (`--scsi 4=cd:IMAGE`).  Its 128 KiB flash is the system backup memory, its NVRAM.

## The S-760

| image | size | CRC32 |
|---|---|---|
| boot ROM IC15 1.0.1 (the `program` role) | 32 KiB | `ac9d8be1` |

This is MAME's `s760` set.  The boot ROM loads the system from a floppy (or SCSI): system disk 2.24 as a 1.44 MB image
in the floppy drive (`--floppy IMAGE`, `floppy` in a profile) boots as the machine does, in about 50 s.  Given as the
system disk instead (`--system-disk IMAGE`, `system_disk` in a profile), it is taken at once when the boot ROM comes
to its floppy loader, and the drive stays free for sound disks.  Wave memory is 2 MB on the board and two SIMM sockets
of 8 or 16 MB (`--simm A=16`, `B`; `simm_a`, `simm_b`).  The OP-760-1 option board (`--option-board` on the command line; in a profile fitted
unless `option_board = no`) brings the CRT, a second picture beside the LCD (`--video-every SECONDS --video-png PREFIX` saves it), and the
EXT CTRL port for the mouse and the RC-100 remote (below); its digital input is not emulated yet.  The EEPROM is the NVRAM, 128 bytes as MAME keeps it; a
fresh one has the setup menu's Controller set to Mouse+CRT with the board, as MAME's `s760` has it, and to Panel+LCD
without.  With Mouse+CRT the system draws its pages on the CRT and the LCD only asks you to look there; MODE held at
power-on opens the setup menu, where Panel+LCD puts the pages back on the LCD.

## The S-770 and S-750

| image | size | CRC32 |
|---|---|---|
| S-770 monitor ROM 1.12 (the `program` role) | 16 KiB | `ca5f8352` |
| S-770 monitor ROM 1.00 | 16 KiB | `d1ed0a5b` |
| S-750 monitor ROM 1.02 (two identical halves) | 32 KiB | `29d9ed2d` |
| S-750 Turbo Kit ROM 1.50 | 16 KiB | `4f4dcaec` |

These are MAME's `s770` (both BIOSes), `s750` and `s750turbo` sets.  The S-770 takes the newest monitor ROM found
and the S-750 its stock 1.02; `program_version = 1.00` in a profile picks another.  The Turbo Kit ROM is the S-750's
1.50, taken only by `program_version = 1.50`, and brings the kit's 16 MHz clock with it: the S-750 then runs as one
with the kit fitted.  Both
models boot SYS-772 system disk 2.25 (a 720 KB image) from the floppy drive in about 50 s, or at once as the system
disk (`--system-disk IMAGE`, `system_disk`), as the S-760 does.  Wave memory is 2 MB on the board and an expansion of
up to 14 MB on the S-770, 16 MB on the S-750, in steps of 2 (`--simm A=14`, `simm_a`).  The S-770 has a stereo pair,
three pairs of individual outputs and a digital output, an analog and a digital input; the S-750 has no digital ones.
Both draw their pages on the CRT (`--video-every SECONDS --video-png PREFIX` saves it) as well as on the LCD.  The
EEPROM is the NVRAM, 128 bytes as MAME keeps it; a fresh one has the controller set to the mouse, as MAME's has it (F1,
F2 or F3 held at power-on sets the panel, the mouse or the mouse and the RC-100); the panel works with every setting.

## The mouse and the RC-100 (S-760, S-770, S-750)

The EXT CTRL port (the S-760's on its OP-760-1) holds the MU-1 mouse at first, as MAME's does; `--ext-port
none|mouse|rc100|rc100+mouse` (`ext_port` in a profile) unplugs it or puts the RC-100 remote there, alone or with the
mouse in its own jack.  The firmware uses what its controller setting says: the S-760's Mouse+CRT or RC100+CRT, the
S-770's mouse (F2) or mouse and RC-100 (F3).  `scemu-cli` drives them by time, beside `--press`: `--mouse SECONDS DX DY`
moves the mouse by counts, `--click SECONDS left|right [HOLD]` clicks, `--pointer SECONDS X Y` puts the pointer on a
dot of the CRT's 640 x 200 picture without the firmware's acceleration, `--remote SECONDS KEY [HOLD]` presses an RC-100
key (`edit`, `menu`, `sub-menu`, `execute`, `f1`, `inc`, `0`, ... as the usage lists them) and `--remote-dial SECONDS
STEPS` turns its dial.  With `--video-every` the CRT's line gives the pointer's place.
