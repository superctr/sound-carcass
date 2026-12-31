# scemu advanced usage

## Build options

Options:
- `-DSCEMU_BUILD_TOOLS=OFF` builds the library and the plugin alone;
- `-DSCEMU_BUILD_PLUGIN=OFF` leaves the plugin out;
- `-DSCEMU_EXTERNAL_EXEC_ALLOCATOR=ON` leaves executable memory to the integrator (see `scemu_config_t` in `src/scemu/scemu.h`).


## Using the library

`src/scemu/scemu.h` is the whole interface.  Create a machine by its model's name from the ROM images, boot it, feed
it MIDI bytes and render frames at the machine's own rate, which `scemu_sample_rate` reports:

```c
scemu_t *m = scemu_create("sc88pro", &roms, NULL);
scemu_boot(m);
if (scemu_memory_damaged(m))      /* a blank battery memory: the first power-on, then the factory reset */
	scemu_factory_reset(m);
scemu_midi_write(m, 0, bytes, count, 0);
int32_t *out[SCEMU_MAX_OUTPUTS] = { output1, output2 };
scemu_render(m, out, frames);
```

`scemu_factory_reset` on the 03R/W needs no file: it clears the memory and runs the program's test mode to its end,
which puts the factory sounds back (some 30 s of the machine's time, the tests on its display).

`scemu_models` lists the models, and marks the ones the library was built with as emulated.  Panel keys, lamps, knobs and the display are exposed for a front end; the machine
state, the battery-backed memory and the cards can be saved and restored.

The outputs are the D/A converters' words.  Where the library has a model of a machine's analog output stage (the
JD-990, the JV-880, the JV-1080, the Sound Canvases, the XV racks, the SD-80, the Fantom, the Korg racks, the S-7xx samplers, and the
S-770, S-750 and S-760 with their input side as well), `scemu_set_analog` puts it after them: the hold, the
filters and whatever the stage distorts, at the same rate and level; on the Korg racks at twice the rate (62.5 kHz),
and on the SC-88, SC-88VL, SC-88Pro, JV-1080 and JV-2080 too (64 kHz), so that the converter's images above half its
rate are in the sound as the jacks have them, `scemu_sample_rate` saying so and a host converting from it (and giving
the INPUT jacks' sound at it).  A model's `scemu_model_info` names the variants
of its stage, and `scemu-cli --analog[=VARIANT]` renders with it.  In the library and `scemu-cli` it is off unless
asked for.  The player and the plugin have it on: in `scgui` it is switched on MACHINE → Hardware (ANALOG OUTPUT, with
the variant beside it where a machine has more than one) or from the VOLUME knob's menu (a right click), and kept in
the profile (`analog = no`, `analog_variant = NAME`); `scgui --no-analog` leaves it out whatever a profile says.  In
the plugin it is the parameter Analog output stage, with Analog output variant where there is a choice.

The analog input pairs have jacks, and the jacks' switch contacts change what a pair carries when a jack is empty.
`scemu_input_jacks` lists a model's (also its info's `input_jacks`): each with its name, its key as the panel maps
name the socket (`in-l`, `in-r` on a rear panel, `input-l`, `mic-guitar` on a front one), its pair and channel, and
`normal`, the jack whose signal its channel carries while it is empty.  `scemu_set_input_plugs` takes which have a
plug in, a bit a jack; every jack has one as a machine starts, so a host that never calls it hears the pairs as
before.  The host gives a plugged jack's signal on its channel of the pair, as it always has, and the contacts make
the rest, ahead of every stage of the circuit:

| Machines | An empty jack |
|---|---|
| S-760, S-770, S-750, SD-90 LINE IN | its channel silent (grounded, or on its stage's resistor; on the S-770 the rear XLR's, not modelled) |
| SD-90 MIC/GUITAR | silence |

A host that routes a mono source to a pair plugs the pair's left jack alone, and an empty pair is no plug at all.
Which jacks have a plug is the host's fact: no state holds it, and a reset or a load leaves it as set.

The analog output pairs have jacks too, `scemu_output_jacks` (the info's `output_jacks`), in the same form and with
the same keys as the rear panel maps name the sockets (`out-a-l`, `mix-r`, `out-1-l`, `out-stereo-l`), and
`scemu_set_output_plugs` says which have a plug in; every one has as a machine starts, and the pairs are as they
always were.  An output jack's `normal` is the jack whose channel its plug also carries while that jack is empty: on
most of these machines an empty jack's switch contact joins the pair's two output tails at the other jack's tip, so
that a lone plug in OUTPUT L (MONO) carries the mono sum, each channel at the jack's `level`, a little over a half
(the two tails' resistors sharing one load).  The sum is at the jacks, after the analog output stage when it is on,
of the D/A's words when it is off; an empty jack's channel is silent, and with both of a pair's jacks empty the pair
is.

| Machines | A lone plug in L | A lone plug in R |
|---|---|---|
| JV-880 MAIN, JV-1080, JV-2080, JD-990, SD-80, XV-5080 and XV-3080 OUTPUT A, SP-700 A, S-770, S-750 and S-760 STEREO OUT (1) | the sum | the sum: the jacks are cross-wired |
| Fantom OUTPUT A (MIX) | the sum | R alone: only R's contact is wired |
| the other pairs: the Sound Canvases and the SD-90 (pin jacks), the XV's B-D, the DIRECT OUTs, the M1R, the 01R/W | L alone | R alone |

`scemu-cli --plug` names jacks of either kind and leaves the rest of that kind empty (`--plug in:in-l`,
`--plug out:mix-l`; `in:none` or `none` every input jack empty, `out:none` every output jack; a direction not named stays plugged).

A program that embeds the library may take what the front ends share in `src/host` (the library `scemu_host`) too.
`host/digital.h` is a digital input's receiver (`scemu_digital_in_open`): it takes the signal on the cable at its own
rate and hands the pair's frames to `scemu_process` at the machine's, and declares the signal to the machine in
place of `scemu_set_digital_input`.  A digital link is not resampled on its way: where the machine runs at the
signal's rate (its own, or the S-7xx's while they sample, which take their clock from the input) the frames pass as
they come, bit for bit; where the receiver takes a rate that is not its clock's, the unit has a rate converter, and
the device converts, with libsamplerate standing in for the unit's own.  It holds the signal a fixed lead ahead of
the machine (`scemu_digital_in_lead`, some 128 to 300 frames), primed with silence when the signal starts, so that a
writer that writes a span's frames before the reads that hear them never runs it short; reads of a single frame are
cheap.  `scemu_digital_out` tells the rate a digital output's frames are at.  It allocates and frees in
`scemu_digital_in_open` and `scemu_digital_in_close` alone; the calls between, the signal's declaration among them,
take nothing.

## Tools

`scgui` is the player: the machine's front panel and its editor in one window, played from the computer's MIDI
ports and keyboard, with a playlist of MIDI files in a second window.  Its settings and profiles are kept in
`~/.config/scemu/`; its keys are in [docs/keybindings.md](docs/keybindings.md).

The playlist also plays Recomposer songs (`.RCP`, `.R36`, `.G36`, `.MCP`), converted in memory as they are about to
play by [rcm2smf](https://github.com/shingo45endo/rcm2smf); the control files a song names (`.GSD`, `.CM6`, `.MTD`)
are looked for beside it.  A song's menu saves it as a MIDI file.  How many times a loop plays is set on MACHINE →
MIDI (twice by default): a loop a Recomposer song repeats for ever, or the one between a MIDI file's `loopStart` and
`loopEnd` markers.

The playlist's settings (its ⋯ panel) are kept in the profile: the message sent before each song (`reset`) and, on
the Sound Canvases and the 03R/W, the instrument map (`map`).  A Sound Canvas's map is the unit's own, every part
forced onto it (`native` leaves the song's choice).  The 03R/W's is bank G (`gm`, its default): once a GM System On
has gone to it (choose GM System On before each song, or the song's own), the song's bank selects are left out and
each program change is put on bank G, G01-G128, the drum parts (channel 10, and one a GS rhythm part assignment
makes) on G129, so that a GM or GS song's bank A, variation and CM-64 selections do not take its tracks off the GM
programs; `native` sends the song's bank selects as they are.

The editor edits the sound in the unit's edit buffer, as the unit's own EDIT does, so a sound chosen on the unit's
panel (its dial, a MODE button) replaces unwritten edits there.  Until the editor reads the unit again it still has
them: the refresh button then offers RECOVER, which sends them back.  Once a page has read the other sound, they are
gone.

`scemu-cli <romdir> <out.wav> --model MODEL [--midi file.mid|file.rcp] [--seconds N] ...` boots a machine (or loads a saved
state) and renders a song to a WAV file; `scemu-cli` alone lists its options.  It is mainly used for debugging.

`scemu.clap` is the emulator as a CLAP instrument, one per model, for a DAW.  See [docs/plugin.md](docs/plugin.md).


