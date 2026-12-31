# The volume

Every front end has the same VOLUME knob (`src/host/volume.h`): positions 0 to 127, the gain the position over 64.
At 0 the machine is silent, at 64 it plays at its level (0 dB), and at the top it plays at twice that
(+5.95 dB), so the knob can lift a quiet song as well as cut a loud one.  A gain over one can clip.

## Where a machine starts

The machines in a family play the same sound at different levels, so a model has a fixed gain before the knob that puts it
level with its family, and every knob starts in the middle, at 64.  scgui keeps the knob in the profile (`volume`, written
once it is turned); a profile without the key, and the plugin's Volume parameter, start there.

Families are not set against each other: their sounds differ too much for one to be the other's reference.

| Family | Model | Sine, dBFS | Fixed gain |
|---|---|---|---|
| Sound Canvas | SC-55 | −21.67 | +0.13 dB |
| | SC-55mkII | −21.37 | −0.14 dB |
| | SC-88, SC-88VL | −21.60 | 0 dB |
| | SC-88Pro, VE-GS Pro, SC-880 | −21.53 | 0 dB |
| | SC-8820 | −22.38 | +0.78 dB |
| | SC-8850 | −24.35 | +2.74 dB |
| JV-1080 and XV | XV-3080, XV-5080, Fantom | −23.21 | 0 dB |
| | JV-1080 | −30.48 | +7.28 dB |
| Studio Canvas | SD-80, SD-90 | −23.35 | 0 dB |
| JV-880 | JV-880 | −7.17 | 0 dB |
| JD-990 | JD-990 | −26.28 | 0 dB |
| S-7xx samplers | S-760, SP-700 | −9.14 | 0 dB |
| | S-770, S-750 | −15.30 | +6.02 dB |
| Korg | M1R | −25.9 (programs' median, not a sine) | 0 dB |
| | 01R/W | −17.6 | −8.34 dB |
| | Wavestation A/D | −19.8 | −5.49 dB |
| | Wavestation SR | −19.5 | −5.75 dB |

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
- **M1R, 01R/W**: rendered, with the analog stage on: every second program of the first bank of the factory memory plays C3, C4, E4 and
  G4 at velocity 100, and the level is the mean square from 50 ms to 0.9 s after the notes, the median of the fifty.  At its own level the
  01R/W's factory songs reach full scale, so its fixed gain is a cut.
- **S-7xx samplers**: computed, not rendered, since they hold no wave of their own: a full-scale sine at the partial's
  top level (TVA `7FFF`), pan centre, through each board's word scales to its D/A, the S-760 at its power-on Digital
  Booster (−6 dB).  The S-770's D/A word is the MIX's 20 bits, its individual outputs 22/39 of the stereo pair as
  the analog stages are; its fixed gain is the one MAME's driver gives the pair.  A check: L-706-03 "Saxes Menu",
  the same five notes rendered in MAME on both, came out within 0.0-0.6 dB.  The SP-700 takes the S-760's
  scales; its level against the S-760 is not measured.
- **M1R, 01R/W**: rendered, with the analog stage on: every second program of the first bank of the factory memory plays C3, C4, E4 and
  G4 at velocity 100, and the level is the mean square from 50 ms to 0.9 s after the notes, the median of the fifty.  At its own level the
  01R/W's factory songs reach full scale, so its fixed gain is a cut.
- **Wavestation A/D, SR**: the same, on every performance of the bank a cold boot starts in (fifty: they have no factory memory to
  load), the A/D with its analog stage on, the SR on its words, from before it borrowed the A/D's stage (which moves a chord of its
  first performance by 0.1 dB).  Each is set level with the 01R/W as its gain leaves it,
  measured again the same way: −17.0 dBFS, so −25.3 after its cut.  Unscaled, the A/D's stage reaches 0.95 of full scale on these
  chords, the SR's words full scale on one of them.

The note is C4 at velocity 127 with CC7 and CC11 at 127, held four seconds; the level is the RMS of both channels
over the held note, its first and last half second left out, at the knob's 64.  Every render was checked to be a
pure tone at the note's pitch.
