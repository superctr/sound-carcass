// LIBRARY's MEDIA pages: the board, card, disk, disc and floppy images the host's library found under the user's
// folders (scgui's library requests), listed for the machine's sockets, drives and slots and put in them from the list.
// A page follows the hardware: Expansions where the model has sockets or a PCM card slot, Hard disks and Sample CDs
// where it has SCSI IDs, Sample CDs where the host's CD player feeds it, Floppies where it has a floppy drive, Memory
// cards where it has a card slot; Software first where it runs more than one program (software.js).  A board and a hard
// disk go through MACHINE's draft and its banner; a disc, a floppy, a memory card and a PCM card go in and out of the
// running machine at once.  Without the library (the plugin, the
// browser) there are none.

import { h, live, signal, watchSignal, holdHandlers } from './ui.js';
import { platform } from './platform.js';
import { describe } from './machine_kit.js';
import { view } from './view.js';
import { cdBar, cdChanged, cdPlay } from './cdplayer.js';
import { sendDumps } from './dumps.js';
import { importFile } from './library.js';
import * as syx from './syx.js';
import { listedFiles, fileOf, contentsText, pins, setPinned, recentFiles, usedFile, addFile, filesHere, newFileDialog, sendAll,
	restoreDialog, modelOfItem, cachedFile } from './libfiles.js';
import { librarySources } from './soundbrowser.js';
import { softwarePage, hasSoftware } from './software.js';

// MACHINE's profile, draft and dialogs (machine.js's machineMedia), handed over by machine.js as it loads
let MM = null;
export const useMachine = (m) => { MM = m; };

const ROW = 26;
// what each page lists and how it says it
const PAGES = {
	Expansions: { key: 'expansions', head: 'EXPANSION BOARDS', one: 'board', many: 'boards', what: 'expansion boards', mine: 'INSTALLED', types: 'Every type' },
	'Hard disks': { key: 'disks', head: 'HARD DISK IMAGES', one: 'image', many: 'images', what: 'hard disk images', mine: 'CONNECTED', types: 'Every format' },
	'Sample CDs': { key: 'cds', head: 'SAMPLE CDS', one: 'disc', many: 'discs', what: 'sample CDs', mine: 'IN A DRIVE', types: 'Every format' },
	Floppies: { key: 'floppies', head: 'FLOPPY DISKS', one: 'image', many: 'images', what: 'floppy images', mine: 'IN THE DRIVE', types: 'Every type' },
	'Memory cards': { key: 'cards', head: 'MEMORY CARDS', one: 'card', many: 'cards', what: 'memory cards', mine: 'IN THE SLOT', types: 'Every type' },
	Sysex: { key: 'sysex', head: 'SYSTEM EXCLUSIVE FILES', one: 'file', many: 'files', what: 'system exclusive files', mine: null, types: 'Every model' },
};
const COLUMNS = [['name', 'NAME'], ['type', 'TYPE'], ['info', 'CONTENTS'], ['size', 'SIZE'], ['where', 'FOLDER'], ['at', 'IN']];
const SYSEX_COLUMNS = [['name', 'NAME'], ['type', 'MODEL'], ['info', 'CONTENTS'], ['size', 'SIZE'], ['where', 'FOLDER']];

const ask = (request) => MM.ask(request);
// a row's file: a profile's memory is listed as "memory:MODEL:FILE"
const fileOfRow = (x) => x.path.replace(/^memory:[^:]*:/, '');
// where the library's folders are chosen: the plugin reads scgui's
const pathsPlace = () => ((MM.state().info || {}).plugin ? 'scgui’s MACHINE › Library Paths' : 'MACHINE › Library Paths');
const hasLibrary = () => {
	const s = platform.machine && MM ? ask('library-state') : null;
	return !!(s && s.generation != null);
};

// the pages the playing machine has, by its hardware
export function mediaPages(ctx) {
	if (ctx.noMachine || !hasLibrary())
		return [];
	const M = MM.state();
	if (!M.info || !M.info.profile || !M.draft)
		return [];
	const hw = MM.hardware(M.draft.model);
	return [...(hasSoftware(M.draft.model) ? ['Software'] : []), ...Object.keys(PAGES).filter((p) => (p === 'Expansions' ? hw.sockets.length > 0 || hw.pcm_card
		: p === 'Sample CDs' ? hw.scsi_ids > 0 || cdPlayerOf(M.draft.model) : p === 'Hard disks' ? hw.scsi_ids > 0
			: p === 'Floppies' ? hw.floppy_drives > 0 || !!ctx.machine.diskDumps : p === 'Sysex' ? takesSysex(ctx) : !!hw.data_card))];
}

// whether the machine takes a file's Data Sets: one with sound kinds the browser lists (libfiles.js), and a sampler
const takesSysex = (ctx) => filesHere(ctx) || sampler(ctx) || !!ctx.machine.dumps;
// a sampler whose Data Sets name places in the memory it has loaded, no sound chosen a place
// (machine.dataSetsInPlace)
const sampler = (ctx) => !!(ctx.map && ctx.machine.dataSetsInPlace);

// a sampler's messages into its memory as they are, each to the place it names, once that is agreed to
function sendToPlaces(ctx, name, bytes) {
	const msgs = syx.parse(bytes, ctx.map.addrBytes).filter((m) => m.ok && m.model.length === 1 && m.model[0] === ctx.map.modelId[0]);
	if (!msgs.length)
		return ctx.status(`${name}: no ${ctx.map.model} data sets in it.`);
	const go = async () => {
		await syx.send(ctx, msgs, 0, (n, of) => ctx.status(`Sending ${name}: ${n} of ${of}…`));
		ctx.status(`${name}: ${msgs.length} data set${msgs.length === 1 ? '' : 's'} sent.`);
		ctx.reload();
	};
	const d = view.dialog(() => [h('h3', {}, name),
		h('p', { class: 'hint' }, `${msgs.length} data set${msgs.length === 1 ? '' : 's'}, each to the place in the unit’s memory it names:`
			+ ' the parameters there are replaced. No sample’s wave is sent.'),
		h('div', { class: 'grid', style: { marginTop: '12px' } },
			h('button', { onclick: () => d.close() }, 'Cancel'),
			h('button', { class: 'on', onclick: () => { d.close(); go(); } }, 'Send'))]);
	return null;
}

// an entry's messages (or, entry -1, a file's own) into the running machine through LIBRARY's import, which asks where
// each sound goes
async function sendSyx(ctx, name, index, path) {
	const r = ask(`library-syx ${index}\n${path}`);
	if (!r || !r.hex)
		return ctx.status(`Not sent: ${r && r.error ? r.error : 'no answer'}.`);
	const bytes = new Uint8Array(r.hex.length / 2);
	for (let k = 0; k < bytes.length; k++)
		bytes[k] = parseInt(r.hex.substr(2 * k, 2), 16);
	if (ctx.machine.dumps)
		sendDumps(ctx, name, bytes);
	else if (sampler(ctx))
		sendToPlaces(ctx, name, bytes);
	else
		await importFile(ctx, name, bytes);
}

// an image read and its entries listed, or null where it cannot be
async function entriesOf(path) {
	for (let k = 0; k < 100; k++) {
		const s = contentsOf(path);
		if (s.state === 'error')
			return null;
		if (s.state !== 'reading')
			return CV.entries;
		await platform.sleep(50);
	}
	return null;
}

// a floppy's sounds into a machine with no drive: its one file's, or the one chosen, since each fills the whole memory
async function sendDisk(ctx, row) {
	const viewed = CV.path, entries = await entriesOf(row.path);
	const files = (entries || []).map((e, i) => ({ e, i })).filter(({ e }) => e.k === 'volume' && (e.x || '').split(' ').includes('syx'));
	if (viewed !== row.path && !pageState(ctx, 'Floppies').view)
		ask('library-view');
	if (!files.length)
		return ctx.status(`${row.name}: no sounds in it to send.`);
	const send = ({ e, i }) => sendSyx(ctx, files.length > 1 ? `${row.name}, ${e.n}` : row.name, i, row.path);
	if (files.length === 1)
		return send(files[0]);
	return ask3(`${row.name} holds ${files.length} files`, 'Each is a whole memory of sounds: the one sent replaces the machine’s.',
		files.map((f) => ({ pill: 'FILE', what: f.e.n, label: 'SEND…', run: () => send(f) })), []);
}

