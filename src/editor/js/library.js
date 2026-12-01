// The library: the unit's banks in a sidebar (USER, the presets, the fitted boards' banks), by name; reading a
// sound into the edit buffer, writing the edit buffer into USER slots, and bulk dumps (.syx) to and from the
// host.  USER memory (and a JV-880's card) is read by name over RQ1; the other banks have no address, so their names
// are read from the machine's own memory, or by choosing each sound in turn and reading the edit buffer's name back,
// once, and kept by the editor.  And the
// machine page, which belongs to the emulator, not the firmware: a mockup until scemu carries it.

import { h, section, listSection, live, signal, watchSignal, watchStore, heldNote, holdHandlers, previewNote, previewPick } from './ui.js';
import { channel } from './unit.js';
import { view } from './view.js';
import * as syx from './syx.js';
import { platform } from './platform.js';
import { cardNumber } from './tables.js';
import { GM2_MSB } from './families/xv.js';
import { AddressMap } from './map.js';
import { mediaGroup } from './media.js';

const kinds = (ctx) => ctx.machine.kinds;
const singular = (kind) => ({ PATCHES: 'patch', PERFORMANCES: 'performance', MULTITIMBRES: 'multitimbre', 'RHYTHM SETS': 'rhythm set' }[kind]);
// a kind that is a whole area of parts, not a sound a part plays
const whole = (kind) => kind === 'PERFORMANCES' || kind === 'MULTITIMBRES';

// The banks of a kind: an id, a label, how many sounds and the bank select that reaches sound k.  The presets
// are each manual's tables; an SR-JV80 board's bank is its own number's (89/2(n-1), 88 for rhythm sets).
// A part can also play the GM2 sounds (the XV-5080's), which no edit buffer of the patch mode takes: `gm` adds them.
export function banks(ctx, kind, gm = false, fav = false) {
	const out = banksOf(ctx, kind);
	if (fav && !whole(kind))
		out.unshift(favoritesBank(ctx, kind, gm));
	const known = (ctx.soundNames || {})[kind] || {};
	for (const b of out)
		if (known[b.id])
			b.count = known[b.id].names.length;
	// GM2 after the presets and before the boards, as the unit's own editor lists it
	if (gm && known.GM2) {
		const at = out.findIndex((b) => /^(XP|EXP)-/.test(b.id));
		out.splice(at < 0 ? out.length : at, 0, { id: 'GM2', label: 'GM2', count: known.GM2.names.length, gm: true, sel: (k) => known.GM2.sel[k] });
	}
	// a board the names say has none of a kind lists no bank of it
	return out.filter((b) => b.user || !/^(XP|EXP)-/.test(b.id) || !ctx.run || known[b.id]);
}

// The favorites: the editor's own list in the unit's FAVORITE LIST's shape, 64 entries each naming a patch or a
// rhythm set by its bank select and program (and here whether it is a rhythm set, which the JV-1080's numbers do
// not tell), registered at the lowest empty entry.  No MIDI message reaches the unit's own list, so this one is kept
// by the editor, per model.
const FAVORITES = 64;
// the search box keeps the keys while the page is drawn again for each letter typed
let searching = false;
const favKey = (ctx) => `xv-favorites:${ctx.map.model}`;
export function favorites(ctx) {
	const a = platform.storage.get(favKey(ctx)) || [];
	return Array.from({ length: FAVORITES }, (_, i) => (Array.isArray(a[i]) ? a[i] : null));
}
const favEntry = (kind, sel) => [sel[0], sel[1], sel[2], kind === 'RHYTHM SETS' ? 1 : 0];
const sameEntry = (a, b) => !!a && !!b && a.every((x, i) => x === b[i]);
export const isFavorite = (ctx, kind, sel) => favorites(ctx).some((f) => sameEntry(f, favEntry(kind, sel)));
export function toggleFavorite(ctx, kind, sel) {
	const list = favorites(ctx), e = favEntry(kind, sel);
	const i = list.findIndex((f) => sameEntry(f, e));
	if (i >= 0)
		list[i] = null;
	else {
		const j = list.indexOf(null);
		if (j < 0) {
			ctx.status(`The favorites are full (${FAVORITES}): remove one first.`);
			return false;
		}
		list[j] = e;
	}
	platform.storage.set(favKey(ctx), list);
	return true;
}

// the favorites of a kind as a bank: numbered by their entries, named from the banks they point into
function favoritesBank(ctx, kind, gm) {
	// the GM2 sounds only where a part chooses
	const items = favorites(ctx).map((f, slot) => ({ f, slot }))
		.filter(({ f }) => f && f[3] === (kind === 'RHYTHM SETS' ? 1 : 0) && (gm || !GM2_MSB.includes(f[0])));
	const names = () => items.map(({ f }) => {
		for (const b of banks(ctx, kind, true))
			for (let k = 0; k < b.count; k++) {
				const s = b.sel(k);
				if (s && s[0] === f[0] && s[1] === f[1] && s[2] === f[2]) {
					if (!b.user)
						return `${(cachedNames(ctx, kind, b) || [])[k] || ''}`;
					const at = entryAt(ctx, kind, k, b);
					return !at ? b.label : ctx.store.leaf(at).named || !ctx.midi.connected() ? ctx.store.name(at) : `${b.label}:${String(k + 1).padStart(3, '0')}`;
				}
			}
		return `${f[0]}/${f[1]}:${String(f[2] + 1).padStart(3, '0')}`;
	});
	return { id: 'FAV', label: '\u2605 FAVORITES', fav: true, count: items.length, sel: (k) => items[k].f.slice(0, 3),
		num: (k) => items[k].slot + 1, names, gm };
}

// the star a sound's row carries: a click registers it or removes it
function star(ctx, kind, sel, after) {
	if (whole(kind) || !sel)
		return h('span');
	const flip = signal();
	return live(watchSignal(flip), () => h('span', { class: 'star' + (isFavorite(ctx, kind, sel) ? ' on' : ''), title: 'Favorite: click to add or remove',
		onclick: (e) => {
			e.stopPropagation();
			if (toggleFavorite(ctx, kind, sel)) {
				flip.emit();
				if (after)
					after();
			}
		},
		ondblclick: (e) => e.stopPropagation() }, '\u2605'));
}

// the sound a kind's selection is on, as a bank and a number in it (the XV's: the system's, or a part's)
export function currentSound(ctx, kind, part, gm = false) {
	const F = ctx.machine.family;
	if (F.currentSound)
		return F.currentSound(ctx, kind, part, banks(ctx, kind, gm));
	if (F.reportsSlot)
		return null;
	const S = ctx.store;
	const at = whole(kind) || part == null ? ctx.sys : ctx.partAt(part);
	const pre = { PERFORMANCES: 'Performance', MULTITIMBRES: 'Multitimbre' }[kind] || 'Patch';
	const want = [`${pre} Bank Select MSB (CC# 0)`, `${pre} Bank Select LSB (CC# 32)`, `${pre} Program Number (PC)`].map((n) => S.get(at, n));
	for (const b of banks(ctx, kind, gm))
		for (let k = 0; k < b.count; k++) {
			const s = b.sel(k);
			if (s && s[0] === want[0] && s[1] === want[1] && s[2] === want[2])
				return { bank: b, k };
		}
	return null;
}

