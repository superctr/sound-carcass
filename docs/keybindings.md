# Default keybindings

These are only active if a text or editor input is not active: no text box has the keys, no dialog is open, and
for the arrow keys, no control was touched with the mouse since the panel was last used (that control takes them
while it shows its outline).  The editor's own keys come first: Ctrl+Z undo, Ctrl+Y and Ctrl+Shift+Z redo, Ctrl+S
write, Alt+Left and Alt+Right the page before and after, Ctrl+L the playlist's window (scgui's).  The note keys (zsxdcvgbhnjm from C3, q2w3er5t6y7u from
C4, moved by the keyboard's octave) play notes wherever no line below binds them, Shift or not.

The panel's SHIFT goes down with Shift and comes up with it, as the unit's own is held, so the unit shows what it
does while SHIFT is held: a key with no Shift line of its own plays under it (Shift+F1 is SHIFT and F1), and so does a
panel key clicked while Shift is held.  A key with a Shift line of its own (Shift+1) presses that panel key alone,
SHIFT let go first.  On the Fantom the bare Ctrl does the same with JUMP, the panel's other modifier (Ctrl+F1 is JUMP
and FAVORITE 1, a bank); the editor's own Ctrl keys stay its own.

## The mouse on the panel

- Left button: presses the key while it is held, under SHIFT (or the Fantom's JUMP) while Shift (Ctrl) is held.
- Right-click: queues the key; it goes down with the next key pressed and comes up after it.  A double right-click
  holds it down from now.  A right-click on a queued or held key lets it go.
- The right button while the left holds one half of a pair (DEC and INC, ◀ ▶, ▲ ▼): presses the other half, as the
  units speed a value up when both are held.  Holding + and pressing - on the computer does the same.
- Middle-click, or Ctrl and right-click: the combinations from the manuals that the key takes part in, in a menu at
  the pointer; choosing one plays it out (held while switching on: through the standby key, or the power switch).

The keypad's + and - work as + and -, and = (the key + shares on many keyboards) as +.


## Shared (scemu)

Ctrl+E:      Enter Patch mode
Ctrl+R:      Enter Rhythm mode
Ctrl+P:      Enter Performance mode
Ctrl+G:      Enter GM mode

Space:       Preview

Up:          Up
Down:        Down
Left:        Left
Right:       Right
+:           Inc
-:           Dec

The shared keys press a model's own panel key where it has one, and nothing where it has none: the JV-880 has no
GM mode and one PATCH/PERFORM key (Ctrl+P), and the JV-1080's GM mode is SHIFT+PERFORM.  The JV-880, SD-80 and
SC-880 have no INC and DEC: + and - turn their VALUE dial.

### JV-880

+:           Increment Data (the DATA dial a step)
-:           Decrement Data
Left:        Cursor <
Right:       Cursor >
Shift:       Tone Select

Shift+1:     Edit

Escape:      System
Ctrl+U:      Utility

F1:          Tone Switch 1/MUTE
F2:          Tone Switch 2/MONITOR
F3:          Tone Switch 3/INFO/COMPARE
F4 or Enter: Tone Switch 4/ENTER

### JV-1080

F1:          Tone Switch 1
F2:          Tone Switch 2
F3:          Tone Switch 3
F4:          Tone Switch 4
F5:          Tone Select 1
F6:          Tone Select 2
F7:          Tone Select 3
F8:          Tone Select 4

Backspace:   Exit

Shift:       Shift
Enter:       Enter
Ctrl+F:      Effects On/Off

Escape:      System (Ctrl+S performs Write in the editor)
Ctrl+U:      Utility
Ctrl+D:      Toggle part 1-8/9-16

Shift+1:     Palette
Shift+2:     Parameter

Shift+A:     Bank A
Shift+B:     Bank B
Shift+C:     Bank C
Shift+D:     Bank D

Shift+U:     Select User bank (USER/CARD)
Shift+K:     Select Card bank (USER/CARD, then Bank C or D)
Shift+P:     Select Preset bank
Shift+X:     Select Exp bank

### XV-3080

F1:          Parameter 1
F2:          Parameter 2
F3:          Parameter 3
F4:          Parameter 4
F5:          Parameter 5
F6:          Parameter 6
F7:          Parameter 7
F8:          Parameter 8

Backspace:   Exit

Shift:       Shift
Enter:       Enter
Shift+Z:     Undo  (Ctrl+Z performs Undo in the editor)
Ctrl+F:      Effects On/Off

Escape:      System (Ctrl+S performs Write in the editor)
Ctrl+U:      Utility

Shift+U:     Select User bank
Shift+K:     Select Card bank
Shift+P:     Select Preset bank
Shift+X:     Select Exp bank

Shift+1:     Palette (the XV-3080 has no PARAMETER key)

Shift+A:     Bank A
Shift+B:     Bank B
Shift+C:     Bank C
Shift+D:     Bank D
Shift+E:     Bank E
Shift+F:     Bank F
Shift+G:     Bank G
Shift+H:     Bank H

Shift+Comma:  Sound List
Shift+Period: Patch Finder

Shift+R:     RX
Shift+S:     Part Select

### XV-5080

F1:          F1
F2:          F2
F3:          F3
F4:          F4
F5:          F5
F6:          F6

Backspace:   Exit

Shift:       Shift
Shift+Z:     Undo  (Ctrl+Z performs Undo in the editor)
Ctrl+D:      Disk
Ctrl+F:      Effects On/Off

Escape:      System/Utility (Ctrl+S performs Write in the editor)

Shift+U:     Select User bank
Shift+K:     Select Card bank
Shift+P:     Select Preset bank
Shift+X:     Select Exp bank

Shift+1:     Tone Switch 1
Shift+2:     Tone Switch 2
Shift+3:     Tone Switch 3
Shift+4:     Tone Switch 4
Shift+5:     Tone Select 1
Shift+6:     Tone Select 2
Shift+7:     Tone Select 3
Shift+8:     Tone Select 4

Shift+A:     Bank A
Shift+B:     Bank B
Shift+C:     Bank C
Shift+D:     Bank D
Shift+E:     Bank E
Shift+F:     Bank F
Shift+G:     Bank G
Shift+H:     Bank H

Shift+Comma:  Sound List
Shift+Period: Patch Finder

Shift+R:     RX
Shift+S:     Part Select

### Fantom

F1 to F8:    Favorite 1 to 8 (the keys under the screen)
Enter:       Favorite 8
Tab:         Menu

Backspace:   Exit
Escape:      Mode
Space:       Stop/Play

Shift:       Shift
Ctrl:        Jump (Ctrl+F1 to F8: Jump and a favorite key)
Ctrl+R:      Rhythm
Shift+M:     Mode
Shift+L:     List
Shift+J:     Jump
Shift+A:     Arpeggio
Shift+R:     Rhythm
Shift+D:     D Beam
Shift+1 to 4: Realtime Control 1 to 4


## Changing them

MACHINE › Keys lists the running model's bindings: each one's panel key chosen from a list, a changed one put back
to its default, and a new one added by pressing it.  It writes `keys.conf` beside scgui's settings
(`~/.config/scemu/keys.conf`, or under `$XDG_CONFIG_HOME/scemu/`) at once, in the model's own section, and the panel
takes it from the next key pressed.  Keys held together and the `[all]` section are the file's to write by hand; the
page leaves those lines, the comments and the other sections as they were, but a line it changes loses its comment.
A bad line is reported on stderr and the rest still read.

```
# a section: all, or a model (jv880, xv5080, s760, sd90, sc8850 ...: panel/<model>.json's), whose lines win over all's
[all]
ctrl+e = patch

[xv5080]
f12 = utility            # a key, ctrl, alt and shift before it, = the panel key it presses while held
ctrl+g = shift+perform   # panel keys held together, in that order
plus = dial+             # the VALUE dial a step clockwise (dial- back), again as the key repeats
ctrl+d = none            # nothing
shift = shift            # the panel key the bare Shift holds (ctrl = the bare Ctrl's)
```

Keys go by their names on an unshifted keyboard: `a` to `z`, `0` to `9`, `f1` to `f12`, `up`, `down`, `left`,
`right`, `enter`, `escape`, `backspace`, `tab`, `space`, `plus`, `minus`, `equals`, `comma`, `period`, `slash`,
`shift`, `ctrl`.  The panel keys go by the names in `src/editor/panel/<model>.json`, and also `preview` (the VOLUME knob's
push), `value` (the VALUE dial's push: the XVs' sound list), `enter`, `tone-select` and `edit` (the JV-880's).

The defaults are in `src/editor/js/keys.js`, in the same form.


## The playlist's window

scgui's playlist has keys of its own: Space plays, pauses and plays on; Enter plays the selected row, Delete takes it
off the list, the Up and Down arrows select; Ctrl+O adds files.  A double-click plays a row, a drag moves it, and the
right button opens its menu (play, show in its folder, remove).  While the Sound Brush runs the list, the
transport is its SONG ◀ ▶, PLAY or PAUSE, and STOP.
