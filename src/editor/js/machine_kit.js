// What a machine's description and its family hold where they say nothing of their own.
//
// A machine is its description (machines/<model>/machine.js, listed in machines/index.js) and its family
// (machine.family: its own or its family's, families/<family>/).  The members below are documented as the shared code
// reads them: who asks, what the answer is, and what holds where a machine gives none.  (Members not listed here are
// still documented beside their readers; they come here as they are settled.)
//
// The entry
//   runs         store.js, context.js: how a request is cut: 'stretch' (as far as the map's next gap), 'param' (one
//                parameter a request); default null, a block whole.  Not a pace: it says what a request covers.
//   pace         context.js, syx.js: how fast the unit is spoken to, { gap, settle, after, between, cable }: gap the ms an
//                answer may pause between its messages before it counts as ended (midi.gap; default 120), settle the
//                ms the unit takes nothing in after an answer, waited before a write that follows a read (default
//                none), after the ms after an answer in which the unit holds a data set it is sent, and the most it
//                holds one: a request behind held data sets is waited for so much longer (midi.after; default
//                none), between the ms from one data set to the next for a unit that loses those that come one
//                upon another, a request waiting as long after the last (midi.between; default none),
//                cable true where messages are sent no faster than the cable carries them (default false:
//                20 ms between messages, 40 after a long one).
//   nameBytes    library.js, tonekit.js, tone pages: { kind: n }, the bytes a slot's name read takes for a kind of
//                sound (more than the name where something read with it, a category, follows it).  Required of a
//                machine with LIBRARY's slots.
//   nameLen      context.js into store.nameLen: the characters of a name in the map's name parameters; default 12.
//                Not nameBytes: one is the name's own length, the other how much a read of it takes.
//   nameFile     context.js into ctx.nameFile: maps/names/<nameFile>.json, the names the machine's sounds and
//                presets go by; default none.
//   afx          context.js into ctx.afx: maps/<afx>.json, an audio mixer's effect types; default none.
//   words        pagekit.js word(): { the editor's text: the machine's }, its own words for what the pages name;
//                default none, the editor's text as it is.
//   keys         keys.js: the default keys.conf lines of the machine's own section; undefined where a keys.conf
//                may not name the model (a warning), '' where it may but the machine has no defaults.
//   underBrush   panel.js: the Sound Brush sits on the machine's panel; default false.
//   fieldCursor  panel.js: the monitor's firmware has a field cursor the pointer aims and the wheel's detents work
//                (INC, DEC); default false, the wheel the VALUE dial.
//   crtOption    panel.js: the option board the machine's CRT needs, named where it has no picture; default none.
//   remote       monitor.js (MONITOR): { keys: [[columns, [[label, code]...]]...], press(ctx, code) }, a remote
//                the machine takes over MIDI; default none.
//   cdPlayer     media.js: no drive of its own, a CD player wired to its digital input; default false.
//   running      machines/index.js machineOf: () the part of the description that depends on what the machine runs
//                now, laid over it as the editor starts (a program of several in its flash or on a card); default none.
//   software     software.js (LIBRARY › Software): 'programs' (a program in its flash or from a card) or 'disks'
//                (the system disks it boots); default none, no Software page.
//   dataSetsInPlace
//                media.js: a file's Data Sets go to the places they name in the loaded memory, no sound chosen a
//                place; default false.
//   systemDisk   machine.js (MACHINE): it boots a system disk from its floppy drive; default false.
//   simm         machine.js: { sizes: [MB], socket(i) -> its name, hint }; default sockets A to C, 0 to 64 MB.
//   romKits      machine.js: { program ROM version: the kit it is }; default none.
//   controller   machine.js: { names: [the Controller's settings], atPowerOn: the board's own device where the
//                device is the one chosen at power-on, kept in the profile }; default the host's, its usual names.
//   media        machine.js (NEW…): { disk, floppy }, each { sizes, format: the machine's menu that formats a
//                blank one, formatted: [{ label, word, what, name }] what the host makes formatted }; defaults
//                100 MB to 2 GB disks, 1.44 MB and 720 KB floppies, blank only.
//   txEditName   machine.js: the unit's own name for its panel-edits switch; default none.
//   strip        panel.js: the compact strip, a description drawn by stripkit.js (stripOf: its face's finish, glass,
//                room and keys); default none, the compact view the glass and a MIDI lamp.
//   write        shell.js: WRITE… where nothing edited goes into a USER slot, { title, target, of(ctx) }: the dialog's
//                target (write.js: 'file', 'project') and of(ctx) its description there; { off } where the unit saves from its
//                own screen alone (why WRITE… is greyed).  Default none: WRITE… stores what is edited in a USER slot,
//                chosen in the list of them (write.js's slots, as kinds and banks describe them).  A page's own bar's
//                write, or a project's (machine.project), comes before either.
//
// describe(model) (below) is a model's entry for code handed a model rather than ctx: the panel, MACHINE's draft.
//
// The family
//   soundMode    unit.js, context.js: { tab: value } of the system's sound mode parameter (machine.names.soundMode)
//                for each sound tab; null where the unit's mode is no parameter (default).  The tab hooks below that
//                take a value are asked only where it is set.
//   tabFor       unit.js (followUnit), a family's own follow and enter: (ctx, v) the sound tab of the unit's mode,
//                from the sound mode's value v where soundMode is set, else from what the family read (ctx, the mode
//                kept in ctx.state); no default, asked only where soundMode is set or by the family itself.
//   select, wake, entered, keeps
//                unit.js: the unit put in a tab's mode by the sound mode parameter; select (ctx, tab, v) true where it
//                chose a sound for the tab; wake (ctx, tab) true where it woke the unit from a GM mode; defaults
//                false (noModes).
//   enter, follow, readMode, modeLabel, editing
//                unit.js, shell.js: the same job for a unit whose mode is not a parameter, done its own way: enter
//                (ctx, tab) puts it there, follow (ctx) takes the tab of the mode it is in, readMode (ctx) asks it.
//                Default none: the parameter's way above, or no mode at all.  Two ways, not one hook set: the first
//                is a parameter the shell sets, the second a family's own messages.
//   follows      context.js into store.follows: (ctx, at, param, value, old) [[param, value], ...] what an edit brings
//                with it, kept as one step to undo (an effect type's values, a range's other end); default none.
//
// ctx.own (context.js, empty): what a machine's or family's own code keeps for the session, each under a key of its
// own; the shell reads none of it.
//
// Layout options
// A machine tunes how its pages look by what its descriptions declare, never by layout code of its own: the kits
// (tonepage.js, toneblocks.js, palette.js, soundpages.js, parts.js, fxpage.js) read the options and lay the page out
// the same way for every machine.  An option is added to a kit when a machine needs it, documented beside the kit's
// other members, and works for any machine.  Those there are:
//   layout       the entry's, by page (layoutOf(machine, page) below): { patch: { ranks }, key: { ranks, density },
//                tone: { cols } }.  ranks { group: rank }: the own pages' groups by how seldom the factory presets
//                change them (toneblocks.js rank(g, name)); a ranked group goes behind its section's button or tabs,
//                the highest first, where the page would not fit the pane.  key.density 'small': a rhythm key's
//                blocks with an envelope on smaller knobs, curves and graphs and their pictures lower (toneblocks.js
//                k.fit), so that they fit under the key strip.  tone.cols: the columns a tone page's and a rhythm
//                key's groups take beside their pictures, or 'fit' (tonepage.js cols; default ten)
//   lines        a tone page's block's, an own page's section form's: its groups as placed, a line an array of them;
//                every line ends flush (tonepage.js fillGroups).  side: groups at the lines' right, as tall as they
//                are; a group's wide: the same in another form
//   a group's items  { node, cols, h }: a control's columns and height (tonekit.js kit's K, T, W (cols: its
//                choices' columns), L (w: its list's width), V, A, CV, SW); grows(node, cols, h) a picture among the
//                groups that takes what its line gains, graph(cols, h, make) one drawn for so many columns; column(g, h)
//                a group's controls one over another
//   cols         a tone page's block's: the columns its groups take beside its picture (default ten)
//   picture      a tone page's block's: { min, low, tall, wrap, env, under, underH }, its least and greatest
//                heights, an envelope's place kept from block to block; an own page's section's: { w, h, least,
//                grow }, its size, its least width beside the groups in a row, how much larger it may grow
//   foot         a tone page's block's: a node at the foot of its groups' column
//   rows, narrow ownPage's: the sections side by side as a wide pane has them, and as a narrower one stacks them
//   flush        ownPage's: a row of one section as wide as the others
//   top          ownPage's: it stands over other things in the pane, as high as its sections
//   forms        an own page's section's: the ways its groups may be placed; in a row with others the one leaving
//                least room empty is taken, alone the lowest, beside a picture the one as tall as its frame
//   tabs         an own page's section's: tabs of its own in its bar
//   rank         a group's (or by layout.ranks above): lower first
//   own, narrow, master  fewOwn's (tonekit.js): an item's own page of few values, its lines wide and narrow, MASTER
//                beside it
//   fold, tall   PALETTE's: the row a section shows folded; a row as tall as a row of faders
//   letters, held, keyMovers, keySwitch, keyName, keyWaves, paletteRanges, envelope, lfoLead, lfoTiming, wave,
//   chips, control.count, .by, .widths, .to, .kind
//                a tone description's (toneblocks.js, its header): the tones' names, their switches and ranges (with
//                fades) kept in a leaf of the patch's, a rhythm key with LFOs and controllers, a key without a switch
//                or with a name, a key of several waves sharing its other blocks (keyPalette its PALETTE's
//                rows), the blocks whose PALETTE shows the ranges, envelopes by their own segments or by what
//                a leaf has, an LFO's names' lead, its delay and fade kept otherwise, a tone's waves (left and right,
//                named while it is on), row 2's chips after the patch's, the controllers' number, when one is on,
//                their groups' widths, the blocks their destinations reach, and a patch's matrix control in their
//                place; patch(…, multi) a patch whose tones play no part, its own page under a key of its own
//   perf.mixer   soundpages.js': a mixer strip's controls ({ pair }, { knob }, { list, labels, follow, off }); perf.cols
//                the parts table's columns and their widths; perf.body an open row's boxes, or perf.tabs its tabs;
//                perf.sections the area's own sections; perf.pages, patch.pages, rhythm.pages a tab's own pages beside
//                the shared ones, shown where present; patch.multi with multiPages and strip, a patch whose tones play
//                no part; rhythm.waves, a key of several waves (soundpages.js, its header)
//   chain, under, below, breaks, frames, links, slim, w
//                fxpage.js': the effects page's columns and rows, a block set under another's column, a card's
//                width and thinness

