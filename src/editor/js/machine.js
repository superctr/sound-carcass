// MACHINE: the emulated machine, not the firmware.  In scemu's player the machine is a profile (a file: the model,
// the boards in its sockets, its cards, the file its battery memory is kept in) and the ROM sets are the player's
// settings, every profile's.  The pages in two groups: the profile's, with the machine it runs (its hardware: its ROM
// set, boards, memory and cards; the unit's own system settings, the firmware's, system.js, sent over MIDI like any
// other edit; the machine's saved states), and the player's settings, every profile's (the ROM sets, with the profiles
// of each model; the MIDI devices; the sound card).  The mode bar's name is the profile's and chooses another (a browser of
// them); UNDO, REDO and WRITE work on the profile and the ROM sets as edited, NEW makes a profile.  Changes take
// effect when they are applied: the machine started again with them, by APPLY or by the panel's POWER switched off
// and on.  Without a machine (no profile yet, or one whose machine cannot be made) the ROM sets and the sound card
// are the editor's only pages.  Elsewhere (the browser, on MAME) the page shows what the machine is, and the system
// settings.

import { h, section, listSection, signal, live, watchSignal } from './ui.js';
import { systemPage, systemReads, sysSection, sysGroup, sized } from './system.js';
import { listOf } from './strips.js';
import { platform } from './platform.js';
import { setting } from './direct.js';
import { view } from './view.js';
import { MACHINES } from './machines/index.js';
import { describe } from './machine_kit.js';
import { sendingCut, sendingLoss } from './dumps.js';
import { word } from './pagekit.js';
import { askShared, mediaPages, useMachine } from './media.js';
import { showButton } from './storage.js';
import { gainText, levelSlider } from './cdplayer.js';
import { bindingsOf, setLine, captureChord, chordLabel, keysChanged, keyCapture } from './keys.js';

// a model's title: scemu's player names its own, the browser's page the machines it knows
// what a model's battery memory holds, in words, and whether MAME's order of it is offered
const XV_MEMORY = 'USER patches, performances and rhythm sets';
const memoryOf = (model) => (MACHINES[model] || {}).memory || XV_MEMORY;
const mameNvram = (model) => (MACHINES[model] || {}).mameNvram !== false;
const titleOf = (name) => (M.info && (M.info.romsets.sets.find((m) => m.name === name) || {}).title) || (MACHINES[name] || {}).title || '?';
// what a model takes, as the host says: its sockets ({ socket, kind }) and its cards
const hardware = (model) => (M.info && M.info.romsets.sets.find((m) => m.name === model)) || { sockets: [], pcm_card: false, data_card: '', simm_slots: 0, scsi_ids: 0, cd_speed: 2, floppy_drives: 0 };
const sockets = (model) => hardware(model).sockets.map((x) => x.socket);
const kindOf = (model, s) => (hardware(model).sockets.find((x) => x.socket === s) || {}).kind;
// the letter the unit prints by a socket, which the settings' letter need not be (the Fantom's SRX are B and C)
const labelOf = (model, s) => (hardware(model).sockets.find((x) => x.socket === s) || {}).label || s;
const index = (s) => s.charCodeAt(0) - 65;
const LIBRARY_PATHS = 'Library Paths';
const PAGES = ['Hardware', 'System', 'States', 'ROM sets', LIBRARY_PATHS, 'MIDI', 'Audio', 'Keys', 'About'];
// the sidebar's groups: the profile's and the machine's, the player's settings, the application's own
const GROUPS = [['PROFILE', ['Hardware', 'System', 'States']], ['SETTINGS', ['ROM sets', LIBRARY_PATHS, 'MIDI', 'Audio', 'Keys']],
	['ABOUT', ['About']]];
// the system settings of system.js: an XV's or a JV's, by its address map (a Sound Canvas's are on its PATCH)
// (or a page of the machine's own: a Korg's global data)
const hasSystem = (ctx) => (!!ctx.map || !!ctx.machine.systemPage) && ctx.machine.system !== false;
// an XV or a JV in a GM mode, which MACHINE leaves it in and which answers no reads
const quietInGm = (ctx) => {
	const F = ctx.machine.family;
	if (!ctx.map || !F.soundMode || !ctx.modes || !ctx.modes.GM)
		return false;
	const p = ctx.map.param(ctx.sys.id, ctx.N.soundMode);
	return /^G[MS]/.test(p.fmt.text(ctx.store.get(ctx.sys, ctx.N.soundMode)));
};
// the pages a machine has: System only where there is a system to edit, the ROM sets and the sound card alone
// without a machine, and the hardware too where the profile's machine did not load (a file it names missing)
const failedLoad = () => !!(M.info && M.info.machine && !M.info.running && M.info.profile);
const pagesOf = (ctx) => PAGES.filter((p) => (p !== 'System' || hasSystem(ctx)) && (p !== 'MIDI' || !!(platform.midi && platform.midi.routing))
	&& (p !== 'Keys' || !!platform.panel)	&& (p !== 'Audio' || !plugin()) && (p !== 'States' || !!platform.browse) && (p !== LIBRARY_PATHS || (!plugin() && !!platform.browse)) && (!ctx.noMachine || p === 'About' || p === 'ROM sets' || p === LIBRARY_PATHS || p === 'Audio' || (p === 'Hardware' && failedLoad())));