// the slot a sound being edited came from, as READ chooses it again and WRITE stores it: "USER:012", a bank by its
// short tag ("XP-B", not the board's name after it), USER as the machine calls it, a bank of one sound by its tag alone
// (the JV-880's rhythm sets); null where it is in no bank
export function slotLabel(ctx, kind, part) {
	const num = (n) => String(n).padStart(3, '0');
	let at;
	// a machine that keeps no selection where the lookup asks (the Studio Canvases' multitimbre): in no bank
	try {
		at = currentSound(ctx, kind, part, part != null);
	} catch {
		return null;
	}
	if (at) {
		const tag = at.bank.user ? at.bank.label : at.bank.id;
		return at.bank.count === 1 ? tag : `${tag}:${num(at.bank.num ? at.bank.num(at.k) : at.k + 1)}`;
	}
	// a JV-1080 reports its patch mode's patch by number
	const slot = ctx.machine.family.reportsSlot ? currentSlot(ctx, kind, part) : null;
	return slot != null ? `${banks(ctx, kind)[0].label}:${num(slot + 1)}` : null;
}

// a sound's category, by number in the model's list: a USER patch's from its common, a preset's from the names
const userCategory = (ctx, kind, bank, k) => {
	const at = entryAt(ctx, kind, k, bank);
	return at && kind === 'PATCHES' && ctx.map.has(at.id, 'Patch Category') ? ctx.store.get(at, 'Patch Category') : null;
};
function categoryOf(ctx, kind, bank, k) {
	if (bank.user)
		return userCategory(ctx, kind, bank, k);
	const rc = romCategories(ctx, kind, bank);
	return rc ? rc[k] : null;
}
const hasCategories = (ctx, kind, bank) => kind === 'PATCHES' && (ctx.map.names.categories || []).length > 0
	&& (bank.user ? ctx.machine.family.userCategories : !!romCategories(ctx, kind, bank));

// the category dropdown the browsers share: All, then the model's categories by abbreviation and name
function categorySelect(ctx, value, onchange) {
	const cats = ctx.map.names.categories || [], full = ctx.map.names.category_names || [];
	return h('select', { title: 'Show one category', onchange: (e) => onchange(e.value === '' ? null : +e.value) },
		h('option', { value: '' }, 'All categories'),
		cats.map((c, i) => (i ? h('option', { value: i, selected: value === i }, full[i] ? `${c} (${full[i]})` : c) : null)));
}

// USER's names (and any bank's with an address), read once and kept: the store holds them; a write or an import
// into one reads them again.  The slots read, by kind and bank
const userRead = {};
const readSlots = (kind, bank = 'USER') => userRead[`${kind}:${bank}`] || (userRead[`${kind}:${bank}`] = new Set());
export function forgetUser(kind) {
	if (kind) {
		for (const k of Object.keys(userRead))
			if (k.startsWith(`${kind}:`))
				delete userRead[k];
	} else
		for (const k of Object.keys(userRead))
			delete userRead[k];
}
async function readUserNames(ctx, kind, alive, progress, bank = banksOf(ctx, kind)[0]) {
	if (!ctx.midi.connected() || !kinds(ctx)[kind].common)
		return true;
	const read = readSlots(kind, bank.id);
	for (let k = 0; k < bank.count; k++) {
		if (read.has(k))
			continue;
		if (!alive())
			return false;
		if (await ctx.store.read(entryAt(ctx, kind, k, bank), nameBytes(ctx, kind)))
			read.add(k);
		else if (bank.id !== 'USER' && k === 0)
			return true;
		if (progress && k % 16 === 15)
			progress();
	}
	return true;
}
// what of a USER entry's common a name read takes: the name, and an XV patch's category after it
const nameBytes = (ctx, kind) => ctx.machine.nameBytes[kind];

function banksOf(ctx, kind) {
	const F = ctx.machine.family, K = kinds(ctx)[kind];
	// USER where the machine keeps sounds of the kind (the SD-90 keeps none)
	const user = K.user ? [{ id: 'USER', label: userLabel(ctx), count: K.count, user: true, area: (k) => ctx.map[K.user](k), sel: F.userSel(K) }] : [];
	return [...user, ...F.banks(ctx, kind, K, cardNumber)];
}
// what the machine calls its USER bank (the JV-880's INT)
const userLabel = (ctx) => ctx.machine.family.userLabel || 'USER';

// a slot's area: the bank's own (USER's, a card's), USER's where no bank is given
function areaAt(ctx, kind, k, bank = null) {
	return bank && bank.area ? bank.area(k) : ctx.map[kinds(ctx)[kind].user](k);
}
// a slot's common, which holds its name; none where the kind has no name (the JV-880's rhythm sets)
function entryAt(ctx, kind, k, bank = null) {
	const K = kinds(ctx)[kind];
	return K.common ? ctx.map.child(areaAt(ctx, kind, k, bank), K.common) : null;
}
// a slot's name as the store has it, none before it is read from a unit; a nameless kind's by its bank
const slotName = (ctx, kind, bank, k) => {
	const at = entryAt(ctx, kind, k, bank);
	if (!at)
		return `${bank.label} ${singular(kind)}`;
	return ctx.store.leaf(at).named || !ctx.midi.connected() ? ctx.store.name(at) : '';
};

// the part a kind's sound is edited on where WRITE named none: the family's (a Studio Canvas's, which has no patch
// mode: the part being edited, or the first that plays the kind), else the rhythm part for a rhythm set, else none
// (the patch mode's)
function partFor(ctx, kind) {
	const F = ctx.machine.family;
	return F.partFor ? F.partFor(ctx, kind) : kind === 'RHYTHM SETS' ? F.rhythmPart(ctx) : null;
}

// a kind's edit buffer: a part's patch or rhythm set in the area of parts the editor is on (ctx), the patch mode's for
// no part, the performance or multitimbre itself
function tempOf(ctx, kind, part) {
	// a kind the machine keeps none of (the Studio Canvases' multitimbre) still has its buffer
	const K = (kinds(ctx) || {})[kind];
	const t = K ? K.temp : { MULTITIMBRES: 'tempMultitimbre', PERFORMANCES: 'tempPerformance' }[kind];
	return ctx[t] ? ctx[t](part) : ctx.map[t](part);
}

// the edit buffer a kind is written from: the one WRITE came from (a part's), else the patch mode's
function tempArea(ctx, kind) {
	const w = ctx.state.writeFrom;
	return tempOf(ctx, kind, w && w.kind === kind ? w.part : partFor(ctx, kind));
}

// the USER slot the sound being edited came from, if it came from one
export function currentSlot(ctx, kind, part) {
	return ctx.machine.family.currentSlot(ctx, kind, part);
}

// the leaves of an area that hold its sound: a 4-tone patch has no use for its 88 split keys
const soundLeaves = (ctx, area) => ctx.map.leaves(area, (n) => !/Split Key/.test(n));

// an area's leaves as the unit has them: [[offset from the area's base, bytes]]
async function readArea(ctx, area) {
	const S = ctx.store, leaves = soundLeaves(ctx, area), rows = [];
	for (const l of leaves) {
		if (ctx.midi.connected())
			await S.read(l);
		ctx.status(`Reading ${rows.length + 1}/${leaves.length}…`);
		rows.push([l.base - area.base, [...S.leaf(l).bytes]]);
	}
	return rows;
}

