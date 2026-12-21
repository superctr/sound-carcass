// The shell: the mode bar, the navigation column, the panel above, the keyboard below, the MIDI ports in the
// status line, all a widget tree the renderer draws (view.js).  A page is rebuilt from the store whenever it
// changes shape; values update in place.  The mode tabs are the panel's mode buttons: choosing PATCH,
// PERFORMANCE, RHYTHM or GM puts the unit in that mode (unit.js).  A machine without an address map has MACHINE
// alone; one without a panel (headless, or its panel not drawn yet) has the editor always shown.

import { h, keyboard, wheels, nudge, hasKeys, keyTo, envView, filterView, live, signal, watchSignal } from './ui.js';
import { machinePage, panelMedia, switchingOn, switchedOn } from './machine.js';
import { mediaPages } from './media.js';
import { makePanel } from './panel.js';
import { keyCapture } from './keys.js';
import { libraryPage, currentSlot, currentSound, soundSlot, choose, writePicker, slotLabel, slotIn, recoverSound, busyPassing } from './library.js';
import { soundPicker } from './soundbrowser.js';
import { folders } from './libfiles.js';
import { writeDialog } from './write.js';
import { gmPage } from './gm.js';
import { gsDefaults, monitorReset } from './gs.js';
import { platform } from './platform.js';
import { readsMode, ramMode, ramSlot } from './direct.js';
import { view } from './view.js';
import { VIEW_KEY, LIBRARY_KEY } from './context.js';
import { singular, editing, channel, channelReads, unitMode, readSelection, readSystem, followHeard, followUnit } from './unit.js';
import { makePorts } from './ports.js';
import { modeName } from './pagekit.js';
import { framePage, sidebar } from './frame.js';
import { makeReach, watchListens } from './reach.js';
import { bufferKey, bufferOfLeaf, bufferInfo, bufferName, frontKeys, withParts } from './buffers.js';

const SHARED = { GM: gmPage, LIBRARY: libraryPage, MACHINE: machinePage };
// the parameters that choose a mode or a sound: the system's, a part's
const CHOICE = /^(Sound Mode|Panel mode|Performance number|Patch mode patch|.*Bank Select (MSB|LSB)|.*Program Number)/;

