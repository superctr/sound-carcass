# The plugin

`scemu.clap` is the emulator as a CLAP instrument, one per model: every emulated machine appears in the host's
instrument list as a plugin of its own (`net.superctr.sound-carcass.sc88pro`, `...xv5080` and so on), each running
its own firmware on its own emulated board, with the player's editor as its window.

## Installing

The build makes `scemu.clap` beside the other tools (`-DSCEMU_BUILD_PLUGIN=OFF` leaves it out).  Put it where the
host looks: `~/.clap/` or `/usr/lib/clap/` on Linux, `%COMMONPROGRAMFILES%\CLAP` on Windows.  A host that runs in a
sandbox (Flatpak) has to be allowed to see that folder and the ROMs.

The ROM sets are found as the player finds them (`roms.md`), from the player's settings (`~/.config/scemu/settings.conf`,
`%APPDATA%\scemu\settings.conf` on Windows), the `roms` folder beside them and `~/.mame/roms`; the MACHINE page's ROM SETS changes those settings for the
player and the plugin alike.  An instrument whose set is not there says so in its window and stays silent.

## What the host sees

- **The unit's outputs** as stereo ports, as many as its rear panel has, and the audio inputs of the SD-90 and the
  samplers as input ports: a sampler samples what the host gives its INPUT.
- **Its MIDI INs** as note ports taking MIDI (channel messages and sysex alike; CLAP note events become note on and
  off), and **its MIDI OUT** as a note port out: the answer to a data request, for instance, comes back as events.
  The input is paced at the cable's speed, as on the unit.
- **Parameters**: the volume (0 to 127, 64 the machine's own level, starting at its model's place:
  [the volume](volume.md)); the instrument map on the Sound Canvases (the song's own, or every part forced onto one
  map); active sensing on the MIDI OUT; the computer switch on USB, on the SD-80 and SD-90; the write protect of the
  DATA card, on the machines that take one; and Host MIDI, on the machines with more than one MIDI IN: `Every port`
  (the default) takes each note port's events to its MIDI IN, the first MIDI IN alone (`PART A only` on the SD-90)
  drops what the host sends on the others, for a host that plays one keyboard into every note port of an instrument.
- **State**: the project keeps the whole instrument: its settings (what a player's profile holds: the ROM set, the
  boards and cards, the parameters), the editor's view and storage, the battery memory, the card's contents and the
  whole machine.  A project reopens with the machine as it was saved; notes that were held are let go.  A state
  from another model is refused, and one that a later version cannot load boots from the saved memory instead.
  Expansion boards that have moved are found again by their contents.
- **Category**: the samplers (the S-7xx) as samplers, the rest as synthesizers.

The host may run at any rate; the plugin converts from the machine's own.  The machine loads when the host activates
the instrument or opens its window, and an offline render waits for it.

## Disks

On a sampler with a floppy drive, MACHINE's FLOPPY DISK sets the startup disk, the one in the drive as the machine
loads.  INSERT… there, and the drive on the panel (a click, or the right button for its menu), put a disk in the
running machine or take it out, as on the unit.  The images are files of the user's, which the machine writes in
place as the unit writes its disks: the project keeps their paths, not their contents.
It keeps the disk in the drive as well, so a project saved in the middle of a load reopens with that disk in the drive
and the load goes on.  What a sampler has loaded is in its memory, which the project keeps: a reopened sampler plays
without its disks.  A disk or CD whose file is gone leaves its drive empty, with a line in the host's log.

## The window

The window is the player's: the front panel and the editor's pages, worked the same way (`keybindings.md`).  It opens
at once and shows how far the machine has come while it loads.  The MACHINE page has the instrument's settings in
place of the player's profiles, with IMPORT PROFILE and EXPORT PROFILE to take a player's profile in or give one out;
the instrument's memory and cards are kept in the project, not in files.  There is no playlist and no audio page.
On Linux it is an X11 window, embedded in the host's; a Wayland host puts it through XWayland like any other
plugin's.

## Not there yet

A VST3 build.  The Windows build is made with mingw-w64 and renders under Wine as on Linux; its window has not been
tried.