// leaves' bytes written into an area of the same kind, each at its offset there
async function writeArea(ctx, to, rows) {
	const S = ctx.store, ids = new Map(soundLeaves(ctx, to).map((l) => [l.base - to.base, l.id]));
	let n = 0;
	for (const [off, bytes] of rows) {
		if (!ids.has(off))
			continue;
		const dst = { base: to.base + off, id: ids.get(off) };
		S.apply(dst.base, bytes, true);
		S.leaf(dst).bytes.set(bytes);
		ctx.midi.dt1(dst.base, bytes);
		ctx.status(`Writing ${++n}/${rows.length}…`);
		await platform.sleep(30);
	}
}

// RECOVER: the sound as the editor holds it sent back into its edit buffer (the unit's panel, or a program change,
// chose another sound over it): every leaf of it the editor read since the sound was chosen (the store's count
// then: since), as it has it now.  The count sent.
export async function recoverSound(ctx, kind, part, since = 0) {
	const p = whole(kind) ? null : part, S = ctx.store, area = tempOf(ctx, kind, p);
	const held = ctx.map.leaves(area).map((l) => S.leaves.get(`${l.base}:${l.id}`)).filter((l) => l && l.known && l.when > since);
	let n = 0;
	S.flush();
	for (const l of held) {
		ctx.midi.dt1(l.base, [...l.bytes]);
		ctx.status(`Sending ${++n}/${held.length}…`);
		await platform.sleep(30);
	}
	return n;
}

// copy one area's leaves onto another of the same kind
async function copyArea(ctx, from, to) {
	await writeArea(ctx, to, await readArea(ctx, from));
}

// COPY FROM: another sound's data into the edit buffer, the buffer still the slot it came from (WRITE… selects it).
// A sound with an address is read where it lies; a preset or a board's sound is chosen, its buffer read, and the
// sound chosen before it chosen again for the bytes to go over.
export async function copyInto(ctx, kind, part, bank, k) {
	const p = whole(kind) ? null : part;
	const to = tempOf(ctx, kind, p);
	if (bank.area)
		await copyArea(ctx, bank.area(k), to);
	else {
		const here = currentSound(ctx, kind, p, p != null);
		choose(ctx, kind, bank, k, p);
		await platform.sleep(300);
		const rows = await readArea(ctx, to);
		if (here) {
			choose(ctx, kind, here.bank, here.k, p, true);
			await platform.sleep(300);
		}
		await writeArea(ctx, to, rows);
	}
	ctx.replaced(kind, p);
	ctx.status(`${bank.label}:${String(k + 1).padStart(3, '0')} copied into the ${p != null ? `part ${p + 1}’s` : 'edit'} buffer.`);
	ctx.reload();
}

// The unit's own initial sounds, as its INIT leaves them (maps/init_<model>.json, captured from each unit by
// docs/editor/web/make_init.py): for each kind, [[offset from the edit buffer's base, bytes as hex]]
const inits = {};
function initFile(ctx) {
	const m = ctx.map.model;
	if (!(m in inits)) {
		const p = Promise.resolve(platform.load(`maps/init_${m.toLowerCase().replace(/[^a-z0-9]/g, '')}.json`)).catch(() => null);
		inits[m] = { p, d: undefined };
		// the page drawn again once the file is in, its INIT then enabled
		p.then((d) => { inits[m].d = d || null; if (d) ctx.render(false); });
	}
	return inits[m];
}
export async function initData(ctx, kind) {
	const d = await initFile(ctx).p;
	return d && d[kind] ? d[kind].map(([off, hex]) => [off, hex.match(/../g).map((x) => parseInt(x, 16))]) : null;
}
// whether the model's INIT of a kind is known; false until the file is in
export function hasInit(ctx, kind) {
	const d = initFile(ctx).d;
	return !!(d && d[kind]);
}

// INIT: the edit buffer as the unit's own INIT leaves it
export async function initSound(ctx, kind, part) {
	const rows = await initData(ctx, kind);
	if (!rows)
		return;
	const p = whole(kind) ? null : part;
	await writeArea(ctx, tempOf(ctx, kind, p), rows);
	ctx.replaced(kind, p);
	ctx.status(`The ${p != null ? `part ${p + 1}’s ` : ''}${singular(kind)} initialised.`);
	ctx.reload();
}

// WRITE's slot chosen in a list of the USER slots (cur in curBank, else the first, selected): the edit buffer written
// there, and the unit then put on that slot, as its own WRITE leaves it
export async function writePicker(ctx, kind, part, cur = null, curBank = null) {
	const user = banksOf(ctx, kind).filter((b) => b.user);
	if (!user.length) {
		ctx.status(`The unit keeps no ${singular(kind)}s of its own to write into.`);
		return;
	}
	const p = whole(kind) ? null : part;
	const what = p != null ? `part ${p + 1}’s ${singular(kind)}` : `the ${singular(kind)} being edited`;
	let bankIx = Math.max(0, user.findIndex((b) => curBank && b.id === curBank.id)), chosen = cur, alive = true, filter = '';
	const home = bankIx;
	const write = async () => {
		const b = user[bankIx], name = slotName(ctx, kind, b, chosen);
		const at = `${b.label}:${String(chosen + 1).padStart(3, '0')}`;
		if (!(await platform.confirm(`Write ${what} into ${at}${name ? ` (${name})` : ''}?`)))
			return;
		d.close();
		ctx.state.writeFrom = { kind, part: p };
		await writeTo(ctx, kind, chosen, b);
		choose(ctx, kind, b, chosen, p);
		ctx.loaded();
		ctx.status(`Written to ${at}.`);
		platform.timer(() => ctx.reload(), 250);
	};
	const build = () => {
		const b = user[bankIx], f = filter.trim().toLowerCase();
		const rows = [];
		for (let k = 0; k < b.count; k++) {
			const n = slotName(ctx, kind, b, k), num = String(k + 1).padStart(3, '0');
			if (f && !n.toLowerCase().includes(f) && num !== f.padStart(3, '0'))
				continue;
			rows.push(h('div', { class: 'it' + (k === chosen ? ' sel' : ''), key: `${b.label}:${k}`, reveal: k === chosen && k === cur && bankIx === home,
				onclick: () => { chosen = k; d.update(); }, ondblclick: () => { chosen = k; write(); } },
			h('span', { class: 'n' }, num), h('span', {}, n || '—')));
		}
		return [h('h3', {}, `Write ${what} into`),
			user.length > 1 ? h('div', { class: 'grid' }, user.map((x, i) => h('button', { class: i === bankIx ? 'on' : '', onclick: () => { bankIx = i; chosen = null; d.update(); } }, x.label))) : null,
			h('div', { class: 'grid', style: { margin: '8px 0' } },
				h('input', { type: 'text', placeholder: 'Search name or number', value: filter, spellcheck: 'false', autofocus: true,
					oninput: (e) => { filter = e.value; d.update(); } })),
			h('div', { class: 'wavelist' }, rows),
			h('div', { class: 'grid', style: { marginTop: '10px' } }, h('span', { style: { flex: 1 } }),
				h('button', { class: 'warm', disabled: chosen == null, onclick: write }, 'WRITE'),
				h('button', { onclick: () => d.close() }, 'Cancel'))];
	};
	const d = view.dialog(build, { cls: 'wide', onClose: () => { alive = false; } });
	for (const b of user)
		if (!(await readUserNames(ctx, kind, () => alive, () => alive && d.update(), b)))
			return;
	alive && d.update();
}

