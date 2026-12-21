// LIBRARY › MEDIA › Software: the programs a machine can run, for the machines that have more than one: the S-700
// series' system disks.  RUN starts the machine again with the disk in its drive (for that start alone); SET AS DEFAULT
// makes it the profile's system disk, which the machine boots from at once, through MACHINE's draft and its banner as
// MACHINE's own field does.
// ADD… takes a file from elsewhere into the list, by its path (kept in the editor's storage), as MEDIA › Sysex's does.
// The rows are MEDIA's (media.js), which hands its machine's profile and draft over (MM).

import { h, live, signal, watchSignal } from './ui.js';
import { platform } from './platform.js';
import { view } from './view.js';
import { describe } from './machine_kit.js';

// the dialogs as MEDIA's are drawn
const DLG = 'mediadlg';

const askHost = (request) => {
	const got = platform.machine ? platform.machine(request) : null;
	try { return got ? JSON.parse(got) : null; } catch { return null; }
};

// whether a model has software to choose (machine.software): 'disks', the system disks it boots from
export const hasSoftware = (model) => !!describe(model).software;

const two = (n) => String(n).padStart(2, '0');
const fileOf = (path) => String(path || '').split('/').pop();

// the files ADD… took in, by model, and what each is (the host's "software-file"), asked once
const addedKey = (model) => `software-added:${model}`;
const added = (model) => (platform.storage.get(addedKey(model)) || []).filter((p) => typeof p === 'string');
const probed = new Map();
function addedItems(model) {
	return added(model).map((path) => {
		if (!probed.has(path))
			probed.set(path, askHost(`software-file\n${path}`));
		const r = probed.get(path);
		return r && !r.error ? { ...r, added: true } : null;
	}).filter(Boolean);
}

const pageState = (ctx) => ctx.state.software || (ctx.state.software = { sel: null, sort: 'name', down: false, width: 1100 });

// the library's rows, asked again when its generation has moved
const got = { generation: null, model: null, items: [] };
function libraryItems(MM, model) {
	const st = MM.ask('library-state') || {};
	if (got.generation !== st.generation || got.model !== model) {
		const a = MM.ask('library software');
		Object.assign(got, { generation: st.generation, model, items: (a && a.items) || [] });
	}
	return { items: got.items, state: st };
}

// The rows: a sampler's system disks.  Each { key, path, id, name, version, file, what, size, folder }
function rowsOf(MM, model) {
	const { items, state } = libraryItems(MM, model);
	const all = [...items, ...addedItems(model).filter((x) => !items.some((i) => i.path === x.path))];
	return { state, rows: all.map((x) => ({ key: x.path, path: x.path, id: x.for, name: String(x.system || '').replace(/ Disk$/, '').replace(/^S-760 /, ''), version: x.version,
		file: fileOf(x.path), what: '', size: x.size, folder: x.folder || '' })) };
}

// the width classes as MEDIA's: every column, then without the contents and the size, the type, the folder
const widthClass = (w) => (w < 520 ? 'w0' : w < 640 ? 'w1' : w < 1000 ? 'w2' : 'w3');
const COLUMNS = [['name', 'NAME'], ['id', 'FOR'], ['what', 'WHAT'], ['version', 'VERSION'], ['file', 'FILE']];
// MEDIA's columns these take: the name's, the type's, the contents', the size's, the folder's
const CLASS = { name: 'name', id: 'type', what: 'info', version: 'size', file: 'where' };