// a size as the list says it
export function sizeText(n) {
	if (n === 1474560)
		return '1.44 MB';
	if (n === 737280)
		return '720 KB';
	// what is less than a kilobyte in bytes, so that a small file is not 0 KB
	if (n < 1024)
		return n === 1 ? '1 byte' : `${n} bytes`;
	if (n < 1048576)
		return `${Math.round(n / 1024)} KB`;
	const mb = n / 1048576;
	if (mb >= 1024)
		return `${(mb / 1024).toFixed(1)} GB`;
	return Number.isInteger(mb) || mb >= 10 ? `${Math.round(mb)} MB` : `${mb.toFixed(1)} MB`;
}

const two = (n) => String(n).padStart(2, '0');
function whenText(t) {
	const d = new Date(t * 1000), now = new Date();
	const day = `${d.getFullYear()}-${two(d.getMonth() + 1)}-${two(d.getDate())}`;
	const today = day === `${now.getFullYear()}-${two(now.getMonth() + 1)}-${two(now.getDate())}`;
	return today ? `today ${two(d.getHours())}:${two(d.getMinutes())}` : day;
}

// the favorites, the playing profile's
const favKey = () => `media-favorites:${MM.state().info.profile.name}`;
const favorites = () => new Set(platform.storage.get(favKey()) || []);
function toggleFavorite(path) {
	const f = favorites();
	if (f.has(path))
		f.delete(path);
	else
		f.add(path);
	platform.storage.set(favKey(), [...f]);
}

// The bays of a page: each a socket, a SCSI ID with a unit, the floppy drive or the card slot, with its pill, the path
// the draft and the running profile give it (draft, run) or the running machine holds (live), and how a file goes
// in (how: 'draft' through MACHINE's draft, 'live' into the running machine)
// the type filter's value for the discs with audio tracks
const CDDA = '\u0001cdda';
// a machine with no drive of its own and a digital input (machine.cdPlayer): an audio disc goes in a CD player wired
// to it (the host's), and a sample heard from a disc's contents goes where the player's sound does
const cdPlayerOf = (model) => !!describe(model).cdPlayer;

function baysOf(ctx, page) {
	const M = MM.state(), d = M.draft, p = M.info.profile, hw = MM.hardware(d.model);
	const base = MM.dirOf(p.path), w = (v) => MM.whole(v || '', base);
	const running = !!M.info.running;
	if (page === 'Sysex')
		return [];
	if (page === 'Expansions') {
		const out = hw.sockets.map((s) => {
			const i = s.socket.charCodeAt(0) - 65;
			return { pill: `XP-${MM.labelOf(d.model, s.socket)}`, kind: s.kind, how: 'draft', draft: w(d.boards[i]), run: p.board_paths[i] || '',
				set: (v) => { d.boards[i] = v; } };
		});
		// a PCM card goes in and out of a running machine at once, where the host changes it (scgui)
		const pcm = hw.pcm_card && running ? (ask('pcm-in') || {}).path : null;
		if (pcm != null)
			out.push({ pill: 'PCM', kind: 'pcm', how: 'live', live: pcm, bay: { kind: 'pcm' } });
		else if (hw.pcm_card)
			out.push({ pill: 'PCM', kind: 'pcm', how: 'draft', draft: w(d.pcm_card), run: p.pcm_card_path || '', set: (v) => { d.pcm_card = v; } });
		return out;
	}
	if (page === 'Sample CDs' && cdPlayerOf(d.model))
		return running ? [{ pill: 'CD', how: 'live', live: (ask('cd-player') || {}).path || '', bay: { kind: 'player' } }] : [];
	if (page === 'Hard disks' || page === 'Sample CDs') {
		const cd = page === 'Sample CDs';
		const drives = cd && running ? ((ask('cd-in') || {}).drives || []) : [];
		const out = [];
		for (let id = 0; id < hw.scsi_ids; id++) {
			const u = MM.unitOf((d.scsi || [])[id]), r = MM.unitOf(p.scsi[id]);
			if (cd) {
				const drive = drives.find((x) => x.id === id);
				if (drive)
					out.push({ pill: `CD${id}`, id, how: 'live', live: drive.path || '', bay: { kind: 'cd', id } });
				else if (u.kind === 'cd' || r.kind === 'cd')
					out.push({ pill: `CD${id}`, id, how: 'draft', draft: u.kind === 'cd' ? w(u.path) : '', run: r.kind === 'cd' ? w(r.path) : '',
						set: (v) => { d.scsi[id] = MM.specOf({ kind: 'cd', path: v }); } });
			} else if (u.kind === 'hd' || r.kind === 'hd')
				out.push({ pill: `HD${id}`, id, how: 'draft', draft: u.kind === 'hd' ? w(u.path) : '', run: r.kind === 'hd' ? w(r.path) : '',
					set: (v) => { d.scsi[id] = v ? MM.specOf({ kind: 'hd', path: v }) : ''; } });
		}
		return out;
	}
	if (page === 'Floppies')
		return running ? [{ pill: 'FD', how: 'live', live: (ask('floppy-in') || {}).path || '', bay: { kind: 'fd' } }] : [];
	// a card goes in and out of a running machine at once, an XV's SmartMedia card and a JV's DATA card alike
	if (hw.data_card && running)
		return [{ pill: 'CARD', how: 'live', live: (ask('card-in') || {}).path || '', bay: { kind: 'card' } }];
	if (hw.data_card === 'SmartMedia')
		return [];
	return [{ pill: 'CARD', how: 'draft', draft: w(d.data_card), run: w(p.data_card), set: (v) => { d.data_card = v; } }];
}

// a bay's hold on a path: 'in' (the machine runs with it and the draft keeps it), 'pending' (the draft's alone),
// 'leaving' (the running machine's alone), or null
function holdOf(b, path) {
	if (b.how === 'live')
		return b.live && b.live === path ? 'in' : null;
	const dr = !!b.draft && b.draft === path, ru = !!b.run && b.run === path;
	return dr && ru ? 'in' : dr ? 'pending' : ru ? 'leaving' : null;
}

// the free SCSI IDs of the draft
function freeIds() {
	const M = MM.state(), d = M.draft, hw = MM.hardware(d.model);
	return Array.from({ length: hw.scsi_ids }, (_, id) => id).filter((id) => !MM.unitOf((d.scsi || [])[id]).kind);
}

// the page's own state, kept while the editor runs: the filter, the search, the type, the sort, the selection
const pageState = (ctx, page) => {
	const all = ctx.state.media || (ctx.state.media = {});
	return all[page] || (all[page] = { chip: 'ALL', search: '', type: '', sort: 'name', down: false, sel: null, top: 0, height: 520, width: 1100, view: false });
};

// the items of a page, asked again when the library's generation has moved
const got = {};
function itemsOf(key, after = 1000) {
	const st = ask('library-state') || {};
	// the profiles' memories change without the library's knowing: asked again after a while
	const stale = key === 'profiles' && got[key] && Date.now() - got[key].at > after;
	if (!got[key] || got[key].generation !== st.generation || stale) {
		const a = ask(`library ${key}`);
		got[key] = { generation: st.generation, items: (a && a.items) || [], at: Date.now() };
	}
	return { items: got[key].items, state: st };
}