export async function writeTo(ctx, kind, k, bank = null) {
	await copyArea(ctx, tempArea(ctx, kind), areaAt(ctx, kind, k, bank));
	const at = entryAt(ctx, kind, k, bank);
	if (at)
		await ctx.store.read(at, nameBytes(ctx, kind));
	ctx.status(`Written to ${bank ? bank.label : userLabel(ctx)} ${k + 1}.`);
}

// choose a sound: in the patch mode's buffer, or the performance part being edited, or as the performance; its bank
// select and program number sent whole, as one message (store.flush), whatever the store holds of them.
// `again` chooses it by bank select and program change on its channel, which the unit takes even for the sound it
// is on (its edits dropped), where the XV's system parameters ignore the same value.
export function choose(ctx, kind, bank, k, part = null, again = false) {
	const [msb, lsb, pc] = bank.sel(k);
	const partAt = (n) => ctx.partAt(n);
	// bank select and program change on a channel, none where it is off
	const select = (ch) => {
		if (ch > 15)
			return false;
		ctx.midi.send([0xb0 | ch, 0, msb]);
		ctx.midi.send([0xb0 | ch, 32, lsb]);
		ctx.midi.send([0xc0 | ch, pc]);
		return true;
	};
	return ctx.machine.family.choose(ctx, kind, [msb, lsb, pc], part, again, select, partAt);
}

// The sound browser: a sound chosen from every bank by name, as the wave browser chooses a wave (a tab a bank,
// a filter, a category): what a performance part plays (part 0-31), or the patch mode's patch or rhythm set, or
// the performance (part null, `only` the kind).  A click chooses it, a double-click chooses and closes.  With
// o.copy the unit is left as it is: a click marks a sound, COPY (or a double-click) hands it to o.copy(bank, k).
const sb = { filter: '', cat: null };
export async function soundBrowser(ctx, part, only = null, o = {}) {
	const kindsHere = only ? [only] : ctx.machine.family.partKinds(ctx, part);
	const gm = part != null;
	const cur = (k) => currentSound(ctx, k, whole(k) ? null : part, gm);
	let kind = kindsHere.find((k) => cur(k)) || (sb.kind && kindsHere.includes(sb.kind) ? sb.kind : kindsHere[0]);
	const here = cur(kind);
	let bankIx = Math.max(0, banks(ctx, kind, gm, true).findIndex((b) => b.id === (here ? here.bank.id : 'USER')));
	let chosen = here && !o.copy ? [here.bank.label, here.k] : null;
	let alive = true, scrolled = false;
	// a USER slot not read yet shows no name, rather than the store's default one
	const namesOf = (b) => (b.user ? Array.from({ length: b.count }, (_, k) => slotName(ctx, kind, b, k)) : cachedNames(ctx, kind, b) || []);
	// the sound heard while its row is held, once a patch has had a moment to load
	const hold = heldNote(ctx.midi), PATCH_MS = 200;
	let down = false;
	// a sound chosen into the edit buffer itself (not a part's) drops its edits: asked once a browsing, then the
	// edits and their history gone
	let asked = false;
	const loading = async () => {
		if (o.copy || part != null && !whole(kind))
			return true;
		if (!asked && ctx.dirty()) {
			// the question takes the press's release, so the press plays nothing
			down = false;
			if (!(await platform.confirm(`Drop the edits to the ${singular(kind)} and choose another?`)))
				return false;
		}
		asked = true;
		ctx.loaded();
		return true;
	};
	const list = (b) => {
		if (!b)
			return [];
		const withCats = hasCategories(ctx, kind, b);
		const cats = ctx.map.names.categories || [];
		const names = namesOf(b), f = sb.filter.trim().toLowerCase();
		const items = [];
		let marked = false;
		for (let k = 0; k < b.count; k++) {
			const n = names[k] || '';
			const num = b.num ? b.num(k) : k + 1;
			if (f && !n.toLowerCase().includes(f) && String(num) !== f)
				continue;
			const c = withCats ? categoryOf(ctx, kind, b, k) : null;
			if (withCats && sb.cat != null && c !== sb.cat)
				continue;
			const sel = chosen && chosen[0] === b.label && chosen[1] === k;
			marked = marked || sel;
			items.push(h('div', { class: 'it' + (sel ? ' sel' : ''), key: `${b.label}:${k}`, title: c ? cats[c] : '', reveal: sel && !scrolled,
				...holdHandlers(async () => {
					down = true;
					scrolled = true;
					if (!(await loading()))
						return;
					chosen = [b.label, k];
					if (o.copy) {
						d.update();
						return;
					}
					choose(ctx, kind, b, k, whole(kind) ? null : part);
					platform.timer(() => ctx.reload(), 250);
					// heard while held, where the button is still down once the sound is chosen (not after a question)
					if (down)
						hold.press(() => channel(ctx), previewNote(kind === 'RHYTHM SETS' ? 'drum' : 'tone'), PATCH_MS);
					d.update();
				}, () => { down = false; hold.release(); }),
				ondblclick: () => (o.copy ? copy() : d.close()) }, h('span', { class: 'n' }, String(num).padStart(3, '0')), h('span', {}, n || '\u2014'),
			star(ctx, kind, b.sel(k), b.fav ? () => d.update() : null)));
		}
		// scrolled to once a browsing
		scrolled = scrolled || marked;
		return items;
	};
	const copy = () => {
		const b = banks(ctx, kind, gm, true).find((x) => chosen && x.label === chosen[0]);
		if (!b)
			return;
		d.close();
		o.copy(b, chosen[1]);
	};
	const what = o.copy ? `Copy a ${singular(only)} from` : whole(only) ? `The ${singular(only)}` : part != null ? `Part ${part + 1}` : only === 'RHYTHM SETS' ? 'The rhythm set' : 'The patch';
	const build = () => {
		const all = banks(ctx, kind, gm, true);
		const b = all[bankIx];
		return [h('h3', {}, what),
			h('div', { class: 'grid' }, kindsHere.length > 1 ? kindsHere.map((k) => h('button', { class: k === kind ? 'on' : '',
				onclick: () => { kind = k; sb.kind = k; bankIx = Math.max(0, banks(ctx, k, gm, true).findIndex((x) => x.id === 'USER')); load(); } }, k)) : null),
			h('div', { class: 'grid' }, all.map((x, i) => h('button', { class: i === bankIx ? 'on' : '', onclick: () => { bankIx = i; d.update(); } }, x.label))),
			h('div', { class: 'grid', style: { margin: '8px 0' } },
				h('input', { type: 'text', placeholder: 'Search name or number', value: sb.filter, spellcheck: 'false', autofocus: true,
					oninput: (e) => { sb.filter = e.value; d.update(); } }),
				h('span', {}, b && hasCategories(ctx, kind, b) ? categorySelect(ctx, sb.cat, (c) => { sb.cat = c; d.update(); }) : null)),
			h('div', { class: 'wavelist' }, list(b)),
			h('div', { class: 'grid', style: { marginTop: '10px' } }, previewPick(kind === 'RHYTHM SETS' ? 'drum' : 'tone'), h('span', { style: { flex: 1 } }),
			o.copy ? h('button', { class: 'cool', disabled: !chosen, onclick: copy }, 'COPY') : null,
			h('button', { class: o.copy ? null : 'on', onclick: () => d.close() }, o.copy ? 'Cancel' : 'Close'))];
	};
	// USER's names are read from the unit the first time, and the reading stops when the browser closes
	const load = async () => {
		d.update();
		for (const b of banks(ctx, kind, gm).filter((x) => x.user))
			if (!(await readUserNames(ctx, kind, () => alive, () => alive && d.update(), b)))
				return;
		alive && d.update();
	};
	const d = view.dialog(build, { cls: 'wide', onClose: () => { alive = false; hold.stop(); if (!o.copy) ctx.reload(); } });
	load();
}