export function softwarePage(ctx, MM, sizeText) {
	const M = MM.state(), model = M.draft.model;
	const st = pageState(ctx);
	const { rows, state } = rowsOf(MM, model);
	const base = MM.dirOf(M.info.profile.path), whole = (v) => MM.whole(v || '', base);
	// what runs and what the profile starts from
	const run = M.info.profile, file = M.info.file || run, d = M.draft;
	const runningRow = (x) => (run.system_disk ? whole(run.system_disk) === x.path : !!run.floppy && whole(run.floppy) === x.path);
	// the system disk the profile starts from: as written, as the draft has it
	const defaultOf = (x) => {
		const dr = whole(d.system_disk) === x.path, fi = whole(file.system_disk) === x.path;
		return dr && fi ? 'in' : dr ? 'pending' : fi ? 'leaving' : null;
	};
	const key = { name: (x) => x.name.toLowerCase(), id: (x) => String(x.id), what: (x) => x.what, version: (x) => x.version, file: (x) => x.file.toLowerCase() }[st.sort]
		|| ((x) => x.name.toLowerCase());
	const shown = [...rows].sort((a, b) => {
		const ka = key(a), kb = key(b);
		const c = ka < kb ? -1 : ka > kb ? 1 : a.file.localeCompare(b.file);
		return st.down ? -c : c;
	});
	if (!rows.some((x) => x.key === st.sel))
		st.sel = (rows.find(runningRow) || rows[0] || {}).key || null;
	const picked = signal(), moved = signal();
	const pills = (x) => {
		const dflt = defaultOf(x);
		return [runningRow(x) ? h('span', { class: 'pill', title: 'What the machine runs now' }, 'RUNNING') : null,
			dflt ? h('span', { class: `pill ${dflt === 'in' ? 'other' : dflt}`, title: dflt === 'pending' ? 'The system the machine starts from once it starts again'
				: dflt === 'leaving' ? 'No longer the system it starts from, once it starts again' : 'The system the machine starts from, at once' }, 'DEFAULT') : null];
	};
	const row = (x) => h('div', { class: `mrow${x.key === st.sel ? ' sel' : ''}`, key: `s${x.key}`, title: x.path || x.file,
		onclick: () => { st.sel = x.key; picked.emit(); }, ondblclick: () => { st.sel = x.key; picked.emit(); runOf(ctx, MM, x).run(); } },
	h('span', {}), h('span', { class: 'name' }, x.name), h('span', { class: 'type' }, x.id || ''), h('span', { class: 'info' }, x.what),
	h('span', { class: 'size' }, x.version || '—'), h('span', { class: 'where' }, x.file), h('span', { class: 'at' }, pills(x)));
	const table = live(watchSignal(moved), () => h('div', { class: `mtable ${widthClass(st.width)}` },
		h('div', { class: 'mrow mhead' }, h('span', {}), COLUMNS.map(([c, t]) => h('span', { class: `${CLASS[c]}${st.sort === c ? ' sorted' : ''}`,
			onclick: () => { st.down = st.sort === c ? !st.down : false; st.sort = c; ctx.render(); } }, st.sort === c ? `${t} ${st.down ? '▾' : '▴'}` : t)), h('span', { class: 'at' })),
		live(watchSignal(picked), () => h('div', {}, shown.map(row)))));
	const box = (b) => {
		const was = widthClass(st.width);
		st.width = b.width;
		if (widthClass(st.width) !== was)
			moved.emit();
	};
	const count = rows.length;
	const at = state.read_at ? new Date(state.read_at * 1000) : null;
	const what = ['system disk', 'system disks'];
	const scan = h('div', { class: 'scan' },
		state.scanning && state.total ? h('div', { class: 'meter' }, h('i', { style: { width: `${Math.round(100 * state.done / state.total)}%` } })) : null,
		h('span', {}, state.scanning ? `Reading ${state.done} of ${state.total}` : `${count} ${what[count === 1 ? 0 : 1]}${at ? ` · read ${two(at.getHours())}:${two(at.getMinutes())}` : ''}`),
		h('button', { title: 'Read the folders again', onclick: () => { MM.ask('library-scan'); ctx.render(); } }, '⟳'));
	// while the library is read, the page drawn again when its entries change
	const token = (ctx.state.softwareToken || 0) + 1;
	ctx.state.softwareToken = token;
	if (state.scanning)
		platform.timer(function poll() {
			if (ctx.state.softwareToken !== token || ctx.state.mode !== 'LIBRARY')
				return;
			const s = MM.ask('library-state') || {};
			if (s.generation !== state.generation || !s.scanning)
				return ctx.render();
			platform.timer(poll, 500);
		}, 500);
	const foot = live(watchSignal(picked), () => {
		const x = rows.find((r) => r.key === st.sel) || null;
		const facts = !x ? `No ${what[0]} chosen.` : [x.path, `${sizeText(x.size)} floppy image`, defaultOf(x) === 'in' ? 'the machine starts from it at once' : 'RUN boots it from the drive'].join(' · ');
		const r = x ? runOf(ctx, MM, x) : null;
		const dflt = x ? defaultOf(x) : null;
		return h('div', { class: 'mediafoot' },
			h('div', { class: 'about' }, h('b', {}, x ? `${x.name}${x.version ? ` ${x.version}` : ''}` : '—'), h('span', {}, facts)),
			platform.browse ? h('button', { title: 'A system disk image from elsewhere, listed here by its path',
				onclick: () => addFile(ctx, model) }, 'ADD…') : null,
			h('button', { disabled: !x || !x.path, onclick: () => MM.ask(`library-show ${x.path}`) }, 'SHOW FILE'),
			h('button', { disabled: !x, title: dflt === 'in' || dflt === 'pending' ? 'The machine boots from its drive once it starts again'
				: 'The machine starts from this system from now on, at once; it takes effect when the machine starts again',
			onclick: () => setDefault(ctx, MM, x, dflt === 'in' || dflt === 'pending') }, dflt === 'in' || dflt === 'pending' ? 'NO DEFAULT' : 'SET AS DEFAULT'),
			r ? h('button', { class: 'cool', disabled: !!r.disabled, title: r.title, onclick: r.run }, r.label) : null);
	});
	return [MM.banner(ctx), h('div', { class: 'mediabar' }, scan),
		h('div', { class: 'section mediabox' }, h('h3', {}, h('span', {}, 'SYSTEM DISKS'), h('small', {}, `${count} ${what[count === 1 ? 0 : 1]}`)),
			h('div', { class: 'mediasplit' }, h('div', { class: 'mediascroll', onbox: box }, rows.length ? table
				: h('p', { class: 'hint mempty' }, state.scanning ? 'Reading the folders…' : `No ${what[1]} found yet: the library reads the sample folders (${(MM.state().info || {}).plugin ? 'scgui’s ' : ''}MACHINE › Library Paths), the ROM sets’ and the profile’s; ADD… takes one from elsewhere.`)))),
		foot];
}