export async function startShell(ctx) {
	const { machine, model, opt, midi, store, state, channels, run, map } = ctx;
	const F = machine.family;
	// the machine's tabs: its own sound pages and the pages every machine shares
	const MODES = Object.fromEntries(machine.modes.map((m) => [m, (machine.sounds || {})[m] || SHARED[m]])
		.filter(([, page]) => !(page.absent && page.absent(ctx))));
	ctx.modes = MODES;
	// the tab at the start: the one the host names (MACHINE or LIBRARY, where the editor was on it when the machine was
	// switched or started again: opt.mode, below), else the page the machine starts on (machine.start: [mode, sub]),
	// else its first sound tab, which the unit's mode then takes the editor from (followRam, or the unit asked as it
	// connects)
	state.mode = Object.keys(MODES).find((m) => m !== 'LIBRARY' && m !== 'MACHINE') || (MODES.MACHINE ? 'MACHINE' : Object.keys(MODES)[0]);
	if (machine.start && MODES[machine.start[0]]) {
		state.mode = machine.start[0];
		if (machine.start[1])
			state.sub[state.mode] = machine.start[1];
	}
	// a link can open a page: ?mode=PERFORMANCE&sub=Mixer&panel=full
	if (opt.mode && MODES[opt.mode])
		state.mode = opt.mode;
	if (opt.sub)
		state.sub[state.mode] = opt.sub;
	// a panel to show: a headless machine has none, and a machine whose panel is not drawn yet neither
	const hasPanel = machine.panel !== false && !machine.headless;

	// what the shell shows besides the page, and the signals its parts follow: the mode bar, the navigation and the
	// glass (shown), the status line (said), the ports, the MIDI lamp, the panel
	const ui = { dirty: false, status: '', lamp: false, panel: 'full' };
	// the MIDI ports (ports.js), made once the shell's own parts are
	let ports = null;
	// the frame of the page shown (frame.js), where it has one
	let framed = null;
	// the tab the page was last drawn for, and what watches it change (ctx.watchMode)
	let drawnMode = null;
	const modeWatch = new Set();
	const shown = signal(), said = signal(), portsChanged = signal(), lamp = signal(), panelChanged = signal();
	// what an edit changes of the window around the page (UNDO, the name's mark, the glass): told once the sets of one
	// press are made, not after each (a solo sets every part's level)
	let shownSoon = false;
	const showSoon = () => {
		if (shownSoon)
			return;
		shownSoon = true;
		Promise.resolve().then(() => { shownSoon = false; shown.emit(); });
	};

	// the keyboard below lights the notes the unit heard, once it is made
	let keysHeard = () => {};
	midi.onChannel = (d, port) => {
		channels.hear(d, port);
		keysHeard(d);
		// a played key chooses what the page edits of it (a rhythm key), where the page follows the keys
		if ((d[0] & 0xf0) === 0x90 && d[2] && ui.editor && state.follow !== false && framed && framed.heard)
			framed.heard(d[1], d[0] & 15, port);
	};
	// the notes the editor plays itself (its keyboard, an audition) count in the channels' activity as those heard do
	const note = midi.note.bind(midi);
	midi.note = (ch, n, vel) => {
		note(ch, n, vel);
		if (vel)
			channels.played(ch >> 4, ch & 15, vel);
	};

	Object.assign(ctx, {
		render: (reread) => render(reread),
		// the mode bar drawn again (a page's own bar actions changed)
		barChanged: () => shown.emit(),
		reload: () => render(true),
		// An edit buffer's state (buffers.js; b: { kind, part }, a family's key, the page's own where not given): its
		// unsaved edits; another sound chosen into it, its edits and their history dropped (null: every buffer's); its
		// edits written into a slot, their history kept
		dirty: (b) => { const k = bufferKey(ctx, b); return !!k && !!store && store.unwritten(k); },
		loaded: (b, since = store && store.tick) => {
			// (a performance's its parts' too, which choosing it loads; since: the store's count as the new sound came
			// in, the reads after it the new sound's)
			const ks = b === null ? null : withParts(ctx, bufferKey(ctx, b));
			if (store) {
				// (every buffer's: nothing the unit held is taken as held, a switch off's)
				if (b === null)
					store.chose(true);
				store.clearHistory(ks);
				for (const k of ks || [])
					store.mark(k).since = since;
			}
			shown.emit();
		},
		written: (b) => { if (store) store.markWritten(bufferKey(ctx, b)); shown.emit(); },
		// a buffer filled anew (INIT, COPY FROM): an edit not in any slot, the history before it dropped, and WRITE
		// asks where it goes
		replaced: (kind, part) => {
			const k = bufferKey(ctx, { kind, part });
			store.clearHistory([k]);
			Object.assign(store.mark(k), { stale: true, replaced: { kind, part }, from: editedFrom({ kind, part }), since: store.tick });
			shown.emit();
		},
		// a buffer's edit state as it is, and put back as it was (a sound auditioned over it, then put back): whether it
		// has edits, what they were made to, and its history
		editState: (b) => {
			const k = bufferKey(ctx, b), E = store.editState(k);
			return { ...E, dirty: !!k && store.unwritten(k), replaced: E.mark.replaced, from: E.mark.from, since: E.mark.since };
		},
		restoreEdits: (e) => { store.restoreEdits(e); shown.emit(); },
		// whether that buffer is the one INIT or COPY FROM last filled
		isReplaced: (kind, part = null) => { const m = store && store.marks.get(bufferKey(ctx, { kind, part })); return !!(m && m.replaced); },
		// fn(mode) told each time the tab changes until the function this answers is called (a dialog of the page's
		// that closes as the tab changes under it)
		watchMode: (fn) => { modeWatch.add(fn); return () => modeWatch.delete(fn); },
		// a change the unit answers by changing more than it was told (an effect type loads that type's defaults):
		// read the page back once it has, however many such changes come at once
		reloadSoon: (ms = 250) => { platform.cancel(ctx.reloadTimer); ctx.reloadTimer = platform.timer(() => render(true), ms); },
		holdReads: () => holdReads(),
		goto: (mode, sub, how) => goto(mode, sub, how),
		// the view kept now, where a page changed it without being drawn again (a list scrolled)
		keepView: () => saveView(),
		status: (t) => { ui.status = t; said.emit(); },
		audition: (n) => {
			const ch = channel(ctx);
			if (ch == null)
				return;
			midi.note(ch, n, 100);
			platform.timer(() => midi.note(ch, n, 0), 250);
		},
	});

	// what the edits were made to, and the slot the unit was on then ("XP-A:040"): a read that finds it on another has
	// read that sound over them (the unit's panel moved on, and a tab was changed or the page read again), and the
	// edits, which no longer are anywhere, are dropped
	// (each buffer's own: a part's that the unit chose another sound into has lost its edits, the others not; since:
	// the store's count before the reads that found it, which read the new sound, the one RECOVER sends back)
	const editedFrom = (ed) => (ed ? { kind: ed.kind, part: ed.part, at: slotLabel(ctx, ed.kind, ed.part) } : null);
	function editsLost(since = store && store.tick) {
		if (!store)
			return false;
		const lost = [];
		for (const [k, m] of store.marks) {
			const f = m.from;
			if (!k || !f || !f.at || !store.unwritten(k))
				continue;
			const now = slotLabel(ctx, f.kind, f.part);
			if (now && now !== f.at)
				lost.push([k, f, now]);
		}
		for (const [k] of lost)
			ctx.loaded(k, since);
		if (!lost.length)
			return false;
		const [, f, now] = lost.find(([k]) => k === bufferKey(ctx)) || lost[0];
		ctx.status(`The unit is on ${now} now, not ${f.at}: the edits${f.part != null ? ` to part ${f.part + 1}’s ${singular(f.kind)}` : ''} not written were read over and are gone.`);
		return true;
	}

	function saveView() {
		const { sub, part, partBank, tones, linked, key, fxSel, libKind, gsPart, gsGroup, lastPatch, lastRhythm, under, side, showAll, follow, open, partTab, tabOf, s7, palette } = state;
		platform.storage.set(VIEW_KEY(model), { sub, part, partBank, tones, linked, key, fxSel, libKind, gsPart, gsGroup, lastPatch, lastRhythm, under, side, showAll, follow, open, partTab, tabOf, s7, palette });
		const { libFilter, libCat, libBank, libFav, libSel, media } = state;
		platform.storage.set(LIBRARY_KEY(model), { sub: sub.LIBRARY || null, libKind, libFilter, libCat, libBank, libFav, libSel, media: media || null });
	}

	const navOf = (page) => (page.navOf ? page.navOf(ctx) : page.nav);
	// the sub-page a mode is on: the one chosen, else the page's own first (its `first`), else the top of its list
	const firstOf = (page, nav) => {
		const all = nav.flatMap(([, items]) => items), f = typeof page.first === 'function' ? page.first(ctx) : page.first;
		return f && all.includes(f) ? f : all[0];
	};
	const subOf = (mode, nav) => state.sub[mode] || firstOf(MODES[mode], nav);
	const label = (it) => it.split(' › ').pop();

	// the places shown, for the arrows: a place what goto takes (the mode, its sub-page) with what it edits (the part,
	// the key); a new place after a step back drops those after it.  Kept while the window runs.
	const hist = { list: [], at: -1 };
	const placeNow = () => {
		const nav = navOf(MODES[state.mode]);
		return { mode: state.mode, sub: nav ? subOf(state.mode, nav) : null, part: state.part ?? null, key: state.key ?? null };
	};
	const samePlace = (a, b) => !!a && !!b && a.mode === b.mode && a.sub === b.sub && a.part === b.part && a.key === b.key;
	function placed(again) {
		const p = placeNow();
		if (again && hist.at >= 0)
			hist.list[hist.at] = p;
		else if (!samePlace(p, hist.list[hist.at])) {
			hist.list = [...hist.list.slice(0, hist.at + 1), p];
			hist.at = hist.list.length - 1;
		}
	}
	const canStep = (d) => { const p = hist.list[hist.at + d]; return !!p && (!ctx.noMachine || p.mode === 'MACHINE'); };
	function step(d) {
		if (!canStep(d))
			return;
		hist.at += d;
		const p = hist.list[hist.at];
		state.part = p.part;
		state.key = p.key;
		goto(p.mode, p.sub, true);
	}

	// a page's own name, UNDO, REDO, READ and WRITE in the mode bar (MACHINE's for the profiles), else the sound's
	const pageBar = () => (MODES[state.mode].bar ? MODES[state.mode].bar(ctx) : null);
	// (on the page's own buffer, the performance its part is in, or the unit's settings: a step not in the page's own
	// buffer said)
	function undo() { const B = pageBar(); B ? B.undo.run() : store && stepOn('undoStack', () => store.undo()); }
	function redo() { const B = pageBar(); B ? B.redo.run() : store && stepOn('redoStack', () => store.redo()); }
	function stepOn(stack, run) {
		const e = store.topOf(undefined, stack), own = bufferKey(ctx);
		run();
		if (e && !e.keys.includes(own))
			ctx.status(`${stack === 'undoStack' ? 'Undone' : 'Redone'} in ${bufferName(ctx, e.keys[0])}.`);
	}
	const stepTitle = (stack) => {
		const e = store && store.topOf(undefined, stack);
		return e && !e.keys.includes(bufferKey(ctx)) ? `: a step in ${bufferName(ctx, e.keys[0])}` : '';
	};

	// the refresh icon: the unit's system asked, the tab that matches its mode shown (the emulator's reading of it
	// where there is one: followRam), the page read again
	async function refresh() {
		// edits the unit may no longer hold (its panel chose another sound over them): asked first, and RECOVER sends
		// them back into its edit buffer instead of reading it
		const ed = editing(ctx);
		if (ed && ctx.dirty(ed) && midi.connected()) {
			const how = await new Promise((done) => {
				const d = view.dialog(() => [h('h3', {}, 'The editor holds edits'),
					h('p', {}, `The ${singular(ed.kind)} being edited has edits not written to a slot. RELOAD reads the unit, which may be on another sound by now, and drops them; RECOVER sends them back into the unit’s edit buffer.`),
					h('div', { class: 'grid', style: { marginTop: '10px' } }, h('span', { style: { flex: 1 } }),
						h('button', { class: 'cool', onclick: () => { done('recover'); d.close(); } }, 'RECOVER'),
						h('button', { class: 'warm', onclick: () => { done('reload'); d.close(); } }, 'RELOAD'),
						h('button', { onclick: () => d.close() }, 'Cancel'))], { onClose: () => done(null) });
			});
			if (!how)
				return;
			if (how === 'recover')
				return recover(ed);
			ctx.loaded(ed);
		}
		await readSystem(ctx);
		const was = state.mode;
		if (ramMode())
			ramSeen = null;
		else if (F.follow)
			await F.follow(ctx);
		else
			followUnit(ctx);
		if (state.mode !== was)
			ctx.status(`The unit is in ${F.modeLabel ? F.modeLabel(ctx) : modeName(ctx, state.mode)}: the editor followed.`);
		if (!followRam())
			render(true);
	}

	// RECOVER: the slot the edits came from chosen again on the unit (its panel may have moved on), and the edits sent
	// back over it into the edit buffer, still edits.  A buffer INIT or COPY FROM filled is in no slot: sent as it is,
	// and so is one whose slot the editor cannot choose again, WRITE then asking where it goes where the unit has moved
	async function recover(ed) {
		const was = slotLabel(ctx, ed.kind, ed.part);
		const at = ctx.isReplaced(ed.kind, ed.part) ? null : soundOf(ed);
		const again = !!at && choose(ctx, ed.kind, at.bank, at.k, ed.kind === 'PERFORMANCES' ? null : ed.part, true) !== false;
		if (again)
			await platform.sleep(300);
		const n = await recoverSound(ctx, ed.kind, ed.part, store.mark(bufferKey(ctx, ed)).since || 0);
		await readSystem(ctx);
		const now = slotLabel(ctx, ed.kind, ed.part);
		const moved = !ctx.isReplaced(ed.kind, ed.part) && was !== now;
		const m = store.mark(bufferKey(ctx, ed));
		if (moved)
			m.replaced = { kind: ed.kind, part: ed.part };
		// the edits are where the unit is now
		m.from = editedFrom(ed);
		ctx.status(`The edits sent back into the edit buffer (${n} blocks)${again && !moved ? `, ${now} chosen again under them` : ''}${moved ? `: the unit is on ${now || 'another sound'} now` : ''}.`);
		shown.emit();
	}

	// The unit's mode as the emulator reads it from the firmware's RAM (direct.js, ramMode), where it knows the
	// firmware: nothing is sent.  While the editor is shown on a sound tab, its tab follows the mode whenever it is not
	// the one last seen; the change a tab chosen here makes is taken as seen, not followed.  True where the tab changed.
	const SOUND_TABS = ['PATCH', 'PERFORMANCE', 'RHYTHM', 'GM', 'MULTITIMBRE'];
	let ramSeen = null, ramQuiet = 0;
	function followRam() {
		const m = ramMode();
		// (a mode a sound is passed through the edit buffer in, the editor's own and put back after it, is not followed)
		if (!m || !ui.editor || !SOUND_TABS.includes(state.mode) || m === ramSeen || busyPassing())
			return false;
		ramSeen = m;
		const tab = { patch: 'PATCH', performance: 'PERFORMANCE', rhythm: 'RHYTHM', gm: 'GM', multitimbre: 'MULTITIMBRE' }[m];
		if (platform.now() < ramQuiet || !MODES[tab] || tab === state.mode)
			return false;
		state.mode = tab;
		ctx.status(`The unit is in ${modeName(ctx, tab)} mode: the editor followed.`);
		// a family that names the mode further reads it (a Studio Canvas: GM2, GS or XG, by its multitimbre's name)
		Promise.resolve(F.readMode && F.gmModes ? F.readMode(ctx) : null).then(() => render(true));
		return true;
	}
	if (readsMode())
		(function poll() { followRam(); platform.timer(poll, 300); })();

	// WRITE: the page's own, a project's; else what is edited into a USER slot, or, on a machine that keeps nothing of
	// it to write into, what it plays and keeps saved as a file or a sampler's volume (machine.write, write.js's target)
	function writeAction(B, P, ed) {
		if (B)
			return B.write;
		if (P)
			return P.write;
		if (!ed && machine.write) {
			const S = machine.write, off = S.off || (!folders()[0] || !platform.writePath ? 'No library folder to save a file into' : null);
			return { label: 'WRITE…', title: off || S.title, can: !off && midi.reaches(), run: () => writeDialog(ctx, { target: S.target, ...S.of(ctx) }) };
		}
		return { label: 'WRITE…', title: ed ? 'Store what is being edited in a USER slot, chosen in a list' : 'Nothing on this page is stored in a slot', can: !!ed, run: writeBack };
	}
	// WRITE, as its button has it (Ctrl+S)
	function writeNow() {
		const B = pageBar(), P = !B && machine.project ? machine.project(ctx) : null;
		const write = writeAction(B, P, editing(ctx));
		if (write && write.can)
			write.run();
	}

	// the slot what is edited came from, as READ chooses it again and WRITE… selects it ("USER:012"); "---" for a buffer
	// INIT or COPY FROM filled, or a sound the editor finds in no bank; null off the sound tabs
	function slotText(ed) {
		if (!ed)
			return null;
		if (ctx.isReplaced(ed.kind, ed.part))
			return '---';
		return slotLabel(ctx, ed.kind, ed.part) || '---';
	}

	// the mode bar: the arrows, the modes, the refresh icon, the name of what is edited, the actions
	function modebar() {
		const page = MODES[state.mode];
		const t = page.title(ctx) || '';
		const ed = editing(ctx);
		const B = pageBar();
		// the name chooses what is edited: the page's own choice where it has one (DRUM's drum set), else the sound's
		const own = !B && page.namePick && page.namePick(ctx);
		const pick = B ? { title: B.pickTitle, run: B.pick } : own || (ed
			? { title: `Choose the ${singular(ed.kind)}${ed.part != null ? ` part ${ed.part + 1} plays` : ''}`, run: pickCurrent } : null);
		// (a machine that keeps a project on the host: the project's name where the slot stands, WRITE saving it)
		const P = !B && machine.project ? machine.project(ctx) : null;
		const read = B ? B.read : P ? null : { label: 'READ', title: 'Choose the sound being edited again from its slot: its edits are dropped', can: !!ed, run: readAgain };
		const write = writeAction(B, P, ed);
		const pos = B ? B.pos || null : P ? P.pos : slotText(ed);
		const posTitle = B && B.posTitle ? B.posTitle : P ? P.posTitle : pos === '---' ? 'In no slot' : 'The slot READ chooses again, selected in WRITE’s list';
		return h('nav', { id: 'modebar' },
			h('div', { id: 'modes' }, h('button', { class: 'arrow', title: 'Back (Alt+Left)', disabled: !canStep(-1), onclick: () => step(-1) }, '◀'),
				h('button', { class: 'arrow', title: 'Forward (Alt+Right)', disabled: !canStep(1), onclick: () => step(1) }, '▶'),
				Object.keys(MODES).map((m) => h('button', { class: state.mode === m ? 'on' : '', disabled: ctx.noMachine && m !== 'MACHINE',
					title: ctx.noMachine && m !== 'MACHINE' ? 'No machine is running' : '', onclick: () => goto(m) }, modeName(ctx, m)))),
			h('button', { id: 'btn-refresh', class: 'icon unit', title: 'Ask the unit its mode and read the edit buffer again', disabled: ctx.noMachine || !map,
				onclick: refresh }, '⟳'),
			h('div', { id: 'current', class: pick ? 'pick unit' : 'unit', title: pick ? pick.title : '', onclick: () => pick && pick.run() },
				h('span', { id: 'dirty' }, (B ? B.dirty : P ? P.dirty : ctx.dirty() && !page.unmarked) ? '*' : ''),
				pos ? h('span', { id: 'current-pos', title: posTitle }, pos) : null,
				// (a project's name once, where the sound is named after it)
				P && t === P.pos ? null : h('span', { id: 'current-name' }, t || '—'), h('span', { id: 'current-pick' }, '▾')),
			h('div', { id: 'actions' },
				B && B.flag ? h('button', { id: 'btn-flag', class: 'unit', title: B.flag.title, onclick: B.flag.run }, B.flag.label) : null,
				h('button', { id: 'btn-undo', class: 'unit', title: `Undo (Ctrl+Z)${B ? '' : stepTitle('undoStack')}`, disabled: B ? !B.undo.can : !(store && store.canUndo()), onclick: undo }, 'UNDO'),
				h('button', { id: 'btn-redo', class: 'unit', title: `Redo (Ctrl+Shift+Z)${B ? '' : stepTitle('redoStack')}`, disabled: B ? !B.redo.can : !(store && store.canRedo()), onclick: redo }, 'REDO'),
				read ? h('button', { id: 'btn-read', class: read.cls ? `${read.cls} unit` : 'unit', title: read.title, disabled: !read.can, onclick: read.run }, read.label) : null,
				h('button', { id: 'btn-write', class: 'warm unit', title: `${write.title} (Ctrl+S)`, disabled: !write.can, onclick: write.run }, write.label || 'WRITE'),
				hasPanel ? panelButton() : null));
	}
	// the panel's split button: its name shows the panel or puts it away, the arrow chooses which view of it
	function panelButton() {
		const views = [['sb55', 'Full panel with SB-55'], ['full', 'Full panel'], ['compact', machine.crt ? 'CRT and RC-100' : 'Compact panel'],
			['crt', 'CRT only']].filter(([v]) => panel.has(v));
		const on = ui.panel !== 'none', shown = shownView();
		const label = (views.find(([v]) => v === shown) || views[0] || [null, 'Panel'])[1];
		const choose = (e) => {
			const r = e.box || { left: e.clientX, bottom: e.clientY };
			const d = view.dialog(() => [h('div', { class: 'menu-head' }, 'PANEL'),
				...views.map(([v, l]) => h('div', { class: 'combo', onclick: () => { d.close(); panelView(v, true); } },
					h('span', { class: 'tick' }, on && ui.panel === v ? '✓' : ''), l))],
			{ cls: 'ctxmenu', at: { x: r.left, y: r.bottom + 4 } });
		};
		return h('div', { id: 'panel-view', class: 'split' },
			h('button', { class: on ? null : 'off', disabled: ctx.noMachine, title: on ? 'Put the panel away' : 'Show the panel above the editor',
				onclick: () => panelView(on ? 'none' : shown, true) }, label),
			h('button', { class: 'caret', disabled: ctx.noMachine || !views.length, title: 'Which view of the panel', onclick: choose }, '▾'));
	}

	// the navigation column: a framed page's sounds as a tree (frame.js), else the mode's pages and what they edit
	function nav(rows) {
		const page = MODES[state.mode];
		if (isFramed(page))
			return framed && sideShown(framed, rows) ? sidebar(ctx, framed, () => render(false), rows()) : h('aside', { id: 'nav' });
		const groups = navOf(page);
		if (!groups)
			return h('aside', { id: 'nav' });
		const cur = subOf(state.mode, groups);
		// (a group without a heading; a page's count beside its name where the page gives one)
		const note = (it) => (page.navNote ? page.navNote(ctx, it) : null);
		// (a page's way elsewhere at the sidebar's foot: page.navFoot, { label, title, go })
		const foot = page.navFoot ? page.navFoot(ctx) : null;
		return h('aside', { id: 'nav' }, groups.map(([g, items]) => [g ? h('h4', {}, g) : null,
			items.map((it) => {
				const n = note(it);
				const more = page.navClass ? page.navClass(ctx, it) : null;
				return h('a', { class: `${it === cur ? 'on' : ''}${n != null ? ' counted' : ''}${more ? ` ${more}` : ''}`.trim() || null, onclick: () => goto(state.mode, it) },
					n != null ? [h('span', {}, label(it)), h('small', {}, n)] : label(it));
			})]), foot ? h('a', { class: 'navfoot', title: foot.title || '', onclick: foot.go }, foot.label) : null);
	}
	// whether a page is drawn in the frame: one that has a frame, on this machine (page.framed)
	const isFramed = (page) => !!page.frame && (!page.framed || page.framed(ctx));
	// whether the sidebar is shown: never where the frame leaves it out, as ☰ left it, else by itself where it lists
	// more than a row and the window is wide; rows() the frame's tree, worked out once for all who ask while the window
	// is drawn
	const sideShown = (F, rows = () => F.tree()) => !!F.tree && F.side !== false && (state.side != null ? state.side : rows().length > 1 && window.innerWidth >= 1600);
	const treeOnce = (F) => { let rows = null; return () => rows || (rows = F.tree()); };
	let sideWas = null;
	view.onResize = () => {
		if (framed && sideShown(framed) !== sideWas)
			shown.emit();
	};

	// (how true: the place stepped to is the history's own, not a new one; 'replace': it takes the place of the one shown
	// (PALETTE thrown, a key followed as it is played))
	async function goto(mode, sub, how = false) {
		if (ctx.noMachine && mode !== 'MACHINE')
			return;
		const was = state.mode;
		state.mode = mode;
		if (sub)
			state.sub[mode] = sub;
		if (how === 'replace')
			placed(true);
		else if (!how)
			placed(false);
		let lost = null;
		if (mode !== was) {
			// a page open over the others is left with its mode
			const page = MODES[mode];
			if (!sub && page.over && overOf(page, subOf(mode, navOf(page))))
				state.sub[mode] = underOf(page, mode);
			ramQuiet = platform.now() + 1000;
			// another sound chosen into the patch mode's edit buffer: the edits to the one there are gone (that buffer's)
			if (await unitMode(ctx, mode))
				for (const kind of ['PATCHES', 'RHYTHM SETS']) {
					const k = bufferKey(ctx, { kind, part: null }), m = k && store.marks.get(k);
					if (m && m.from && ctx.dirty(k)) {
						lost = m.from;
						ctx.loaded(k);
					}
				}
			ramQuiet = platform.now() + 1000;
		}
		// done once the page's reads from the unit are in
		// (a tab of the same mode: what was read a moment ago is not asked for again)
		await render(true, mode === was);
		if (lost)
			ctx.status(`The edits to ${lost.at || `the ${singular(lost.kind)}`} were not written: the unit chose another sound over them.`);
	}

	// a framed page's pages that open over the others (MIXER, EFFECTS): whether a sub-page is one, and the place under
	// it, the last the mode was on that is none
	const overOf = (page, sub) => (page.over ? page.over(ctx) : []).find(([s]) => s === sub) || null;
	function underOf(page, mode) {
		const all = navOf(page).flatMap(([, items]) => items), u = (state.under || {})[mode];
		const f = firstOf(page, navOf(page));
		return u && all.includes(u) && !overOf(page, u) ? u : !overOf(page, f) ? f : all.find((x) => !overOf(page, x));
	}
	// where each page's pane was when it was left
	const places = new Map();
	let reading = 0, here = '';
	// what was read from the unit and when, by block: a change of tab inside a mode within FRESH ms of a read does
	// not ask for it again (the refresh icon, a sound chosen, a mode changed read everything, and so does the first
	// change of tab after the unit's panel was played)
	const FRESH = 15000, fresh = new Map();
	// the unit's own panel played (a key, the dial, a knob, its mouse, its remote, by the pointer or the computer's
	// keys): what it changes is not known, so nothing read before counts as read
	// (a key, the dial or a knob may choose another sound: looked at once the panel rests, panelRested)
	const played = (o, names) => {
		for (const k of names)
			if (o && typeof o[k] === 'function') {
				const f = o[k];
				o[k] = (...a) => { fresh.clear(); if (k !== 'power' && k !== 'floppy') panelPlayed(); return f(...a); };
			}
	};
	played(platform.panel, ['key', 'dial', 'knob', 'mouse', 'keys', 'power', 'floppy']);
	played(platform.panel && platform.panel.remote, ['key', 'dial']);
	// The slot what is edited was in as the panel began to be played, and once it rests the unit's selection read: a
	// sound its panel chose over the one edited (the dial on another patch) is named in the mode bar and read, its
	// edits and their history, which belong to the sound before, dropped
	let restTimer = null, restFrom = null, resting = false;
	// (for a test that waits: the panel's choice not yet looked at)
	ctx.panelResting = () => !!restTimer || resting;
	function panelPlayed() {
		const ed = ui.editor && editing(ctx);
		if (!restTimer)
			restFrom = ed ? { kind: ed.kind, part: ed.part, at: slotLabel(ctx, ed.kind, ed.part) } : null;
		platform.cancel(restTimer);
		restTimer = platform.timer(panelRested, 500);
	}
	const sameEd = (a, b) => !!a && !!b && a.kind === b.kind && a.part === b.part;
	async function panelRested() {
		restTimer = null;
		const f = restFrom, ed = ui.editor && editing(ctx);
		restFrom = null;
		if (!f || !f.at || !sameEd(ed, f) || !midi.connected())
			return;
		// (asked of the unit only where the emulator does not read its slot from the firmware's memory: a message to some
		// units brings up a screen that takes the panel's next turn)
		resting = true;
		try {
			if (ramSlot('patch') == null)
				await readSelection(ctx, ed);
		} finally {
			resting = false;
		}
		// (a slot the emulator reads from the firmware's memory may be kept there a moment after the sound changed: looked
		// at a while longer, without messages)
		let now = slotLabel(ctx, ed.kind, ed.part);
		for (const end = platform.now() + 2000; now === f.at && platform.now() < end && !restTimer;) {
			await platform.sleep(250);
			now = slotLabel(ctx, ed.kind, ed.part);
		}
		if (!now || now === f.at || restTimer || !ui.editor || !sameEd(editing(ctx), ed))
			return;
		// (edits: dropped and said so as the page's reads find the unit on another slot)
		const k = bufferKey(ctx, ed);
		if (!ctx.dirty(k) && (store.canUndo([k]) || store.canRedo([k])))
			ctx.loaded(k);
		await render(true);
		editsLost();
	}
	const readKey = (r) => { const at = r.at || r; return `${r.store ? 'u' : ''}:${r.range ? `r${r.range.join(',')}` : `${at.base}:${at.id}`}:${r.n || ''}:${r.only ? r.only.join('|') : ''}`; };
	const isFresh = (r) => platform.now() - (fresh.get(readKey(r)) ?? -Infinity) < FRESH;
	// the reads made in turn (a function among them gives more once those before it are in), until another page's
	// begin: true where every one was answered, null where they were cut short; n.count how many were asked
	async function runReads(reads, mine, lazy, n) {
		let ok = true;
		while (reads.length) {
			const r = reads.shift();
			if (mine !== reading)
				return null;
			if (typeof r === 'function') {
				reads.unshift(...r());
				continue;
			}
			// a reading of the machine's memory rather than of the unit's parameters (the sample memory's partials),
			// told whether the page still wants it
			if (r.task) {
				await r.task(() => mine === reading);
				continue;
			}
			if (lazy && isFresh(r))
				continue;
			const key = readKey(r);
			const alive = () => mine === reading;
			n.count++;
			if (!n.quiet)
				ctx.status(`Reading ${n.count} of ${n.count + reads.filter((x) => typeof x !== 'function' && !x.task && !(lazy && isFresh(x))).length} blocks…`);
			// a read of another store's (r.store: a machine's own memories, ctx.user)
			const st = r.store || store;
			const got = r.range ? await st.readRange(...r.range, alive) : r.at ? await st.read(r.at, r.n, r.only, alive) : await st.read(r, undefined, null, alive);
			if (got)
				fresh.set(key, platform.now());
			if (got && r.done)
				r.done();
			ok = got && ok;
		}
		return mine === reading ? ok : null;
	}

	// A picker open that chooses on the unit as it is clicked (a sound browser): the page's
	// reads wait for it to close, so that the unit answers nothing but what the picker asks while its sounds are heard.
	// The reads under way end as it opens, those queued dropped unsent; a page drawn meanwhile, or read again for a
	// program change heard, is drawn from what the editor holds.  Each choice has the mode bar's slot read again (the
	// system's selection), and `also` (a name the editor does not know), once the choices stop coming.  As the last one
	// closes, the page is read once where a choice was made or a read was wanted meanwhile (or cut short as it
	// opened), else not at all.  A choice made after its picker closed (a question asked first closes it) has the page
	// read once it is made.
	//   holdReads() -> { chose(also), done() }
	let holds = 0, heldRead = false, pageReads = 0;
	// the page's reads under way, for a test that waits for them (scgui's --control)
	ctx.reads = () => pageReads;
	function holdReads() {
		holds++;
		// (the page's reads cut short: it is read as the picker closes)
		if (pageReads)
			heldRead = true;
		++reading;
		let open = true, more = [], timer = null;
		const frame = async () => {
			const reads = [...(F.soundMode && editing(ctx) && midi.connected() ? [ctx.sys] : []), ...more];
			more = [];
			if (!reads.length || !open)
				return;
			await runReads(reads, ++reading, false, { count: 0, quiet: true });
			shown.emit();
		};
		return {
			chose(also = []) {
				if (!open) {
					if (holds)
						heldRead = true;
					else
						ctx.reloadSoon(250);
					return;
				}
				heldRead = true;
				more.push(...also);
				platform.cancel(timer);
				timer = platform.timer(frame, 250);
			},
			done() {
				if (!open)
					return;
				open = false;
				platform.cancel(timer);
				if (--holds)
					return;
				const again = heldRead;
				heldRead = false;
				if (again)
					render(true);
			},
		};
	}
	// the page's reads (render's, a program change's): counted while under way, so that a picker opening knows it cut them
	async function pageRuns(reads, mine, lazy, n) {
		pageReads++;
		try {
			return await runReads(reads, mine, lazy, n);
		} finally {
			pageReads--;
		}
	}
	// the status line's words: why the unit is out of reach first, while it is
	function statusText() {
		const why = ctx.reach ? ctx.reach.why() : null;
		return h('span', { id: 'status-text' }, why && ui.status && ui.status !== why ? `${why} ${ui.status}` : why || ui.status);
	}
	// the window marked while the unit is out of reach (reach.js): what needs the unit is greyed under it, the page
	// where it needs the unit (needsUnit) and the mode bar's actions, each marked `unit`
	function marked() {
		document.body.classList.toggle('unreachable', ctx.reach.held());
	}
	// whether a page needs the unit: its `unit`, false where it never does or a function of what it shows; else it does
	function needsUnit(page) {
		return typeof page.unit === 'function' ? page.unit(ctx) : page.unit !== false;
	}
	// (keys that edit or write the page's sound: not while it is greyed)
	const keysHeld = () => ctx.reach.held() && needsUnit(MODES[state.mode]);
	async function render(reread, lazy = false) {
		// (the tab changed since the page was last drawn, by the editor or the unit: told to what watches it)
		if (state.mode !== drawnMode) {
			drawnMode = state.mode;
			for (const f of [...modeWatch])
				f(drawnMode);
		}
		// (a picker open: the page drawn, its reads made as it closes)
		if (reread && holds) {
			heldRead = true;
			reread = false;
		}
		saveView();
		const page = MODES[state.mode];
		if (here && view.place && view.place())
			places.set(here, view.place());
		if (store) {
			store.unbindAll();
			store.linked = null;
		}
		channels.unbindAll();
		if (state.gm2Binds)
			state.gm2Binds.clear();
		if (ctx.gs && ctx.gs.store !== store)
			ctx.gs.store.unbindAll();
		if (ctx.user)
			ctx.user.store.unbindAll();
		const now = `${state.mode}/${state.sub[state.mode] || ''}/${state.libKind}`;
		const same = now === here;
		here = now;
		let nodes, rows;
		framed = null;
		try {
			if (isFramed(page)) {
				const all = navOf(page).flatMap(([, items]) => items), s = state.sub[state.mode];
				// (a sub-page of the other kind of page, from the history: the page's own mapping first)
				const m = s && !all.includes(s) && page.mapSub ? page.mapSub(ctx, s) : null;
				// (the pages named as the place mapped to has them: a tone's at its block)
				if (m)
					state.sub[state.mode] = m;
				if (s && !all.includes(s) && !(m && navOf(page).flatMap(([, items]) => items).includes(m)))
					state.sub[state.mode] = s.startsWith('Part › ') && all.includes('Part › Common') ? 'Part › Common' : firstOf(page, navOf(page));
			}
			nodes = [page.build(ctx)].flat(2).filter(Boolean);
			if (isFramed(page)) {
				// the page in its frame: the head's rows over the pane; a page open over the others under the crumbs of
				// the place it was opened from
				const sub = subOf(state.mode, navOf(page)), over = overOf(page, sub);
				const base = over ? underOf(page, state.mode) : sub;
				if (!over)
					(state.under || (state.under = {}))[state.mode] = sub;
				framed = page.frame(ctx, base);
				rows = treeOnce(framed);
				nodes = framePage(ctx, framed, { mode: state.mode, sub, base, over, overs: page.over ? page.over(ctx) : [], goto,
					side: sideShown(framed, rows), toggleSide: () => { state.side = !sideShown(framed); render(false); },
					again: () => render(false) }, nodes);
			}
		} catch (e) {
			nodes = [h('pre', { class: 'hint' }, `${e}\n${e.stack || ''}`)];
		}
		sideWas = framed ? sideShown(framed, rows) : null;
		// (the place in the history as shown: a part or key chosen on the page, a sub-page put right)
		placed(true);
		view.page(nodes, same, same ? null : places.get(now) || null);
		shown.emit();
		// a function among the reads gives more of them, once those before it are in (what a part plays decides
		// which of its edit buffers answers)
		// (on a sound's page the system first: its selection names the slot the mode bar shows, which the unit's panel
		// may have changed unseen)
		const reads = reread && ui.editor && store && page.reads && midi.reaches()
			? [...(F.soundMode && editing(ctx) ? [ctx.sys, () => channelReads(ctx)] : []), ...page.reads(ctx)] : [];
		// a page drawn anew ends the reads of the one before
		const mine = reread ? ++reading : reading;
		if (reads.length) {
			if (!lazy)
				fresh.clear();
			midi.newRead();
			const t0 = store.tick, n = { count: 0 }, ok = await pageRuns(reads, mine, lazy, n);
			if (ok == null || !n.count)
				return;
			const silent = midi.silentGroups();
			if (!editsLost(t0))
				ctx.status(ok ? `Read ${n.count} blocks from the unit.` : silent
					? `Group${silent.length > 1 ? 's' : ''} ${[...silent].join(' and ')} did not answer: not read.`
					: 'The unit did not answer every request: check the ports and the device ID.');
			render(false);
		}
	}

	envView.onChange = () => render(false);
	filterView.onChange = () => render(false);
	if (store) {
		// each step on the edit buffers it changed, the page in front acting on its own (buffers.js)
		store.keysOf = (at) => bufferOfLeaf(ctx, at);
		store.front = () => frontKeys(ctx);
		// an undone or redone choice of a sound changes what the page shows of it: drawn again from the unit
		// and an undone or redone patch type the other kind's pages
		store.onReplay = (step) => {
			if (step.some((x) => /Bank Select|Program Number|^Tone Type$/.test(x.p.name))) {
				store.chose();
				ctx.reloadSoon(400);
			}
		};
		// an edit on MACHINE (a system setting) is the machine's, not the sound's: a step of that page's history
		const told = store.onEdit;
		store.onEdit = (at, p) => {
			told(at, p);
			// (a sound or a mode chosen by its parameter: what the buffers held is not taken as theirs now)
			if (p && CHOICE.test(p.name))
				store.chose();
			// a machine that keeps a project marks it changed
			if (machine.edited)
				machine.edited(ctx, at, p);
			// a page that acts on its edits (DRUM: a User Drum Set chosen again on its part, which plays a copy)
			const pg = MODES[state.mode];
			if (pg.edited)
				pg.edited(ctx, at, p);
			// (the sound a buffer's edits were made to, as its first edit found it)
			const top = store.undoStack[store.undoStack.length - 1];
			for (const k of top ? top.keys : [])
				if (k && !store.mark(k).from)
					store.mark(k).from = editedFrom(bufferInfo(ctx, k));
			showSoon();
		};
		// a data set the unit sent unasked (a panel edit under Transmit Edit Data, Control Output on a Studio Canvas):
		// the undo history, its steps made against the values before it, dropped; an edit of a sound marks it edited;
		// a sound or a mode chosen on the panel sends only the choice, so the page is read again, the tab following
		store.onUnitEdit = (changes) => {
			// (the buffers it changed lose their histories, the others' kept; each then holds edits, where the family's
			// unit sends its edits so)
			const keys = [...new Set(changes.map((c) => store.keysOf(c.at)))];
			store.clearHistory(keys);
			if (F.soundMode || F.editing)
				for (const k of keys.filter(Boolean))
					Object.assign(store.mark(k), { stale: true, from: store.mark(k).from || editedFrom(bufferInfo(ctx, k)) });

			const chosen = changes.filter((c) => CHOICE.test(c.p.name));
			if (chosen.length) {
				store.chose();
				unitChose(chosen.some((c) => ctx.N && c.p.name === ctx.N.soundMode));
			}
			showSoon();
		};
	}

	// the panel above (panel.js): the unit's full panel, the compact strip, or nothing, with the glass of the emulated
	// unit as the host (or run.py's MAME) draws it; without one, the edit's name in a glass of its own
	const lcd = run && hasPanel ? await platform.glass() : null;
	const textGlass = live(watchSignal(shown), () => h('div', { class: 'glass' },
		h('div', { id: 'glass-mode' }, `${state.mode}${ctx.part != null ? `   part ${ctx.part + 1}` : ''}`),
		h('div', { id: 'glass-name' }, MODES[state.mode].title(ctx) || ''),
		h('div', { id: 'glass-sub' }, state.mode === 'PATCH' ? ` ${state.sub.PATCH || 'Common'}` : '')));
	// the editor below the panel shown or put away (the panel's chevron), the panel and the status line left
	const editorShown = signal();
	ui.editor = !hasPanel || platform.storage.get('xv-editor-shown') !== false;
	// where the window can be sized (scgui), it takes the panel's height while the editor is put away, and the height
	// it had again when the editor comes back
	let editorHeight = window.innerHeight;
	function fitWindow() {
		if (ui.editor || !platform.resizeWindow)
			return;
		requestAnimationFrame(() => {
			const panelEl = document.getElementById('panel'), statusEl = document.getElementById('status');
			if (ui.editor || !panelEl || !statusEl)
				return;
			const want = Math.ceil(panelEl.getBoundingClientRect().height + statusEl.getBoundingClientRect().height);
			if (want > 0 && Math.abs(want - window.innerHeight) > 1)
				platform.resizeWindow(window.innerWidth, want);
		});
	}
	// kept: the user's choice, remembered (scgui's settings); else the start's or a machine's that did not load
	function showEditor(on, kept = false) {
		on = on || !hasPanel;
		const was = ui.editor;
		ui.editor = on;
		if (kept)
			platform.storage.set('xv-editor-shown', on);
		document.body.classList.toggle('no-editor', !on);
		editorShown.emit();
		// the editor's last word goes with it
		if (!on && was)
			ctx.status('');
		// what the panel changed while the editor was away read again from the unit, as the refresh button does (or
		// the unit asked for the first time, where the editor was put away when its ports were chosen); the editor put
		// away asks the unit nothing
		if (on && !was && ports)
			ports.resume() || refresh();
		if (!platform.resizeWindow || was === on)
			return fitWindow();
		if (!on) {
			editorHeight = window.innerHeight;
			fitWindow();
		} else
			platform.resizeWindow(window.innerWidth, Math.max(editorHeight, 400));
	}
	window.addEventListener('resize', fitWindow);
	// whether the unit can be reached (reach.js): the window marked while it cannot, the page read again once it can
	// (a reason come: what the status line said before it is past)
	ctx.reach = makeReach(ctx, { marked, said: (why) => { if (why) ui.status = ''; said.emit(); }, again: () => render(true) });
	// what was to go to the unit while it is out of reach (an edit in the moment before, a page's action) said once
	let dropTold = false;
	midi.onDropped = () => {
		if (dropTold)
			return;
		dropTold = true;
		platform.timer(() => { dropTold = false; }, 1000);
		ctx.status('Not sent to it: the page is read again once it is back.');
	};
	const panel = hasPanel ? await makePanel({ model, name: machine.title, strip: machine.strip, compact: machine.compact, crt: !!machine.crt, lcd, textGlass, midiLamp: { signal: lamp, lit: () => ui.lamp },
		// a keyboard port's controllers, which the panel's knobs send (the Fantom's REALTIME CONTROL)
		controllers: machine.keyboard ? (bytes) => midi.sendKeys(bytes, machine.keyboard.port) : null,
		editor: { shown: () => ui.editor, toggle: () => showEditor(!ui.editor, true), signal: editorShown },
		// the card slot's and the floppy drive's media, and LIBRARY's page of them, shown with the editor
		media: platform.machine ? { ...panelMedia(ctx), library: (page) => { if (!ui.editor) showEditor(true, true); goto('LIBRARY', page); },
			pages: () => mediaPages(ctx) } : null,
		monitor: () => state.mode === 'MONITOR' && ui.editor, switchingOn: () => switchingOn(ctx),
		// switched off and on, the same machine booted again: the unit found and read as at the start
		switchedOn: () => { switchedOn(); if (machine.switchedOn) machine.switchedOn(ctx); return ports ? ports.reconnect() : null; },
		// the emulated unit switched off or starting: out of reach; on again, read by switchedOn where the switch is
		// the panel's own.  Switched off it loses its edit buffers: no edit of theirs is left to write or to undo
		powered: (power, hard) => {
			if (power === 'off')
				ctx.loaded(null);
			return ctx.reach.set('power', power === 'off' ? `The ${machine.title} is switched off.` : power === 'booting'
				? `The ${machine.title} is starting.` : null, { read: !hard });
		} }) : null;
	// MONITOR's view of the panel: its CRT, the view it shows and when that changes
	Object.assign(ctx, { panel, panelChanged, panelShown: () => (ctx.noMachine || !panel ? 'none' : ui.panel) });
	// the view asked for or kept, where the machine has it; else the full panel, or the compact one without
	const panelFirst = hasPanel && !panel.has('full') && panel.has('compact') ? 'compact' : 'full';
	ui.panel = !hasPanel ? 'none' : opt.panel || platform.storage.get('xv-editor-panel') || panelFirst;
	if (hasPanel && ui.panel !== 'none' && !panel.has(ui.panel))
		ui.panel = panelFirst;
	// the editor put away with no panel kept: a panel, with its chevron to bring the editor back, kept so
	if (hasPanel && !opt.panel && ui.panel === 'none' && !ui.editor) {
		ui.panel = panelFirst;
		platform.storage.set('xv-editor-panel', ui.panel);
	}
	// the view the panel's button shows again: the last one shown, else the first
	const shownView = () => {
		const v = ui.panel !== 'none' ? ui.panel : platform.storage.get('xv-editor-panel-shown');
		return v && v !== 'none' && panel.has(v) ? v : panelFirst;
	};
	function panelView(v, kept = false) {
		ui.panel = v;
		if (kept)
			platform.storage.set('xv-editor-panel', v);
		if (kept && v !== 'none')
			platform.storage.set('xv-editor-panel-shown', v);
		panelChanged.emit();
		showSoon();
		fitWindow();
		// without a panel there is no chevron to bring the editor back
		if (v === 'none' && !ui.editor)
			showEditor(true, kept);
	}
	panelView(ui.panel);
	// the machine at the start, as the host has it: none puts the editor on MACHINE's ROM sets, without a panel
	machinePage.start(ctx, false);
	showEditor(ui.editor || ui.panel === 'none' || ctx.noMachine);
	if (store)
		store.onHistory = () => {
			if (state.mode === 'MACHINE' && MODES.MACHINE.storeHistory)
				MODES.MACHINE.storeHistory(ctx);
			showSoon();
		};

	// the keyboard below plays where its port and channel say: on Auto the port and channel of what is being edited
	// (a Sound Canvas's part on its group's port); so do two octaves of the computer keyboard (zsxdcvgbhnjm from C3,
	// q2w3er5t6y7u from C4, both moved with the octave, as far as every note 0 to 127; the keys below go with it as far
	// as they fit) while no text box has the keys.  A machine whose keyboard is a
	// MIDI port of its own (the Fantom's KEYBOARD) starts on that port, where the keys below are the unit's, E1 to G7,
	// fixed, any channel, and the octave moves the computer's keys alone, as far as they reach the unit's.  A note's end
	// goes where its start went.
	const kb = machine.keyboard || null, LO = kb ? kb.lo : 36, HI = kb ? kb.hi : 96;
	const KEYS_KEY = `xv-editor-keys:${model}`;
	const kbar = Object.assign({ port: kb ? kb.port : null, channel: null, octave: 0 }, platform.storage.get(KEYS_KEY) || {});
	const chosen = () => (typeof kbar.channel === 'number' ? kbar.channel : null);
	const onKeys = () => !!kb && kbar.port === kb.port;
	// the octaves the computer's keys (two from C3) may move: every note, or on the unit's keyboard as far as some reach it
	const octaves = () => (onKeys() ? [Math.ceil((LO - 71) / 12), Math.floor((HI - 48) / 12)] : [-4, 5]);
	const octave = () => Math.max(octaves()[0], Math.min(octaves()[1], kbar.octave));
	const stripFrom = () => (onKeys() ? LO : LO + 12 * Math.max(Math.ceil(-LO / 12), Math.min(Math.floor((127 - HI) / 12), octave())));
	// where a message goes now: { port, ch }, or null where Auto finds nothing to play
	const target = () => {
		if (onKeys())
			return { port: kb.port, ch: 0 };
		const c = kbar.port == null || chosen() == null ? channel(ctx) : 0;
		if (c == null)
			return null;
		return { port: kbar.port ?? (c >> 4), ch: chosen() ?? (c & 15) };
	};
	// the editor's parts' ports through midi.note and send, the unit's ports beside them (KEYBOARD) through sendKeys
	const out = (t, bytes) => {
		const b = [bytes[0] | t.ch, ...bytes.slice(1)];
		if (t.port < Math.max(1, midi.reach) && (b[0] & 0xf0) !== 0xb0 && (b[0] & 0xf0) !== 0xe0)
			midi.note(t.port * 16 + t.ch, b[1], (b[0] & 0xf0) === 0x90 ? b[2] : 0);
		else if (t.port < Math.max(1, midi.reach))
			midi.send(b, t.port);
		else
			midi.sendKeys(b, t.port);
	};
	// a note ends where it began
	const sounding = new Map();
	const strip = keyboard(stripFrom(), stripFrom() + HI - LO, (n, vel) => {
		const t = vel ? target() : sounding.get(n);
		if (vel)
			sounding.set(n, t);
		else
			sounding.delete(n);
		if (t)
			out(t, [vel ? 0x90 : 0x80, n, vel || 64]);
	});
	keysHeard = strip.hear;
	const keysChanged = signal();
	const keepBar = () => {
		platform.storage.set(KEYS_KEY, { ...kbar });
		strip.range(stripFrom());
		keysChanged.emit();
	};
	// the port's names: the machine's own where the host says them (scgui), else as many ports as the platform reaches
	const portNames = () => {
		const R = platform.midi && platform.midi.routing, r = R && R.get();
		const names = r && Array.isArray(r.ports) && r.ports.some((x) => x) ? [...r.ports]
			: Array.from({ length: Math.max(1, platform.midi.reach || 1) }, (_, i) => `PORT ${'ABCD'[i]}`);
		if (kb && !names[kb.port])
			names[kb.port] = 'KEYBOARD';
		return names.map((name, i) => ({ i, name })).filter((x) => x.name);
	};
	const keysBar = () => {
		const names = portNames(), keys = onKeys();
		const port = names.length > 1 ? h('select', { title: 'The port the keyboard plays: Auto, that of what is being edited',
			onchange: (e) => { kbar.port = e.value === '' ? null : +e.value; keepBar(); } },
			h('option', { value: '' }, 'Auto'), names.map((x) => h('option', { value: x.i, selected: x.i === kbar.port }, x.name))) : null;
		const ch = h('select', { title: keys ? 'The unit’s own keyboard takes any channel' : 'The channel the keyboard plays: Auto, that of what is being edited',
			disabled: keys, onchange: (e) => { kbar.channel = e.value === '' ? null : +e.value; keepBar(); } },
			h('option', { value: '' }, 'Auto'), Array.from({ length: 16 }, (_, c) => h('option', { value: c, selected: c === kbar.channel }, `CH ${c + 1}`)));
		const oct = (d) => h('button', { disabled: octave() + d < octaves()[0] || octave() + d > octaves()[1],
			title: `The computer’s keys an octave ${d < 0 ? 'down' : 'up'}${keys ? ' (the keys below are the unit’s own)' : ''}`,
			onclick: () => { kbar.octave = octave() + d; keepBar(); } }, d < 0 ? '−' : '+');
		return h('div', { class: 'keys-ctl' }, port || h('span', { class: 'keys-oct' }, 'KEYS'), h('div', { class: 'keys-ctl-row' }, ch),
			h('div', { class: 'keys-ctl-row' }, oct(-1), h('span', { class: 'keys-oct' }, `OCT ${octave() > 0 ? '+' : ''}${octave()}`), oct(1)));
	};
	const bend = wheels((bytes) => {
		const t = target();
		if (t)
			out(t, bytes);
	});
	// such a keyboard's notes come back on the unit's MIDI OUT, with those the unit plays itself (its arpeggio)
	if (kb) {
		const receive = midi.receive.bind(midi);
		midi.receive = (d, port) => {
			receive(d, port);
			if (d[0] < 0xf0)
				strip.hear(d, true);
		};
	}
	const KEYS = 'zsxdcvgbhnjmq2w3er5t6y7u';
	// the computer keys playing notes
	const keysDown = new Map();      // a computer key held -> the note it started
	view.onKey = (e) => {
		// the key bindings' page waiting for a key
		if (keyCapture.take && !e.dialog) {
			keyCapture.take(e, true);
			e.preventDefault();
			return;
		}
		if ((e.ctrlKey || e.metaKey) && !e.typing) {
			const k = e.key.toLowerCase(), held = keysHeld();
			if (k === 'z' && !e.shiftKey && !held) { undo(); e.preventDefault(); return; }
			if ((k === 'y' || k === 'z' && e.shiftKey) && !held) { redo(); e.preventDefault(); return; }
			if (k === 's' && !e.shiftKey && !e.altKey && !held) { writeNow(); e.preventDefault(); return; }
			// the emulator's playlist window
			if (k === 'l' && !e.shiftKey && !e.altKey && platform.machine && platform.machine('playlist show')) { e.preventDefault(); return; }
		}
		if (e.altKey && (e.key === 'ArrowLeft' || e.key === 'ArrowRight')) {
			step(e.key === 'ArrowLeft' ? -1 : 1);
			e.preventDefault();
			return;
		}
		// a picture that took the keys (WAVE's events)
		if (!e.typing && !e.dialog && !keysHeld() && keyTo(e)) {
			e.preventDefault();
			return;
		}
		// the arrow keys tweak the control last touched with the mouse while it has them
		if (!e.altKey && !e.typing && !e.dialog && /^Arrow(Up|Down|Left|Right)$/.test(e.key) && hasKeys() && !keysHeld()) {
			nudge((/Up|Right/.test(e.key) ? 1 : -1) * (e.shiftKey ? 10 : 1));
			e.preventDefault();
			return;
		}
		// else the computer's keys that press the panel's
		if (panel && !e.typing && !e.dialog && !e.metaKey && panel.keyDown(e)) {
			e.preventDefault();
			return;
		}
		if (e.ctrlKey || e.metaKey || /^Arrow/.test(e.key))
			return;
		if (e.altKey || e.repeat || e.typing || e.dialog)
			return;
		const k = KEYS.indexOf(e.key.toLowerCase());
		if (k >= 0 && !keysDown.has(k)) {
			keysDown.set(k, 48 + 12 * octave() + k);
			strip.press(keysDown.get(k), 100);
			e.preventDefault();
		}
	};
	view.onKeyUp = (e) => {
		if (keyCapture.take) {
			keyCapture.take(e, false);
			return;
		}
		if (panel)
			panel.keyUp(e);
		const k = KEYS.indexOf(e.key.toLowerCase());
		if (keysDown.has(k)) {
			strip.press(keysDown.get(k), 0);
			keysDown.delete(k);
		}
	};
	// a key let go while the window had lost the keys is never heard: every note the keys hold ends with them
	view.onBlur = () => {
		if (panel)
			panel.blur();
		for (const n of keysDown.values())
			strip.press(n, 0);
		keysDown.clear();
	};

	// the name in the bar chooses what is edited from every bank, as the mixer's names choose a part's sound
	function pickCurrent() {
		const ed = editing(ctx);
		if (!ed)
			return;
		if (ed.kind === 'PERFORMANCES' || ed.kind === 'MULTITIMBRES' || ed.part == null || ed.part === F.rhythmPart(ctx))
			soundPicker(ctx, ed.part, ed.kind);
		else
			soundPicker(ctx, ed.part);
	}

	// the slot what is edited is in, as the editor last read the unit's selection: a bank and a number in it
	const soundOf = (ed) => soundSlot(ctx, ed.kind, ed.part, ed.part != null);

	// READ chooses the sound again, its edits dropped
	async function readAgain() {
		const ed = editing(ctx);
		if (!ed || !midi.connected())
			return;
		await readSelection(ctx, ed);
		const at = soundOf(ed);
		if (!at) {
			ctx.status(`The ${singular(ed.kind)} being edited is not one the editor can choose again; choose it with its name.`);
			return;
		}
		if (ctx.dirty(ed) && !(await platform.confirm(`Drop the edits and choose ${slotIn(ctx, ed.kind, at.bank, at.k)} again?`)))
			return;
		if (choose(ctx, ed.kind, at.bank, at.k, ed.kind === 'PERFORMANCES' ? null : ed.part, true) === false) {
			ctx.status(`The ${singular(ed.kind)}’s channel is off: READ chooses it on its channel.`);
			return;
		}
		ctx.loaded(ed);
		ctx.status(`${slotIn(ctx, ed.kind, at.bank, at.k)} chosen again.`);
		platform.timer(() => render(true), 250);
	}
	// WRITE…: the slot chosen in a list of the USER slots, the one the sound came from selected where it came from one
	async function writeBack() {
		const ed = editing(ctx);
		if (!ed)
			return;
		const { kind, part } = ed;
		state.writeFrom = { kind, part };
		await readSelection(ctx, ed);
		const here = currentSound(ctx, kind, part);
		if (here && here.bank.user)
			await writePicker(ctx, kind, part, here.k, here.bank);
		else
			await writePicker(ctx, kind, part, currentSlot(ctx, kind, part));
	}

	ports = makePorts(ctx, { changed: portsChanged, render, shown: () => ui.editor });
	// the unit's device ID changed by the editor (a family that follows the unit's own ID): the status line's box
	ctx.deviceChanged = () => ports.sync();

	// a program or bank change from elsewhere changes what the unit plays: the page read again once they stop
	// (a page whose parts follow the channels the unit hears shows the change already; one that knows what a channel's
	// change touches, reselect(ctx, channels), has that read alone)
	let selectTimer = null, selected = [];
	midi.onSelect = (d, port = 0) => {
		if (!selected.some((c) => c.port === port && c.ch === (d[0] & 15)))
			selected.push({ port, ch: d[0] & 15 });
		platform.cancel(selectTimer);
		selectTimer = platform.timer(async () => {
			const chans = selected, page = MODES[state.mode];
			selected = [];
			if (!['PATCH', 'PERFORMANCE', 'MULTITIMBRE', 'RHYTHM', 'PROGRAM'].includes(state.mode) || page.follows)
				return;
			const reads = page.reselect && ui.editor && midi.connected() ? page.reselect(ctx, chans) : null;
			// (a picker open: read as it closes)
			if (!reads || holds)
				return render(true);
			fresh.clear();
			const n = { count: 0 };
			// (beside the page's own reads, where they are still going: it ends with them when another page is drawn)
			if (await pageRuns([...reads], reading, false, n) != null && n.count)
				render(false);
		}, 400);
	};

	// a sound or mode the unit's panel chose, read again once the choices stop coming
	let choseTimer = null, choseMode = false;
	const unitChose = (mode) => {
		choseMode = choseMode || mode;
		platform.cancel(choseTimer);
		choseTimer = platform.timer(async () => {
			const m = choseMode;
			choseMode = false;
			if (!(m && await modeSwitched(null)))
				render(true);
		}, 400);
	};

	// a reset the unit heard (a song's GS Reset, GM System On): the channels at their rests, and the GS map's values the
	// unit's defaults again, read back once it has reset where it answers, else its defaults put back (an XV's GS map)
	midi.onReset = () => unitReset();
	ctx.unitReset = () => unitReset();
	// a sound mode switch the unit heard (the playlist's, a sequencer's), or the editor sent itself (the GM tab's
	// buttons): the tab that matches the unit's mode now, the unit sent nothing more
	const modeSwitched = async (kind) => {
		if (store)
			store.chose();
		if (!ui.editor)
			return;
		// the emulator's reading follows the tab (followRam); a family that names the mode further reads it (a Studio
		// Canvas: GM2, GS or XG)
		if (ramMode()) {
			if (F.readMode && F.gmModes)
				await F.readMode(ctx);
			shown.emit();
			render(false);
			return;
		}
		if (await followHeard(ctx, kind)) {
			ctx.status(`The unit switched to ${F.modeLabel ? F.modeLabel(ctx) : modeName(ctx, state.mode)}: the editor followed.`);
			render(true);
			return true;
		}
		shown.emit();
		return false;
	};
	midi.onModeSwitch = modeSwitched;
	ctx.modeSent = modeSwitched;
	function unitReset() {
		if (store)
			store.chose();
		channels.reset();
		if (ctx.gs)
			monitorReset(ctx.gs);
		if (ctx.gs && ctx.gs.store !== store) {
			ctx.gs.store.leaves.clear();
			gsDefaults(ctx.gs);
		}
		ctx.reloadSoon(600);
	}

	midi.onActivity = () => {
		ui.lamp = true;
		lamp.emit();
		platform.cancel(midi.lampTimer);
		midi.lampTimer = platform.timer(() => { ui.lamp = false; lamp.emit(); }, 80);
	};

	// at the left of the status line, where the editor is an emulator's: the profile playing (the profiles' dialog, from
	// any page and with the editor put away) and the playlist's window
	function quick() {
		if (!platform.machine || !platform.machine('playlist'))
			return null;
		const name = machinePage.profileName();
		return h('span', { id: 'status-quick' },
			h('button', { id: 'btn-profile', title: 'Choose, make or delete a profile', onclick: () => machinePage.pick(ctx) },
				h('span', {}, name || 'No profile'), h('span', { class: 'caret' }, '▾')),
			ctx.noMachine ? null : h('button', { id: 'btn-playlist', title: 'The playlist: Standard MIDI Files played into the machine (Ctrl+L)',
				onclick: () => platform.machine('playlist show') }, 'PLAYLIST'));
	}

	// the window: the panel, the mode bar, the navigation and the page, the keyboard, the status line
	view.title(`${machine.title} Editor`);
	view.start([
		live(watchSignal(panelChanged), () => {
			const v = ctx.noMachine || !panel ? 'none' : ui.panel;
			return h('header', { id: 'panel', class: `panel-${v}` }, panel ? panel.view(v) : null);
		}),
		live(watchSignal(shown), modebar),
		live(watchSignal(shown), () => {
			const page = MODES[state.mode], rows = framed ? treeOnce(framed) : undefined;
			const side = isFramed(page) ? !!framed && sideShown(framed, rows) : !!navOf(page);
			const cls = [isFramed(page) ? 'framed' : '', needsUnit(page) ? 'unit' : ''].join(' ').trim();
			return h('main', { id: 'main', class: side ? null : 'no-nav' }, nav(rows), h('section', { id: 'page', class: cls || null }));
		}),
		h('footer', { id: 'keys' }, h('div', { class: 'keys-row' }, live([watchSignal(keysChanged), watchSignal(portsChanged)], keysBar), bend,
			h('div', { class: 'keys-strip' }, strip.node))),
		h('div', { id: 'status' }, quick(), live(watchSignal(said), statusText),
			live(watchSignal(portsChanged), ports.bar)),
	]);

	// an emulator's machine loading behind the window: how far it is in the status line until it runs; where it did
	// not load, why, as the unit's reason to be out of reach
	let failed = '';
	async function machineUp() {
		if (!platform.machine)
			return true;
		for (;;) {
			let p = null;
			try { p = JSON.parse(platform.machine('progress') || 'null'); } catch { /* none */ }
			if (!p || p.state === 'ready' || p.state === 'none')
				return true;
			ctx.status(p.text);
			if (p.state === 'failed') {
				failed = p.text;
				return false;
			}
			await platform.sleep(100);
		}
	}
	if (ctx.noMachine)
		ctx.reach.set('none', 'No machine is running: choose a profile with the name in the bar, or make one with NEW.');
	// (MONITOR is the machine's own screen: shown from the start, so that a boot from a floppy disk is seen on it)
	else if (platform.machine && state.mode === 'MONITOR')
		render(false);
	const up = !ctx.noMachine && await machineUp();
	// a machine that did not load: MACHINE alone, as without one
	if (!up && !ctx.noMachine && platform.machine && machinePage.start(ctx, true)) {
		ctx.reach.set('none', failed || 'The machine did not start.');
		panelChanged.emit();
		showEditor(true);
	}
	if (up) {
		try {
			await midi.init();
			midi.onPorts = () => ports.update(false);
			// (no port open to the unit: out of reach; one opened reads the unit itself, ports.js)
			midi.onLink = () => ctx.reach.set('ports', midi.connected() ? null : 'No MIDI port to the unit: choose its in and out.', { read: false });
			if (!ports.update(true))
				midi.onLink();
		} catch (e) {
			ctx.reach.set('ports', `No MIDI: ${e.message}.`);
		}
	}
	render(false);
	// the unit not listening for a while (reach.js)
	if (up)
		watchListens(ctx);
	// the machine's tables, read while the editor runs on: the page drawn again with them
	if (run && up && machine.tables)
		ctx.tables = machine.tables(model, run.cards || {}, ctx.status).then((t) => {
			ctx.tablesRead(t);
			ctx.status('The wave names, the sounds’ names and the effect tables read from the machine.');
			render(true);
			return t;
		});
}