// READ: the sound into the edit buffer it belongs in (a performance part's when one is being written from)
async function readInto(ctx, kind, bank, k) {
	const w = ctx.state.writeFrom;
	const F = ctx.machine.family, rhythm = kind === 'RHYTHM SETS' && !F.partFor ? F.rhythmPart(ctx) : null;
	await F.prepareRead(ctx, kind, rhythm != null ? rhythm : kind === 'PATCHES' && w && w.kind === kind ? w.part : null);
	const part = !whole(kind) && w && w.kind === kind ? w.part : F.partFor ? partFor(ctx, kind) : null;
	if (part == null) {
		if (ctx.dirty() && !(await platform.confirm(`Drop the edits and read ${bank.label}:${String(k + 1).padStart(3, '0')}?`)))
			return;
		ctx.loaded();
	}
	choose(ctx, kind, bank, k, rhythm != null ? rhythm : part);
	ctx.status(`${bank.label}:${String(k + 1).padStart(3, '0')} read into the ${part != null ? `part ${part + 1}’s` : 'edit'} buffer.`);
	platform.timer(() => ctx.reload(), 200);
}

// the names of a bank that has no address: each sound chosen in turn and its name read back from the edit buffer,
// then the unit put back on what it was on.  Kept per model, kind, bank and board.
const nameKey = (ctx, kind, bank) => `xv-names:${ctx.map.model}:${kind}:${bank.label}`;
function cachedNames(ctx, kind, bank) {
	// a bank that names its own (the favorites, a Studio Canvas's GM2 bank)
	if (bank.names)
		return bank.names();
	const rom = ctx.soundNames && ctx.soundNames[kind] && ctx.soundNames[kind][bank.id];
	if (rom)
		return rom.names;
	return platform.storage.get(nameKey(ctx, kind, bank));
}
const romCategories = (ctx, kind, bank) => {
	const rom = ctx.soundNames && ctx.soundNames[kind] && ctx.soundNames[kind][bank.id];
	return rom && rom.categories;
};
let scanning = null;
async function scanNames(ctx, kind, bank) {
	if (scanning || !ctx.midi.connected())
		return;
	scanning = bank.label;
	const S = ctx.store, sys = ctx.sys, F = ctx.machine.family, rhythm = F.rhythmPart(ctx);
	const names = [];
	await S.read(sys);
	const back = S.leaf(sys).bytes.slice();
	// the edit buffer the scan passes through, kept to be put back with its unsaved edits
	const area = tempOf(ctx, kind, kind === 'RHYTHM SETS' ? rhythm : null);
	const temp = ctx.map.child(area, kinds(ctx)[kind].common);
	const kept = [];
	for (const l of soundLeaves(ctx, area))
		if (await S.read(l))
			kept.push([l.base, [...S.leaf(l).bytes]]);
	const mode = ctx.N.soundMode;
	const want = F.soundMode[{ PATCHES: 'PATCH', PERFORMANCES: 'PERFORMANCE', MULTITIMBRES: 'MULTITIMBRE', 'RHYTHM SETS': 'RHYTHM' }[kind]];
	if (S.get(sys, mode) !== want) {
		S.set(sys, mode, want, false);
		S.flush();
		await platform.sleep(300);
	}
	let last = null, same = 0;
	for (let k = 0; k < bank.count; k++) {
		choose(ctx, kind, bank, k);
		await platform.sleep(whole(kind) ? 120 : 20);
		const ok = await S.read(temp, 12);
		const nm = ok ? S.name(temp) : null;
		ctx.status(`Reading the names of ${bank.label}: ${k + 1}/${bank.count} ${nm || ''}`);
		// past a board's last sound the unit stays where it was: the same name over and over ends the bank
		same = nm === last ? same + 1 : 0;
		last = nm;
		if (!ok || (same >= 3 && k > 8)) {
			names.length = Math.max(0, names.length - same);
			break;
		}
		names.push(nm);
	}
	// back to what the unit was on: the family's way, then the system as it was
	F.restoreAfterScan(ctx, kind, back, choose);
	const diff = [];
	for (let i = 0; i < back.length; i++)
		if (back[i] !== S.leaf(sys).bytes[i])
			diff.push(i);
	if (diff.length) {
		const lo = Math.min(...diff), hi = Math.max(...diff);
		ctx.midi.dt1(sys.base + lo, [...back.slice(lo, hi + 1)]);
		S.leaf(sys).bytes.set(back);
	}
	await platform.sleep(400);
	for (const [base, bytes] of kept) {
		S.apply(base, bytes, true);
		ctx.midi.dt1(base, bytes);
		await platform.sleep(20);
	}
	scanning = null;
	platform.storage.set(nameKey(ctx, kind, bank), names);
	ctx.status(`${bank.label}: ${names.length} names read.`);
	ctx.reload();
}

// a patch keeps its 88 split keys only when it is a multi-partial one (the XV-5080's); everything else is sent whole
function leafFilter(ctx, area) {
	const b = ctx.map.block(area.id);
	if (!(b.entries || []).some((e) => /Split Key/.test(e.name)))
		return () => true;
	const common = ctx.map.child(area, 'Patch Common');
	const multi = ctx.map.has(common.id, 'Tone Type') && ctx.store.get(common, 'Tone Type') === 1;
	return (n) => multi || !/Split Key/.test(n);
}

const download = (bytes, name) => platform.saveFile(`${(name || 'untitled').trim().replace(/[^\w.-]+/g, '_')}.syx`, bytes);

export async function exportAreas(ctx, areas, name) {
	// a patch's common is read first: it says whether the split keys go too
	for (const area of areas)
		if (ctx.midi.connected() && (ctx.map.block(area.id).entries || []).some((e) => /Split Key/.test(e.name)))
			await ctx.store.read(ctx.map.child(area, 'Patch Common'));
	const parts = [];
	for (const area of areas)
		parts.push(await syx.dump(ctx, [area], leafFilter(ctx, area), (n, t) => ctx.status(`Reading ${name}: ${n}/${t}…`)));
	const bytes = new Uint8Array(parts.reduce((a, p) => a + p.length, 0));
	let o = 0;
	for (const p of parts) { bytes.set(p, o); o += p.length; }
	download(bytes, name);
	ctx.status(`${name}.syx: ${bytes.length} bytes.`);
}