// ADD…: a file from elsewhere, kept by its path where it is one the machine runs
async function addFile(ctx, model) {
	const path = await platform.browse({ kind: 'open', title: 'A system disk image', start: '~', filters: [['Floppy images', 'img,ima,out,dsk']] });
	if (!path)
		return;
	probed.delete(path);
	const r = askHost(`software-file\n${path}`);
	if (!r || r.error)
		return ctx.status(`${fileOf(path)}: ${r ? r.error : 'no answer'}.`);
	platform.storage.set(addedKey(model), [...added(model).filter((p) => p !== path), path]);
	pageState(ctx).sel = path;
	ctx.status(`${fileOf(path)} is listed.`);
	ctx.render();
}

// SET AS DEFAULT (or NO DEFAULT): the profile's system disk in MACHINE's draft, taken when the machine starts again
function setDefault(ctx, MM, x, clear) {
	const d = MM.state().draft;
	MM.edit(null, () => { d.system_disk = clear ? '' : x.path; });
	if (!clear)
		MM.used(x.path);
	ctx.status(clear ? 'The machine boots from its drive once it starts again (APPLY).' : `${x.file} is the system the machine starts from once it starts again (APPLY), at once from then on.`);
	ctx.render();
}

// a sentence about what a restart drops: MACHINE's changes not applied
const drops = (MM) => (MM.edited() ? ' MACHINE’s changes not applied are dropped.' : '');

// RUN for a row: { label, title, disabled, run }
function runOf(ctx, MM, x) {
	if (!MM.state().info.running)
		return { label: 'RUN', disabled: true, title: 'The machine is not running', run: () => {} };
	return { label: 'RUN', title: 'Restarts the machine with this disk in the drive, for this start', run: () => runDisk(ctx, MM, x) };
}

// a sampler started again with the disk in its drive, its instant boot left out for that start
function runDisk(ctx, MM, x) {
	const title = MM.state().info.romsets.sets.find((s) => s.name === MM.state().draft.model)?.title || 'machine';
	const dlg = view.dialog(() => [h('h3', {}, `Run ${x.name} ${x.version}`),
		h('div', { class: 'hint' }, `The ${title} starts again with ${x.file} in its drive and boots from it, for this start; what is in its memory is lost.${drops(MM)}`),
		h('div', { class: 'grid' }, h('span', { style: { flex: 1 } }), h('button', { onclick: () => dlg.close() }, 'CANCEL'),
			h('button', { class: 'cool', onclick: () => { dlg.close(); MM.used(x.path); MM.runWith(ctx, 'floppy', x.path); } }, 'RUN'))], { cls: DLG });
}
