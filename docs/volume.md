# The volume

Every front end has the same VOLUME knob (`src/host/volume.h`): positions 0 to 127, the gain the position over 64.
At 0 the machine is silent, at 64 it plays at its own level (0 dB), and at the top it plays at twice that
(+5.95 dB), so the knob can lift a quiet song as well as cut a loud one.  A gain over one can clip.

## Where a machine starts

The machines in a family play the same sound at different levels.  A model far under the rest of its family has a
fixed gain after the knob, the JV-1080 6 dB and the SC-8850 3 dB, and each model starts at the knob position that
puts it level with its family.  scgui keeps the knob in the profile (`volume`, written once it is turned); a profile
without the key starts at its model's place.  The plugin's Volume parameter defaults to it.

Families are not set against each other: their sounds differ too much for one to be the other's reference.

| Family | Model | Sine, dBFS | Fixed gain | Position | Gain at the start |
|---|---|---|---|---|---|
| Sound Canvas | SC-55 | −21.67 | | 65 | +0.13 dB |
| | SC-55mkII | −21.37 | | 63 | −0.14 dB |
| | SC-88, SC-88VL | −21.60 | | 64 | 0 dB |
| | SC-88Pro, VE-GS Pro, SC-880 | −21.53 | | 64 | 0 dB |
| | SC-8820 | −22.38 | | 70 | +0.78 dB |
| | SC-8850 | −24.35 | +3.01 dB | 62 | +2.74 dB |
| JV-1080 and XV | XV-3080, XV-5080, Fantom | −23.21 | | 64 | 0 dB |
| | JV-1080 | −30.48 | +6.02 dB | 74 | +7.28 dB |
| Studio Canvas | SD-80, SD-90 | −23.35 | | 64 | 0 dB |
| JV-880 | JV-880 | −7.17 | | 64 | 0 dB |
| JD-990 | JD-990 | −26.28 | | 64 | 0 dB |
| S-7xx samplers | S-760, SP-700 | −9.14 | | 64 | 0 dB |
| | S-770, S-750 | −15.30 | +6.02 dB | 64 | +6.02 dB |

The JV-1080's own factory patches, sent to the XVs and the Fantom as JV-1080 patches, play a median 5.5 to 6.3 dB
louder there than on the JV-1080, so the gap holds beyond the sine.

## How it was measured

Each machine plays a sine on one part, at full level and velocity, with no reverb, chorus or insertion effect:

- **Sound Canvases**: a GS reset, then tone 081 variation 8 of the SC-55 map (bank select 8, CC32 1 for the SC-55
  map on the SC-88 and later, program 80).
- **JV-1080, XV-3080, XV-5080, Fantom**: PATCH mode, then a JV-1080 patch of one tone playing the internal sine wave
  (wave gain 0 dB, tone, patch and envelope levels 127, sends 0) sent to the temporary patch at `03 00 00 00`, which
  the XVs and the Fantom convert.
- **SD-80, SD-90**: Native On, then an SD-80 patch of the same kind sent to part 1's temporary patch.
- **JV-880**: PATCH mode, then a JV-880 patch of the same kind sent to the patch mode's temporary patch.
- **JD-990**: Patch mode, then the temporary patch set a parameter at a time to one tone (A alone in the layer) playing
  internal waveform 12, the sine: patch level and TVA level 100, the TVA's envelope at 100 from the start with no
  velocity sensitivity, the filter open, the EQ flat, and the effects switched off in the patch and in the system
  (chorus, delay, reverb and group A).  The level is the same with the filter as a high-pass at 0 and with the
  velocity sensitivity at its top.  Eight-note chords on five factory patches peak between 0.46 and 1.00 of full
  scale, so the machine has no fixed gain.
- **S-7xx samplers**: computed, not rendered, since they hold no wave of their own: a full-scale sine at the partial's
  top level (TVA `7FFF`), pan centre, through each board's word scales to its D/A, the S-760 at its power-on Digital
  Booster (−6 dB).  The S-770's D/A word is the MIX's 20 bits, its individual outputs 22/39 of the stereo pair as
  the analog stages are; its fixed gain is the one MAME's driver gives the pair.  A check: L-706-03 "Saxes Menu",
  the same five notes rendered in MAME on both, came out within 0.0-0.6 dB.  The SP-700 takes the S-760's
  scales; its level against the S-760 is not measured.

The note is C4 at velocity 127 with CC7 and CC11 at 127, held four seconds; the level is the RMS of both channels
over the held note, its first and last half second left out, at the knob's 64.  Every render was checked to be a
pure tone at the note's pitch.