function exportSlots(ctx, kind, ks, bank = null) {
	const label = bank ? bank.label : userLabel(ctx);
	const one = ks.length === 1 && entryAt(ctx, kind, ks[0], bank);
	const name = ks.length === 1 ? (one && ctx.store.name(one)) || `${label} ${ks[0] + 1}` : `${ctx.map.model} ${label} ${kind.toLowerCase()} ${ks.map((k) => k + 1).join(',')}`.slice(0, 80);
	return exportAreas(ctx, ks.map((k) => areaAt(ctx, kind, k, bank)), name);
}

function exportTemporary(ctx, kind) {
	const area = tempArea(ctx, kind);
	return exportAreas(ctx, [area], ctx.store.name(ctx.map.child(area, kinds(ctx)[kind].common)) || 'temporary');
}

function exportBackup(ctx) {
	const areas = [ctx.map.system()];
	for (const [kind, K] of Object.entries(kinds(ctx)))
		for (let k = 0; k < K.count; k++)
			areas.push(ctx.map[K.user](k));
	return exportAreas(ctx, areas, `${ctx.map.model} backup`);
}

// another model's map, read once, and the unit's ports under its model ID, one view a Midi
const foreignMaps = {};
const foreignMap = (id) => (foreignMaps[id] = foreignMaps[id] || AddressMap.load(id));
const foreignViews = new WeakMap();
function foreignView(ctx, map) {
	if (!foreignViews.has(ctx.midi))
		foreignViews.set(ctx.midi, new Map());
	const views = foreignViews.get(ctx.midi);
	if (!views.has(map.model))
		views.set(map.model, ctx.midi.view(map.modelId, map.addrBytes));
	return views.get(map.model);
}

// A file in: what it holds, where each sound goes (its own place, an edit buffer, or a slot of its kind), then
// sent.  `slots` are USER slots chosen in the library: a file's sounds of that kind go to them in order.
export async function importFile(ctx, name, bytes, choose = true, slots = null) {
	const msgs = syx.parse(bytes);
	const ofModel = (id) => (m) => m.model.length === id.length && m.model.every((b, i) => b === id[i]);
	// the sets: the unit's own model's, and another model's it takes (an XV a JV-1080's patches), read by that model's
	// map and sent under its model ID
	const sets = [{ map: ctx.map, msgs: msgs.filter(ofModel(ctx.map.modelId)) }];
	for (const t of ctx.machine.takes || []) {
		const map = await foreignMap(t.map);
		sets.push({ map, areas: t.areas, msgs: msgs.filter(ofModel(map.modelId)), via: foreignView(ctx, map) });
	}
	const mine = sets.flatMap((s) => s.msgs);
	if (!mine.length) {
		const ids = [...new Set(msgs.map((m) => m.model.map((b) => b.toString(16).padStart(2, '0').toUpperCase()).join(' ')))];
		ctx.status(`${name}: no ${ctx.map.model} data sets in it${ids.length ? ` (model ID ${ids.join(', ')})` : ''}.`);
		return null;
	}
	const F = ctx.machine.family;
	const bad = mine.filter((m) => !m.ok).length;
	let stray = 0, cut = 0, set = 0, refused = 0;
	let nextSlot = 0;
	const rows = [];
	for (const s of sets) {
		const fitted = syx.fit(s.map, s.msgs);
		stray += fitted.outside;
		cut += fitted.cut;
		set += fitted.set;
		const c = syx.classify(s.map, fitted.msgs);
		stray += c.stray;
		const groups = c.groups.filter((g) => !s.areas || s.areas.test(g.area.name));
		refused += c.groups.length - groups.length;
		for (const g of groups)
			rows.push({ g, s, all: s.areas ? c.all.filter((x) => s.areas.test(x.name)) : c.all });
	}
	for (const r of rows) {
		const { g, s } = r;
		const foreign = s.map !== ctx.map;
		// an edit buffer that is the sound's own place is offered once, as its own place
		const temps = foreign ? [] : temporaries(ctx, g.area).filter((t) => t.at.base !== g.area.base);
		const same = syx.targets(r.all, g.area).filter((x) => x.base !== g.area.base);
		// a place as the family names it (a Studio Canvas's "Native Mode Part 4"), else as the map does
		const place = (n) => (F.placeName && !foreign ? F.placeName(n) : n);
		const options = [{ label: `its own place (${place(g.area.name)})`, name: g.area.name, shift: 0 },
			...temps.map((t) => ({ label: t.label, shift: t.at.base - g.area.base, temp: true })),
			...same.map((x) => ({ label: place(x.name), name: x.name, shift: x.base - g.area.base, base: x.base }))];
		// one sound alone goes to an edit buffer: the unit's own, or another model's patch mode's, else its first
		const tempAt = foreign ? [/^Temporary .*\(Patch Mode\)$/, /^Temporary /].map((re) => options.findIndex((o) => re.test(o.name)))
			.find((i) => i >= 0) ?? -1 : 1;
		let def = rows.length === 1 && (foreign ? tempAt >= 0 : temps.length) ? tempAt : 0;
		if (slots && slots.kind && nextSlot < slots.list.length) {
			let want = null;
			try { want = s.map[kinds(ctx)[slots.kind].user](slots.list[nextSlot]); } catch { /* past the other model's count */ }
			const i = want ? options.findIndex((o) => g.area.base + o.shift === want.base && want.id === g.area.id) : -1;
			if (i >= 0) {
				def = i;
				nextSlot++;
			}
		}
		r.kind = foreign ? `${s.map.model} ${g.area.kind}` : g.area.kind;
		r.options = options;
		r.choice = def;
	}
	const plural = (k, one, many = `${one}s`) => `${k} ${k === 1 ? one : many}`;
	const notes = [stray && `${stray} outside the map`, cut && `${plural(cut, 'message')} cut to the unit’s blocks`,
		set && `${plural(set, 'value')} past the unit’s range set to the first`,
		refused && `${plural(refused, 'sound')} of another model the unit does not take`,
		bad && `${bad} with a bad checksum`].filter(Boolean);
	const go = async () => {
		let n = 0;
		for (const r of rows) {
			const o = r.options[r.choice];
			if (o.skip)
				continue;
			// an edit buffer the unit does not answer for takes nothing either (an XV-5080 whose current patch is in
			// a group it does not have): say so rather than send into it
			if (o.temp && ctx.midi.connected()) {
				const first = ctx.map.leaves({ base: r.g.area.base + o.shift, id: r.g.area.id })[0];
				if (!(await ctx.store.read(first, 1))) {
					ctx.status(`${name}: ${o.label} does not answer; select a patch on the unit or in LIBRARY first.`);
					return;
				}
			}
			await syx.send(ctx, r.g.msgs, o.shift, (k, t) => ctx.status(`Sending ${name}: sound ${n + 1} of ${rows.length}, block ${k} of ${t}…`), r.s.via);
			n++;
			if (o.temp)
				ctx.state.mode = /Performance/.test(r.g.area.kind) ? 'PERFORMANCE' : /Multitimbre/.test(r.g.area.kind) ? 'MULTITIMBRE'
					: /Rhythm/.test(r.g.area.kind) ? 'RHYTHM' : 'PATCH';
		}
		forgetUser();
		ctx.status(`${name}: ${n} sound${n === 1 ? '' : 's'} sent${notes.map((x) => `; ${x}`).join('')}.`);
		ctx.reload();
	};
	if (!choose)
		return { rows, go };
	for (const r of rows)
		r.options.push({ label: 'leave out', skip: true });
	const d = view.dialog(() => [h('h3', {}, name),
		h('p', { class: 'hint' }, `${mine.length} data sets: ${rows.length} sound${rows.length === 1 ? '' : 's'}`
			+ notes.map((x) => `, ${x}`).join('') + '.'
			+ (rows.some((r) => r.s.via) ? ' Another model’s sounds go to its places, which the unit converts into its own.' : '')
			+ (slots && slots.list.length ? ` The selected USER slots are filled in order.` : '')),
		h('div', { style: { maxHeight: '60vh', overflow: 'auto' } }, h('table', {}, rows.map((r) => h('tr', {},
			h('td', { class: 'hint' }, r.kind), h('td', {}, r.g.name || '—'),
			h('td', {}, h('select', { onchange: (e) => { r.choice = e.index; } }, r.options.map((o, i) => h('option', i === r.choice ? { selected: true } : {}, o.label)))))))),
		h('div', { class: 'grid', style: { marginTop: '12px' } },
			h('button', { onclick: () => d.close() }, 'Cancel'),
			rows.length > 1 ? h('button', { onclick: () => { rows.forEach((r) => { r.choice = 0; }); d.close(); go(); } }, 'All to their own places') : null,
			h('button', { class: 'on', onclick: () => { d.close(); go(); } }, 'Send'))]);
	return rows;
}