// The machines' descriptions as machines/index.js lists them, for code handed a model rather than ctx (the panel, MACHINE's
// draft): describe(model) is its entry, {} for a model the editor does not know.  (Here, and not in machines/index.js, so
// that the shell's modules need not import the machines' pages.)
let known = {};
export const knownMachines = (all) => { known = all; };
export const describe = (model) => known[model] || {};
export const knownModels = () => Object.keys(known);

// a machine's layout options for a page (above: layout), {} where it gives none
export const layoutOf = (machine, page) => (machine.layout || {})[page] || {};

// the family of a unit with no sound modes to follow: the tabs do not change what the unit plays, no part plays a
// rhythm set by its bank select, and the unit reports no slot
export const noModes = {
	soundMode: null,
	async wake() { return false; },
	select: () => false,
	rhythmPart: () => null,
	playsRhythm: () => false,
	reportsSlot: false,
};

// the family of a unit without pages of its own yet: the panel, LIBRARY's MEDIA pages (library.js) and MACHINE, the
// unit reached through its keys and its MIDI
export const fx = {
	id: 'fx',
	...noModes,
	tabFor: () => 'MACHINE',
	partKinds: () => [],
	channel: () => 0,
	async connect() { return false; },
};

// the description such a unit's starts from: the panel, LIBRARY's MEDIA pages and MACHINE, no address map yet
export const FX = { family: fx, map: null, modes: ['LIBRARY', 'MACHINE'], sounds: {}, strip: null, tables: null, gs: null, system: false,
	device: 0, systemControls: [], names: {}, mameNvram: false, compact: false };
