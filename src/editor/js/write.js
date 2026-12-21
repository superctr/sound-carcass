// WRITE…: one dialog for what every machine stores, its target described by the machine or the page that writes:
//   slots    a list of the unit's slots to write into, a tab a bank (its USER slots, its user programs, its banks)
//   file     what a unit with no memory to write into plays or keeps, chosen by kind and saved as a file
//   project  a file or a project of the unit's, its name and folder asked first, what goes in it listed
// writeDialog(ctx, t) opens the dialog of t.target, t the target's description (below, beside each).

import { h } from './ui.js';
import { view } from './view.js';
import { platform } from './platform.js';
import { listNodes, rowNode, colsIn, sourceColumn, bare } from './soundbrowser.js';
import { newFileDialog } from './libfiles.js';

export function writeDialog(ctx, t) {
	if (t.target === 'file')
		return fileList(ctx, t.kinds);
	if (t.target === 'project')
		return projectSave(t);
	return slotList(t);
}

// slots: a tab a bank, a search by name or number, the slots' numbers and names; the slot chosen written once agreed
// to.  t: what (the words for what is written), banks [{ label, count }], bank (the one open first), cur (its slot
// selected), name(b, k), num(b, k), match(b, k, f) (whether a search matches the slot's own number, or null), at(b, k)
// (the slot as a question names it), load(alive, update) (what is read while it is open), write(b, k, at) (once
// agreed to, the dialog closed)
async function slotList(o) {
	const banks = o.banks;
	let bankIx = o.bank || 0, chosen = o.cur ?? null, alive = true, filter = '';
	const home = bankIx;
	const write = async () => {
		const b = banks[bankIx], name = o.name(b, chosen);
		const at = o.at(b, chosen);
		if (!(await platform.confirm(`Write ${o.what} into ${at}${name ? ` (${name})` : ''}?`)))
			return;
		d.close();
		await o.write(b, chosen, at);
	};
	const build = () => {
		const b = banks[bankIx], f = filter.trim().toLowerCase();
		const rows = [];
		for (let k = 0; k < b.count; k++) {
			const n = o.name(b, k), num = o.num(b, k), own = f && o.match ? o.match(b, k, f) : null;
			if (f && !n.toLowerCase().includes(f) && (own ?? num.toLowerCase() === f.padStart(3, '0')) === false)
				continue;
			rows.push(h('div', { class: 'it' + (k === chosen ? ' sel' : ''), key: `${b.label}:${k}`, reveal: k === chosen && k === o.cur && bankIx === home,
				onclick: () => { chosen = k; d.update(); }, ondblclick: () => { chosen = k; write(); } },
			h('span', { class: 'n' }, num), h('span', {}, n || '—')));
		}
		return [h('h3', {}, `Write ${o.what} into`),
			banks.length > 1 ? h('div', { class: 'grid' }, banks.map((x, i) => h('button', { class: i === bankIx ? 'on' : '', onclick: () => { bankIx = i; chosen = null; d.update(); } }, x.label))) : null,
			h('div', { class: 'grid', style: { margin: '8px 0' } },
				h('input', { type: 'text', placeholder: 'Search name or number', value: filter, spellcheck: 'false', autofocus: true,
					oninput: (e) => { filter = e.value; d.update(); } })),
			h('div', { class: 'wavelist' }, rows),
			h('div', { class: 'grid', style: { marginTop: '10px' } }, h('span', { style: { flex: 1 } }),
				h('button', { class: 'warm', disabled: chosen == null, onclick: write }, 'WRITE'),
				h('button', { onclick: () => d.close() }, 'Cancel'))];
	};
	const d = view.dialog(build, { cls: 'wide', onClose: () => { alive = false; } });
	if (o.load)
		await o.load(() => alive, () => alive && d.update());
	alive && d.update();
}