// a path that may break after its slashes
const brk = (path) => String(path || '').replace(/\//g, '/\u200b');

// the page's own state, kept while the editor runs: what the host said, the profile and the ROM sets as edited,
// their history, a note
const M = {
	info: null, draft: null, roms: null, note: '', other: {}, wanted: {},
	undo: [], redo: [], seen: new WeakSet(), replaying: false, last: null, lastAt: 0, checks: new Map(),
};
const changed = signal();
let bar = () => {};
// the machine a plugin's: its profile, memory and card kept in the host's project, no profiles of the player's but by
// import and export, the sound and the MIDI the host's
const plugin = () => !!(M.info && M.info.plugin);

const ask = (request) => {
	const got = platform.machine ? platform.machine(request) : null;
	try { return got ? JSON.parse(got) : null; } catch { return null; }
};
const clone = (x) => (x == null ? x : JSON.parse(JSON.stringify(x)));
// the profile's keys as edited, and the settings' ROM set keys
const KEYS = ['model', 'rom', 'roms', 'boards_dir', 'boards', 'pcm_card', 'data_card', 'data_card_protect', 'simm', 'scsi', 'cd_speed', 'floppy', 'nvram', 'nvram_format', 'fix_timer_relink', 'fix_xfer_masked', 'files', 'program_version',
	'system_disk', 'option_board', 'ext_port', 'drive_sounds'];
const keysOf = (p) => (p ? JSON.stringify(KEYS.map((k) => p[k])) : '');
const romsOf = (r) => ({ roms: r.roms, boards: r.boards, rom: Object.fromEntries(r.sets.map((s) => [s.name, s.own])),
	files: Object.fromEntries(r.sets.map((s) => [s.name, Object.fromEntries((s.files || []).filter((f) => f.own).map((f) => [f.role, f.own]))])) });

// What the host says, the edits dropped (fetch) or kept (refresh).  Which ROM sets are found is asked for from the
// first time MACHINE or the profiles' dialog is opened ('get sets': the host looks through the ROM folders for it);
// until then a machine that stands has each set's found null, no versions and no board images found, and its ROM
// sets' looked false.  The host's first look is made on a thread of its own (the answer's looking): the page shows
// what it has and is drawn again once the look is done (redraw, the page's last), and so is a dialog open over it
// that shows which sets are found (lookDone); until then no set is said to be missing.
let looked = false, lookWait = null, redraw = null;
const lookDone = signal();
function getInfo() {
	const a = ask(looked ? 'get sets' : 'get');
	if (a && a.looking && !lookWait)
		lookWait = platform.timer(function wait() {
			if ((ask('looking') || {}).looking)
				return void (lookWait = platform.timer(wait, 100));
			lookWait = null;
			refresh();
			changed.emit();
			bar();
			if (redraw)
				redraw();
			lookDone.emit();
		}, 100);
	return a;
}
function look() {
	if (looked)
		return;
	looked = true;
	if (M.info)
		refresh();
}
// the settings in the unit's memory wanted for its next start, by key (the host's 'wanted')
const wantedNow = () => (M.info && M.info.machine && (ask('wanted') || {}).wanted) || {};
function fetchInfo() {
	M.info = getInfo();
	M.wanted = wantedNow();
	if (!M.info)
		return;
	M.draft = clone(M.info.file || M.info.profile);
	M.roms = romsOf(M.info.romsets);
	M.other = {};
}
function refresh(ctx) {
	if (ctx)
		redraw = () => ctx.render();
	const d = M.draft, r = M.roms;
	M.info = getInfo();
	M.wanted = wantedNow();
	if (M.info) {
		M.draft = d;
		M.roms = r;
	}
}

const saved = () => M.info.file || M.info.profile;
const profileEdited = () => !!M.draft && keysOf(M.draft) !== keysOf(saved());
const romsEdited = () => !!M.roms && JSON.stringify(M.roms) !== JSON.stringify(romsOf(M.info.romsets));
const edited = () => !!M.info && (profileEdited() || romsEdited());
// changes the machine does not run yet: unwritten, or written since it started
const wanting = () => Object.keys(M.wanted).length > 0;
// the profile the machine started from: a start with a medium of its own (LIBRARY's Software: M.info.run, a card or
// a floppy for that start alone) has the file's in its place
const started = () => {
	const p = M.info.profile, r = M.info.run, f = saved();
	return !r || !p || !f ? p : r.key === 'card' ? { ...p, data_card: f.data_card } : { ...p, floppy: f.floppy, system_disk: f.system_disk };
};
const unapplied = () => !!M.info && M.info.machine && (edited() || wanting() || keysOf(M.info.file) !== keysOf(started())
	|| (!!M.info.romdir_now && M.info.romdir_now !== M.info.romdir));

// a profile as its file holds it (src/host/conf.h), and the settings' ROM set keys
const q = (v) => `"${String(v).replace(/\\/g, '\\\\').replace(/"/g, '\\"').replace(/\n/g, '\\n')}"`;
function profileText(p) {
	const out = [`model = ${p.model}`];
	if (p.roms)
		out.push(`roms = ${q(p.roms)}`);
	if (p.rom)
		out.push(`rom = ${q(p.rom)}`);
	if (p.boards_dir)
		out.push(`boards = ${q(p.boards_dir)}`);
	p.boards.forEach((b, i) => {
		if (b)
			out.push(`board = ${q(`${i < 4 ? 'srjv80' : 'srx'}:${String.fromCharCode(65 + i)}=${b}`)}`);
	});
	if (p.pcm_card)
		out.push(`pcm_card = ${q(p.pcm_card)}`);
	if (p.data_card)
		out.push(`data_card = ${q(p.data_card)}`);
	if (p.data_card || p.data_card_protect)
		out.push(`data_card_protect = ${p.data_card_protect ? 'yes' : 'no'}`);
	(p.simm || []).forEach((mb, i) => {
		if (mb)
			out.push(`simm_${'abc'[i]} = ${mb}`);
	});
	(p.scsi || []).forEach((u, id) => {
		if (u)
			out.push(`scsi${id} = ${q(u)}`);
	});
	if (p.cd_speed)
		out.push(`cd_speed = ${p.cd_speed}`);
	if (p.floppy)
		out.push(`floppy = ${q(p.floppy)}`);
	if (p.system_disk)
		out.push(`system_disk = ${q(p.system_disk)}`);
	if (!!p.option_board !== (!!hardware(p.model).option_board && !hardware(p.model).option_board_out))
		out.push(`option_board = ${p.option_board ? 'yes' : 'no'}`);
	if (p.ext_port)
		out.push(`ext_port = ${q(p.ext_port)}`);
	if (p.drive_sounds)
		out.push('drive_sounds = yes');
	if (p.nvram)
		out.push(`nvram = ${q(p.nvram)}`);
	if (p.nvram_format === 'mame')
		out.push('nvram_format = mame');
	if (p.fix_timer_relink)
		out.push('fix_timer_relink = yes');
	if (p.fix_xfer_masked)
		out.push('fix_xfer_masked = yes');
	for (const [role, path] of Object.entries(p.files || {}))
		if (path)
			out.push(`file_${role} = ${q(path)}`);
	if (p.program_version)
		out.push(`program_version = ${p.program_version}`);
	return out.join('\n') + '\n';
}
function romsText(r) {
	const out = [];
	if (r.roms)
		out.push(`roms = ${q(r.roms)}`);
	for (const [m, v] of Object.entries(r.rom))
		if (v)
			out.push(`rom_${m} = ${q(v)}`);
	if (r.boards)
		out.push(`boards = ${q(r.boards)}`);
	for (const [m, files] of Object.entries(r.files || {}))
		for (const [role, path] of Object.entries(files))
			if (path)
				out.push(`file_${m}_${role} = ${q(path)}`);
	return out.join('\n') + '\n';
}
// the ROM sets as edited: the host's answer for the settings written, else asked for those edited
function sets() {
	if (!romsEdited())
		return M.info.romsets;
	const text = romsText(M.roms);
	if (!M.checks.has(text)) {
		const r = ask(`romsets-check\n${text}`);
		M.checks.set(text, r && r.romsets ? r.romsets : M.info.romsets);
	}
	return M.checks.get(text);
}

// a request's answer: an error noted on the page, else then()
const act = (redraw, request, then) => {
	const r = ask(request);
	M.note = r && r.error ? r.error : '';
	if (!r || r.error) {
		redraw();
		return false;
	}
	if (then)
		then();
	return true;
};

// The history of the edits: the profile and the ROM sets as they were, a run of typing into one field a step;
// and the system settings' edits, the store's own steps, undone through the store while still its last
const snap = () => ({ draft: clone(M.draft), roms: clone(M.roms) });
function before(key) {
	const now = platform.now();
	if (!(key && key === M.last && now - M.lastAt < 700)) {
		M.undo.push({ snap: snap() });
		if (M.undo.length > 200)
			M.undo.shift();
		M.redo = [];
	}
	M.last = key;
	M.lastAt = now;
}
const edit = (key, fn) => { before(key); fn(); changed.emit(); bar(); };
function step(ctx, from, to) {
	M.last = null;
	for (let e; (e = from.pop());) {
		if (e.store) {
			const st = ctx.store;
			if (st.topOf(undefined, from === M.undo ? 'undoStack' : 'redoStack') !== e.store)
				continue;
			M.replaying = true;
			try { from === M.undo ? st.undo() : st.redo(); } finally { M.replaying = false; }
			to.push(e);
		} else {
			to.push({ snap: snap() });
			M.draft = e.snap.draft;
			M.roms = e.snap.roms;
			M.other = {};
			ctx.render();
		}
		break;
	}
	bar();
}

// a button that does what it says once the user agrees to its question
const sure = (label, title, question, run) => h('button', { title, onclick: async () => {
	if (await platform.confirm(question))
		run();
} }, label);

// a path as written made whole against the folder it is relative to, and a path's folder
const isWhole = (v) => /^([\\/~]|[A-Za-z]:)/.test(v);
// a path with no doubled slash and none at its end, as the host keeps them
const tidy = (v) => String(v || '').replace(/(.)\/{2,}/g, '$1/').replace(/^\/{2,}/, '/').replace(/([^/:])\/+$/, '$1');
const whole = (v, base) => (!v ? '' : tidy(isWhole(v) || !base ? v : `${base}/${v}`));
const dirOf = (path) => String(path || '').replace(/[\\/][^\\/]*$/, '');
// a "…" button beside a path, where the desktop's file dialogs open: b.kind 'open', 'save' or 'folder', b.title, b.base
// the folder a relative path is in, b.start where to start without a path, b.name a save's, b.filters
const browseButton = (b, value, set) => (platform.browse ? h('button', {
	title: b.kind === 'folder' ? 'Choose the folder' : 'Choose the file',
	onclick: async () => {
		const path = await platform.browse({ kind: b.kind, title: b.title, start: whole(value, b.base) || b.start || '~',
			name: b.name, filters: b.filters || [] });
		if (path) {
			edit(null, () => set(path));
			b.render();
		}
	} }, '…') : null);
// (with b.open, the folder the path names or stands for, opened in the file browser)
const pathRow = (input, b, value, set) => (b && platform.browse ? h('div', { class: 'path' }, input, browseButton(b, value, set),
	b.open !== undefined ? showButton(b.open, b.status) : null) : input);

const field = (label, value, set, o = {}) => h('div', { class: 'ctl' }, h('label', {}, label),
	pathRow(h('input', { type: 'text', value: value || '', placeholder: o.placeholder || '', title: o.title || '',
		oninput: (e) => { edit(label, () => set(e.value)); if (o.live) o.live(); } }), o.browse && { title: label, ...o.browse }, value, set));

// whether the panel's POWER switches the unit off and on, which starts the machine again as APPLY does where the
// profile has changed (a firmware's standby key does not)
const powerKey = (ctx) => !!(ctx.panel && ctx.panel.powerSwitch);
const orPower = (ctx) => (powerKey(ctx) ? '; so does switching the unit off and on with the panel’s POWER' : '');

// WRITE: the profile and the ROM sets as edited into their files; APPLY: that, and the machine started again
function write(ctx) {
	const ok = (!profileEdited() || act(ctx.render, `save\n${profileText(M.draft)}`))
		&& (!romsEdited() || act(ctx.render, `romsets\n${romsText(M.roms)}`));
	if (ok) {
		fetchInfo();
		ctx.status(M.info.machine ? `Written: the changes take effect when applied${powerKey(ctx) ? ' (APPLY, or the panel’s POWER off and on)' : ''}.` : 'Written.');
		ctx.render();
	}
	bar();
	return ok;
}
function apply(ctx) {
	if (write(ctx) && M.info.machine)
		act(ctx.render, `restart${again(ctx)}`);
}

// the tab the editor starts on again after a switch, restart or reset, where it is MACHINE or LIBRARY (the host
// passes it on as the start's mode); else none, the machine's mode's
const again = (ctx) => (ctx.state.mode === 'MACHINE' || ctx.state.mode === 'LIBRARY' ? ` ${ctx.state.mode}` : '');

// A setting the unit's memory keeps that its firmware reads as it starts ('controller N'; the unit's own settings,
// wantSetting: direct.js): only wanted, held by the host until the machine starts again (APPLY, or the panel's
// POWER), the banner up till then; the host's answer, or null
export const want = (ctx, request) => wanted(ctx, ask(request));
export const wantSetting = (ctx, key, value) => wanted(ctx, setting(ctx, key, value));
function wanted(ctx, r) {
	if (!r || r.error)
		ctx.status(`Not taken: ${r ? r.error : 'no answer'}.`);
	M.wanted = wantedNow();
	changed.emit();
	bar();
	ctx.render();
	return r && !r.error ? r : null;
}

// the panel's POWER switched on: the edits written first, as APPLY writes them, for the host to make the machine
// anew of the profile where it has changed; the tab to start on again then
export function switchingOn(ctx) {
	if (M.info && M.info.machine && edited() && !write(ctx))
		ctx.status(`The changes could not be written: ${M.note || 'no answer'}`);
	return again(ctx).trim();
}
// the same machine booted again: the settings wanted are in its memory now
export function switchedOn() {
	if (M.info)
		refresh();
	changed.emit();
	bar();
}

// another profile played: the machine started again with it; the ROM sets as edited written first, as every profile
// finds its set through them, the profile's own edits dropped
async function play(ctx, name) {
	const loss = sendingLoss(), dropped = profileEdited();
	if ((dropped || loss) && !(await platform.confirm(`${dropped ? 'Drop the profile’s changes not written, and play' : 'Play'} the other profile?${loss}`)))
		return;
	if (romsEdited() && !act(ctx.render, `romsets\n${romsText(M.roms)}`))
		return;
	act(ctx.render, `switch ${name}${again(ctx)}`);
}

// The profiles, every model's or one family's or one model's: each played, or deleted with its memory file.  The
// machines are filtered by family, the Sound Canvases one, the JVs and XVs one, and every other series its own, each
// a split button: the family itself, and a list of its machines under the arrow.  The instruments come first, then
// each category of machine that is not one (the samplers), which is one family here whatever its
// makers' series: one button and one head for all of them.
const categoryOf = (set) => (set && set.category) || '';
const familyOf = (set) => categoryOf(set) || (/^SC/.test(set.series || '') ? 'SC' : /^(JV|XV)$/.test(set.series || '') ? 'JV/XV'
	: set.series || set.title);
// the sets in the picker's order: the instruments, then each category in the order the library lists it first
const pickerOrder = (all) => {
	const cats = [...new Set(all.map(categoryOf))].sort((a, b) => (a === '' ? -1 : b === '' ? 1 : 0));
	return cats.flatMap((c) => all.filter((s) => categoryOf(s) === c));
};
function browser(ctx, model = null) {
	let only = model ? { model } : null, open = null;
	const redraw = () => d.update();
	const choose = (o) => { only = o; open = null; redraw(); };
	const build = () => {
		const info = M.info, all = pickerOrder(sets().sets);
		const found = Object.fromEntries(all.map((s) => [s.name, s.found]));
		const fam = Object.fromEntries(all.map((s) => [s.name, familyOf(s)]));
		const order = Object.fromEntries(all.map((s, i) => [s.name, i]));
		const families = [...new Set(all.map(familyOf))];
		const has = (p) => !only || (only.model ? p.model === only.model : fam[p.model] === only.family);
		const count = (test) => info.profiles.filter(test).length;
		const list = info.profiles.filter(has).sort((a, b) => (order[a.model] ?? 99) - (order[b.model] ?? 99) || a.name.localeCompare(b.name));
		const row = (p) => h('div', { class: `prow${p.current ? ' cur' : ''}`, ondblclick: () => !p.current && found[p.model] && play(ctx, p.name) },
			h('div', {}, h('b', {}, p.name), p.current ? h('span', { class: 'tag' }, ' · playing') : null),
			h('div', {}, titleOf(p.model), found[p.model] === false ? h('span', { class: 'warn' }, ' · no ROM set') : null),
			h('div', { class: 'n' }, p.boards ? `${p.boards} board${p.boards === 1 ? '' : 's'}` : 'no boards'),
			h('div', { class: 'hint' }, p.memory ? 'memory saved' : 'factory settings'),
			h('div', { class: 'act' }, p.current ? null : [
				h('button', { class: 'on', disabled: !found[p.model], title: 'Keep this machine’s memory and play that profile',
					onclick: () => play(ctx, p.name) }, 'PLAY'),
				sure('DELETE', `Delete the profile and its memory file: its ${memoryOf(p.model)}`, `Delete the profile ${p.name}? Its memory file goes with it: its ${memoryOf(p.model)}.`,
					() => act(redraw, `delete ${p.name}`, () => { refresh(); redraw(); }))]));
		// the rows under their families' heads where every family is shown
		const rows = [];
		for (const p of list) {
			if (!only && (!rows.length || fam[rows[rows.length - 1].model] !== fam[p.model]))
				rows.push({ head: fam[p.model], model: p.model });
			rows.push(p);
		}
		const drawn = rows.map((r) => (r.head ? h('div', { class: 'pfam' }, r.head) : row(r)));
		// a family's split button: the family, or the one machine of it chosen; its arrow opens the machines' list
		const split = (f) => {
			const models = all.filter((s) => familyOf(s) === f);
			const mine = only && (only.family === f || models.some((s) => s.name === only.model));
			const one = mine && only.model ? models.find((s) => s.name === only.model) : null;
			return h('div', { class: `split${mine ? ' on' : ''}` },
				h('button', { class: mine ? 'on' : '', title: `Every ${f} profile`, onclick: () => choose({ family: f }) },
					one ? one.title : f, h('span', { class: 'n' }, String(count((p) => (one ? p.model === one.name : fam[p.model] === f))))),
				h('button', { class: `caret${mine ? ' on' : ''}`, title: `The profiles of one ${f} machine`,
					onclick: () => { open = open === f ? null : f; redraw(); } }, '▾'),
				open === f ? h('div', { class: 'menu' }, models.map((s) => h('button', {
					class: only && only.model === s.name ? 'on' : '', title: s.found === false ? 'Its ROM set is not found' : '',
					onclick: () => choose({ model: s.name }) },
				h('span', { class: s.found === false ? 'dim' : null }, s.title), h('span', { class: 'n' }, String(count((p) => p.model === s.name)))))) : null);
		};
		const head = h('div', { class: 'prow head' }, ['Profile', 'Machine', 'Boards', 'Memory', ''].map((t, i) => h('div', { class: i === 2 ? 'n' : null }, t)));
		const what = !only ? '' : only.model ? titleOf(only.model) : only.family;
		return [h('h3', {}, 'Profiles'),
			h('div', { class: 'pfilter' }, h('button', { class: only ? '' : 'on', onclick: () => choose(null) }, 'ALL', h('span', { class: 'n' }, String(info.profiles.length))),
				families.map(split)),
			h('div', { class: 'profiles', onclick: () => { if (open) { open = null; redraw(); } } }, rows.length ? [head, ...drawn]
				: h('p', { class: 'hint' }, only ? `No ${what} profile yet.` : 'No profile yet.')),
			h('div', { class: 'hint' }, `In ${info.dir}. Double-click a profile to play it.`),
			M.note ? h('div', { class: 'hint', style: { color: 'var(--warm)' } }, M.note) : null,
			h('div', { class: 'grid', style: { marginTop: '10px' } },
				h('button', { class: 'cool', onclick: () => { d.close(); newProfile(ctx, only && only.model); } }, 'NEW…'),
				h('span', { style: { flex: 1 } }), h('button', { class: 'on', onclick: () => d.close() }, 'Close'))].filter(Boolean);
	};
	M.note = '';
	const d = view.dialog(build, { cls: 'wide', onClose: () => off() });
	const off = lookDone.on(redraw);
}

// NEW: a profile's name and model; made, and played where the model's ROM set is there
function newProfile(ctx, model = null) {
	let all = pickerOrder(sets().sets);
	const first = all.find((s) => s.found) || all[0];
	let mdl = model || (M.info.profile && M.info.profile.model) || (first && first.name) || Object.keys(MACHINES)[0], note = '', from = '';
	// the name: the model's own, or with _1, _2 ... after it where a profile has it already; it follows the machine
	// chosen until it is typed
	const taken = new Set(M.info.profiles.map((p) => p.name));
	const free = (m) => {
		if (!taken.has(m))
			return m;
		let n = 1;
		while (taken.has(`${m}_${n}`))
			n++;
		return `${m}_${n}`;
	};
	let name = free(mdl), typed = false;
	// the profiles of the model whose memory a new one may start as a copy of
	const donors = () => M.info.profiles.filter((p) => p.model === mdl && (p.memory || p.current));
	const ok = (n) => /^[A-Za-z0-9_-][A-Za-z0-9._-]*$/.test(n);
	const create = async () => {
		const n = name.trim();
		if (!ok(n)) {
			note = 'A profile’s name is letters, digits, “-”, “_” and “.”.';
			return d.update();
		}
		const r = ask(`create ${n} ${mdl}${from ? ` ${from}` : ''}`);
		if (!r || r.error) {
			note = r ? r.error : 'Not made.';
			return d.update();
		}
		d.close();
		refresh();
		const set = all.find((s) => s.name === mdl);
		if (set && set.found)
			return play(ctx, n);
		ctx.status(`The profile ${n} is made; the ${titleOf(mdl)}’s ROM set is not found, so it plays once the ROM sets page finds it.`);
		ctx.render();
	};
	const d = view.dialog(() => [h('h3', {}, 'New profile'),
		h('div', { class: 'newprofile' },
			h('div', { class: 'ctl' }, h('label', {}, 'Name'),
				h('input', { type: 'text', value: name, autofocus: true, spellcheck: 'false',
					oninput: (e) => { name = e.value; typed = true; note = ''; } })),
			h('div', { class: 'ctl' }, h('label', {}, 'Machine'),
				h('select', { onchange: (e) => { mdl = e.value; from = ''; if (!typed) name = free(mdl); d.update(); } },
					[...new Set(all.map(categoryOf))].map((c) => {
						const options = all.filter((s) => categoryOf(s) === c).map((s) => h('option', { value: s.name, selected: s.name === mdl },
							s.found === false ? `${s.title} (no ROM set found)` : s.title));
						return c ? h('optgroup', { label: c }, options) : options;
					}))),
			h('div', { class: 'ctl' }, h('label', {}, 'Battery memory'),
				h('select', { onchange: (e) => { from = e.value; } },
					h('option', { value: '', selected: !from }, 'New: the factory settings'),
					donors().map((p) => h('option', { value: p.name, selected: p.name === from }, `A copy of ${p.name}’s${p.current ? ' (playing)' : ''}`))))),
		h('p', { class: 'hint' }, `A profile is one machine with its own boards, cards and memory, kept in ${M.info.dir}.`),
		note ? h('p', { class: 'hint', style: { color: 'var(--warm)' } }, note) : null,
		h('div', { class: 'grid', style: { marginTop: '10px' } }, h('span', { style: { flex: 1 } }),
			h('button', { onclick: () => d.close() }, 'Cancel'),
			h('button', { class: 'cool', onclick: create }, 'CREATE'))].filter(Boolean), { onClose: () => off() });
	// (the sets found, once the host's first look is done)
	const off = lookDone.on(() => { all = pickerOrder(sets().sets); d.update(); });
}

// the banner over both pages while the machine does not run what is edited
function banner(ctx) {
	return live(watchSignal(changed), () => {
		if (!unapplied())
			return h('div');
		return h('div', { class: 'banner' },
			h('span', {}, edited() ? `${plugin() ? 'The instrument’s settings have' : 'The profile has'} changes that take effect when they are applied: APPLY ${plugin() ? 'keeps' : 'writes'} them and starts the machine again${orPower(ctx)}.`
				: `Changes are written that take effect when they are applied: APPLY starts the machine again with them${orPower(ctx)}.`),
			edited() || wanting() ? h('button', { title: 'Back to the profile as its file has it', onclick: () => { before(null); if (wanting()) ask('wanted drop'); fetchInfo(); changed.emit(); ctx.render(); bar(); } }, 'REVERT') : null,
			h('button', { class: 'warm', title: 'Write the changes and start the machine again with them', onclick: () => askApply(ctx) }, 'APPLY'));
	});
}

// what a restart loses of the machine's own (a Korg's sounds still on their way to it), said; '' for nothing
export const restartLoss = (ctx) => (ctx.machine && ctx.machine.restartLoss ? ctx.machine.restartLoss(ctx) : '');
// APPLY, asked first where the restart loses something
async function askApply(ctx) {
	const loss = restartLoss(ctx);
	if (loss && !(await platform.confirm(`Apply the changes and start the machine again?${loss}`)))
		return;
	apply(ctx);
}

// a sentence ended
const stop = (t) => String(t).trim().replace(/([^.])$/, '$1.');
const note = () => (M.note ? h('div', { class: 'hint', style: { color: 'var(--warm)' } }, M.note) : null);

// the profile: what it is, and the ROM set it plays
function overview(ctx) {
	const d = M.draft, info = M.info, p = info.profile;
	if (plugin())
		return section('INSTRUMENT', titleOf(d.model),
			h('table', {}, h('tr', {}, h('td', { class: 'hint k' }, 'ROM set'), h('td', {}, brk(info.romdir)))),
			version(),
			h('div', { class: 'hint' }, 'Settings, memory and card are kept in the project.'),
			platform.browse ? h('div', { class: 'grid' },
				h('button', { title: 'Bring in a profile of the player’s (its file, its battery memory and its card beside it): the machine starts again with it',
					onclick: async () => {
						const loss = sendingLoss();
						if ((edited() || loss) && !(await platform.confirm(`${edited() ? 'Drop the changes not kept, and bring' : 'Bring'} in a profile?${loss}`)))
							return;
						const path = await platform.browse({ kind: 'open', title: 'Import a profile', start: '~', filters: [['Profiles', 'conf']] });
						if (path)
							act(ctx.render, `import ${path}`);
					} }, 'IMPORT PROFILE'),
				h('button', { title: 'Write these settings out as a profile of the player’s, its battery memory and its card beside it',
					onclick: async () => {
						const path = await platform.browse({ kind: 'save', title: 'Export a profile', start: '~', name: `${d.model}.conf`, filters: [['Profiles', 'conf']] });
						if (path)
							act(ctx.render, `export ${path}`, () => ctx.status(`Written: ${path}.`));
					} }, 'EXPORT PROFILE')) : null);
	return section('PROFILE', titleOf(d.model),
		h('table', {},
			h('tr', {}, h('td', { class: 'hint k' }, 'Name'), h('td', {}, h('b', {}, p.name))),
			h('tr', {}, h('td', { class: 'hint k' }, 'File'), h('td', {}, brk(p.path))),
			h('tr', {}, h('td', { class: 'hint k' }, 'ROM set'), h('td', {}, brk(info.romdir)))),
		version(),
		h('div', { class: 'hint' }, 'A profile’s own ROMs override the ROM sets page.'));
	// the program ROM's version, where the set has more than one: the newest unless the profile names another
	function version() {
		const found = info.versions || [];
		if (found.length < 2 || p.model !== d.model)
			return null;
		const own = !!(d.files && d.files.program), kits = describe(d.model).romKits;
		return h('div', { class: 'ctl' }, h('label', {}, 'Program ROM version'),
			h('select', { disabled: own, title: own ? 'The profile’s own program ROM file stands in for the set’s (ROM sets page)'
				: 'Which of the program ROMs found the machine runs; a change takes effect when the machine starts again',
			onchange: (e) => edit(null, () => { d.program_version = e.value; }) },
			h('option', { value: '', selected: !d.program_version }, `${kits ? 'The stock ROM' : 'The newest found'} (${found[0]})`),
			found.map((v) => h('option', { value: v, selected: d.program_version === v }, kits && kits[v] ? `${v} (${kits[v]})` : v))));
	}
}

// a board as the page names it: Roland's by label and title (by its header's name where that starts with the label and
// there is no title), a Korg card, whose label is its series, and another by the name in its header
const boardName = (b) => (b.label === 'M1' || b.label === '01/W' ? b.name || `${b.label} PCM card without a name`
	: b.label && b.title ? `${b.label}: ${b.title}`
	: b.label && !(b.name || '').startsWith(b.label) ? b.label : b.name || '?');
const fileOf = (path) => path.split('/').pop();

// the way to LIBRARY's page of a slot's cards, where the host has the library; null else
const libraryButton = (ctx, page) => (mediaPages(ctx).includes(page)
	? h('button', { title: `Choose one in LIBRARY › ${page}`, onclick: () => ctx.goto('LIBRARY', page) }, 'LIBRARY…') : null);

function boards(ctx) {
	const d = M.draft, info = M.info;
	// those found, Roland's first by label, the same board twice told apart by its file
	const found = (kind) => {
		const list = info.found.filter((f) => f.kind === kind && (!f.fits || f.fits.includes(d.model)))
			.sort((x, y) => (!x.label - !y.label) || boardName(x).localeCompare(boardName(y)) || x.path.localeCompare(y.path));
		const seen = {};
		list.forEach((f) => { seen[boardName(f)] = (seen[boardName(f)] || 0) + 1; });
		return list.map((f) => ({ ...f, shown: seen[boardName(f)] > 1 ? `${boardName(f)} (${fileOf(f.path)})` : boardName(f) }));
	};
	// a dropdown of the images found of a kind, or another file; key keeps "another file" chosen, cur is the profile's
	// value as edited, saved and whole its value and path as written, was what that file is
	const chooser = (key, label, kind, cur, saved, whole, was, set) => {
		const list = found(kind);
		// the profile's path as written, or the same file as one found
		const path = cur === saved ? whole : cur;
		const hit = list.find((f) => f.path === path);
		const other = M.other[key] || (cur && !hit);
		return [
			h('div', { class: 'sock' }, label,
				h('select', { onchange: (e) => {
					M.other[key] = e.value === '\u0001';
					if (M.other[key])
						ctx.render();
					else {
						edit(null, () => set(e.value));
						ctx.render();
					}
				} },
				h('option', { value: '', selected: !cur && !other }, '—'),
				list.map((f) => h('option', { value: f.path === path ? cur : f.path, selected: !other && f.path === path }, f.shown)),
				h('option', { value: '\u0001', selected: other }, 'Another file…'))),
			other ? h('div', { class: 'sock' }, h('span'), h('span'),
				pathRow(h('input', { type: 'text', value: cur, placeholder: 'The image’s path',
					oninput: (e) => edit(`board ${key}`, () => set(e.value)) }),
				{ kind: 'open', title: 'A board image', base: dirOf(info.profile.path), start: info.board_dir, render: ctx.render }, cur, set)) : null,
			other && cur && cur === saved ? h('div', { class: 'sock' }, h('span'), h('span'),
				h('span', { class: 'hint' }, was ? boardName(was) : 'Not a board image')) : null,
		];
	};
	const p = info.profile;
	const socket = (s) => {
		const i = index(s), kind = kindOf(d.model, s);
		return chooser(i, [h('b', { style: { color: 'var(--accent)' } }, labelOf(d.model, s)), h('span', { class: 'hint' }, kind === 'srx' ? 'SRX' : 'SR-JV80')],
			kind, d.boards[i] || '', p.boards[i], p.board_paths[i], p.board_info[i], (v) => { d.boards[i] = v; });
	};
	// the PCM card goes in and out of a running machine at once, where the host changes it (scgui)
	const hot = !!info.running && (ask('pcm-in') || {}).path != null;
	const putCard = (v) => {
		if (hot)
			return insertMedium(ctx, { kind: 'pcm' }, whole(v, dirOf(p.path)) || null);
		edit(null, () => { d.pcm_card = v; });
		used(v);
		ctx.render();
	};
	const card = () => {
		const cur = d.pcm_card || '', path = cur === p.pcm_card ? p.pcm_card_path : cur;
		const is = cur && cur === p.pcm_card ? p.pcm_card_info : info.found.find((f) => f.path === path);
		return h('div', { class: 'sock' }, h('span'), h('span', { class: 'hint' }, 'PCM card'),
			h('div', { class: 'grid' },
				h('span', { class: 'cardname', title: path || null }, !cur ? '—' : is ? boardName(is) : fileOf(path)),
				libraryButton(ctx, 'Expansions') || (platform.browse ? h('button', { title: 'A PCM card image put in the slot', onclick: async () => {
					const got = await platform.browse({ kind: 'open', title: 'A PCM card image', start: dirOf(path) || info.board_dir });
					if (got)
						putCard(got);
				} }, 'INSERT…') : null),
				h('button', { disabled: !cur, title: 'Take the card out of its slot', onclick: () => putCard('') }, 'TAKE OUT')));
	};
	const count = sockets(d.model).length;
	if (!count && !hardware(d.model).pcm_card)
		return null;
	return section('WAVE EXPANSION', count ? `${count} socket${count === 1 ? '' : 's'}` : 'PCM card', sockets(d.model).map(socket),
		hardware(d.model).pcm_card ? card() : null,
		count ? h('div', { class: 'hint' }, `Images found in ${brk(info.board_dir)}.`) : null);
}

function memory(ctx) {
	const d = M.draft, info = M.info;
	if (plugin())
		return section('MEMORY', 'in the project',
			h('div', { class: 'hint' }, memoryOf(d.model) === XV_MEMORY
				? 'The USER memory is kept in the project.'
				: `The ${memoryOf(d.model)} are kept in the project.`),
			h('div', { class: 'grid' },
				sure('FACTORY RESET', 'Start the machine again from a factory reset', memoryOf(d.model) === XV_MEMORY
					? 'Start the machine again from a factory reset? Every USER patch, performance and rhythm set is lost.'
					: `Start the machine again from a factory reset? Its ${memoryOf(d.model)} are lost.`,
					() => act(ctx.render, `reset${again(ctx)}`))),
			hardware(d.model).data_card ? [
				h('div', { class: 'ctl' }, h('label', {}, cardLabel(d.model)),
					h('span', { class: 'hint' }, 'In the slot, kept in the project')),
				h('div', { class: 'grid' }, libraryButton(ctx, 'Memory cards'), h('button', { class: info.profile.data_card_protect ? 'on' : '',
					title: 'The card’s write protect switch', onclick: () => act(ctx.render, `protect ${info.profile.data_card_protect ? 0 : 1}`, () => { refresh(); ctx.render(); }) }, 'PROTECT')),
			] : null);
	return section('MEMORY', info.nvram_kept ? 'kept' : 'not yet saved',
		field('Battery memory file', d.nvram, (v) => { d.nvram = v; }, { placeholder: `${info.profile.name}.nvram, the profile’s own`,
			browse: { kind: 'save', base: dirOf(info.profile.path), start: info.nvram_file, name: `${info.profile.name}.nvram`, render: ctx.render } }),
		h('div', { class: 'hint' }, memoryOf(d.model) === XV_MEMORY
			? `USER memory: ${brk(info.nvram_file)}, written when the machine stops.`
			: `${brk(info.nvram_file)}, written when the machine stops.`),
		mameNvram(d.model) ? h('div', { class: 'ctl' }, h('label', {}, 'File format'),
			h('select', { title: 'MAME keeps the same memory with its bytes in another order', onchange: (e) => edit(null, () => { d.nvram_format = e.value; }) },
				h('option', { value: 'native', selected: d.nvram_format !== 'mame' }, 'scemu'),
				h('option', { value: 'mame', selected: d.nvram_format === 'mame' }, 'MAME (a file MAME uses too)'))) : null,
		h('div', { class: 'grid' },
			h('button', { title: 'Write the battery memory to its file now (it is written when the machine stops too)', onclick: () => act(ctx.render, 'nvram', () => { refresh(); ctx.render(); }) }, 'SAVE NOW'),
			sure('FACTORY RESET', 'Start the machine again from a factory reset', memoryOf(d.model) === XV_MEMORY
				? 'Start the machine again from a factory reset? Every USER patch, performance and rhythm set is lost.'
				: `Start the machine again from a factory reset? Its ${memoryOf(d.model)} are lost.`,
				() => act(ctx.render, `reset${again(ctx)}`))),
		hardware(d.model).data_card ? [
			field(cardLabel(d.model), d.data_card, (v) => { d.data_card = v; },
				{ placeholder: 'none', browse: { kind: 'open', base: dirOf(info.profile.path), start: dirOf(info.profile.path), render: ctx.render } }),
			h('div', { class: 'grid' }, libraryButton(ctx, 'Memory cards'), d.data_card ? h('button', { class: info.profile.data_card_protect ? 'on' : '',
				title: 'The card’s write protect switch', onclick: () => act(ctx.render, `protect ${info.profile.data_card_protect ? 0 : 1}`, () => { refresh(); ctx.render(); }) }, 'PROTECT') : null),
		] : null);
}

// the media used last, every profile's, newest first (the editor's, kept as the favorites are): a path put at the head
const RECENT = 'media-recent';
const recent = () => (platform.storage.get(RECENT) || []).filter((r) => r && r.path);
function used(path) {
	if (!path)
		return;
	const profile = M.info && M.info.profile ? M.info.profile.name : '';
	platform.storage.set(RECENT, [{ path, time: Math.floor(Date.now() / 1000), profile }, ...recent().filter((r) => r.path !== path)].slice(0, 64));
}

// A medium put in a drive of the running machine at once, or taken out with no path: a CD-ROM drive's disc
// ({ kind: 'cd', id }), which scgui keeps in the profile and the draft takes too, so that no banner appears; the
// floppy drive's disk ({ kind: 'fd' }), never kept; the card slot's card ({ kind: 'card' }) and the PCM card
// ({ kind: 'pcm' }), kept as a disc is.
// True where it went in or out.
function insertMedium(ctx, bay, path) {
	const word = bay.kind === 'cd' ? `cd ${bay.id}` : bay.kind === 'fd' ? 'floppy' : bay.kind === 'player' ? `cd-player ${path ? 'insert' : 'eject'}` : bay.kind === 'pcm' ? 'pcm' : 'card';
	return act(ctx.render, path ? `${word} ${path}` : word, () => {
		if (bay.kind !== 'fd' && bay.kind !== 'player') {
			const d = M.draft, spec = bay.kind === 'cd' ? specOf({ kind: 'cd', path: path || '' }) : path || '';
			refresh();
			M.draft = d;
			// where the host kept it (scgui does, a plugin does not)
			const kept = saved();
			if (bay.kind === 'cd' && (kept.scsi || [])[bay.id] === spec)
				d.scsi[bay.id] = spec;
			else if (bay.kind === 'card' && kept.data_card === spec)
				d.data_card = spec;
			else if (bay.kind === 'pcm' && kept.pcm_card === spec)
				d.pcm_card = spec;
		}
		used(path);
		ctx.status(bay.kind === 'cd' ? (path ? `In the CD-ROM drive at SCSI ${bay.id}: ${path}.` : `The disc is out of the CD-ROM drive at SCSI ${bay.id}.`)
			: bay.kind === 'player' ? (path ? `In the CD player: ${path}.` : 'The disc is out of the CD player.')
			: bay.kind === 'fd' ? (path ? `In the drive: ${path}.` : 'The disk is out of the drive.')
				: bay.kind === 'pcm' ? (path ? `In the PCM card slot: ${path}.` : 'The PCM card is out of its slot.')
					: path ? `In the card slot: ${path}.` : 'The card is out of the slot.');
		changed.emit();
		ctx.render();
	});
}
const ejectMedium = (ctx, bay) => insertMedium(ctx, bay, null);

// a SCSI unit as the profile writes it ("cd:PATH", "hd:PATH", "mo:PATH" and "syquest:PATH" the removable disk drives,
// "cd", "mo" or "syquest" an empty drive, a bare path by its extension)
function unitOf(spec) {
	const m = /^(cd|hd|mo|syquest)(?::(.*))?$/i.exec(spec || '');
	if (m)
		return { kind: m[1].toLowerCase(), path: m[2] || '' };
	return spec ? { kind: /\.(iso|cdr|cue)$/i.test(spec) ? 'cd' : 'hd', path: spec } : { kind: '', path: '' };
}
const specOf = (u) => (!['cd', 'hd', 'mo', 'syquest'].includes(u.kind) ? '' : u.path ? `${u.kind}:${u.path}` : u.kind === 'hd' ? 'hd:' : u.kind);

// a machine that boots a system disk (machine.systemDisk)
const systemDisk = (model) => !!describe(model).systemDisk;
// a machine whose Controller is the device chosen at power-on, kept in the profile since it keeps it nowhere (the key
// held at power-on chooses; machine.controller.atPowerOn, the board's own)
const atPowerOn = (model) => (describe(model).controller || {}).atPowerOn != null;
// each SIMM socket's sizes in MB (scemu_set_simm), what the page calls a socket and what it says of the memory
// (machine.simm: { sizes, socket(i), hint }); where a machine says none, sockets A to C of up to 64 MB
const simmOf = (model) => ({ sizes: [0, 16, 32, 64], socket: (n) => `SIMM ${'ABC'[n]}`, hint: null, ...describe(model).simm });

// The SIMM slots (the sample memory), the SCSI units at IDs 0 to 6 and how fast the CD-ROM drives read
function storage(ctx) {
	const d = M.draft, hw = hardware(d.model);
	if (!hw.simm_slots && !hw.scsi_ids)
		return null;
	d.simm = d.simm || [0, 0, 0];
	d.scsi = d.scsi || Array(hw.scsi_ids).fill('');
	const sizes = simmOf(d.model).sizes;
	// the discs in the CD-ROM drives of the running machine, changed while it runs
	const live = M.info.running ? ask('cd-in') : null, drives = (live && live.drives) || [];
	const insert = async (id, now) => {
		const path = await platform.browse({ kind: 'open', title: 'A CD-ROM image', start: dirOf(now) || dirOf(M.info.profile.path),
			filters: [['CD-ROM images', 'iso,cdr,cue']] });
		if (path)
			insertMedium(ctx, { kind: 'cd', id }, path);
	};
	// a disk image another profile names (the library's), asked about before it is connected
	const sharedDisk = (path) => {
		const a = ask('library disks'), p = whole(path, dirOf(M.info.profile.path));
		return ((a && a.items) || []).find((x) => x.path === p && (x.profiles || []).length) || null;
	};
	const hdChosen = (id, was) => (path) => {
		d.scsi[id] = specOf({ kind: 'hd', path });
		const row = sharedDisk(path);
		if (!row)
			return;
		d.scsi[id] = was;
		const to = (p) => { edit(null, () => { d.scsi[id] = specOf({ kind: 'hd', path: p }); }); ctx.render(); };
		platform.timer(() => askShared(ctx, row, () => to(path), to), 0);
	};
	const simm = (i) => h('div', { class: 'ctl' }, h('label', {}, simmOf(d.model).socket(i)),
		h('select', { onchange: (e) => edit(null, () => { d.simm[i] = Number(e.value); }) },
			sizes.map((mb) => h('option', { value: mb, selected: (d.simm[i] || 0) === mb }, mb ? `${mb} MB` : '—'))));
	const unit = (id) => {
		const u = unitOf(d.scsi[id]), drive = drives.find((x) => x.id === id);
		const set = (k, path) => edit(path === undefined ? null : `scsi ${id}`, () => { d.scsi[id] = specOf({ kind: k, path: path === undefined ? u.path : path }); });
		return [
			h('div', { class: 'sock' },
				h('b', { style: { color: 'var(--accent)' } }, String(id)),
				h('span', { class: 'hint' }, 'SCSI'),
				h('select', { onchange: (e) => set(e.value) },
					h('option', { value: '', selected: !u.kind }, '—'),
					h('option', { value: 'cd', selected: u.kind === 'cd' }, 'CD-ROM drive'),
					h('option', { value: 'hd', selected: u.kind === 'hd' }, 'Hard disk'))),
			u.kind ? h('div', { class: 'sock' }, h('span'), h('span'),
				pathRow(h('input', { type: 'text', value: u.path, spellcheck: 'false',
					placeholder: u.kind === 'cd' ? 'An .iso image or a .cue sheet; none for an empty drive' : 'A raw disk image',
					oninput: (e) => set(u.kind, e.value) }),
				{ kind: 'open', title: u.kind === 'cd' ? 'A CD-ROM image' : 'A hard disk image', base: dirOf(M.info.profile.path),
					start: dirOf(M.info.profile.path), filters: u.kind === 'cd' ? [['CD-ROM images', 'iso,cdr,cue']] : [], render: ctx.render },
				u.path, u.kind === 'hd' ? hdChosen(id, d.scsi[id]) : (path) => { d.scsi[id] = specOf({ kind: u.kind, path }); })) : null,
			drive && u.kind === 'cd' ? h('div', { class: 'sock' }, h('span'), h('span'),
				h('div', { class: 'grid' },
					h('span', { class: 'hint', style: { overflowWrap: 'anywhere' }, title: drive.path || '' }, `In the drive: ${drive.path ? fileOf(drive.path) : 'none'}`),
					platform.browse ? h('button', { title: 'Put a disc in the drive now; the machine sees it as a disc changed by hand', onclick: () => insert(id, drive.path) }, 'INSERT…') : null,
					h('button', { disabled: !drive.path, title: 'Take the disc out of the drive now', onclick: () => ejectMedium(ctx, { kind: 'cd', id }) }, 'EJECT'))) : null,
			u.kind === 'hd' && platform.browse ? h('div', { class: 'sock' }, h('span'), h('span'),
				h('div', { class: 'grid' }, h('button', { class: 'cool', title: 'A new disk image, blank or formatted, connected here', onclick: () => newDisk(ctx, id) }, 'NEW IMAGE…'),
					!u.path ? h('span', { class: 'hint' }, 'No image: the unit is left out until it has one.') : null)) : null,
		];
	};
	const total = (d.simm[0] || 0) + (d.simm[1] || 0) + (d.simm[2] || 0);
	const speeds = [1, 2, 4, 8, 16, 32, 48, 64];
	return section('SAMPLE MEMORY AND SCSI', total ? `${total} MB` : 'no SIMMs',
		Array.from({ length: hw.simm_slots }, (_, i) => simm(i)),
		Array.from({ length: hw.scsi_ids }, (_, id) => unit(id)),
		h('div', { class: 'ctl' }, h('label', {}, 'CD-ROM speed'),
			h('select', { title: 'How fast the CD-ROM drives read: faster loads sooner and costs the emulator nothing',
				onchange: (e) => edit(null, () => { d.cd_speed = Number(e.value); }) },
			h('option', { value: 0, selected: !d.cd_speed }, `Default (${hw.cd_speed}×)`),
			speeds.map((x) => h('option', { value: x, selected: d.cd_speed === x }, `${x}×`)))),
		h('div', { class: 'hint' }, `${simmOf(d.model).hint || 'The SIMMs hold the samples the DISK menu loads.'} CD-ROMs are .iso images or .cue sheets (audio discs among them), hard disks raw images. INSERT and EJECT change a running drive’s disc, not the startup one.`));
}

// A sampler's system disk, booted from at once (machine.systemDisk), its option board (the host's hardware) and what
// its EXT CTRL port holds
const EXT_PORTS = [['', 'The model’s own (the mouse)'], ['none', 'Nothing'], ['mouse', 'The mouse (MU-1)'], ['rc100', 'The RC-100'],
	['rc100+mouse', 'The RC-100, the mouse in its jack']];
// the Controller's settings by the model's own names (machine.controller.names), where it names none these
const CONTROLLER_NAMES = ['Panel (LCD)', 'Mouse (CRT)', 'Mouse and RC-100 (CRT)'];
function samplerPage(ctx) {
	const d = M.draft, hw = hardware(d.model);
	if (!(systemDisk(d.model) || hw.option_board_out) || (!hw.floppy_drives && !hw.option_board && !hw.ext_port))
		return null;
	const disk = hw.floppy_drives && systemDisk(d.model) ? [
		h('div', { class: 'sock' }, h('span', { class: 'hint' }, 'System disk'), h('span'),
			pathRow(h('input', { type: 'text', value: d.system_disk || '', spellcheck: 'false', placeholder: 'None: the machine boots from its drive',
				oninput: (e) => edit('system_disk', () => { d.system_disk = e.value; }) }),
			{ kind: 'open', title: 'A system disk image', base: dirOf(M.info.profile.path), start: dirOf(M.info.profile.path),
				filters: [['Floppy images', 'img,ima,out,dsk']], render: ctx.render },
			d.system_disk || '', (path) => { d.system_disk = path; })),
		h('div', { class: 'hint' }, 'Booted from directly and never written, leaving the drive free.'),
	] : null;
	const board = hw.option_board ? h('div', { class: 'ctl' }, h('label', {}, hw.option_board),
		h('select', { title: hw.option_board_out ? 'The 01/W Pro’s wave ROMs in place of the rack’s: the third and fourth banks at their full 16 bits, and a fifth' : `Whether the ${hw.option_board} is fitted (its CRT and EXT CTRL port); the firmware looks for it at power-on`,
			onchange: (e) => edit(null, () => { d.option_board = e.value === 'yes'; }) },
		h('option', { value: 'no', selected: !d.option_board }, 'Not fitted'),
		h('option', { value: 'yes', selected: !!d.option_board }, 'Fitted'))) : null;
	const port = hw.ext_port ? h('div', { class: 'ctl' }, h('label', {}, hw.ext_port),
		h('select', { disabled: !!hw.option_board && !d.option_board, title: hw.option_board && !d.option_board ? `On the ${hw.option_board}, which is not fitted` : 'What is plugged into the port; the machine playing takes it at once, as a hand plugs it in',
			onchange: (e) => {
				edit(null, () => { d.ext_port = e.value; });
				if (M.info.running && M.info.profile.model === d.model)
					act(ctx.render, `ext-port ${e.value}`, () => ctx.render());
			} },
		EXT_PORTS.map(([v, t]) => h('option', { value: v, selected: (d.ext_port || '') === v }, t)))) : null;
	const now = M.info.machine && !atPowerOn(d.model) ? ask('controller') : null;
	const c = atPowerOn(d.model) ? d.controller ?? describe(d.model).controller.atPowerOn ?? 0 : now && now.controller != null ? now.wanted ?? now.controller : null;
	const plugged = atPowerOn(d.model) ? d.ext_port : M.info.profile.ext_port;
	const names = (describe(d.model).controller || {}).names || CONTROLLER_NAMES;
	const control = c == null ? null : [h('div', { class: 'ctl' }, h('label', {}, 'Controller'),
		h('select', { title: atPowerOn(d.model) ? 'The EXT CTRL device the system takes, as the key held at power-on chooses it; a change takes effect when the machine starts again'
			: 'The system’s Controller, kept in its memory; a change takes effect when the machine starts again',
		onchange: (e) => (atPowerOn(d.model) ? edit(null, () => { d.controller = Number(e.value); }) : want(ctx, `controller ${e.value}`)) },
		names.map((t, i) => h('option', { value: i, selected: c === i }, t)))),
		c && hw.option_board && !M.info.profile.option_board ? h('div', { class: 'hint' }, `Without the ${hw.option_board} the system stays on the LCD.`) : null,
		c === 2 && !/rc100/.test(plugged || '') ? h('div', { class: 'hint' }, 'The RC-100 is not on the EXT CTRL port.') : null,
		c === 1 && /^(none|rc100)$/.test(plugged || '') ? h('div', { class: 'hint' }, 'The mouse is not on the EXT CTRL port.') : null];
	const what = [hw.floppy_drives && systemDisk(d.model) ? (d.system_disk ? fileOf(d.system_disk) : 'drive boot') : null,
		hw.option_board ? (d.option_board ? hw.option_board : null) : null].filter(Boolean).join(' · ');
	const out = hw.option_board_out && M.info.running && M.info.profile.model === d.model ? ask('option-board') : null;
	return section('SYSTEM AND OPTIONS', what, disk, board,
		out && out.without ? h('div', { class: 'hint', style: { color: 'var(--warm)' } }, `The machine started without the ${hw.option_board}: ${out.without}.`) : null, port, control,
		hw.ext_port ? h('div', { class: 'hint' }, 'The Controller and the port change when the machine starts again.') : null);
}

// The unit's switch that has it send its panel's edits as data sets, which the editor takes as the unit's own: kept in
// its memory and read as it starts, so only wanted until the machine starts again (APPLY, or the panel's POWER); the
// unit's own name for it where its manual gives one (machine.txEditName)
function txEdit(ctx) {
	const d = M.draft, info = M.info;
	if (!info.running || info.profile.model !== d.model)
		return null;
	const now = setting(ctx, 'tx_edit');
	if (!now || now.error || now.value == null)
		return null;
	const on = (now.wanted ?? now.value) === 1, name = describe(d.model).txEditName;
	return section('PANEL EDITS', on ? 'sent' : 'not sent',
		h('div', { class: 'ctl' }, h('label', {}, 'Send panel edits'),
			h('select', { title: `Whether the unit sends each edit made on its panel as a data set, so that the editor follows it${name ? `: its ${name}` : ''}; a change takes effect when the machine starts again`,
				onchange: (e) => wantSetting(ctx, 'tx_edit', e.value) },
			h('option', { value: 1, selected: on }, 'On'),
			h('option', { value: 0, selected: !on }, 'Off'))),
		h('div', { class: 'hint' }, `The editor follows what is changed on the unit’s panel. ${name ? `The unit’s own ${name}, kept` : 'Kept'} in its memory; a change takes effect when the machine starts again.`));
}

// The SDs' INST StartUp: the sound mode the unit starts in, kept in its memory and read as it starts, so only wanted until
// the machine starts again, as the panel edits' switch
const INST_STARTUP = ['GM2', 'Native', 'GS'];
function instStartup(ctx) {
	const d = M.draft, info = M.info;
	if (!info.running || info.profile.model !== d.model)
		return null;
	const now = setting(ctx, 'inst_startup');
	if (!now || now.error || now.value == null)
		return null;
	const mode = now.wanted ?? now.value;
	return section('START-UP MODE', INST_STARTUP[mode] || '',
		h('div', { class: 'ctl' }, h('label', {}, 'INST StartUp'),
			h('select', { title: 'The sound mode the unit starts in: its own INST StartUp (SYSTEM); a change takes effect when the machine starts again',
				onchange: (e) => wantSetting(ctx, 'inst_startup', e.value) },
			INST_STARTUP.map((t, i) => h('option', { value: i, selected: mode === i }, t)))),
		h('div', { class: 'hint' }, 'The unit’s own INST StartUp (SYSTEM), kept in its memory; a change takes effect when the machine starts again.'));
}

// The SD-90's Sample Rate: the rate its audio clock runs at, every output and USB's audio with it, kept in its memory and
// taken as it starts, so only wanted until the machine starts again, as INST StartUp
const SAMPLE_RATES = ['44.1 kHz', '48.0 kHz'];
function sampleRate(ctx) {
	const d = M.draft, info = M.info;
	if (!info.running || info.profile.model !== d.model)
		return null;
	const now = setting(ctx, 'sample_rate');
	if (!now || now.error || now.value == null)
		return null;
	const rate = now.wanted ?? now.value;
	return section('SAMPLE RATE', SAMPLE_RATES[rate] || '',
		h('div', { class: 'ctl' }, h('label', {}, 'Sample Rate'),
			h('select', { title: 'The rate the unit runs at, its outputs and the computer’s audio with it: its own Sample Rate (SYSTEM); a change takes effect when the machine starts again',
				onchange: (e) => wantSetting(ctx, 'sample_rate', e.value) },
			SAMPLE_RATES.map((t, i) => h('option', { value: i, selected: rate === i }, t)))),
		h('div', { class: 'hint' }, 'The unit’s own Sample Rate (SYSTEM), kept in its memory; a change takes effect when the machine starts again.'));
}

// The floppy drive's disk: an image of 720 KB or 1.44 MB, written in place
function floppy(ctx) {
	const d = M.draft, hw = hardware(d.model);
	if (!hw.floppy_drives)
		return null;
	const set = (path) => edit('floppy', () => { d.floppy = path; });
	// the disk in the drive of the running machine, put in and taken out as the panel's slot and eject key do
	const now = M.info.running ? ask('floppy-in') : null, inDrive = now && now.path != null ? now.path : null;
	const put = (path) => insertMedium(ctx, { kind: 'fd' }, path);
	const insert = async () => {
		const path = await platform.browse({ kind: 'open', title: 'A floppy disk image', start: dirOf(inDrive || whole(d.floppy, dirOf(M.info.profile.path))) || dirOf(M.info.profile.path),
			filters: [['Floppy images', 'img,ima,out,dsk']] });
		if (path)
			put(path);
	};
	return section('FLOPPY DISK', inDrive != null ? (inDrive ? `in the drive: ${fileOf(inDrive)}` : 'the drive empty') : d.floppy ? fileOf(d.floppy) : 'none',
		inDrive != null ? h('div', { class: 'ctl' }, h('label', {}, 'In the drive'), h('span', { style: { overflowWrap: 'anywhere' } }, inDrive || '—')) : null,
		inDrive != null ? h('div', { class: 'grid' },
			platform.browse ? h('button', { title: 'Put a disk image in the drive now, as the panel’s slot does', onclick: insert }, 'INSERT…') : null,
			h('button', { disabled: !inDrive, title: 'Take the disk out of the drive, as the panel’s eject key does', onclick: () => put(null) }, 'EJECT')) : null,
		h('div', { class: 'sock' }, h('span', { class: 'hint' }, 'Startup disk'), h('span'),
			pathRow(h('input', { type: 'text', value: d.floppy || '', spellcheck: 'false', placeholder: 'None: the drive empty at start',
				oninput: (e) => set(e.value) }),
			{ kind: 'open', title: 'The startup disk', base: dirOf(M.info.profile.path), start: dirOf(M.info.profile.path),
				filters: [['Floppy images', 'img,ima,out,dsk']], render: ctx.render },
			d.floppy || '', (path) => { d.floppy = path; })),
		h('div', { class: 'grid' }, h('button', { title: 'A new floppy image, blank or formatted, put in the drive', onclick: () => newFloppy(ctx) }, 'NEW IMAGE…')),
		h('div', { class: 'ctl' }, h('label', {}, 'Drive sounds'),
			h('select', { disabled: !M.info.mame_samples, title: 'The drive’s motor and head heard, from MAME’s floppy samples',
				onchange: (e) => edit(null, () => { d.drive_sounds = e.value === 'yes'; }) },
			h('option', { value: 'no', selected: !d.drive_sounds || !M.info.mame_samples }, 'Off'),
			h('option', { value: 'yes', selected: !!d.drive_sounds && !!M.info.mame_samples }, 'On'))),
		!M.info.mame_samples ? h('div', { class: 'hint' }, 'Drive sounds need MAME’s samples folder (Settings › Library Paths).') : null,
		h('div', { class: 'hint' }, 'INSERT and EJECT don’t change the startup disk. .out images are read only.'));
}

// the card slot as the panel names it
const cardLabel = (model) => {
	const kind = hardware(model).data_card;
	return kind === 'SmartMedia' ? 'MEMORY CARD (SmartMedia)' : `DATA card (${kind})`;
};

// What NEW… makes for a medium ('disk', 'floppy', 'card') on a model: each type a label, the host's word for it (sclib_make),
// what it is, its sizes (MB for a disk, KB for a floppy; none for a card) and, where its volume can be named as it is
// formatted, how many characters the name holds.  Formatted ones only where the host can
// make them (the host has the library); a sampler's hard disks no larger than the 579 MB its format uses.
function newKinds(medium, model, formats) {
	// the machine's own (machine.media: { disk, floppy }, each { sizes, format: the machine's menu that formats a blank
	// one, formatted: [{ label, word, what, name }] the formats the host makes })
	const own = (describe(model).media || {})[medium] || {};
	const made = (sizes) => (!formats ? [] : (own.formatted || []).map((k) => ({ ...k, sizes })));
	if (medium === 'disk') {
		const sizes = own.sizes || [100, 250, 500, 1024, 2048];
		return [{ label: 'Unformatted', word: 'disk', what: own.format ? `Blank: ${own.format} formats it on the machine.` : 'Blank, for the machine to format.', sizes },
			...made(sizes)];
	}
	if (medium === 'floppy') {
		const sizes = own.sizes || [1440, 720];
		return [{ label: 'Unformatted', word: 'floppy', what: 'Blank, for the machine to format.', sizes }, ...made(sizes)];
	}
	// an XV's SmartMedia card: of a size, and blank or as the machine's own format leaves it
	if (hardware(model).data_card === 'SmartMedia' && formats) {
		const sizes = [8, 16, 32, 64, 128], title = (M.info.romsets.sets.find((m) => m.name === model) || {}).title || 'XV';
		return [{ label: 'Unformatted', word: 'card', what: 'A blank SmartMedia card: DISK › Format formats it on the machine.', sizes, size: 32 },
			{ label: 'Formatted', word: 'cardfat', what: 'Formatted as the machine formats it, with its ROLAND folder, ready to save to.', sizes, size: 32,
				name: 11, named: title }];
	}
	return [{ label: 'Blank card', word: 'card', what: hardware(model).data_card === 'SmartMedia' ? 'A blank SmartMedia card, for the machine to format.' : 'A blank card, for the machine to write to.' }];
}
const sizeLabel = (medium, n) => (medium === 'floppy' ? (n === 1440 ? '1.44 MB (2HD)' : '720 KB (2DD)') : n >= 1024 ? `${n / 1024} GB` : `${n} MB`);

// NEW…: a new image of a medium, of a type and size, made where the desktop's save dialog says (starting in the player's
// cards folder or its disks folder, else the profile's), on the host's thread; then(path) once it is made and in the library
function newMedium(ctx, medium, then, o = {}) {
	const model = M.draft.model, st = ask('library-state') || {};
	const kinds = newKinds(medium, model, !!st.formats);
	let kind = kinds[0], size = kind.sizes ? kind.size || kind.sizes[0] : 0, note = '', busy = false, volume = '';
	if (kind.sizes && o.size && kind.sizes.includes(o.size))
		size = o.size;
	const what = medium === 'disk' ? 'hard disk image' : medium === 'floppy' ? 'floppy image' : 'memory card';
	const base = dirOf(M.info.profile.path);
	const start = (medium === 'card' ? M.info.cards : M.info.disks) || base;
	const make = async () => {
		// a hard disk is a VHD, which takes the room of what is written to it; a floppy its sectors as they are
		const name = o.name || (medium === 'disk' ? 'disk.vhd' : medium === 'floppy' ? 'floppy.img' : `${M.info.profile.name}.card`);
		const path = await platform.browse({ kind: 'save', title: `A new ${what}`, start, name,
			filters: medium === 'card' ? [] : medium === 'disk' ? [['Disk images', 'vhd']] : [['Floppy images', 'img']] });
		if (!path)
			return;
		const bytes = medium === 'floppy' ? size * 1024 : size * 1048576;
		// a host without the library (the plugin) makes a blank disk or floppy itself, at once
		if (st.generation == null && medium !== 'card') {
			const r = ask(medium === 'disk' ? `disk-new ${size} ${path}` : `floppy-new ${size} ${path}`);
			if (!r || r.error) {
				note = r ? r.error : 'Not made.';
				return dlg.update();
			}
			dlg.close();
			return then(path, kind);
		}
		// the volume's name goes with a formatted one that holds it
		const named = kind.name ? (volume.trim() || kind.named || '').slice(0, kind.name) : '';
		const r = ask(`library-new ${kind.word} ${bytes}\n${path}${named ? `\n${named}` : ''}`);
		if (!r || r.error) {
			note = r ? r.error : 'Not made.';
			return dlg.update();
		}
		busy = true;
		note = 'Making it…';
		dlg.update();
		const wait = () => {
			const s = ask('library-state') || {};
			if (s.making)
				return platform.timer(wait, 200);
			busy = false;
			if (s.copy_error || s.made !== path) {
				note = `Not made: ${s.copy_error || 'no answer'}.`;
				return dlg.update();
			}
			dlg.close();
			then(path, kind);
		};
		platform.timer(wait, 100);
	};
	const dlg = view.dialog(() => [h('h3', {}, o.title || `New ${what}`),
		h('div', { class: 'hint' }, kinds.length > 1 ? 'Unformatted, or formatted as the machine formats it.' : st.formats || medium === 'card' ? kinds[0].what
			: 'Unformatted: formatted images need a build with the disk image library.'),
		...(kinds.length > 1 ? kinds.map((k) => h('div', { class: `offer choose${k === kind ? ' on' : ''}`, onclick: () => {
			kind = k;
			if (!k.sizes.includes(size))
				size = k.size || k.sizes[0];
			dlg.update();
		} }, h('span', { class: 'pill' }, k.label), h('div', { class: 'what' }, k.what))) : []),
		kind.sizes && kind.sizes.length > 1 ? h('div', { class: 'ctl' }, h('label', {}, 'Size'),
			h('select', { onchange: (e) => { size = Number(e.value); } },
				kind.sizes.map((x) => h('option', { value: x, selected: x === size }, sizeLabel(medium, x))))) : null,
		kind.name ? h('div', { class: 'ctl' }, h('label', {}, 'Volume name'),
			h('input', { type: 'text', size: 16, maxlength: kind.name, value: volume, spellcheck: 'false',
				placeholder: kind.named || (kind.word === 'fat' || kind.word === 'dos' ? 'none' : 'Formatted'), oninput: (e) => { volume = e.value; } })) : null,
		note ? h('div', { class: 'hint', style: { color: busy ? null : 'var(--warm)' } }, note) : null,
		h('div', { class: 'grid' }, h('span', { style: { flex: 1 } }),
			h('button', { disabled: busy, onclick: () => dlg.close() }, 'Cancel'),
			h('button', { class: 'cool', disabled: busy, onclick: make }, 'CHOOSE WHERE…'))].filter(Boolean), { cls: 'mediadlg' });
	return dlg;
}

// MACHINE's NEW IMAGE… for a floppy: the new image put in the drive of a running machine, else made the startup disk
function newFloppy(ctx) {
	return newMedium(ctx, 'floppy', (path, kind) => {
		const put = M.info.running ? ask(`floppy ${path}`) : null;
		if (!put)
			edit(null, () => { M.draft.floppy = path; });
		used(path);
		const format = kind.word === 'floppy' ? ': the machine’s disk menu formats it' : '';
		ctx.status(put && !put.error ? `Made ${path} and put it in the drive${format}.`
			: put ? `Made ${path}, but it is not in the drive: ${put.error}.` : `Made ${path}, the startup disk${format ? `${format} once the machine starts` : ''}.`);
		ctx.render();
	});
}

// MACHINE's NEW IMAGE… for a hard disk: the new image connected at the unit
function newDisk(ctx, id) {
	return newMedium(ctx, 'disk', (path, kind) => {
		const diskFormat = ((describe(M.draft.model).media || {}).disk || {}).format;
		edit(null, () => { M.draft.scsi[id] = specOf({ kind: 'hd', path }); });
		used(path);
		ctx.status(kind.word !== 'disk' ? `Made ${path}, formatted, at SCSI ${id} once the machine starts again.`
			: diskFormat ? `Made ${path}: once the machine runs with it, ${diskFormat} formats it.`
				: `Made ${path}: once the machine runs with it, format it on the machine.`);
		ctx.render();
	}, { title: `New hard disk image · SCSI ${id}`, name: `scsi${id}.vhd`, size: 250 });
}

// The firmware's mistakes the emulator can mend, where the set's program is the version a fix was made for: the
// XV-3080 1.11's hang after quick program changes, the XV-5080's hang when a note comes while the panel reads the
// sample memory
const FIXES = {
	xv3080: { key: 'fix_timer_relink', bit: 1, label: 'Fix timer relink', wrong: 'not version 1.11',
		says: 'The 1.11 firmware can stop answering data requests until it is switched off when program changes come quickly, the more likely while the editor reads the unit.',
		other: 'This program ROM is not the 1.11 firmware the fix was made for, so the machine runs it as it is.' },
	xv5080: { key: 'fix_xfer_masked', bit: 2, label: 'Fix sample memory reads', wrong: 'another on-chip ROM',
		says: 'A note played while the panel reads the sample memory (a Multi-Partial Patch’s PATCH PLAY page) can leave the firmware searching the wave memory for ever: the panel, the sound and MIDI stop until it is switched off.',
		other: 'This on-chip ROM is not the one the fix was made for, so the machine runs it as it is.' },
};
function firmware(ctx) {
	const d = M.draft, info = M.info, f = FIXES[d.model];
	if (!f || info.profile.model !== d.model)
		return null;
	const fits = !!(info.fixes_known & f.bit), on = !!(info.fixes & f.bit);
	return section('FIRMWARE', !fits ? f.wrong : on ? 'fixed' : 'as dumped',
		h('div', { class: 'ctl' }, h('label', {}, f.label),
			h('select', { disabled: !fits, title: 'Whether the machine runs with the firmware’s mistake mended',
				onchange: (e) => edit(null, () => { d[f.key] = e.value === 'on'; }) },
			h('option', { value: 'on', selected: !!d[f.key] }, 'On'),
			h('option', { value: 'off', selected: !d[f.key] }, 'Off'))),
		h('div', { class: 'hint' }, fits
			? `${f.says} Takes effect when the machine starts again.`
			: f.other));
}

// the analog output stage's model, on a machine that has one: on or off, and beside it which build of the stage
// where the model lists more than one, the board's own first.  The profile's, taken at once; the VOLUME knob's menu
// has the same switch, and the page shown is drawn again when that one is used
let stageShown = null;
view.analogChanged = () => { if (stageShown) stageShown(); };
function analogStage(ctx) {
	const d = M.draft, info = M.info;
	stageShown = ctx.render;
	if (!info.running || info.profile.model !== d.model)
		return null;
	const a = (ask('analog') || {}).analog;
	if (!a)
		return null;
	const set = (request) => act(ctx.render, request, () => ctx.render());
	// one control: off, then on, or on a stage with several variants each of them
	const several = a.variants.length > 1;
	const name = (v) => v[0].toUpperCase() + v.slice(1);
	const choose = (value) => {
		if (value === '')
			return set('analog 0');
		if (several)
			ask(`analog-variant ${value}`);
		set('analog 1');
	};
	return section('ANALOG SIMULATION', a.forced_off ? 'left out for this run' : !a.on ? 'off' : several ? a.variant : 'on',
		h('div', { class: 'grid' },
			h('div', { class: 'ctl' }, h('label', {}, 'Analog simulation'),
				h('select', { disabled: a.forced_off, title: 'Whether the sound passes through the model of the unit’s analog circuits, and on a unit with several hardware revisions which one',
					onchange: (e) => choose(e.value) },
				h('option', { value: '', selected: !a.on }, 'Off'),
				several ? a.variants.map((v) => h('option', { value: v, selected: a.on && v === a.variant }, name(v)))
					: h('option', { value: a.variant, selected: a.on }, 'On')))),
		a.forced_off ? h('div', { class: 'hint' }, 'The player was started with --no-analog: the outputs are the D/A converter’s words whatever the profile says.') : null);
}

// why there is no machine (no profile yet, one that cannot be made, one whose machine failed to load), or why the
// profile chosen last was not played
function problem(ctx) {
	const info = M.info, s = sets();
	const failed = info.machine && !info.running && ctx.noMachine ? (ask('progress') || {}).text : '';
	const why = info.problem || failed;
	return !ctx.noMachine && !info.problem ? null : h('div', { class: 'banner' }, h('span', {}, !info.profiles.length
		? (s.sets.some((m) => m.found) ? 'No profile yet: NEW makes one, a machine of a model whose ROM set is found, and starts it.'
			: 'No profile yet: once a model’s ROM set is found, NEW makes a profile of it and the machine starts.')
		: ctx.noMachine && failedLoad() ? `The machine did not start.${why ? ` ${stop(why)}` : ''} Mend the profile on the Hardware page and APPLY, or choose another profile with the name above.`
		: ctx.noMachine ? `No machine is running.${why ? ` ${stop(why)}` : ''} Choose a profile with the name above, or make one with NEW.`
			: `The profile was not played. ${stop(why)}`));
}

// The ROM sets: the directory holding them by MAME's names, a model's own set, where the board images are; each
// model's set found or what it lacks, its profiles and a new one
// a set's file by its role, as the page names it
const roleName = (role) => (role === 'cpu' ? 'CPU’s ROM' : role === 'program' ? 'Program ROM' : role === 'tone' ? 'Tone flash'
	: role.replace(/^wave(\d+)$/, 'Wave ROM $1'));
// a set's files, a path of their own each standing in for the one in the set (`own` the paths as edited, `base` the
// folder relative paths are in, `dir` where the set is)
const fileRows = (ctx, files, own, base, dir, key, set) => files.map((f) => h('div', { class: 'ctl romfile' },
	h('label', {}, roleName(f.role), h('span', { class: 'hint' }, ` · ${f.name}, ${f.size >= 1048576 ? `${f.size / 1048576} MB` : `${f.size / 1024} kB`}`)),
	pathRow(h('input', { type: 'text', value: own[f.role] || '', placeholder: `else ${dir}/${f.name}`, spellcheck: 'false',
		title: `A file of its own for the ${roleName(f.role)}, whatever its name`,
		oninput: (e) => edit(`${key} ${f.role}`, () => set(f.role, e.value)) }),
	{ kind: 'open', title: roleName(f.role), base, start: dir, render: ctx.render }, own[f.role], (v) => set(f.role, v))));
const chevron = (open, toggle, title) => h('button', { class: `chev${open ? ' on' : ''}`, title, onclick: toggle }, open ? '▾' : '▸');

function romSets(ctx) {
	const r = M.roms, s = sets(), info = M.info;
	const opened = M.opened || (M.opened = new Set());
	const toggle = (k) => () => { opened.has(k) ? opened.delete(k) : opened.add(k); ctx.render(); };
	const count = (m) => info.profiles.filter((p) => p.model === m).length;
	const rows = s.sets.flatMap((m) => {
		const own = r.files[m.name] || (r.files[m.name] = {});
		const n = Object.values(own).filter(Boolean).length;
		return [h('div', { class: plugin() ? 'rs-line bare' : 'rs-line' },
			h('div', {}, chevron(opened.has(m.name), toggle(m.name), `The ${m.title}’s files one by one${n ? ` (${n} of their own)` : ''}`),
				h('b', {}, m.title)),
			h('div', {}, pathRow(h('input', { type: 'text', size: 34, value: r.rom[m.name] || '', placeholder: m.dir, spellcheck: 'false',
				title: `The ${m.title}’s own set; else the sets directory’s ${m.name}`,
				oninput: (e) => { edit(`rom ${m.name}`, () => { r.rom[m.name] = e.value; }); ctx.render(); } }),
			{ kind: 'folder', title: `The ${m.title}’s own set`, start: m.dir, render: ctx.render, open: whole(r.rom[m.name], '') || m.dir || '', status: ctx.status }, r.rom[m.name], (v) => { r.rom[m.name] = v; })),
			h('div', { class: m.found ? 'found' : 'missing', title: m.status }, m.found ? 'Found' : m.found == null && info.looking ? 'Looking…' : m.status || 'Not found'),
			// the plugin's instrument keeps its model and has no profiles to list or make
			plugin() ? null : h('div', {}, h('button', { disabled: !count(m.name), title: `The ${m.title}’s profiles`, onclick: () => browser(ctx, m.name) },
				`PROFILES (${count(m.name)})`)),
			plugin() ? null : h('div', {}, h('button', { class: 'cool', title: `A new ${m.title} profile`, onclick: () => newProfile(ctx, m.name) }, 'NEW'))),
		opened.has(m.name) ? h('div', { class: 'romfiles' },
			fileRows(ctx, m.files || [], own, '', m.dir, `file ${m.name}`, (role, v) => { own[role] = v; })) : null];
	});
	return [
		section('ROM SETS', info.looking ? 'looking for them…' : `${s.sets.filter((m) => m.found).length} of ${s.sets.length} found`,
			field('Sets directory', r.roms, (v) => { r.roms = v; }, { placeholder: s.roms_dir, live: ctx.render, title: 'The directory holding the ROM sets by MAME’s names: xv5080, xv3080, jv1080',
				browse: { kind: 'folder', start: s.roms_dir, render: ctx.render, open: whole(r.roms, '') || s.roms_dir || '', status: ctx.status } }),
			h('div', { class: 'hint' }, 'MAME’s files by MAME’s names, in a folder named after the set.'),
			h('div', { class: 'rs-list' }, h('div', { class: `rs-line rs-head${plugin() ? ' bare' : ''}` }, ['Machine', 'Its own set', 'ROMs', ...(plugin() ? [] : ['', ''])].map((t) => h('div', {}, t))), rows),
			field('Board images', r.boards, (v) => { r.boards = v; }, { placeholder: s.board_dir, live: ctx.render, title: 'Where SR-JV80 and SRX images are looked for, by their contents; else the sets directory',
				browse: { kind: 'folder', start: s.board_dir, render: ctx.render, open: whole(r.boards, '') || s.board_dir || '', status: ctx.status } }),
			note()),
	];
}

// the profile's own ROM settings, standing in for the sets page's: its set, its sets directory, its board images,
// and any of its set's files
function profileRoms(ctx) {
	const d = M.draft, info = M.info, p = info && info.profile;
	if (!p || !d)
		return null;
	const set = sets().sets.find((x) => x.name === d.model) || {};
	const folder = (start) => ({ kind: 'folder', base: dirOf(p.path), start, render: ctx.render });
	const files = d.files || (d.files = {});
	const opened = M.opened || (M.opened = new Set());
	const n = Object.values(files).filter(Boolean).length;
	return section('ROMS', 'the profile’s own',
		field('Its own set', d.rom, (v) => { d.rom = v; }, { placeholder: `else ${set.dir || 'the ROM sets above'}`, browse: folder(set.dir || info.romdir) }),
		field('Its own sets directory', d.roms, (v) => { d.roms = v; }, { placeholder: 'else the ROM sets above', browse: folder(dirOf(info.romdir)) }),
		sockets(d.model).length || hardware(d.model).pcm_card
			? field('Its own board images', d.boards_dir, (v) => { d.boards_dir = v; }, { placeholder: 'else the ROM sets above', browse: folder(info.board_dir) }) : null,
		h('div', { class: 'ctl' }, h('label', {}, chevron(opened.has('profile'), () => { opened.has('profile') ? opened.delete('profile') : opened.add('profile'); ctx.render(); },
			'The set’s files one by one'), ` Its own files${n ? ` (${n})` : ''}`)),
		opened.has('profile') ? fileRows(ctx, set.files || [], files, dirOf(p.path), info.romdir, 'profile file', (role, v) => { files[role] = v; }) : null,
		h('div', { class: 'hint' }, 'Relative paths are in the profile’s folder. Read when the machine starts.'));
}

// The sample libraries: folders of floppy, CD and disk images and WAV files, every profile's (scgui's settings), each
// change written at once (the Library Paths page); the LIBRARY tab's Samples page is to find them there
function samplesPage(ctx) {
	const dirs = M.info.samples || [];
	const put = (list) => act(ctx.render, `samples\n${list.join('\n')}`, () => { fetchInfo(); ctx.render(); });
	const add = async () => {
		const path = tidy(await platform.browse({ kind: 'folder', title: 'A sample library’s folder', start: dirs[dirs.length - 1] || '~' }));
		if (path && !dirs.includes(path))
			put([...dirs, path]);
	};
	return [section('SAMPLE LIBRARIES', dirs.length ? `${dirs.length} folder${dirs.length > 1 ? 's' : ''}` : 'none',
		dirs.map((d, i) => h('div', { class: 'grid' }, h('span', { style: { flex: 1, minWidth: 0, whiteSpace: 'nowrap', overflow: 'hidden', textOverflow: 'ellipsis' }, title: d }, d), showButton(d, ctx.status),
			h('button', { title: 'Take the folder off the list (nothing in it is touched)', onclick: () => put(dirs.filter((_, j) => j !== i)) }, 'REMOVE'))),
		h('div', { class: 'grid' }, h('button', { class: 'cool', disabled: dirs.length >= 16, onclick: add }, 'ADD FOLDER…')),
		h('div', { class: 'hint' }, 'Folders of disk images and WAV files, for every profile.')),
	sysexFolders(ctx), mameSamples(ctx)];
}

// The sound library's folders of system exclusive files, every profile's (scgui's settings), the first where LIBRARY
// makes new files; none set, the player's own (scemu/sysex)
function sysexFolders(ctx) {
	const dirs = M.info.sysex || [], own = !!M.info.sysex_own;
	const put = (list) => act(ctx.render, `sysex\n${list.join('\n')}`, () => { fetchInfo(); ctx.render(); });
	const add = async () => {
		const path = tidy(await platform.browse({ kind: 'folder', title: 'A folder of system exclusive files', start: dirs[dirs.length - 1] || '~' }));
		if (path && !dirs.includes(path))
			put([...dirs, path]);
	};
	return section('SYSTEM EXCLUSIVE FILES', own ? `${dirs.length} folder${dirs.length > 1 ? 's' : ''}` : 'the player’s own',
		dirs.map((d, i) => h('div', { class: 'grid' }, h('span', { style: { flex: 1, minWidth: 0, whiteSpace: 'nowrap', overflow: 'hidden', textOverflow: 'ellipsis' }, title: d }, d), showButton(d, ctx.status),
			own ? h('button', { title: 'Take the folder off the list (nothing in it is touched)', onclick: () => put(dirs.filter((_, j) => j !== i)) }, 'REMOVE') : null)),
		h('div', { class: 'grid' }, h('button', { class: 'cool', disabled: !platform.browse || dirs.length >= 16, onclick: add }, 'ADD FOLDER…')),
		h('div', { class: 'hint' }, 'LIBRARY’s files, for every profile; new ones go in the first.'));
}

// MAME's samples folder, whose floppy/ sounds the drives (a profile's Drive sounds), changed at once
function mameSamples(ctx) {
	const dir = M.info.mame_samples || '';
	const put = (path) => act(ctx.render, `mame-samples\n${path}`, () => { fetchInfo(); ctx.render(); });
	const pick = async () => {
		const path = await platform.browse({ kind: 'folder', title: 'MAME’s samples folder', start: dir || '~' });
		if (path)
			put(path);
	};
	return section('MAME SAMPLES', dir ? fileOf(dir) : 'none',
		h('div', { class: 'grid' }, h('span', { style: { flex: 1, overflowWrap: 'anywhere' } }, dir || '—'),
			dir ? showButton(dir, ctx.status) : null,
			platform.browse ? h('button', { onclick: pick }, 'CHOOSE…') : null,
			h('button', { disabled: !dir, onclick: () => put('') }, 'CLEAR')),
		h('div', { class: 'hint' }, 'Its floppy folder’s sounds play for a profile with Drive sounds on. Read when the machine starts.'));
}

// the sound card's buffers offered, in ms: powers of two in the settings' range, and the one set
const bufferChoices = (a) => {
	const [lo, hi] = a.buffers || [2, 32], out = [];
	for (let ms = lo; ms <= hi; ms *= 2)
		out.push(ms);
	return out.includes(a.buffer) ? out : [...out, a.buffer].sort((x, y) => x - y);
};

// the sound card the machine plays through, changed at once (scgui's settings, every profile's), and where each of
// the machine's audio pairs goes: an output to a channel pair of a host device (several on the same channels mixed),
// an input from one (the profile's, taken at once)
function audio(ctx) {
	const info = M.info, a = info.audio;
	const cards = a.devices.filter((x) => x.outputs >= 2);
	return [section('AUDIO', info.running ? `${info.rate} Hz` : 'no machine running',
		h('div', { class: 'ctl' }, h('label', {}, 'Sound card'),
			h('select', { onchange: (e) => act(ctx.render, `audio ${e.value}`, () => { refresh(); ctx.render(); }) },
				h('option', { value: -1, selected: a.device === -1 }, 'The default output'),
				cards.map((x) => h('option', { value: x.index, selected: x.index === a.device }, x.name)))),
		h('div', { class: 'ctl' }, h('label', {}, 'Buffer'),
			h('select', { onchange: (e) => act(ctx.render, `buffer ${e.value}`, () => { refresh(); ctx.render(); }) },
				bufferChoices(a).map((ms) => h('option', { value: ms, selected: ms === a.buffer },
					`${ms} ms${info.running ? `, ${Math.round(info.rate * ms / 1000)} frames` : ''}`)))),
		h('div', { class: 'hint' }, `For every profile; takes effect at once. Use a larger buffer if the sound drops out.${a.latency != null ? ` Latency now ${Math.round(a.latency)} ms.` : ''}`),
		note()),
	a.outputs && a.outputs.length ? routes(ctx, false) : null,
	a.inputs && a.inputs.length ? routes(ctx, true) : null];
}

// a gain's slider, sent as it moves (`request` with the value after it; `keep` notes it in what the page shows); its
// default, as it comes, marked, and a double click or the mark puts it back there
function gainSlider(ctx, value, request, keep, title) {
	const send = (v) => {
		const r = ask(`${request} ${v}`);
		M.note = r && r.error ? r.error : '';
		if (r && !r.error)
			keep(v);
		ctx.render();
	};
	return levelSlider(value, 100, send, { text: gainText, title });
}

// the input's knobs' names on the panels
const KNOB_NAMES = { 'rec-level': 'REC LEVEL', 'rec-level-l': 'REC LEVEL L', 'rec-level-r': 'REC LEVEL R', sens: 'SENS' };
const knobName = (name) => KNOB_NAMES[name] || name;

// the input's knobs (`levels`): each one's place 0-127, its default marked where a full-scale host signal fills the A/D,
// a double click or the mark taking the profile's key away
function knobRows(ctx, levels) {
	return levels.knobs.map((k) => {
		const send = (v) => {
			const r = ask(`level ${k.name} ${v}`);
			M.note = r && r.error ? r.error : '';
			ctx.render();
		};
		const name = knobName(k.name);
		return h('div', { class: 'route-line' },
			h('div', {}, h('b', {}, name)),
			h('div', { class: 'hint' }, 'The panel’s knob'), h('div', {}),
			levelSlider(k.level, k.default, send, { back: 'default',
				title: `${name} before the A/D: all the way down is silent; at the mark a full-scale signal from the computer fills the A/D` }),
			h('div', { class: 'hint' }, k.level === k.default ? 'Full scale at the A/D' : ''));
	});
}

// where a SCSI sampler's drive's disc goes besides its main output: where the player goes, or with the sound card chosen
// DIGITAL IN where there is one
function driveHint(pl) {
	if (!pl.drive)
		return '';
	const main = M.info.audio.outputs[0].name, digital = pl.choices.find((c) => c.key === 'digital');
	return pl.to !== 'card' ? ` A CD-ROM drive’s disc goes there too, and is heard on ${main}.`
		: ` A CD-ROM drive’s disc is heard on ${main}${digital ? ` and feeds ${digital.name}` : ''}.`;
}

// the pairs one way: each one's device and channels, and where it plays now
function routes(ctx, input) {
	const a = M.info.audio, pairs = input ? a.inputs : a.outputs;
	const devices = a.devices.filter((x) => (input ? x.inputs >= 1 : x.outputs >= 2));
	// the channels a device has that way: the sound card's (the settings' device, or the default) for ''
	const channelsOf = (name) => {
		const d = name ? devices.find((x) => x.name === name)
			: a.devices.find((x) => (input ? x.default_input : a.device === -1 ? x.default : x.index === a.device));
		return Math.min(64, d ? (input ? d.inputs : d.outputs) : 2);
	};
	const send = (p, off, channel, device) => act(ctx.render, `route ${input ? 'input' : 'output'} ${p.key} ${off ? 'off' : channel + 1}${device ? ` ${device}` : ''}`,
		() => { refresh(); ctx.render(); });
	const known = (name) => !name || devices.some((x) => x.name === name);
	const line = (p) => {
		const n = channelsOf(p.device), pairsOn = Math.max(1, Math.floor(n / 2));
		const mono = input && n === 1;
		return h('div', { class: 'route-line' },
			h('div', { title: p.mixed || input ? '' : 'Carries what another output already has, so it is off unless routed' }, h('b', {}, p.name)),
			h('select', { title: `The device ${input ? `the ${p.name} hears` : `${p.name} plays on`}`, onchange: (e) => {
				const v = e.value;
				if (v === 'off')
					send(p, true, 0, '');
				else {
					const device = v === 'default' ? '' : v.slice(2), most = Math.floor(channelsOf(device) / 2);
					send(p, false, p.channel / 2 < most ? p.channel : 0, device);
				}
			} },
			h('option', { value: 'off', selected: p.off }, input ? 'Not heard' : 'Not played'),
			h('option', { value: 'default', selected: !p.off && !p.device }, input ? 'The default input' : 'The sound card'),
			!known(p.device) ? h('option', { value: `d:${p.device}`, selected: !p.off }, `${p.device} (not there)`) : null,
			devices.map((x) => h('option', { value: `d:${x.name}`, selected: !p.off && x.name === p.device }, x.name))),
			h('select', { disabled: p.off, title: 'The device’s channels it takes', onchange: (e) => send(p, false, Number(e.value), p.device) },
				mono ? h('option', { value: 0, selected: true }, '1')
					: Array.from({ length: pairsOn }, (_, i) => h('option', { value: 2 * i, selected: 2 * i === p.channel }, `${2 * i + 1}–${2 * i + 2}`))),
			gainSlider(ctx, p.gain, `gain ${input ? 'input' : 'output'} ${p.key}`, (v) => { p.gain = v; },
				`The gain of ${input ? `what the ${p.name} hears` : p.name}: all the way down is silent, a double click as it comes`),
			h('div', { class: 'hint', title: 'Where it plays now, and how often its device has run short' },
				p.off ? '' : `${p.now || ''}${p.dropouts ? ` · ${p.dropouts} dropout${p.dropouts === 1 ? '' : 's'}` : ''}`));
	};
	// where the host's player and LIBRARY's previews go: the sound card or one of the inputs, with the CD player's level
	// (a SCSI sampler's drive's disc goes there too, and to the main output)
	const pl = input ? ask('player-to') : null;
	const player = pl && !pl.error ? [h('div', { class: 'route-line' },
		h('div', {}, 'Player and previews go to'),
		h('select', { title: 'Where LIBRARY’s previews and the CD player are heard',
			onchange: (e) => act(ctx.render, `player-to ${e.value}`, () => { refresh(); ctx.render(); }) },
			pl.choices.map((c) => h('option', { value: c.key, selected: c.key === pl.to }, c.name))),
		h('div', {}),
		a.cd_gain != null ? gainSlider(ctx, a.cd_gain, 'gain cd', (v) => { a.cd_gain = v; },
			`How loud the CD player is${pl.drive ? `, and a disc playing in a drive in ${M.info.audio.outputs[0].name}` : ''}: all the way down is silent`) : h('div', {}),
		h('div', {})),
	h('div', { class: 'hint', style: { marginLeft: '144px' } }, `Where LIBRARY’s previews and the CD player are heard.${driveHint(pl)}`)] : null;
	// the input's knobs
	const levels = input ? ask('levels') : null;
	const knob = levels && levels.knobs && levels.knobs.length ? knobRows(ctx, levels) : null;
	return section(input ? 'INPUTS' : 'OUTPUTS', `${pairs.length} ${pairs.length === 1 ? 'pair' : 'pairs'}`,
		h('div', { class: 'route-list' }, pairs.map(line), knob, player),
		h('div', { class: 'hint' }, input
			? 'Takes effect at once.'
			: 'Outputs on the same channels are mixed. Takes effect at once.'));
}

// The computer's keys that press the panel's, the running model's: each binding from the defaults or keys.conf, changed
// or put back to its default at once (keys.conf written, the panel reading it again), and one added by pressing it.
// A model's own lines go in its section; keys held together and the [all] section are keys.conf's to write by hand.
const panelKeys = {};                    // model -> [{ name, label }] once panel/<model>.json is read
const MODS_BARE = { Shift: 'shift', Control: 'ctrl' };
function keysPage(ctx) {
	const model = ctx.machine.id;
	if (!panelKeys[model]) {
		panelKeys[model] = [];
		platform.load(`panel/${model}.json`, 'json').then((map) => {
			const names = map ? [...map.keys, ...[map.knob, map.dial].filter((x) => x && x.push).map((x) => ({ name: x.push }))] : [];
			panelKeys[model] = names.map((k) => ({ name: k.name, label: k.label || k.name.replace(/-left$/, ' ◀').replace(/-right$/, ' ▶').replace(/-/g, ' ').toUpperCase() }));
			ctx.render();
		});
	}
	const file = ask('keys') || { path: 'keys.conf', text: null };
	// plain keys first, then with Shift, Ctrl and Alt; the function keys and the letters in their order
	const order = (c) => { const p = c.split('+'), k = p.pop(); return `${['', 'shift', 'ctrl', 'ctrl+shift', 'alt'].indexOf(p.join('+')) + 1}${/^f\d/.test(k) ? 1 : k.length > 1 ? 0 : 2}`; };
	const list = bindingsOf(model, file.text).sort((a, b) => order(a.chord).localeCompare(order(b.chord))
		|| a.chord.localeCompare(b.chord, undefined, { numeric: true }));
	const write = (text) => {
		const got = ask(`keys-write\n${text}`);
		M.note = got && got.error ? `${got.error}.` : '';
		keysChanged.emit();
		ctx.render();
	};
	// a model's line back to what the defaults give is taken out
	const set = (chord, value) => {
		const b = list.find((x) => x.chord === chord);
		write(setLine(file.text, model, chord, b && b.section === model && b.from === 'file' && value === b.default ? null : value));
	};
	const reset = (b) => write(setLine(file.text, b.section, b.chord, null));
	const keyLabel = (v) => (v === 'none' ? 'Nothing' : v === 'dial+' ? 'VALUE dial ▶' : v === 'dial-' ? 'VALUE dial ◀'
		: v.split('+').map((n) => ((panelKeys[model].find((k) => k.name === n) || {}).label || n.toUpperCase())).join(' + '));
	const choices = (value) => {
		const own = ['none', ...panelKeys[model].map((k) => k.name), 'dial+', 'dial-'];
		return [...(value == null || own.includes(value) ? [] : [value]), ...own].map((v) => h('option', { value: v, selected: v === value }, keyLabel(v)));
	};
	const line = (b) => h('div', { class: 'route-line' },
		h('div', {}, h('b', {}, chordLabel(b.chord))),
		h('select', { title: `What ${chordLabel(b.chord)} presses on the panel`, onchange: (e) => set(b.chord, e.value) }, choices(b.value)),
		b.from === 'file' ? h('button', { title: b.default ? `Back to ${keyLabel(b.default)}` : 'Take the binding out', onclick: () => reset(b) }, b.default ? 'Default' : 'Remove') : h('div'),
		h('div', { class: 'hint' }, b.from === 'file' ? b.section === 'all' ? 'keys.conf, shared' : 'keys.conf' : b.section === 'all' ? 'shared' : ''));
	// the line being added: waiting for a key, then its panel key
	const adding = M.keyAdd && M.keyAdd.model === model ? M.keyAdd : null;
	const stopCapture = () => { keyCapture.take = null; };
	const capture = () => {
		M.keyAdd = { model, chord: null, waiting: true, bare: null };
		keyCapture.take = (e, down) => {
			const a = M.keyAdd;
			if (down && e.key === 'Escape' && !e.ctrlKey && !e.shiftKey && !e.altKey) {
				M.keyAdd = null;
				stopCapture();
			} else if (down && MODS_BARE[e.key])
				a.bare = MODS_BARE[e.key];
			else if (down) {
				const chord = captureChord(e);
				if (!chord)
					return;
				a.chord = chord;
				a.bare = null;
			} else if (MODS_BARE[e.key] && a.bare === MODS_BARE[e.key] && !a.chord)
				a.chord = a.bare;
			if (a && a.chord && !down) {
				a.waiting = false;
				stopCapture();
			}
			ctx.render();
		};
		ctx.render();
	};
	const had = adding && adding.chord ? list.find((b) => b.chord === adding.chord) : null;
	const addLine = !adding ? h('div', { class: 'route-line' }, h('div'),
		h('button', { title: 'Press the computer’s key (with Shift, Ctrl or Alt) to bind; Escape gives up', onclick: capture }, 'Add a key…'))
		: adding.waiting ? h('div', { class: 'route-line' }, h('div', {}, h('b', {}, adding.chord ? chordLabel(adding.chord) : '…')),
			h('div', { class: 'hint' }, 'Press the key, with Shift, Ctrl or Alt if wanted; Escape gives up.'),
			h('button', { onclick: () => { M.keyAdd = null; stopCapture(); ctx.render(); } }, 'Cancel'))
		: h('div', { class: 'route-line' }, h('div', {}, h('b', {}, chordLabel(adding.chord))),
			h('select', { title: `What ${chordLabel(adding.chord)} presses on the panel`, onchange: (e) => { M.keyAdd = null; set(adding.chord, e.value); } },
				h('option', { value: '', selected: true }, had ? `Now ${keyLabel(had.value)}: choose…` : 'Choose a panel key…'), choices(null)),
			h('button', { onclick: () => { M.keyAdd = null; ctx.render(); } }, 'Cancel'));
	return [h('div', { class: 'machine' },
		section('KEYS', `${ctx.machine.title} · ${list.length} bound`,
			h('div', { class: 'route-list' }, list.map(line), addLine),
			h('div', { class: 'hint' }, `The computer’s keys that press the panel’s, while no text box has them. Changes are written to ${brk(file.path)} at once, in the ${ctx.machine.title}’s own section; keys held together and the lines for every model are the file’s to edit by hand.`),
			note()))];
}

// The machine's MIDI: each of its ports tied to one of the host's devices (the status line's ties, the SC-8850's port
// groups C and D with them), the devices the playlist's song goes to as well, a port group each, the times the
// playlist's songs play a loop (the player's, kept in the settings), and whether its MIDI OUT sends active sensing
// (kept in the profile)
function midiPage(ctx) {
	const R = platform.midi.routing, r = R.get() || { inputs: [], outputs: [] };
	const groups = r.groups || 2, letters = 'ABCD'.slice(0, groups).split('');
	const tie = (k, list, label, title) => h('div', { class: 'ctl' }, h('label', {}, label),
		h('select', { title, onchange: (e) => {
			const got = R.tie(k, e.value);
			M.note = got && got.error ? `${got.error}.` : '';
			ctx.render();
		} }, h('option', { value: '' }, '—'), list.map((n) => h('option', { value: n, selected: n === r[k.replace('-', '_')] }, n))));
	const ports = plugin()
		? [section('INPUTS AND OUTPUT', `${groups} port groups`,
			h('div', { class: 'hint' }, `The host plays the unit through the instrument’s MIDI ports, ${letters.map((l, i) => (r.ports && r.ports[i]) || `MIDI IN ${l}`).join(', ')}, and hears its MIDI OUT on the instrument’s output.`))]
		: [section('INPUTS AND OUTPUT', `${groups} port groups`,
				letters.map((l, i) => tie(l.toLowerCase(), r.inputs, (r.ports && r.ports[i]) || `MIDI IN ${l}`,
					`The device that plays the unit’s ${(r.ports && r.ports[i]) || `${groups > 2 ? 'port group' : 'MIDI IN'} ${l}`}`)),
				tie('out', r.outputs, 'MIDI OUT', 'The device the unit’s MIDI OUT plays'),
				h('div', { class: 'hint' }, 'For every profile.')),
			section('THE PLAYLIST’S SONG', 'as well as the machine',
				letters.map((l) => tie(`song-${l.toLowerCase()}`, r.outputs, `Port ${l}`, `A device the song’s port ${l} goes to as well, for a unit beside the emulated one`)),
				h('div', { class: 'hint' }, 'The playlist plays to these too.')),
			r.loops == null ? null : section('LOOPS', r.loops === 1 ? 'played once' : `played ${r.loops} times`,
				h('div', { class: 'ctl' }, h('label', {}, 'A song’s loop'),
					h('select', { title: 'The times a song’s loop is played before the song goes on: the one between a Standard MIDI File’s loopStart and loopEnd markers, or one a Recomposer song repeats for ever',
						onchange: (e) => act(ctx.render, `song-loops ${e.value}`, () => ctx.render()) },
					[...new Set([1, 2, 3, 4, 5, 6, 8, 10, 16, r.loops])].sort((x, y) => x - y)
						.map((n) => h('option', { value: String(n), selected: n === r.loops }, n === 1 ? 'Once' : n === 2 ? 'Twice' : `${n} times`)))),
				h('div', { class: 'hint' }, 'For every profile, and for the songs read in from now on.'))];
	const kept = plugin() ? 'Kept in the project' : 'Kept in the profile';
	return [
		h('div', { class: 'machine' },
			ports,
			r.usb == null ? null : section('USB', r.usb ? 'a computer connected' : 'no computer',
				h('div', { class: 'ctl' }, h('label', {}, 'Computer'),
					h('select', { title: 'Whether the player is a computer on the unit’s USB, plugged in or out at once',
						onchange: (e) => act(ctx.render, `usb ${e.value}`, () => ctx.render()) },
					h('option', { value: '1', selected: !!r.usb }, 'Connected'),
					h('option', { value: '0', selected: !r.usb }, 'Not connected'))),
				h('div', { class: 'hint' }, `${word(ctx, 'USB: the computer plays parts A and B. MIDI: MIDI IN 1 and 2 do.')} ${kept}.`)),
			section('ACTIVE SENSING', r.sensing ? 'sent' : 'not sent',
				h('div', { class: 'ctl' }, h('label', {}, 'From the MIDI OUT'),
					h('select', { title: 'Whether the unit’s MIDI OUT sends active sensing (FE), as the unit does',
						onchange: (e) => act(ctx.render, `sensing ${e.value}`, () => ctx.render()) },
					h('option', { value: '1', selected: !!r.sensing }, 'Sent'),
					h('option', { value: '0', selected: !r.sensing }, 'Not sent'))),
				h('div', { class: 'hint' }, `${kept}, and taken at once.`))),
		note()];
}

// The machine's states: those of its model in the states' folder, newest first, as the library lists sounds: one
// chosen, loaded with a double-click, a new one saved as the machine stands; renamed, deleted, or any file loaded or
// saved elsewhere.  A state carries the media it was saved with: one saved with a disc the machine does not have will
// not load, and a hard disk missing or written since is asked about first.
const two = (n) => String(n).padStart(2, '0');
const stamp = () => { const d = new Date(); return `${d.getFullYear()}${two(d.getMonth() + 1)}${two(d.getDate())}-${two(d.getHours())}${two(d.getMinutes())}${two(d.getSeconds())}`; };
const stemOf = (path) => fileOf(path).replace(/\.state$/, '');
const when = (t) => { const d = new Date(t * 1000); return `${d.getFullYear()}-${two(d.getMonth() + 1)}-${two(d.getDate())} ${two(d.getHours())}:${two(d.getMinutes())}`; };
const played = (sec) => `${Math.floor(sec / 60)}:${two(Math.floor(sec % 60))}`;

async function loadState(ctx, path) {
	const c = ask(`state-check ${path}`);
	if (!c || c.error || c.refuse) {
		M.note = c ? c.error || c.refuse : 'Not loaded.';
		return ctx.render();
	}
	const loss = sendingLoss();
	if ((c.warn || loss) && !(await platform.confirm(`${c.warn ? `${c.warn} ` : ''}Load the state${c.warn ? ' anyway' : ''}?${loss}`)))
		return;
	if (act(ctx.render, `state-load ${path}`)) {
		sendingCut();
		ctx.status(`Loaded: ${stemOf(path)}.`);
		ctx.render();
	}
}

function renameState(ctx, path) {
	let name = stemOf(path), note = '';
	const go = () => {
		const r = ask(`state-rename ${path}\n${name.trim()}`);
		if (!r || r.error) {
			note = r ? r.error : 'Not renamed.';
			return d.update();
		}
		M.stateSel = `${dirOf(path)}/${name.trim()}.state`;
		d.close();
		ctx.render();
	};
	const d = view.dialog(() => [h('h3', {}, 'Rename the state'),
		h('div', { class: 'ctl' }, h('label', {}, 'Name'),
			h('input', { type: 'text', value: name, autofocus: true, spellcheck: 'false', oninput: (e) => { name = e.value; note = ''; } })),
		note ? h('p', { class: 'hint', style: { color: 'var(--warm)' } }, note) : null,
		h('div', { class: 'grid', style: { marginTop: '10px' } }, h('span', { style: { flex: 1 } }),
			h('button', { onclick: () => d.close() }, 'Cancel'),
			h('button', { class: 'cool', onclick: go }, 'RENAME'))].filter(Boolean));
}

function statesPage(ctx) {
	const info = M.info, p = info.profile || {};
	const got = ask('states') || { dir: '', states: [] };
	const filter = (M.stateFilter || '').toLowerCase();
	const all = !!M.stateAll;
	const list = got.states.filter((x) => (all || !x.profile || x.profile === p.name)
		&& (!filter || stemOf(x.path).toLowerCase().includes(filter) || (x.profile || '').toLowerCase().includes(filter)));
	if (!list.some((x) => x.path === M.stateSel))
		M.stateSel = list.length ? list[0].path : null;
	const chosen = () => list.find((x) => x.path === M.stateSel);
	const picked = signal();
	const media = (x) => (x.media.length ? x.media.map((m) => h('div', { class: m.path && !m.there ? 'warn' : null,
		title: m.path ? `${m.path}${m.there ? '' : ' (not there now)'}` : 'An empty drive' },
	`${m.kind === 'fd' ? 'Floppy' : `SCSI ${m.id} ${m.kind.toUpperCase()}`}: ${m.path ? fileOf(m.path) : 'empty'}${m.path && !m.there ? ' (missing)' : ''}`)) : h('span', { class: 'hint' }, x.profile ? 'none' : '?'));
	const row = (x) => live(watchSignal(picked), () => h('div', { class: `srow${x.path === M.stateSel ? ' sel' : ''}${x.fits ? '' : ' dim'}`,
		title: x.fits ? x.path : `${x.path}: saved with another ROM set or other boards, so this machine cannot take it`,
		onclick: () => { M.stateSel = x.path; picked.emit(); }, ondblclick: () => x.fits && loadState(ctx, x.path) },
	h('b', {}, stemOf(x.path)), h('span', {}, when(x.time)), h('span', {}, x.profile || '—'),
	h('span', { class: 'n' }, played(x.seconds)), h('span', { class: 'm' }, media(x)),
	h('span', { class: 'n' }, x.size >= 1048576 ? `${Math.round(x.size / 1048576)} MB` : `${Math.ceil(x.size / 1024)} kB`)));
	const head = h('div', { class: 'srow head' }, ['Name', 'Saved', 'Profile', 'Ran', 'Media', 'Size'].map((t, i) => h('span', { class: i === 3 || i === 5 ? 'n' : null }, t)));
	const save = () => {
		const path = `${got.dir}/${p.name || p.model}-${stamp()}.state`;
		if (act(ctx.render, `state-save ${path}`)) {
			M.stateSel = path;
			ctx.status(`Saved: ${stemOf(path)}.`);
			ctx.render();
		}
	};
	const elsewhere = async (saving) => {
		const path = await platform.browse(saving
			? { kind: 'save', title: 'Save the machine’s state', start: got.dir, name: `${p.name || p.model}-${stamp()}.state`, filters: [['States', 'state']] }
			: { kind: 'open', title: 'Load a state of this machine', start: got.dir, filters: [['States', 'state']] });
		if (!path)
			return;
		if (!saving)
			return loadState(ctx, path);
		if (act(ctx.render, `state-save ${path}`))
			ctx.status(`Saved: ${path}.`);
	};
	const tools = () => {
		const x = chosen();
		return [
			h('button', { class: 'on', disabled: !x || !x.fits || !info.running, title: 'Put the machine in the selected state (double-click does the same)', onclick: () => loadState(ctx, x.path) }, 'LOAD'),
			h('button', { class: 'cool', disabled: !info.running, title: 'Save the whole machine as it stands, as a new state', onclick: save }, 'SAVE NEW'),
			h('button', { disabled: !x, onclick: () => renameState(ctx, x.path) }, 'RENAME…'),
			x ? sure('DELETE', 'Delete the selected state’s file', `Delete the state ${stemOf(x.path)}?`, () => act(ctx.render, `state-delete ${x.path}`, () => ctx.render())) : h('button', { disabled: true }, 'DELETE'),
			h('button', { disabled: !info.running, title: 'Load a state file from anywhere', onclick: () => elsewhere(false) }, 'LOAD FILE…'),
			h('button', { disabled: !info.running, title: 'Save a state file anywhere', onclick: () => elsewhere(true) }, 'SAVE AS…'),
		];
	};
	const search = h('input', { type: 'text', placeholder: 'Search name or profile', value: M.stateFilter || '', autofocus: M.stateTyping,
		oninput: (e) => { M.stateFilter = e.value; M.stateTyping = true; ctx.render(); } });
	M.stateTyping = false;
	return [
		h('div', { class: 'grid' },
			h('button', { class: all ? '' : 'on', onclick: () => { M.stateAll = false; ctx.render(); } }, `${(p.name || 'THIS PROFILE').toUpperCase()}`),
			h('button', { class: all ? 'on' : '', onclick: () => { M.stateAll = true; ctx.render(); } }, `EVERY ${titleOf(p.model).toUpperCase()}`),
			search, h('span', { class: 'hint' }, 'Click selects; double-click loads.')),
		listSection('STATES', `${list.length} saved`, list.length ? [head, ...list.map(row)]
			: h('p', { class: 'hint' }, filter ? 'No state matches.' : 'No state saved yet: SAVE NEW saves the machine as it stands.')),
		live(watchSignal(picked), () => h('div', { class: 'grid' }, ...tools())),
		h('div', { class: 'hint' }, `In ${brk(got.dir)}. Loads into the same model, ROM set and boards.`),
		note()];
}

// ABOUT: the application, its version and licence, the licences of what the build has built in (about/*.txt, the
// host's, a file only for what the build linked), and thanks.  `only` keeps one to the player or the plugin.
const LIBRARIES = [
	['sljit', 'sljit', 'Machine code for the CPUs’ and the DSPs’ programs'],
	['quickjs', 'QuickJS-ng', 'The editor’s JavaScript'],
	['rcm2smf', 'rcm2smf', 'Recomposer songs played', 'player'],
	['quickdom', 'quickdom', 'The editor’s document, layout and drawing'],
	['nanovg', 'NanoVG', 'Vector drawing'],
	['stb', 'stb_truetype, stb_image', 'Type and pictures read'],
	['pugl', 'PUGL', 'The window'],
	['nfd', 'Native File Dialog Extended', 'The desktop’s file dialogs'],
	['libsamplerate', 'libsamplerate', 'The resampler'],
	['portaudio', 'PortAudio', 'The sound card', 'player'],
	['portmidi', 'PortMidi', 'The MIDI devices', 'player'],
	['synthfs', 'synthfs', 'Sampler disks and wave boards'],
	['miniz', 'miniz', 'Zip files'],
	['clap', 'CLAP', 'The plugin’s interface', 'plugin'],
	['noto', 'Noto Sans', 'Type'],
	['dejavu', 'DejaVu Sans', 'Type'],
];
const THANKS = [
	['giulioz', 'for reverse engineering the XP and LSP chips, and for help with the XV, SP, MEQ and TVF chips'],
	['nukeykt', 'for reverse engineering the GP (the SC-55’s sound chip)'],
	['kode54', 'for reverse engineering Sound Canvas VA and its synth engine, the reference for the first XP implementation'],
	['R. Belmont, AJR, Olivier Galibert, Juergen Buchmueller and David Haywood', 'for MAME’s H8/500, SH-2 and MCS-96 '
		+ 'cores, the oracles the H8/500, SH-2 and 80C196KB cores were fuzz-tested against'],
	['Jesus Ramos', 'for MAME’s SH7709S, whose cycle counts the SH-3 core takes'],
];
const ABOUT = { texts: null };
function about(ctx) {
	if (!ABOUT.texts) {
		ABOUT.texts = {};
		Promise.all(['version', 'scemu', ...LIBRARIES.map(([id]) => id)].map((id) =>
			platform.load(`about/${id}.txt`, 'text').then((t) => { ABOUT.texts[id] = t; }, () => {})))
			.then(() => ctx.render());
	}
	const t = ABOUT.texts, mine = plugin() ? 'plugin' : 'player';
	// a blank line held open, as the window's pre-wrap drops an empty one
	const text = (s) => h('div', { class: 'licence' }, s.replace(/\r\n?/g, '\n').trim().replace(/^[ \t]*$/gm, '\u00a0'));
	return [h('div', { class: 'about' },
		section('SOUND-CARCASS', '',
			h('table', {},
				h('tr', {}, h('td', { class: 'hint k' }, 'Application'), h('td', {}, h('b', {}, 'sound-carcass'))),
				h('tr', {}, h('td', { class: 'hint k' }, 'Version'), h('td', {}, t.version ? t.version.trim() : 'unknown')),
				h('tr', {}, h('td', { class: 'hint k' }, 'Licence'), h('td', {}, 'BSD 3-Clause')),
				h('tr', {}, h('td', { class: 'hint k' }, 'Source'), h('td', {}, 'https://github.com/superctr/sound-carcass'))),
			h('div', { class: 'hint' }, 'An emulator of Roland’s sample-playback modules. Not affiliated with Roland Corporation.')),
		section('THANKS', '', THANKS.map(([who, what]) => h('div', { class: 'thanks' }, h('b', {}, who), ` ${what}.`))),
		t.scemu ? section('LICENCE', 'sound-carcass', text(t.scemu)) : null,
		LIBRARIES.filter(([id, , , only]) => t[id] && (!only || only === mine))
			.map(([id, title, what]) => section(title, what, text(t[id]))))];
}

// what the browser's page can say: the machine run.py started, and the system settings
function shown(ctx) {
	const cards = Object.entries((ctx.run && ctx.run.cards) || {});
	return [
		h('div', { class: 'hint' }, 'Profiles are chosen in scemu’s player.'),
		h('div', { class: 'machine' },
			section('UNIT', ctx.machine.title, h('div', { class: 'grid' }, cards.length
				? cards.map(([s, c]) => h('span', {}, h('b', { style: { color: 'var(--accent)' } }, s.toUpperCase()), ` ${c}`))
				: h('span', { class: 'hint' }, 'No boards fitted.')))),
		hasSystem(ctx) ? (ctx.machine.systemPage ? ctx.machine.systemPage(ctx, {}) : systemPage(ctx)) : null,
	];
}

// a page's name of before, kept by the editor's storage or given by a script, as it is now
const OLD_NAMES = { Samples: LIBRARY_PATHS };
const pageAlias = (sub) => OLD_NAMES[sub] || sub;

// the page shown: without a machine, not the profile's
const sub = (ctx) => {
	let want = pageAlias(ctx.state.sub.MACHINE || PAGES[0]);
	if (!PAGES.includes(want))
		want = ctx.state.sub.MACHINE = PAGES[0];
	return pagesOf(ctx).includes(want) ? want : ctx.noMachine ? 'ROM sets' : PAGES[0];
};

export const machinePage = {
	// (the host's: live while the editor cannot reach the unit, where it is turned on or another chosen; System the unit's)
	unit: (ctx) => sub(ctx) === 'System',
	// a page's name of before as it is now (a script's, the page tours')
	alias: pageAlias,
	// the Library Paths page's name where the editor has it (LIBRARY's sidebar goes there), else null
	libraryPaths(ctx) {
		if (!M.info)
			fetchInfo();
		return M.info && pagesOf(ctx).includes(LIBRARY_PATHS) ? LIBRARY_PATHS : null;
	},
	// a key of the profile as last written (the running one's where none is written yet), asked afresh
	setting(key) {
		const info = ask('get');
		const p = info && (info.file || info.profile);
		return p ? p[key] : undefined;
	},
	// the profile playing, and the profiles' dialog, for the status line wherever the editor is (or with it put away)
	profileName() {
		if (!M.info)
			fetchInfo();
		return M.info && M.info.profile ? M.info.profile.name : null;
	},
	pick(ctx) {
		look();
		if (!M.info)
			fetchInfo();
		if (M.info)
			browser(ctx);
	},
	navOf(ctx) {
		if (!M.info)
			fetchInfo();
		if (!M.info)
			return null;
		const pages = pagesOf(ctx);
		return GROUPS.map(([g, list]) => [g === 'PROFILE' && plugin() ? 'INSTRUMENT' : g, list.filter((p) => pages.includes(p))])
			.filter(([, list]) => list.length);
	},
	build(ctx) {
		bar = () => ctx.barChanged && ctx.barChanged();
		redraw = () => ctx.render();
		const first = !looked;
		look();
		if (!M.info)
			fetchInfo();
		else if (!first)
			refresh();
		if (!M.info)
			return shown(ctx);
		if (!M.draft && M.info.profile)
			fetchInfo();
		// the store's steps from here on are this page's too
		if (ctx.store)
			ctx.store.undoStack.forEach((e) => M.seen.add(e));
		if (sub(ctx) === 'About')
			return about(ctx);
		if (sub(ctx) === 'Audio')
			return [problem(ctx), banner(ctx), audio(ctx)];
		if (sub(ctx) === 'Keys')
			return [problem(ctx), banner(ctx), keysPage(ctx)];
		if (sub(ctx) === 'MIDI')
			return [problem(ctx), banner(ctx), midiPage(ctx)];
		if (sub(ctx) === 'States')
			return [problem(ctx), banner(ctx), statesPage(ctx)];
		if (sub(ctx) === LIBRARY_PATHS)
			return [problem(ctx), banner(ctx), samplesPage(ctx)];
		if (sub(ctx) === 'ROM sets' || !M.info.profile)
			return [problem(ctx), banner(ctx), romSets(ctx)];
		if (sub(ctx) === 'System')
			return [problem(ctx), banner(ctx), quietInGm(ctx) ? h('div', { class: 'hint' },
				'The unit is in a GM mode, where it answers no requests: what is shown was read before. A sound tab other than GM takes it out.') : null,
				ctx.machine.systemPage ? ctx.machine.systemPage(ctx, { want: (key, value) => wantSetting(ctx, key, value) }) : systemPage(ctx)];
		return [problem(ctx), banner(ctx), note(),
			h('div', { class: 'machine' }, overview(ctx), memory(ctx), boards(ctx), samplerPage(ctx), storage(ctx), floppy(ctx), analogStage(ctx), txEdit(ctx), instStartup(ctx), sampleRate(ctx), firmware(ctx), profileRoms(ctx)),
			(MACHINES[M.draft.model] || {}).toCome ? h('div', { class: 'hint' }, MACHINES[M.draft.model].toCome) : null];
	},
	reads(ctx) { return hasSystem(ctx) && (!M.info || (!ctx.noMachine && sub(ctx) === 'System')) ? systemReads(ctx) : []; },
	title(ctx) { return M.info ? (M.info.profile ? M.info.profile.name : 'No profile') : `${ctx.machine.title} · machine`; },
	where() { return M.info ? 'The emulator’s machine' : 'The unit'; },
	// the mode bar's name, UNDO, REDO, NEW (for READ) and WRITE, where there are profiles
	bar(ctx) {
		if (!M.info)
			return null;
		if (plugin())
			return {
				dirty: edited(),
				undo: { can: M.undo.length > 0, run: () => step(ctx, M.undo, M.redo) },
				redo: { can: M.redo.length > 0, run: () => step(ctx, M.redo, M.undo) },
				write: { can: edited(), title: 'Keep the changes in the project (they take effect when applied)', run: () => write(ctx) },
			};
		return {
			dirty: edited(),
			pick: () => browser(ctx), pickTitle: 'Choose, make or delete a profile',
			undo: { can: M.undo.length > 0, run: () => step(ctx, M.undo, M.redo) },
			redo: { can: M.redo.length > 0, run: () => step(ctx, M.redo, M.undo) },
			read: { label: 'NEW', cls: 'cool', title: 'A new profile: its name and its machine', can: true, run: () => newProfile(ctx) },
			write: { can: edited(), title: 'Write the profile and the ROM sets to their files (they take effect when applied)', run: () => write(ctx) },
		};
	},
	// a system setting's edit on the page, a step of its history
	storeHistory(ctx) {
		const top = ctx.store.undoStack[ctx.store.undoStack.length - 1];
		if (!top || M.replaying || M.seen.has(top))
			return;
		M.seen.add(top);
		M.undo.push({ store: top });
		M.redo = [];
	},
	// what the host says of the machine at the start: none (no profile yet, or one whose machine cannot be made)
	// puts the editor on the ROM sets, its only page then
	start(ctx, failed) {
		fetchInfo();
		if (!M.info)
			return false;
		ctx.noMachine = !M.info.machine || failed;
		if (ctx.noMachine || (!plugin() && !M.info.profiles.length) || (sets().looked !== false && !sets().sets.some((s) => s.found))) {
			ctx.state.mode = 'MACHINE';
			ctx.state.sub.MACHINE = failed && failedLoad() ? 'Hardware' : 'ROM sets';
		}
		return ctx.noMachine;
	},
};

// what LIBRARY's MEDIA pages share with this page: the profile as the host has it and as edited, the model's
// hardware, the edits and their banner, the units' specs, paths made whole, the new images' dialogs, and the media put
// in and taken out of the running machine
export const machineMedia = {
	state: () => {
		if (!M.info)
			fetchInfo();
		return M;
	},
	ask, hardware, labelOf, edit, banner, refresh, unitOf, specOf, whole, dirOf, fileOf, newMedium,
	insertMedium, ejectMedium, used, recent, edited, look,
	// the profile as edited written and the machine started again with it (APPLY), the editor back on this tab
	apply,
	// the machine started again with a medium of its own for that start alone: a card in the slot ('card', '' none) or a
	// disk in the floppy drive with no instant boot ('floppy'); true where the host took it
	runWith: (ctx, key, path) => act(ctx.render, `run ${key}${again(ctx)}\n${path || ''}`),
};
useMachine(machineMedia);

// The card slots and the floppy drive on the panel (panel.js), a slot 'card', 'pcm' or 'fd': the image in it ('' nothing;
// null where the host changes none while the machine runs), one put in or taken out (no path) as LIBRARY's pages do
// it, the images of its kind used last (those the library lists for the model; without a library, by their names), where a file dialog starts, and
// the card's PROTECT switch set
const SLOT_FILES = { fd: /\.(img|ima|out|dsk)$/i, card: /\.(card|img|vhd)$/i, pcm: /sopcm/i };
const SLOT_ASKS = { fd: 'floppy-in', card: 'card-in', pcm: 'pcm-in' }, SLOT_PAGES = { fd: 'floppies', card: 'cards', pcm: 'expansions' };
export const panelMedia = (ctx) => ({
	held: (slot) => {
		const a = ask(SLOT_ASKS[slot]);
		return a && a.path != null ? a.path : null;
	},
	insert: (slot, path) => {
		if (!M.info)
			fetchInfo();
		if (!M.info)
			return false;
		const ok = insertMedium(ctx, { kind: slot }, path);
		if (!ok && M.note)
			ctx.status(M.note);
		return ok;
	},
	recent: (slot) => {
		const lib = ask(`library ${SLOT_PAGES[slot]}`);
		const items = ((lib && lib.items) || []).filter((x) => slot !== 'pcm' || x.kind === 'pcm');
		const listed = items.length ? new Set(items.map((x) => x.path)) : null;
		return recent().filter((r) => (listed ? listed.has(r.path) : SLOT_FILES[slot].test(r.path)));
	},
	start: (slot, now) => {
		if (!M.info)
			fetchInfo();
		return dirOf(now) || (M.info && ((slot === 'card' && M.info.cards) || (slot === 'pcm' && M.info.board_dir) || dirOf(M.info.profile.path))) || undefined;
	},
	protect: (on) => {
		const r = ask(`protect ${on ? 1 : 0}`);
		if (r && r.error)
			ctx.status(r.error);
		else if (M.info)
			refresh();
		ctx.render();
	},
});