// The library as the sound browser's files reach it (libfiles.js), null without one: its rows of a page (the
// profiles' asked again after `after` ms), its requests, the folders of system exclusive files, a scan asked for and
// the page drawn again once it is done, a file shown in its folder
export function mediaLibrary() {
	if (!MM || !platform.machine || !hasLibrary())
		return null;
	return {
		ask,
		items: (key, after) => itemsOf(key, after).items,
		folders: () => ((MM.state().info || {}).sysex || []),
		rescan(ctx) {
			ask('library-scan');
			delete got.profiles;
			if (!ctx)
				return;
			let n = 0;
			const wait = () => {
				const s = ask('library-state') || {};
				if (s.scanning && ++n < 100)
					return platform.timer(wait, 300);
				ctx.render();
			};
			platform.timer(wait, 300);
		},
		show: (path) => ask(`library-show ${path}`),
	};
}

// OPEN: a file as a source of the sound browser on LIBRARY, while it is open; the kind shown one it holds
export function openFile(ctx, row) {
	const F = fileOf(ctx, row);
	if (F && F.error)
		return ctx.status(`${row.name}: ${F.error}.`);
	ctx.state.libOpen = row.path;
	usedFile(ctx, row.path);
	const st = ctx.state;
	if (F && !(F.sounds[st.libKind] || []).length) {
		const k = Object.keys(kinds(ctx)).find((x) => (F.sounds[x] || []).length);
		if (k)
			st.libKind = k;
	}
	st.libSel = [];
	st.libCat = null;
	const src = librarySources(ctx, st.libKind).find((x) => x.id === `F:${row.path}`);
	ctx.goto('LIBRARY', src ? src.label : undefined);
}
const kinds = (ctx) => ctx.machine.kinds || {};

// the dialog's frame: a title, a sentence, offers (a pill, what, its button), and the buttons after Cancel
function ask3(title, text, offers, buttons) {
	const dlg = view.dialog(() => [h('h3', {}, title), h('div', { class: 'hint' }, text),
		...offers.map((o) => h('div', { class: 'offer' }, h('span', { class: 'pill' }, o.pill), h('div', { class: 'what' }, o.what),
			h('button', { class: 'warm', onclick: () => { dlg.close(); o.run(); } }, o.label))),
		h('div', { class: 'grid' }, h('span', { style: { flex: 1 } }), h('button', { onclick: () => dlg.close() }, 'Cancel'),
			buttons.map((b) => h('button', { class: b.cls || null, onclick: () => { dlg.close(); b.run(); } }, b.label)))], { cls: 'mediadlg' });
	return dlg;
}
const toMachine = (ctx) => ({ label: 'MACHINE…', run: () => ctx.goto('MACHINE', 'Hardware') });

// what the footer's button does with a row: its label, its tooltip, and run()
function actionOf(ctx, page, row, bays, names) {
	const M = MM.state(), d = M.draft;
	const nameOf = (path) => (names.get(path) || MM.fileOf(path));
	const held = bays.filter((b) => b.how === 'draft' ? b.draft === row.path : holdOf(b, row.path));
	const draftEdit = (b, v, said) => () => {
		MM.edit(null, () => b.set(v));
		if (v)
			MM.used(v);
		ctx.status(said);
		ctx.render();
	};
	// a Korg's file or floppy: its dumps into the machine's memory
	if (ctx.machine.dumps && (page === 'Sysex' || page === 'Floppies'))
		return { label: 'SEND…', cls: 'cool', disabled: !M.info.running, title: M.info.running ? 'Its sounds into the machine’s memory, in place of those there' : 'The machine is not running',
			run: () => (page === 'Floppies' ? sendDisk(ctx, row) : sendSyx(ctx, row.name, -1, row.path)) };
	// a sampler's file: its Data Sets to the places they name; another machine's opened in the sound browser
	if (page === 'Sysex')
		return sampler(ctx) ? { label: 'SEND…', cls: 'cool', disabled: !M.info.running, title: M.info.running ? 'Every data set to the place it names' : 'The machine is not running',
			run: () => sendSyx(ctx, row.name, -1, row.path) } : { label: 'OPEN', cls: 'on', run: () => openFile(ctx, row) };
	if (page === 'Expansions') {
		const hot = row.kind === 'pcm' ? bays.find((b) => b.kind === 'pcm' && b.how === 'live') : null;
		if (hot)
			return hot.live === row.path ? { label: 'TAKE OUT OF PCM', run: () => MM.ejectMedium(ctx, hot.bay) }
				: { label: 'INSERT IN PCM', cls: 'cool', title: hot.live ? `Takes ${nameOf(hot.live)} out first` : 'The PCM card slot',
					run: () => MM.insertMedium(ctx, hot.bay, row.path) };
		if (held.length)
			return { label: `REMOVE FROM ${held[0].pill}`, run: draftEdit(held[0], '', `${row.name} comes out of ${held[0].pill} when the machine starts again.`) };
		const mine = bays.filter((b) => b.kind === row.kind);
		const free = mine.find((b) => !b.draft);
		if (free)
			return { label: `INSTALL IN ${free.pill}`, cls: 'cool', title: `The first free ${row.kind === 'srx' ? 'SRX' : row.kind === 'pcm' ? 'PCM card' : 'SR-JV80'} slot`,
				run: draftEdit(free, row.path, `${row.name} goes in ${free.pill} when the machine starts again.`) };
		if (!mine.length)
			return { label: 'INSTALL…', disabled: true, title: 'The machine has no socket of its kind' };
		return { label: 'INSTALL…', cls: 'cool', run: () => ask3(`Every ${row.kind === 'srx' ? 'SRX' : row.kind === 'pcm' ? 'PCM card' : 'SR-JV80'} slot holds a board`,
			'Replace a board; the change takes effect when the machine starts again.',
			mine.map((b) => ({ pill: b.pill, what: nameOf(b.draft), label: 'REPLACE', run: draftEdit(b, row.path, `${row.name} goes in ${b.pill} when the machine starts again.`) })),
			[toMachine(ctx)]) };
	}
	if (page === 'Hard disks') {
		if (held.length)
			return { label: `DISCONNECT ${held[0].pill}`, run: draftEdit(held[0], '', `${row.name} is disconnected from SCSI ${held[0].id} when the machine starts again.`) };
		const id = freeIds()[0];
		if (id == null)
			return { label: 'CONNECT…', cls: 'cool', run: () => ask3('Every SCSI ID holds a unit', 'Make room for the disk in MACHINE.', [], [{ ...toMachine(ctx), cls: 'cool' }]) };
		const connect = () => {
			MM.edit(null, () => { d.scsi = d.scsi || []; d.scsi[id] = MM.specOf({ kind: 'hd', path: row.path }); });
			MM.used(row.path);
			ctx.status(`${row.name} is connected at SCSI ${id} when the machine starts again.`);
			ctx.render();
		};
		return { label: `CONNECT AS HD${id}`, cls: 'cool', title: 'The first free SCSI ID', run: () => askShared(ctx, row, connect, (copy) => {
			MM.edit(null, () => { d.scsi = d.scsi || []; d.scsi[id] = MM.specOf({ kind: 'hd', path: copy }); });
			MM.used(copy);
			Object.assign(pageState(ctx, page), { sel: copy, reveal: copy });
			ctx.status(`A copy of ${row.name} is connected at SCSI ${id} when the machine starts again.`);
			ctx.render();
		}) };
	}
	// a medium the running machine takes at once: a disc, a floppy, a SmartMedia card; a JV's card through the draft
	const live = bays.filter((b) => b.how === 'live');
	if (held.length && held[0].how === 'live')
		return { label: page === 'Sample CDs' ? `EJECT ${held[0].pill}` : 'EJECT', run: () => MM.ejectMedium(ctx, held[0].bay) };
	if (held.length)
		return { label: page === 'Memory cards' ? 'TAKE OUT' : `EJECT ${held[0].pill}`, run: draftEdit(held[0], '', `${row.name} is out when the machine starts again.`) };
	if (page === 'Memory cards' && bays.length && bays[0].how === 'draft')
		return { label: 'INSERT IN CARD', cls: 'cool', title: bays[0].draft ? `Takes ${nameOf(bays[0].draft)} out first` : 'The card slot',
			run: draftEdit(bays[0], row.path, `${row.name} is in the card slot when the machine starts again.`) };
	if (!M.info.running)
		return { label: 'INSERT…', disabled: true, title: 'The machine is not running' };
	// the host's CD player plays an audio disc alone
	if (live.length && live[0].bay.kind === 'player' && !row.cdda)
		return { label: `INSERT IN ${live[0].pill}`, disabled: true, title: 'The disc has no audio tracks' };
	if (page === 'Floppies' || page === 'Memory cards') {
		const b = live[0];
		return { label: page === 'Floppies' ? 'INSERT IN FD' : 'INSERT IN CARD', cls: 'cool', title: b.live ? `Takes ${nameOf(b.live)} out first` : '',
			run: () => MM.insertMedium(ctx, b.bay, row.path) };
	}
	return discAction(ctx, row, live, nameOf);
}