// the temporary areas a sound of a file can be put into: the edit buffers of its kind
function temporaries(ctx, area) {
	const st = ctx.state, F = ctx.machine.family;
	// on a tab of parts the unit is playing (an XV in performance mode)
	const part = (ctx.machine.multis || {})[st.mode] && (!F.soundMode || F.soundMode[st.mode] === st.soundMode) ? st.part : null;
	const out = [];
	const add = (label, at) => { if (at && at.id === area.id) out.push({ label, at }); };
	add(`the temporary ${ctx.multi.toLowerCase()}`, ctx.multiAt());
	try { add('the temporary patch', ctx.map.tempPatch(null)); } catch { /* no patch mode (a Studio Canvas) */ }
	if (part != null)
		add(`part ${part + 1}’s temporary patch`, ctx.tempPatch(part));
	const rp = F.rhythmPart(ctx);
	try { add(rp != null ? `part ${rp + 1}’s temporary rhythm set` : 'the temporary rhythm set', ctx.tempRhythm(rp)); } catch { /* none */ }
	return out;
}

// the MEDIA pages the machine has (media.js), and whether the page is one; a machine with no sound kinds (a sampler)
// has those alone
const media = (ctx) => mediaGroup.pagesOf(ctx);
const onMedia = (ctx) => media(ctx).includes(ctx.state.sub.LIBRARY) || (!kinds(ctx) && media(ctx).length > 0);