// file: chosen as the picker chooses a sound, the kinds on the left, the kind's items on the right; SAVE… asks the
// file's name and folder (libfiles.js newFileDialog) and reads the data from the unit.  t.kinds [{ id, label, items()
// [{ key, num, name, tag, file (the file's name), bytes() (the data, null where the unit did not answer), off (why it
// cannot be saved now: greyed) }], load(alive, update) what is read while the kind is shown (its items' names) }]
const saved = {};
function fileList(ctx, kinds) {
	const id = ctx.machine.id;
	let kind = kinds.find((k) => k.id === (saved[id] || {}).kind) || kinds[0], chosen = null, alive = true, cols = 0, search = '';
	const loaded = new Set();
	const show = (k) => {
		kind = k;
		chosen = null;
		saved[id] = { kind: k.id };
		if (k.load && !loaded.has(k.id)) {
			loaded.add(k.id);
			k.load(() => alive && kind === k, () => alive && d.update()).then(() => alive && d.update());
		}
		d && d.update();
	};
	const save = () => {
		const it = chosen && kind.items().find((x) => x.key === chosen);
		if (!it || it.off)
			return;
		d.close();
		newFileDialog(ctx, { name: `${it.file}.syx`, start: 'made',
			made: { id: 'made', label: [it.num, it.name].filter(Boolean).join(' '), right: kind.label.toLowerCase(), bytes: it.bytes } });
	};
	const build = () => {
		const q = search.trim().toLowerCase();
		const all = kind.items();
		const rows = all.filter((r) => !q || (r.name || '').toLowerCase().includes(q) || bare(r.num || '') === bare(q));
		const narrow = window.innerWidth < 1200;
		cols = cols || colsIn(Math.min(1240, window.innerWidth * 0.94) - 200 - 70, 200);
		const M = { multi: false, abbr: [], cats: [], groups: [{ bank: { id: kind.id }, rows, total: all.length }] };
		const list = listNodes(M, cols, (r) => rowNode(M, r, { sel: r.key === chosen, off: r.off,
			handlers: r.off ? {} : { onclick: () => { chosen = r.key; d.update(); }, ondblclick: () => { chosen = r.key; save(); } } }));
		return [h('div', { class: `sbpick${narrow ? ' narrow' : ''}` },
			h('div', { class: 'sbhead' }, h('h3', {}, 'Save as a file'),
				h('input', { type: 'text', placeholder: 'Search name or number', value: search, spellcheck: 'false', autofocus: true,
					oninput: (e) => { search = e.value; d.update(); } })),
			h('div', { class: 'sbbody' },
				sourceColumn(kinds.map((k) => ({ id: k.id, label: k.label, group: null })), kind.id, (s) => String(kinds.find((k) => k.id === s.id).items().length),
					(s) => show(kinds.find((k) => k.id === s.id)), 'SAVE'),
				h('div', { class: 'section sblist' }, h('h3', {}, h('span', {}, kind.label.toUpperCase()), h('small', {}, rows.length === all.length ? String(all.length) : `${rows.length} of ${all.length}`)),
					h('div', { class: 'sbscroll', key: kind.id, onbox: (b) => {
						const c = colsIn(b.width - 24, 200);
						if (b.width && c !== cols) {
							cols = c;
							alive && d.update();
						}
					} }, list.length ? list : h('p', { class: 'hint mempty' }, 'Nothing matches.')))),
			h('div', { class: 'sbfoot' }, h('span', { style: { flex: 1 } }),
				h('button', { onclick: () => d.close() }, 'Cancel'),
				h('button', { class: 'cool', disabled: !chosen || !ctx.midi.reaches(), onclick: save }, 'SAVE…')))];
	};
	let d = null;
	d = view.dialog(build, { cls: 'sbdialog', onClose: () => { alive = false; } });
	show(kind);
	return d;
}

// project: its name and folder (CHOOSE… another), what goes in it, a switch under that, SAVE.  t: title (the dialog's
// heading), name (the one offered; named a promise of one, taken where the name is still empty), nameTitle and
// placeholder the name box's, folder (the one offered), browse (the folder dialog's title), other (CHOOSE…'s title),
// offers() what goes in [{ title, small, warn }], toggle { label, on } or null, holds (CANCEL greyed while it runs),
// save(X, D) once SAVE is pressed: X { name, folder, on (the switch), running (true, or what it is doing), error }, D
// { update(), close(), open() (whether the dialog is still open), confirm(text) (a question asked on the way: the
// editor's dialogs are one at a time, so the dialog is shown again after it, where the question took its place) }
function projectSave(o) {
	const X = { name: o.name, folder: o.folder, on: o.toggle ? o.toggle.on : false, running: null, error: '' };
	let open = true, asking = false, shut = false, d = null;
	if (o.named)
		o.named.then((n) => { if (open && !X.name) { X.name = n; d.update(); } });
	const choose = async () => {
		const path = await platform.browse({ kind: 'folder', title: o.browse, start: X.folder || '~' });
		if (path) {
			X.folder = path;
			d.update();
		}
	};
	const D = { update: () => d.update(), close: () => d.close(), open: () => open,
		confirm: async (text) => {
			asking = true;
			shut = false;
			let yes = false;
			try {
				yes = await platform.confirm(text);
			} finally {
				asking = false;
			}
			if (shut && open)
				d = view.dialog(build, opts);
			return yes;
		} };
	const box = (x) => h('div', { class: `offer${x.warn ? ' warn' : ''}` }, h('div', { class: 'what' }, x.title, h('small', {}, x.small)));
	const build = () => [h('h3', {}, o.title),
		h('div', { class: 'grid line' }, h('span', {}, 'Name'), h('input', { type: 'text', value: X.name, spellcheck: 'false', autofocus: true,
			...(o.placeholder ? { placeholder: o.placeholder } : {}), title: o.nameTitle, style: { flex: 1 }, oninput: (e) => { X.name = e.value; } })),
		h('div', { class: 'grid line' }, h('span', {}, 'Folder'), h('span', { class: 'projdir', title: X.folder }, X.folder || '—'),
			platform.browse ? h('button', { disabled: !!X.running, title: o.other, onclick: choose }, 'CHOOSE…') : null),
		...o.offers().map(box),
		o.toggle ? h('div', { class: `toggle${X.on ? ' on' : ''}`, onclick: () => { X.on = !X.on; d.update(); } }, h('div', { class: 'sw' }),
			h('span', {}, o.toggle.label)) : null,
		X.error ? h('p', { class: 'hint warn' }, X.error) : typeof X.running === 'string' ? h('p', { class: 'hint' }, X.running) : null,
		h('div', { class: 'grid' }, h('span', { style: { flex: 1 } }),
			h('button', { ...(o.holds ? { disabled: !!X.running } : {}), onclick: () => d.close() }, 'CANCEL'),
			h('button', { class: 'cool', disabled: !!X.running, onclick: () => o.save(X, D) }, 'SAVE'))];
	const opts = { cls: 'mediadlg samplesdlg projectdlg', onKey: () => !!X.running, onClose: () => { if (asking) shut = true; else open = false; } };
	d = view.dialog(build, opts);
	return d;
}
