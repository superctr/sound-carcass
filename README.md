# Sound Carcass

An emulator of various samplers and sample playback synthesizer modules from the 90s and early 2000s.

Available as a C library, with a desktop player, a command-line renderer and an audio plugin.

Clean-room, BSD-3.  You need your own ROM images: see `docs/roms.md`. **Do not contact the author and ask for ROMs! Any such requests will be ignored and the sender will be blocked.**

Project Discord: https://discord.gg/ByEwYhusVN

## Emulated targets

scemu can emulate the following targets:

- **SC-55**, including **SC-55mkII**
- **SC-88**, including **SC-88VL**
- **SC-88Pro**, including **SC-880**, VE-GSPro
- **SC-8850**
- **SC-8820**
- **SD-80**
- **SD-90**
- **S-770**, including **S-750**
- **S-760**
- **SP-700**
- **JV-880**
- **JV-1080**
- **JV-2080**
- **XV-3080**
- **XV-5080**
- **Fantom** (FA-76)
- **M1R**
- **01R/W**
- **03R/W**

## Features

A desktop player and CLAP plugin featuring the following:

- Layouts drawn from the real front panels.
    - Additional layouts with `SB-55` MIDI player and `RC-100` controllers.
	- Compact panels available for some targets
- A fully featured editor and librarian for all emulated targets:
	- Patch editor
	- Rhythm set editor
	- Performance editor
	- GM part editor
	- Multitimbral editor
	- HDD, memory card, expansion, sample CD and floppy management
	- SysEx import/export
- Configurable profiles for each synth featuring:
	- All wave expansion boards can be populated (SR-JV80, SRX)
	- SIMM memory expansion
	- SCSI devices (CD-ROM, hard disk drives)
	- Floppy disk images
	- Memory card images
	- Hard disk images in VHD format
	- CD-ROM images in ISO and BIN/CUE format
- Sampling and audio effects:
	- Sampling from sound card or CDDA output (S-700 series only)
	- Audio effects from sound card or CDDA output (SD-90)
- MIDI player supporting Standard MIDI Files and Recomposer formats
- Savestates

## Building

```
git submodule update --init --recursive
cmake -S . -B build
cmake --build build
```

For build options, library usage and tool usage see `docs/advanced.md`.

The player and the plugin draw with OpenGL, in an X11 window on Linux; the player's file dialogs need D-Bus.

## Credits

Created by superctr 2026.

Thanks to:

- [giulioz](https://theusualsuspects.io/) for reverse engineering the XP and LSP chips, and for help with the XV, SP, MEQ and TVF chips.
- [nukeykt](https://github.com/nukeykt/) for reverse engineering the GP (SC-55 sound chip)
- [kode54](https://github.com/TabulaSonora) for reverse engineering Sound Canvas VA and its synth engine which was used as a reference for the initial XP implementation.
- omni for making 01/W hardware recordings
- R. Belmont, AJR, Olivier Galibert, Juergen Buchmueller and David Haywood for MAME's H8/500, SH-2 and MCS-96 cores, the oracles the H8/500, SH-2 and 80C196KB cores were fuzz-tested against.
- Jesus Ramos for MAME's SH7709S, whose cycle counts the SH-3 core takes.

### Disclaimers

This project is not affiliated with Roland Corporation or Korg Corporation.

AI disclosure: Anthropic's Claude models were used in this project.