export const libraryPage = {
	nav: null,
	// a tab with nothing on it: no sound kinds and no media
	absent: (ctx) => !kinds(ctx) && !media(ctx).length,
	navOf(ctx) {
		const kind = ctx.state.libKind;
		const files = ctx.machine.libraryFiles;
		const pages = media(ctx);
		return [...(kinds(ctx) ? [[kind, banks(ctx, kind, false, true).map((b) => b.label)]] : []), ...(files ? [[files.group, Object.keys(files.pages)]] : []),
			...(pages.length ? [[mediaGroup.group, pages]] : [])];
	},
	build(ctx) {
		const S = ctx.store, st = ctx.state;
		if (onMedia(ctx))
			return mediaGroup.build(ctx, media(ctx).includes(st.sub.LIBRARY) ? st.sub.LIBRARY : media(ctx)[0]);
		if (!kinds(ctx)[st.libKind])
			st.libKind = 'PATCHES';
		const kind = st.libKind;
		const all = banks(ctx, kind, false, true);
		// a machine's own pages beside the banks (a Studio Canvas's FILES)
		const files = ctx.machine.libraryFiles;
		if (files && files.pages[st.sub.LIBRARY])
			return files.pages[st.sub.LIBRARY].build(ctx);
		// the bank chosen, else USER, else the first (a machine without a user memory: the SD-90)
		const bank = all.find((b) => b.label === (st.sub.LIBRARY || userLabel(ctx))) || all.find((b) => b.user) || all.find((b) => !b.fav) || all[0];
		const cats = ctx.map.names.categories || [];
		const filter = st.libFilter.toLowerCase();
		const sel = st.libSel.filter((k) => k < bank.count);
		if (!sel.length)
			sel.push(0);
		st.libSel = sel;
		const names = bank.user ? null : cachedNames(ctx, kind, bank);
		const rom = !bank.user && ((ctx.soundNames[kind] && ctx.soundNames[kind][bank.id]) || (!bank.fav && bank.names));
		const count = bank.user ? bank.count : names ? names.length : bank.count;
		// a click selects, in place: a page drawn again between the two clicks of a double-click would lose it
		const picked = signal();
		const pick = (k, e) => {
			if (e.shiftKey) {
				const a = Math.min(st.libSel[0], k), b = Math.max(st.libSel[0], k);
				st.libSel = Array.from({ length: b - a + 1 }, (_, i) => a + i);
			} else if (e.ctrlKey || e.metaKey)
				st.libSel = st.libSel.includes(k) ? st.libSel.filter((x) => x !== k) : [...st.libSel, k].sort((x, y) => x - y);
			else
				st.libSel = [k];
			picked.emit();
		};
		const withCats = hasCategories(ctx, kind, bank);
		if (typeof st.libCat !== 'number')
			st.libCat = null;
		// a slot's entry: drawn again alone when its name arrives or the selection changes
		const entry = (k) => {
			const name = bank.user ? slotName(ctx, kind, bank, k) : names ? names[k] : '';
			const c = withCats ? categoryOf(ctx, kind, bank, k) : null;
			const num = bank.num ? bank.num(k) : k + 1;
			return h('div', { class: 'it' + (st.libSel.includes(k) ? ' sel' : ''), key: k, onclick: (e) => pick(k, e), ondblclick: () => readInto(ctx, kind, bank, k) },
				h('span', { class: 'n' }, String(num).padStart(3, '0')), h('span', {}, name || '—'), h('span', { class: 'c' }, c != null ? cats[c] || '' : ''),
				star(ctx, kind, bank.sel(k), bank.fav ? () => ctx.render() : null));
		};
		const shown = (k) => {
			const name = bank.user ? slotName(ctx, kind, bank, k) : names ? names[k] : '';
			const num = bank.num ? bank.num(k) : k + 1;
			if (filter && !(name || '').toLowerCase().includes(filter) && String(num) !== filter)
				return false;
			return !(withCats && st.libCat != null && categoryOf(ctx, kind, bank, k) !== st.libCat);
		};
		// USER's names as they are read: each entry follows its own; the list itself only while a search or a
		// category chooses by them
		const named = (k) => (bank.user && entryAt(ctx, kind, k, bank) ? [watchStore(S, entryAt(ctx, kind, k, bank))] : []);
		const choosing = !!filter || (withCats && st.libCat != null);
		const list = live(choosing && bank.user ? Array.from({ length: count }, (_, k) => named(k)[0]) : [], () => {
			const ks = Array.from({ length: count }, (_, k) => k).filter(shown);
			return h('div', { class: 'lib', style: { gridTemplateRows: `repeat(${Math.max(1, Math.ceil(ks.length / 4))}, auto)` } },
				ks.map((k) => live([watchSignal(picked), ...named(k)], () => entry(k), { lazy: true })));
		}, { lazy: true });
		const importChosen = async () => {
			const f = await platform.openFile('.syx,.mid,.smf');
			if (f)
				await importFile(ctx, f.name, f.bytes, true, bank.user && st.libSel.length > 1 ? { kind, list: st.libSel } : null);
		};
		const search = h('input', { type: 'text', placeholder: 'Search name or number', value: st.libFilter, autofocus: searching,
			oninput: (e) => { st.libFilter = e.value; searching = true; ctx.render(); } });
		searching = false;
		const first = () => st.libSel[0];
		const w = st.writeFrom && st.writeFrom.kind === kind ? st.writeFrom : null;
		const from = w && w.part != null ? `part ${w.part + 1}’s ${singular(kind)}` : `the ${singular(kind)} being edited`;
		const tools = () => (bank.user ? [
			h('button', { class: 'on', onclick: () => readInto(ctx, kind, bank, first()), title: 'The selected sound into the edit buffer (double-click does the same)' }, 'READ'),
			h('button', { class: 'warm', title: `Store ${from} in the selected slot`, onclick: async () => {
				if (await platform.confirm(`Write ${from} into ${bank.label} ${first() + 1}?`)) { await writeTo(ctx, kind, first(), bank); ctx.written(); ctx.reload(); }
			} }, 'WRITE'),
			h('button', { onclick: () => exportSlots(ctx, kind, st.libSel, bank) }, st.libSel.length > 1 ? `EXPORT ${st.libSel.length} SLOTS…` : 'EXPORT SLOT…'),
			h('button', { onclick: () => exportTemporary(ctx, kind) }, 'EXPORT EDIT BUFFER…'),
			h('button', { onclick: () => exportSlots(ctx, kind, Array.from({ length: bank.count }, (_, i) => i), bank) }, 'EXPORT BANK…'),
			h('button', { onclick: () => exportBackup(ctx) }, 'BACKUP ALL…'),
			h('button', { onclick: importChosen, title: 'A .syx or .mid file: its sounds go to their own places, the edit buffer, the selected slots or others' }, st.libSel.length > 1 ? `IMPORT INTO ${st.libSel.length} SLOTS…` : 'IMPORT…'),
		] : bank.fav ? [
			h('button', { class: 'on', onclick: () => readInto(ctx, kind, bank, first()), title: 'The selected sound into the edit buffer (double-click does the same)' }, 'READ'),
			h('span', { class: 'hint' }, (ctx.machine.words || {}).favorites || `The editor’s own favorites, ${FAVORITES} entries as the unit’s FAVORITE LIST has, kept by the editor: a star on any list adds or removes one. The unit’s own list answers no MIDI message.`),
		] : [
			h('button', { class: 'on', onclick: () => readInto(ctx, kind, bank, first()), title: 'The selected sound into the edit buffer (double-click does the same)' }, 'READ'),
			rom ? h('span', { class: 'hint' }, (ctx.machine.words || {}).romNames || 'Names read from the machine\u2019s own memory when it started.') : h('button', {
				disabled: !ctx.midi.connected() || !!scanning, onclick: () => scanNames(ctx, kind, bank) }, names ? 'READ NAMES AGAIN' : 'READ NAMES'),
			rom ? null : h('span', { class: 'hint' }, names ? 'Names read from the unit earlier, kept by the editor.'
				: 'This bank has no address: its names are read by choosing each sound in turn, once; the edit buffer is kept and put back.'),
		]);
		return [
			h('div', { class: 'grid' }, Object.keys(kinds(ctx)).map((k) => h('button', { class: kind === k ? 'on' : '', onclick: () => { st.libKind = k; st.libSel = [0]; st.libCat = null; st.sub.LIBRARY = userLabel(ctx); ctx.render(true); } }, k)),
				search, withCats ? categorySelect(ctx, st.libCat, (c) => { st.libCat = c; ctx.render(); }) : null,
				h('span', { class: 'hint' }, 'Click selects, ctrl-click and shift-click select several; double-click reads into the edit buffer.')),
			listSection(`${bank.label} ${kind}`, `${count} ${bank.user ? 'slots' : 'sounds'}`, list,
				bank.user && bank.id !== 'USER' ? `${bank.label} is the memory card's: its slots answer only while a card is in` : null),
			live(watchSignal(picked), () => h('div', { class: 'grid' }, ...tools())),
		];
	},
	reads(ctx) {
		if (onMedia(ctx))
			return [];
		const kind = ctx.state.libKind;
		const sub = ctx.state.sub.LIBRARY || userLabel(ctx);
		const files = ctx.machine.libraryFiles;
		if (files && files.pages[sub])
			return files.pages[sub].reads(ctx);
		// the favorites name their USER entries from the unit
		if (sub.endsWith('FAVORITES')) {
			const user = banksOf(ctx, kind)[0];
			const ks = favorites(ctx).filter((f) => f && f[3] === (kind === 'RHYTHM SETS' ? 1 : 0))
				.map((f) => Array.from({ length: user.count }, (_, k) => k).find((k) => sameEntry(user.sel(k), f.slice(0, 3)))).filter((k) => k != null);
			return [ctx.sys, ...ks.map((k) => entryAt(ctx, kind, k)).filter(Boolean).map((at) => ({ at, n: 12 }))];
		}
		const bank = banksOf(ctx, kind).find((b) => b.label === sub);
		if (!bank || !bank.user || !kinds(ctx)[kind].common)
			return [ctx.sys];
		// each slot's name once: the store keeps it; a card's first, the rest only where it answered (a card is in)
		const read = readSlots(kind, bank.id);
		const slot = (k) => ({ at: entryAt(ctx, kind, k, bank), n: nameBytes(ctx, kind), done: () => read.add(k) });
		const rest = () => Array.from({ length: bank.count }, (_, k) => k).filter((k) => !read.has(k)).map(slot);
		if (bank.id === 'USER' || read.has(0))
			return [ctx.sys, ...rest()];
		return [ctx.sys, slot(0), () => (read.has(0) ? rest() : [])];
	},
	title(ctx) {
		if (onMedia(ctx))
			return media(ctx).includes(ctx.state.sub.LIBRARY) ? ctx.state.sub.LIBRARY : media(ctx)[0];
		const files = ctx.machine.libraryFiles, sub = ctx.state.sub.LIBRARY;
		if (files && files.pages[sub])
			return sub;
		const all = banks(ctx, ctx.state.libKind, false, true);
		const bank = all.find((b) => b.label === (sub || userLabel(ctx))) || all.find((b) => b.user) || all.find((b) => !b.fav) || all[0];
		return `${bank ? bank.label : userLabel(ctx)} ${ctx.state.libKind}`;
	},
};
