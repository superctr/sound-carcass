// Everything the editor takes from where it runs, behind one object: the options it was started with, its data
// files, the MIDI ports, storage, the dialogs, files in and out, timers, the emulated unit's glass, its memory and
// a ROM image beside it.  The modules reach the browser (or scemu's host) only through `platform`; web.js
// installs the browser's, before anything else runs.
//
//   options                         the start options, by name (the page's query on the web)
//   load(path, as)                  a data file as 'json', 'text' or 'bytes', or null: maps/<model>.json, run/…
//   storage.get(key)                a stored value, or null; storage.set(key, value) keeps one (failures dropped)
//   midi.init()                     the MIDI access, or throws why there is none
//   midi.ports()                    { inputs, outputs }, each port { id, name }; midi.onChange when they change
//   midi.input(id, receive)         an input opened, its messages to receive(bytes, port): { close() }; port the
//                                   unit's output they came on where the host tells (scgui: 0 MIDI OUT, 1 to 3 a
//                                   USB port group's)
//   midi.output(id)                 an output opened: { send(bytes, port) }, port the unit's MIDI IN A (0) to D
//                                   where the host reaches them (reach), else ignored; false where it took nothing
//   midi.reach                      the unit's MIDI INs the host reaches (scgui's 4); 1 without
//   midi.routing                    where the unit's own MIDI ports are the host's to tie (scgui): get() the
//                                   devices and those tied, { inputs, outputs, a, b, out } by name; tie(which, name)
//                                   ties MIDI IN A ('a'), B ('b') or OUT ('out') to a device, '' none.  Then the
//                                   editor's own port to the unit is the host's and not chosen
//   midi.fixed                      true where the host routes the MIDI itself (a plugin): no port is chosen, only
//                                   the device ID
//   midi.listen(receive)            what the unit's inputs get from elsewhere (a sequencer), each message to
//                                   receive(bytes, port), port 0 MIDI IN A to 3 D, where the host can tell
//   confirm(text)                   a yes or no from the user, as a promise
//   saveFile(name, bytes)           bytes out to a file the user keeps: its path (true where none is told), null where
//                                   none was chosen, false where it was not written
//   openFile(accept)                a file the user chooses: { name, bytes }, or null
//   readPath(path), writePath(path, bytes)  a file by its path read whole (bytes, or null) and written whole (whether
//                                   it was), where the host reaches files by path (scgui), else absent
//   browse(o)                       the desktop's file dialog (scemu's window), else null: o.kind 'open', 'save' or
//                                   'folder', o.title, o.start (a path to start from), o.name (a save's), o.filters
//                                   ([name, 'ext,ext'] pairs); a promise of the path chosen, or null
//   timer(fn, ms) / cancel(t)       a call later, and its cancelling; sleep(ms) a promise that waits
//   now()                           milliseconds, for spacing and merging edits
//   drawn()                         whether the document is drawn (a window), else laid out alone (a scenario's run)
//   glass()                         the emulated unit's display: { width, height, frame(pitch, clear) }, its size in
//                                   dots and its frame drawn at `pitch` pixels a dot pitch where the host draws it so
//                                   (else a pixel a dot), its dots alone over a clear glass where `clear` and the host
//                                   can, { width, height, rgba }, or null where it is as it was; or null
//   panel                           the emulated unit's panel, where the host plays it (scgui), else null:
//                                   key(name, down) a key pressed or let go, by the names of panel/<model>.json;
//                                   dial(steps) the VALUE dial turned; knob(n, steps) encoder n beside the glass
//                                   turned (the SD-90's V1-V3); keys(timeline) keys pressed and let go on the
//                                   machine's clock ([ms, name, 1|0]); power(on, hold, timeline, tab) the power switch, on
//                                   with keys held through the boot and a timeline from its end, the machine made
//                                   again where its profile has changed (the editor then starting on tab, MACHINE or
//                                   LIBRARY, else on its mode); combos() the panel's
//                                   button combinations; lamps() { lamps, display, marks, power }: the lamp drives (bit n is the map's
//                                   led n), or null; volume(v) the VOLUME knob set (0-127) and its value, v null to read;
//                                   analog(on) the analog output stage's model ({ on, variant, variants, forced_off },
//                                   null on a machine without one), switched where on is given; analogVariant(name) puts it at
//                                   one of its variants;
//   resizeWindow(w, h)              the window asked to take that size (scgui's), or null where the page cannot
//   unit                            what the emulated unit tells beside MIDI, by name, where the host runs it,
//                                   else absent.  modes: whether it tells the unit's sound mode.  param(name) a
//                                   fact of its state, read where the emulator knows the firmware, else null:
//                                   'play-mode' the sound mode ('patch', 'performance', 'rhythm', 'gm',
//                                   'multitimbre'); 'patch-number', 'performance-number' and 'rhythm-number' the
//                                   sound it is on where the unit reports none over MIDI (from 0); 'omni' and
//                                   'receive-channel' where they are in no block the unit answers for.
//                                   region(name, offset, count) a promise of a named part of its memory ('edit' an
//                                   effects unit's edit program, 'user-programs', 'user-patches', 'preset-patches'):
//                                   { size, base, fixed, bytes }, the whole region's size, what the unit's own
//                                   pointers call its first byte, whether its size is a layout's, and as many of the
//                                   bytes asked for as it has there; null where it has no such region or its memory
//                                   is not as the host expects it
//   board(socket)                   what the board in a socket ('a'-'d' SR-JV80, 'e'-'h' SRX) lists, as the host reads
//                                   it through synthfs: a promise of { waves, number, short, banks: [{ tag, name,
//                                   kind, select, names, categories }] }, or null where none is known
//   machine(request)                the emulator's answer to a request of the MACHINE page's (text), or null where
//                                   the machine is not the editor's to change (scgui's: src/scgui/scgui.c)

export const platform = {};

export function install(impl) {
	Object.assign(platform, impl);
	platform.sleep = (ms) => new Promise((r) => platform.timer(r, ms));
}