// a disc: the first empty CD-ROM drive; else every drive's disc to replace, a drive to add, or MACHINE
function discAction(ctx, row, drives, nameOf) {
	const M = MM.state(), d = M.draft;
	const empty = drives.find((b) => !b.live);
	if (empty)
		return { label: `INSERT IN ${empty.pill}`, cls: 'cool', title: 'The first empty CD-ROM drive; the machine sees a disc changed by hand',
			run: () => MM.insertMedium(ctx, empty.bay, row.path) };
	const id = freeIds()[0];
	const add = id == null ? null : {
		label: 'ADD DRIVE', cls: drives.length ? null : 'warm',
		run: () => {
			MM.edit(null, () => { d.scsi = d.scsi || []; d.scsi[id] = MM.specOf({ kind: 'cd', path: row.path }); });
			MM.used(row.path);
			ctx.status(`${row.name} is in a CD-ROM drive at SCSI ${id} when the machine starts again.`);
			ctx.render();
		},
	};
	if (drives.length)
		return { label: 'INSERT…', cls: 'cool', run: () => ask3('Every CD-ROM drive holds a disc',
			add ? `Replace a disc, or add a drive at SCSI ${id}, which takes effect when the machine starts again.` : 'Replace a disc.',
			drives.map((b) => ({ pill: b.pill, what: nameOf(b.live), label: 'REPLACE', run: () => MM.insertMedium(ctx, b.bay, row.path) })),
			[toMachine(ctx), add].filter(Boolean)) };
	if (add)
		return { label: 'INSERT…', cls: 'cool', run: () => ask3('The machine has no CD-ROM drive', `Add one at SCSI ${id}, which takes effect when the machine starts again.`, [], [toMachine(ctx), add]) };
	return { label: 'INSERT…', cls: 'cool', run: () => ask3('The machine has no CD-ROM drive', 'Every SCSI ID holds a hard disk. Make room for a drive in MACHINE.', [],
		[{ ...toMachine(ctx), cls: 'cool' }]) };
}

// A hard disk another profile names: connected only once the user says, or a copy of it beside the original
// connected instead (USE A COPY…, the copy made by the host)
export function askShared(ctx, row, connect, connectCopy) {
	const others = row.profiles || [];
	if (!others.length)
		return connect();
	const who = others.length === 1 ? `${others[0]}’s` : `${others.slice(0, -1).join(', ')} and ${others[others.length - 1]}’s`;
	const copy = async () => {
		const path = platform.browse ? await platform.browse({ kind: 'save', title: 'A copy of the disk', start: MM.dirOf(row.path),
			name: `${MM.fileOf(row.path).replace(/(\.[^.]*)?$/, ' copy$1')}`, filters: [] }) : null;
		if (!path)
			return;
		const r = ask(`library-copy ${row.path}\n${path}`);
		if (!r || r.error)
			return ctx.status(`Not copied: ${r ? r.error : 'no answer'}.`);
		ctx.status(`Copying ${row.name}…`);
		const wait = () => {
			const s = ask('library-state') || {};
			if (s.copying) {
				ctx.status(`Copying ${row.name}: ${Math.round(100 * (s.copying.done || 0) / Math.max(1, s.copying.total || 1))}%…`);
				return platform.timer(wait, 300);
			}
			if (s.copy_error)
				return ctx.status(`Not copied: ${s.copy_error}.`);
			connectCopy(path);
		};
		platform.timer(wait, 200);
	};
	ask3('This disk is connected in another profile', `${row.name} is also ${who}. Two machines running at once can corrupt it.`, [],
		[{ label: 'USE A COPY…', run: copy }, { label: 'CONNECT', cls: 'warm', run: connect }]);
	return null;
}

// A job of the library's thread (a copy, an export) followed in the status line until it ends:
// then(true) once it is done
function follow(ctx, doing, then) {
	const wait = () => {
		const s = ask('library-state') || {};
		if (s.copying) {
			ctx.status(`${doing}: ${Math.round(100 * (s.copying.done || 0) / Math.max(1, s.copying.total || 1))}%…`);
			return platform.timer(wait, 300);
		}
		if (s.copy_error)
			return ctx.status(`${doing}: not done. ${s.copy_error}.`);
		then();
	};
	platform.timer(wait, 200);
}

// an entry's parameters as system exclusive into the running machine through LIBRARY's import, which asks where each
// sound goes, where the machine's model or one whose Data Sets it takes sent them; null where it has none
function sendOf(ctx, n) {
	const names = ((n.e && n.e.x) || '').split(' ');
	return names.includes('syx') && !ctx.noMachine && (ctx.map || ctx.machine.dumps) && ctx.midi
		? { label: 'Send to the machine…', run: () => sendSyx(ctx, n.e.n || 'entry', n.i, CV.path) } : null;
}

// What an entry of the image viewed can be written out as, for its menu: its wave as a WAV file, its own file
function exportsOf(ctx, n) {
	const names = ((n.e && n.e.x) || '').split(' '), safe = (n.e.n || 'entry').replace(/[\/\\:*?"<>|]/g, '_');
	const offer = (label, as, name) => ({ label, run: async () => {
		const path = platform.browse ? await platform.browse({ kind: 'save', title: label.replace('…', ''), start: MM.dirOf(CV.path), name, filters: [] }) : null;
		if (!path)
			return;
		const r = ask(`library-export ${as} ${n.i}\n${CV.path}\n${path}`);
		if (!r || r.error)
			return ctx.status(`Not written: ${r ? r.error : 'no answer'}.`);
		follow(ctx, `Writing ${MM.fileOf(path)}`, () => ctx.status(`${MM.fileOf(path)} is written.`));
	} });
	return [names.includes('wav') ? offer('Export as WAV…', 'wav', /\.wav$/i.test(safe) ? safe : `${safe}.wav`) : null,
		names.includes('raw') ? offer('Export the file…', 'raw', safe) : null,
		names.includes('syx') ? offer('Export as system exclusive…', 'syx', `${safe}.syx`) : null,
		sendOf(ctx, n)].filter(Boolean);
}

// what the footer says of where a row is
function whereOf(row, bays, recent) {
	for (const b of bays) {
		const hold = holdOf(b, row.path);
		if (hold === 'pending')
			return `goes in ${b.pill} when the machine starts again`;
		if (hold === 'leaving')
			return `comes out of ${b.pill} when the machine starts again`;
		if (hold === 'in')
			return /^HD/.test(b.pill) ? `connected at SCSI ${b.id}` : b.bay && b.bay.kind === 'player' ? 'in the CD player'
				: /^CD/.test(b.pill) ? `in the CD-ROM drive at SCSI ${b.id}`
				: b.pill === 'FD' ? 'in the drive' : b.pill === 'CARD' ? 'in the card slot' : `installed in ${b.pill}`;
	}
	if ((row.profiles || []).length)
		return `in ${row.profiles.join(', ')}`;
	const r = recent.find((x) => x.path === row.path);
	return r ? `last used ${whenText(r.time)}${r.profile ? ` in ${r.profile}` : ''}` : '';
}

// the medium NEW… makes on a page
const NEW_OF = { 'Hard disks': 'disk', Floppies: 'floppy', 'Memory cards': 'card' };
// a new image in the list: every filter off and its row selected and shown
function made(ctx, page, path) {
	const st = pageState(ctx, page);
	Object.assign(st, { chip: 'ALL', search: '', type: '', sel: path, reveal: path });
	ctx.status(`Made ${path}.`);
	ctx.render();
}

// the view kept a second after the list last scrolled
let keepTimer = null;
// the search field focused again when the page is drawn as it is typed in
let typing = false;
// the contents pane drawn now
let paneNow = null;
// a button's label as a menu's line
const mixed = (t) => t.charAt(0) + t.slice(1).toLowerCase();

// the width classes: every column, then without the contents and the size, the type, the folder
const widthClass = (w) => (w < 520 ? 'w0' : w < 640 ? 'w1' : w < 1000 ? 'w2' : 'w3');

// ---- the contents pane: the selected image's volumes, patches and samples as a tree (the host's library-view)

const CROW = 22;
const KIND_ORDER = ['partition', 'volume', 'area', 'bank', 'folder', 'performance', 'multi', 'combi', 'patch', 'program', 'rhythm', 'kit', 'song', 'multisound', 'drum', 'partial',
	'sample', 'tone', 'wave', 'file', 'track', 'other'];
const KIND_MANY = { partition: 'Partitions', volume: 'Volumes', area: 'Areas', bank: 'Banks', folder: 'Folders', performance: 'Performances',
	multi: 'Multis', patch: 'Patches', program: 'Programs', rhythm: 'Rhythm sets', partial: 'Partials', sample: 'Samples', tone: 'Tones', wave: 'Waves',
	file: 'Files', track: 'CDDA Tracks', combi: 'Combinations', kit: 'Drum kits', song: 'Songs', multisound: 'Multisounds', drum: 'Drum sounds',
	other: 'Other files' };
const KIND_ONE = { partition: 'PART', volume: 'VOL', area: 'AREA', bank: 'BANK', folder: 'DIR', performance: 'PERF', multi: 'MULTI', patch: 'PATCH',
	program: 'PROG', rhythm: 'RHY', partial: 'PRTL', sample: 'SMP', tone: 'TONE', wave: 'WAVE', file: 'FILE', track: 'TRK', combi: 'COMBI', kit: 'KIT', song: 'SONG', multisound: 'MS', drum: 'DRUM', other: 'FILE' };
// the image listed now: its entries as a tree, and each image's open nodes kept while the editor runs
const CV = { path: null, serial: -1, roots: [], entries: [], held: new Map(), only: {}, kind: '', uses: -1, users: new Map(), sel: new Map(), tops: new Map(), top: 0, height: 400, open: new Map() };

// a node's children, made when first asked for: the entries it holds and those it uses (a volume's performances, a
// patch's partials, a program's samples), in the image's order, a kind after another
function kidsOf(n) {
	if (n.kids)
		return n.kids;
	const node = (i) => ({ id: `${n.id}/${i}`, i, e: CV.entries[i], count: new Set([...(CV.held.get(i) || []), ...(CV.entries[i].u || [])]).size });
	if (n.group)
		return (n.kids = n.list.map(node));
	// turned about: what uses it and what holds it, each with its own above it in turn
	if (n.up)
		return (n.kids = usersOf(n.i).map((i) => ({ id: `${n.id}/${i}`, i, e: CV.entries[i], up: true, count: usersOf(i).length })));
	// what it holds and what it uses, each once (a board's wave holds the samples it uses)
	const mine = [...new Set([...(CV.held.get(n.i) || []), ...((n.e && n.e.u) || [])])];
	const kinds = KIND_ORDER.filter((k) => mine.some((i) => CV.entries[i].k === k));
	// headings at the image's top alone: below it the kinds follow one another (a volume's programs, then its samples)
	n.kids = kinds.length < 2 ? mine.map(node) : n.i >= 0 ? kinds.flatMap((k) => mine.filter((i) => CV.entries[i].k === k)).map(node)
		: kinds.map((k) => { const list = mine.filter((i) => CV.entries[i].k === k); return { id: `${n.id}/${k}`, group: KIND_MANY[k], list, count: list.length }; });
	return n.kids;
}
const usersOf = (i) => [...(CV.users.get(i) || []), ...(CV.entries[i].p >= 0 ? [CV.entries[i].p] : [])];
function grown(entries) {
	CV.entries = entries;
	CV.uses = -1;
	CV.users = new Map();
	entries.forEach((e, i) => (e.u || []).forEach((u) => {
		if (!CV.users.has(u))
			CV.users.set(u, []);
		CV.users.get(u).push(i);
	}));
	CV.only = {};
	CV.held = new Map();
	entries.forEach((e, i) => {
		if (!CV.held.has(e.p))
			CV.held.set(e.p, []);
		CV.held.get(e.p).push(i);
	});
	return kidsOf({ id: '', i: -1 });
}

// the host's state of the image, its entries taken again when a reading of them is done
function contentsOf(path) {
	const s = ask(`library-view ${path}`) || {};
	if (CV.path !== path || CV.serial !== s.serial) {
		const a = s.state === 'reading' && CV.path !== path ? null : ask('library-tree');
		if (CV.path !== path)
			CV.top = CV.tops.get(path) || 0;
		CV.path = path;
		CV.serial = a ? s.serial : -1;
		CV.roots = grown((a && a.entries) || []);
		if (!CV.open.has(path))
			CV.open.set(path, new Set(CV.roots.length === 1 ? [CV.roots[0].id] : []));
	}
	return s;
}

const lengthText = (e) => {
	const t = e.f / e.r;
	return `${t < 10 ? t.toFixed(2) : t.toFixed(1)} s`;
};
const detailOf = (n) => (n.count ? `${n.count}` : n.e.r ? `${(n.e.r / 1000).toFixed(1)} kHz · ${lengthText(n.e)}${n.e.loop ? ' · loop' : ''}`
	: n.e.b ? sizeText(n.e.b) : '');

// a row whose wave is heard while it is pressed, and whether one is
const plays = (n) => !!(n.e && (n.e.r || n.e.at != null));
// one heard at middle C: the sample it sounds there, not a recording of its own
const atC = (n) => n.e.k === 'wave' || n.e.at != null;
let hearing = false;
const hear = (i) => { hearing = true; ask(`library-play ${i}`); };
const unhear = () => { if (hearing) { hearing = false; ask('library-stop'); } };

function contentsPane(ctx, row, close) {
	const changed = signal(), moved = signal();
	let alive = true;
	const body = live([watchSignal(changed), watchSignal(moved), watchSignal(cdChanged)], () => {
		const s = contentsOf(row.path), open = CV.open.get(row.path);
		if (s.state === 'reading')
			platform.timer(() => { if (alive && CV.path === row.path) changed.emit(); }, 200);
		// the row pressed, heard or dragged over last, shown as chosen until another is
		const mark = (n) => { if (CV.sel.get(row.path) !== n.id) { CV.sel.set(row.path, n.id); changed.emit(); } };
		const toggle = (n) => { if (open.has(n.id)) open.delete(n.id); else open.add(n.id); changed.emit(); };
		const rows = [];
		const walk = (list, depth) => list.forEach((n) => {
			rows.push([n, depth]);
			if (n.count && open.has(n.id))
				walk(kidsOf(n), depth + 1);
		});
		// one kind alone: every entry of it in the image, each with what it holds and uses inside
		const kinds = KIND_ORDER.filter((k) => CV.entries.some((e) => e.k === k));
		const uses = CV.uses >= 0 && CV.uses < CV.entries.length ? CV.uses : -1;
		const only = uses < 0 && kinds.includes(CV.kind) ? CV.kind : '';
		// one entry turned about: it, and under it what uses and holds it, up to the volumes
		if (uses >= 0)
			walk([CV.up && CV.up.i === uses ? CV.up : (CV.up = { id: `up:${uses}`, i: uses, e: CV.entries[uses], up: true, count: usersOf(uses).length })], 0);
		else
			walk(only ? kidsOf(CV.only[only] || (CV.only[only] = { id: `only:${only}`, group: only, list: CV.entries.map((e, i) => (e.k === only ? i : -1)).filter((i) => i >= 0) })) : CV.roots, 0);
		const first = Math.max(0, Math.floor(CV.top / CROW) - 8), last = Math.min(rows.length, Math.ceil((CV.top + CV.height) / CROW) + 8);
		// an entry that holds nothing and can be sent: sent by a double click
		const sendable = (n) => (!n.group && !n.count ? sendOf(ctx, n) : null);
		const line = ([n, depth]) => h('div', { class: `crow${n.id === CV.sel.get(row.path) ? ' sel' : ''}${n.group ? ' group' : ''}${n.count ? ' holds' : ''}${plays(n) ? ' plays' : ''}`, key: n.id, style: { paddingLeft: `${8 + depth * 14}px` },
			title: n.group ? '' : plays(n) ? `${n.e.n}: hold to hear it${atC(n) ? ' at middle C' : ''}, drag to hear the next`
				: sendable(n) ? `${n.e.n}: double-click to send it to the machine` : n.e.n,
			...(plays(n) ? { ...holdHandlers(() => { hear(n.i); mark(n); }, unhear),
				// dragged over with the button held: each wave in turn
				onpointerenter: (e) => { if (e.buttons & 1) { hear(n.i); mark(n); } } } : {}),
			oncontextmenu: n.group ? null : (e) => { e.preventDefault(); unhear(); mark(n); rowMenu(n, e); },
			// a row that is heard opens by its arrow or a double click, so that hearing it does not open it
			onclick: () => { CV.sel.set(row.path, n.id); if (n.count && !plays(n)) toggle(n); else changed.emit(); },
			// a disc's track, twice: played in the drive, where the disc is in one; a sound sent to the machine
			ondblclick: () => {
				if (n.count && plays(n))
					toggle(n);
				else if (n.e && n.e.track && bar) {
					unhear();
					cdPlay(n.e.track);
				} else {
					const s = sendable(n);
					if (s) {
						unhear();
						s.run();
					}
				}
			} },
		h('span', { class: 'caret', ...(n.count && plays(n) ? { onpointerdown: (e) => e.stopPropagation(), onclick: (e) => { e.stopPropagation(); toggle(n); },
			ondblclick: (e) => e.stopPropagation() } : {}) }, n.count ? (open.has(n.id) ? '▾' : '▸') : ''),
		n.group ? null : h('span', { class: 'kind' }, KIND_ONE[n.e.k] || ''),
		h('span', { class: 'name' }, n.group || n.e.n || '(no name)'),
		n.e && n.e.t ? h('span', { class: 'tag' }, n.e.t) : null,
		only && !depth && n.e && n.e.p >= 0 ? h('span', { class: 'from', title: 'What holds it' }, CV.entries[n.e.p].n) : null,
		h('span', { class: 'detail' }, detailOf(n)));
		// an entry's menu at the pointer
		const rowMenu = (n, e) => {
			// what uses and holds it, and what uses those in turn, a level a step in; the first of a long list
			const lines = [];
			let more = 0;
			const up = (i, depth) => usersOf(i).forEach((u) => {
				if (lines.length < 24)
					lines.push(h('div', { class: 'usedby', style: { paddingLeft: `${10 + depth * 14}px` } },
						h('span', { class: 'kind' }, KIND_ONE[CV.entries[u].k] || ''), h('span', {}, CV.entries[u].n || '(no name)')));
				else
					more++;
				if (more < 1000)
					up(u, depth + 1);
			});
			up(n.i, 0);
			const d = view.dialog(() => [
				h('div', { class: 'menu-head' }, n.e.n || '(no name)'),
				h('div', { class: 'menu-head' }, lines.length ? 'USED BY' : 'Nothing uses or holds it'),
				...lines,
				more ? h('div', { class: 'menu-head' }, `and ${more >= 1000 ? 'many' : more} more`) : null,
				lines.length ? h('div', { class: 'combo', onclick: () => { d.close(); CV.uses = n.i; CV.top = 0; open.add(`up:${n.i}`); changed.emit(); } }, 'Show these in the pane') : null,
				...exportsOf(ctx, n).map((x) => h('div', { class: 'combo', onclick: () => { d.close(); x.run(); } }, x.label)),
			], { cls: 'ctxmenu', at: { x: e.clientX, y: e.clientY } });
		};
		const what = [s.format, s.label].filter(Boolean).join(' · ');
		// the drive's keys under the tree, while this disc is in a drive and has audio
		const bar = cdBar(row.path);
		return h('div', { class: 'mediapane' },
			h('div', { class: 'chead' }, h('div', { class: 'about' }, h('b', {}, row.name), h('span', {}, s.state === 'reading' ? 'Reading…' : what || '—')),
				kinds.length > 1 ? h('select', { title: 'One kind alone, wherever it is in the image', onchange: (e) => { if (e.value !== 'uses') { CV.kind = e.value; CV.uses = -1; } CV.top = 0; changed.emit(); } },
					uses >= 0 ? h('option', { value: 'uses', selected: true }, `Uses of ${CV.entries[uses].n}`) : null,
					h('option', { value: '', selected: uses < 0 && !only }, 'Everything'), kinds.map((k) => h('option', { value: k, selected: uses < 0 && only === k }, KIND_MANY[k]))) : null,
				h('button', { title: 'Read the image again', onclick: () => { if (row.running) ask('library-memory'); ask('library-reread'); changed.emit(); } }, '⟳'),
				h('button', { title: 'Close the contents', onclick: close }, '✕')),
			h('div', { class: 'ctree', key: `${row.path}\n${only}\n${uses}\n${rows.length ? 1 : 0}`, scrollto: CV.top || null, onbox: (b) => {
				const was = [Math.floor(CV.top / CROW / 4), Math.ceil(CV.height / CROW)].join();
				// each image's place kept, once its rows are there to be scrolled
				if (rows.length) {
					CV.top = b.top;
					CV.tops.set(row.path, b.top);
				}
				CV.height = b.height;
				if ([Math.floor(CV.top / CROW / 4), Math.ceil(CV.height / CROW)].join() !== was)
					moved.emit();
			} },
			s.state === 'error' ? h('p', { class: 'hint mempty' }, s.error || 'The image cannot be read.')
				: !rows.length ? h('p', { class: 'hint mempty' }, s.state === 'reading' ? 'Reading the image…' : 'Nothing is listed in this image.')
					: [h('div', { style: { height: `${first * CROW}px` } }), rows.slice(first, last).map(line), h('div', { style: { height: `${(rows.length - last) * CROW}px` } })]),
			bar ? h('div', { class: 'cfoot' }, bar) : null);
	});
	return { body, gone: () => { alive = false; } };
}

function mediaPage(ctx, page) {
	MM.state();
	MM.refresh(ctx);
	const P = PAGES[page], st = pageState(ctx, page), M = MM.state();
	// the system exclusive files: the machine's own and those of the models it takes, each with its model, what the
	// editor read of it where it has, pinned per model
	const sysex = page === 'Sysex' && !ctx.machine.dumps;
	const got = itemsOf(P.key), state = got.state;
	const items = sysex ? listedFiles(ctx).map((x) => {
		const F = cachedFile(x.path);
		return { ...x, type: F && F.model !== '—' ? F.model : modelOfItem(ctx, x), contents: F ? contentsText(F) : x.contents || '—', read: true };
	}) : got.items;
	const bays = baysOf(ctx, page);
	// floppies sent as dumps, into a machine with no drive
	const sentDisks = page === 'Floppies' && !!ctx.machine.diskDumps;
	const favs = sysex ? new Set(pins(ctx)) : favorites();
	const recent = sysex ? recentFiles(ctx).map((path) => ({ path })) : MM.recent();
	const names = new Map(items.map((x) => [x.path, x.name]));
	const others = (row) => {
		const o = row.profiles || [];
		return o.length > 1 ? [h('span', { class: 'pill other', title: o.join(', ') }, `${o.length} profiles`)]
			: o.map((n) => h('span', { class: 'pill other', title: 'Named in another profile too' }, n));
	};
	const pills = (row) => [...others(row), ...bays.map((b) => {
		const hold = holdOf(b, row.path);
		return hold ? h('span', { class: `pill${hold === 'in' ? '' : ` ${hold}`}`, title: hold === 'pending' ? 'In when the machine starts again'
			: hold === 'leaving' ? 'Out when the machine starts again' : '' }, b.pill) : null;
	})].filter(Boolean);
	const mine = (row) => bays.some((b) => holdOf(b, row.path));
	const recentPaths = new Set(recent.map((r) => r.path));
	const q = st.search.trim().toLowerCase();
	const shown = items.filter((x) => (st.chip === 'ALL' || (st.chip === 'MINE' ? mine(x) : st.chip === 'FAVORITES' || st.chip === 'PINNED' ? favs.has(x.path) : recentPaths.has(x.path)))
		&& (!st.type || (st.type === CDDA ? !!x.cdda : x.type === st.type))
		&& (!q || `${x.name}\n${x.type}\n${x.folder}`.toLowerCase().includes(q)));
	const key = { name: (x) => x.name.toLowerCase(), type: (x) => x.type.toLowerCase(), info: (x) => x.contents, size: (x) => x.size,
		where: (x) => x.folder.toLowerCase(), at: (x) => (mine(x) ? 0 : 1) }[st.sort] || ((x) => x.name);
	shown.sort((a, b) => {
		const ka = key(a), kb = key(b);
		const c = ka < kb ? -1 : ka > kb ? 1 : a.name.localeCompare(b.name);
		return st.down ? -c : c;
	});
	if (!items.some((x) => x.path === st.sel))
		st.sel = shown.length ? shown[0].path : null;
	// the list back at its top once, its filter or its order changed
	const rewind = st.rewind;
	st.rewind = false;
	if (rewind)
		st.top = 0;
	// a row to bring into view once (a new image's), the list's rows built about it
	const revealing = st.reveal;
	st.reveal = null;
	if (revealing && shown.some((x) => x.path === revealing))
		st.top = Math.max(0, shown.findIndex((x) => x.path === revealing) * ROW - st.height / 2);
	const types = [...new Set(items.map((x) => x.type).filter(Boolean))].sort();
	// the discs with audio tracks, of whatever format: a filter of its own where the machine takes their sound
	const cdda = items.some((x) => x.cdda);
	if (st.type && !(st.type === CDDA ? cdda : types.includes(st.type)))
		st.type = '';
	// the status line names the library the first time the page is drawn
	if (ctx.state.mediaSaid !== page) {
		ctx.state.mediaSaid = page;
		const folders = state.roots || 0;
		ctx.status(`Library: ${items.length} ${items.length === 1 ? P.what.replace(/s$/, '') : P.what}${folders ? ` from ${folders} folder${folders === 1 ? '' : 's'}` : ''}.`);
	}
	const picked = signal(), moved = signal();
	const select = (path) => { st.sel = path; picked.emit(); };
	const row = (x) => {
		const fav = favs.has(x.path);
		return h('div', { class: `mrow${x.path === st.sel ? ' sel' : ''}${x.read ? '' : ' unread'}`, key: x.path, title: fileOfRow(x), reveal: x.path === revealing,
			onclick: () => select(x.path), oncontextmenu: (e) => { e.preventDefault(); select(x.path); menu(x, e); }, ondblclick: () => { select(x.path); const a = actionOf(ctx, page, x, bays, names); if (a && a.run && !a.disabled) a.run(); } },
		sysex ? h('span', { class: `pin${fav ? ' on' : ''}`, title: 'Pinned: a source of the sound browser',
			onclick: (e) => { e.stopPropagation(); setPinned(ctx, x.path, !fav); ctx.render(); }, ondblclick: (e) => e.stopPropagation() }, fav ? '●' : '○')
			: h('span', { class: `star${fav ? ' on' : ''}`, title: 'Favorite: click to add or remove',
				onclick: (e) => { e.stopPropagation(); toggleFavorite(x.path); ctx.render(); }, ondblclick: (e) => e.stopPropagation() }, fav ? '★' : '☆'),
		h('span', { class: 'name' }, x.name), h('span', { class: 'type' }, x.running ? `${x.type} · running` : x.type),
		h('span', { class: 'info' }, x.read ? x.contents : 'reading…'), h('span', { class: 'size' }, sizeText(x.size)),
		h('span', { class: 'where' }, x.folder), sysex ? null : h('span', { class: 'at' }, pills(x)));
	};
	// (a sampler's file shows its contents beside the list; another machine's opens in the sound browser)
	const canView = !!state.formats && !(sysex && filesHere(ctx));
	const setView = (on) => { st.view = on; if (!on) ask('library-view'); ctx.render(); };
	// a row's menu at the pointer: what its button does, its contents, its star, its folder
	const menu = (x, e) => {
		const item = (label, run) => h('div', { class: 'combo', onclick: () => { d.close(); run(); } }, label);
		const a = actionOf(ctx, page, x, bays, names), fav = favs.has(x.path);
		const d = view.dialog(() => [
			h('div', { class: 'menu-head' }, x.name),
			a && a.run && !a.disabled ? item(mixed(a.label), () => a.run()) : null,
			canView ? item(st.view ? 'Hide contents' : 'View contents', () => setView(!st.view)) : null,
			sysex ? item(fav ? 'Unpin' : 'Pin', () => { setPinned(ctx, x.path, !fav); ctx.render(); })
				: item(fav ? 'Remove from favorites' : 'Add to favorites', () => { toggleFavorite(x.path); ctx.render(); }),
			item('Show in its folder', () => ask(`library-show ${fileOfRow(x)}`)),
		], { cls: 'ctxmenu', at: { x: e.clientX, y: e.clientY } });
	};
	// the rows in view alone, and the room the rest take above and below them
	const table = live(watchSignal(moved), () => {
		const first = Math.max(0, Math.floor(st.top / ROW) - 8), last = Math.min(shown.length, Math.ceil((st.top + st.height) / ROW) + 8);
		return h('div', { class: `mtable ${widthClass(st.width)}${sysex ? ' sysex' : ''}` },
			h('div', { class: 'mrow mhead' }, h('span', {}, sysex ? 'PIN' : ''), (sysex ? SYSEX_COLUMNS : COLUMNS).map(([c, t]) => h('span', { class: `${c}${st.sort === c ? ' sorted' : ''}`,
				onclick: () => { st.down = st.sort === c ? !st.down : false; st.sort = c; st.rewind = true; ctx.render(); } }, st.sort === c ? `${t} ${st.down ? '▾' : '▴'}` : t))),
			h('div', { style: { height: `${first * ROW}px` } }),
			live(watchSignal(picked), () => h('div', {}, shown.slice(first, last).map(row))),
			h('div', { style: { height: `${(shown.length - last) * ROW}px` } }));
	});
	const box = (b) => {
		const was = [Math.floor(st.top / ROW / 4), Math.ceil(st.height / ROW), widthClass(st.width)].join();
		if (b.top !== st.top && ctx.keepView) {
			platform.cancel(keepTimer);
			keepTimer = platform.timer(() => ctx.keepView(), 1000);
		}
		st.top = b.top;
		st.height = b.height;
		st.width = b.width;
		if ([Math.floor(st.top / ROW / 4), Math.ceil(st.height / ROW), widthClass(st.width)].join() !== was)
			moved.emit();
	};
	// the scan's state: how far it is, or how many there are and when they were read
	const at = state.read_at ? new Date(state.read_at * 1000) : null;
	const scan = h('div', { class: 'scan' },
		state.scanning && state.total ? h('div', { class: 'meter' }, h('i', { style: { width: `${Math.round(100 * state.done / state.total)}%` } })) : null,
		h('span', {}, state.scanning ? `Reading ${state.done} of ${state.total}`
			: `${items.length} ${items.length === 1 ? P.one : P.many}${at ? ` · read ${two(at.getHours())}:${two(at.getMinutes())}` : ''}`),
		h('button', { title: 'Read the folders again', onclick: () => { ask('library-scan'); ctx.render(); } }, '⟳'));
	const chips = (sysex ? [['ALL', 'ALL'], ['PINNED', 'PINNED'], ['RECENT', 'RECENT']] : [['ALL', 'ALL'], ['MINE', P.mine], ['FAVORITES', 'FAVORITES'], ['RECENT', 'RECENT']])
		.filter(([c, t]) => t && (c !== 'MINE' || !sentDisks));
	if (!chips.some(([c]) => c === st.chip))
		st.chip = 'ALL';
	const bar = h('div', { class: 'mediabar' },
		h('div', { class: 'chips' }, chips.map(([c, t]) => h('button', { class: st.chip === c ? 'on' : null, onclick: () => { st.chip = c; st.rewind = true; ctx.render(); } }, t))),
		h('input', { type: 'text', placeholder: sysex ? 'Search name, model or folder' : 'Search name, type or folder', value: st.search, spellcheck: 'false', autofocus: typing,
			oninput: (e) => { st.search = e.value; st.rewind = true; typing = true; ctx.render(); } }),
		h('select', { onchange: (e) => { st.type = e.value; st.rewind = true; ctx.render(); } }, h('option', { value: '', selected: !st.type }, P.types),
			types.map((t) => h('option', { value: t, selected: st.type === t }, t)),
			cdda ? h('option', { value: CDDA, selected: st.type === CDDA }, 'With CDDA tracks') : null),
		// a file from anywhere on disk, opened in the sound browser as the library's are
		sysex && filesHere(ctx) && platform.browse ? h('button', { title: 'A file from anywhere, opened in the browser', onclick: () => addAny(ctx) }, 'ADD…') : null,
		scan);
	typing = false;
	// the selected image's contents beside the list
	if (paneNow)
		paneNow.gone();
	paneNow = null;
	const pane = st.view && canView ? live(watchSignal(picked), () => {
		if (paneNow)
			paneNow.gone();
		const x = items.find((i) => i.path === st.sel);
		paneNow = x ? contentsPane(ctx, x, () => setView(false)) : null;
		return paneNow ? paneNow.body : h('div', { class: 'mediapane' }, h('p', { class: 'hint mempty' }, `No ${P.one} chosen.`));
	}) : null;
	const foot = live(watchSignal(picked), () => {
		const x = items.find((i) => i.path === st.sel);
		const a = x ? actionOf(ctx, page, x, bays, names) : null;
		if (sysex)
			return sysexFoot(ctx, x, a, favs, P);
		const where = x ? whereOf(x, bays, recent) : '';
		return h('div', { class: 'mediafoot' },
			h('div', { class: 'about' }, h('b', {}, x ? x.name : '—'),
				h('span', {}, x ? [fileOfRow(x), x.label, x.type, sizeText(x.size), where].filter(Boolean).join(' · ') : `No ${P.one} chosen.`)),
			x && canView ? h('button', { class: st.view ? 'on' : null, title: 'What the image holds, beside the list', onclick: () => setView(!st.view) }, 'VIEW CONTENTS') : null,
			NEW_OF[page] && platform.browse && !sentDisks ? h('button', { title: NEW_OF[page] === 'card' ? 'A new blank memory card, put in the list' : `A new ${NEW_OF[page] === 'disk' ? 'hard disk' : 'floppy'} image, blank or formatted, put in the list`,
				onclick: () => MM.newMedium(ctx, NEW_OF[page], (path) => made(ctx, page, path)) }, 'NEW…') : null,
			a ? h('button', { class: a.cls || null, disabled: !!a.disabled, title: a.title || '', onclick: () => a.run && a.run() }, a.label) : null);
	});
	// while the library is read, its state asked twice a second and the page drawn again when its entries changed
	const token = (ctx.state.mediaToken || 0) + 1;
	ctx.state.mediaToken = token;
	if (state.scanning)
		platform.timer(function poll() {
			if (ctx.state.mediaToken !== token || ctx.state.mode !== 'LIBRARY')
				return;
			const now = ask('library-state') || {};
			if (now.generation !== state.generation || !now.scanning)
				return ctx.render();
			platform.timer(poll, 500);
		}, 500);
	const count = shown.length === items.length ? `${items.length} ${items.length === 1 ? P.one : P.many}` : `${shown.length} of ${items.length} ${P.many}`;
	return [MM.banner(ctx), bar,
		h('div', { class: 'section mediabox' }, h('h3', {}, h('span', {}, P.head), h('small', {}, count)),
			h('div', { class: 'mediasplit' },
				h('div', { class: 'mediascroll', onbox: box, scrollto: rewind ? 0 : st.top || null }, shown.length ? table
					: h('p', { class: 'hint mempty' }, items.length ? `No ${P.one} matches.` : state.scanning ? 'Reading the folders…'
						: sysex ? `No system exclusive files found yet: the library reads its folders (${pathsPlace()}) and the profile’s.`
							: `No ${P.what} found yet: the library reads the sample folders (${pathsPlace()}), the ROM sets’ and the profile’s.`)),
				pane)),
		foot];
}

// the Sysex page's foot: the file, SHOW FILE, NEW FILE…, PIN or UNPIN, SEND ALL… (RESTORE… on a backup), OPEN; a
// sampler's SEND…
function sysexFoot(ctx, x, a, favs, P) {
	const own = filesHere(ctx), F = x && own ? fileOf(ctx, x) : null;
	const pinned = x && favs.has(x.path);
	const conv = F && F.foreign ? `the ${ctx.machine.title} converts a ${F.model}’s sounds itself` : null;
	const send = !x || !own ? null : F && F.backup
		? h('button', { class: 'warm unit', disabled: !ctx.midi.reaches(), onclick: () => restoreDialog(ctx, F) }, 'RESTORE…')
		: h('button', { class: 'unit', disabled: !ctx.midi.reaches() || !F || !!F.error, onclick: () => sendAll(ctx, F) }, 'SEND ALL…');
	return h('div', { class: 'mediafoot' },
		h('div', { class: 'about' }, h('b', {}, x ? x.name : '—'),
			h('span', {}, x ? [fileOfRow(x), x.type, sizeText(x.size), conv].filter(Boolean).join(' · ') : `No ${P.one} chosen.`)),
		x ? h('button', { onclick: () => ask(`library-show ${fileOfRow(x)}`) }, 'SHOW FILE') : null,
		own && platform.writePath ? h('button', { onclick: () => newFileDialog(ctx) }, 'NEW FILE…') : null,
		x ? h('button', { onclick: () => { setPinned(ctx, x.path, !pinned); ctx.render(); } }, pinned ? 'UNPIN' : 'PIN') : null,
		send,
		a ? h('button', { class: a.cls || null, disabled: !!a.disabled, title: a.title || '', onclick: () => a.run && a.run() }, a.label) : null);
}

// ADD…: a file from anywhere on disk, kept beside the library's and opened in the browser
async function addAny(ctx) {
	const path = await platform.browse({ kind: 'open', title: 'A system exclusive file', start: (mediaLibrary()?.folders() || [])[0] || '~',
		filters: [['.syx, .mid, .svd', 'syx,mid,smf,svd']] });
	if (!path)
		return;
	addFile(ctx, path);
	const row = listedFiles(ctx).find((r) => r.path === path);
	if (row)
		openFile(ctx, row);
}

// LIBRARY's MEDIA group, as library.js takes a machine's own pages
export const mediaGroup = {
	group: 'MEDIA',
	pagesOf: mediaPages,
	build: (ctx, page) => (page === 'Software' ? (MM.refresh(ctx), softwarePage(ctx, MM, sizeText)) : mediaPage(ctx, page)),
};
