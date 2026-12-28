// The library: the unit's banks (USER, the presets, the fitted boards' banks), by name, which the sound browser
// (soundbrowser.js) lists on LIBRARY's page and in the picker; reading a sound into the edit buffer, writing the edit
// buffer into USER slots, copying sounds into them, and bulk dumps (.syx) to and from the host.  USER memory (and a
// JV-880's card) is read by name over RQ1; the other banks have no address, so their names are read from the machine's
// own memory, or by choosing each sound in turn and reading the edit buffer's name back, once, and kept by the editor.

import { h } from './ui.js';
import { editing, singular, readSelection } from './unit.js';
import { view } from './view.js';
import * as syx from './syx.js';
import { platform } from './platform.js';
import { isHeld } from './midi.js';
import { cardNumber } from './tables.js';
import { GM2_MSB } from './banks.js';
import { AddressMap } from './map.js';
import { mediaGroup } from './media.js';
import { librarySources, librarySource, libraryBrowser, sourceTotal, firstCategory, soundPicker, copyToSlots, picksOf, copies, revealAgain } from './soundbrowser.js';
import {
	sendToSlots, sendsToSlots, sendToParts, exportDialog, newFileDialog, backupDialog, restoreDialog, restorePicker, canBackUp, removeFromFile, fileHead,
	audition, keeper, keepFor, putBack, filesHere,
} from './libfiles.js';
import { partName } from './pagekit.js';
import { writeDialog } from './write.js';

export const kinds = (ctx) => ctx.machine.kinds;
// a kind that is a whole area of parts, not a sound a part plays (a Sound Canvas's setup: every part and the effects)
export const whole = (kind) => kind === 'PERFORMANCES' || kind === 'MULTITIMBRES' || kind === 'SETUPS';
// a kind whose sounds are played as drums (a keyed set of sounds)
export const isKit = (kind) => kind === 'RHYTHM SETS' || kind === 'DRUM SETS';
// a family's own ways with the library (a Sound Canvas's: families/sc/family.js), or none
const ownLib = (ctx) => ctx.machine.family.library || null;

// The banks of a kind: an id, a label, how many sounds and the bank select that reaches sound k (`user` one WRITE…
// writes into, `card` one that is a card's, as WRITE's refusals name it).  The presets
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
export const FAVORITES = 64;
const favKey = (ctx) => `xv-favorites:${ctx.map.model}`;
export function favorites(ctx) {
	const a = platform.storage.get(favKey(ctx)) || [];
	return Array.from({ length: FAVORITES }, (_, i) => (Array.isArray(a[i]) ? a[i] : null));
}
// (the fourth number the kind: 1 a rhythm set or drum set, 2 an instrument, 0 a patch)
const favFlag = (kind) => (isKit(kind) ? 1 : kind === 'INSTRUMENTS' ? 2 : 0);
const favEntry = (kind, sel) => [sel[0], sel[1], sel[2], favFlag(kind)];
export const sameEntry = (a, b) => !!a && !!b && a.every((x, i) => x === b[i]);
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

// a slot as the machine itself writes it where its family or the bank has a form of its own; else null, and the
// bank's tag and number as each place has them
const ownSlot = (ctx, kind, bank, k) => (bank.own ? bank.own(k)
	: ctx.machine.family.slotText && bank.file === undefined ? ctx.machine.family.slotText(kind, bank, k) : null);
// a slot in a message: the machine's own form, else the bank's label and its numbering in three digits
export const slotIn = (ctx, kind, bank, k) => ownSlot(ctx, kind, bank, k) ?? `${bank.label}:${String(bank.num ? bank.num(k) : k + 1).padStart(3, '0')}`;
// a slot's number in a list of its bank: the machine's own form, else the bank's numbering in three digits
export const listNumber = (ctx, kind, bank, k) => ownSlot(ctx, kind, bank, k) ?? String(bank.num ? bank.num(k) : k + 1).padStart(3, '0');
// a filter typed over a list that a slot's own form passes (part of it, "i-1"); null where the machine has none
export const ownMatch = (ctx, kind, bank, k, f) => {
	const own = ownSlot(ctx, kind, bank, k);
	return own == null ? null : own.toLowerCase().includes(f);
};

// the favorites of a kind as a bank: numbered by their entries, named from the banks they point into
function favoritesBank(ctx, kind, gm) {
	// the GM2 sounds only where a part chooses
	const items = favorites(ctx).map((f, slot) => ({ f, slot }))
		.filter(({ f }) => f && f[3] === favFlag(kind) && (gm || !GM2_MSB.includes(f[0])));
	const names = () => items.map(({ f }) => {
		for (const b of banks(ctx, kind, true))
			for (let k = 0; k < b.count; k++) {
				const s = b.sel(k);
				if (s && s[0] === f[0] && s[1] === f[1] && s[2] === f[2]) {
					if (!b.user)
						return `${(cachedNames(ctx, kind, b) || [])[k] || ''}`;
					if (b.name)
						return b.name(k);
					const at = entryAt(ctx, kind, k, b);
					return !at ? b.label : ctx.store.leaf(at).named || !ctx.midi.connected() ? ctx.store.name(at) : slotIn(ctx, kind, b, k);
				}
			}
		return `${f[0]}/${f[1]}:${String(f[2] + 1).padStart(3, '0')}`;
	});
	return { id: 'FAV', label: '\u2605 FAVORITES', fav: true, count: items.length, sel: (k) => items[k].f.slice(0, 3),
		num: (k) => items[k].slot + 1, names, gm };
}

// a kind's selection as the editor last read it, its bank select and program ([msb, lsb, pc]: the system's, or a part's);
// null where nothing there chooses one (a Studio Canvas's system, which has no patch mode)
export function selectionOf(ctx, kind, part) {
	const at = whole(kind) || part == null ? ctx.sys : ctx.partAt(part);
	const pre = { PERFORMANCES: 'Performance', MULTITIMBRES: 'Multitimbre' }[kind] || 'Patch';
	const names = [`${pre} Bank Select MSB (CC# 0)`, `${pre} Bank Select LSB (CC# 32)`, `${pre} Program Number (PC)`];
	if (!at || !names.every((n) => ctx.map.has(at.id, n)))
		return null;
	return names.map((n) => ctx.store.get(at, n));
}

// the sound a kind's selection is on, as a bank and a number in it (the XV's: the system's, or a part's)
export function currentSound(ctx, kind, part, gm = false) {
	const F = ctx.machine.family;
	if (F.currentSound)
		return F.currentSound(ctx, kind, part, banks(ctx, kind, gm));
	if (F.reportsSlot)
		return null;
	const want = selectionOf(ctx, kind, part);
	if (!want)
		return null;
	for (const b of banks(ctx, kind, gm)) {
		for (let k = 0; k < b.count; k++) {
			const s = b.sel(k);
			if (s && s[0] === want[0] && s[1] === want[1] && s[2] === want[2])
				return { bank: b, k };
		}
	}
	return null;
}

// the slot a sound is in as the editor last read the unit's selection, a bank and a number in it: currentSound's, or
// on a unit that reports its patch mode's patch by number (a JV-1080) that number in its first bank
export function soundSlot(ctx, kind, part, gm = false) {
	const at = currentSound(ctx, kind, part, gm);
	if (at || !ctx.machine.family.reportsSlot)
		return at;
	const slot = currentSlot(ctx, kind, part);
	return slot != null ? { bank: banks(ctx, kind)[0], k: slot } : null;
}

// the slot a sound being edited came from, as READ chooses it again and WRITE stores it: "USER:012", a bank by its
// short tag ("XP-B", not the board's name after it), USER as the machine calls it, a bank of one sound by its tag alone
// (the JV-880's rhythm sets), a GM2 sound by GM2's (which a patch mode may play too, the XV-5080's group GM); null where
// it is in no bank
export function slotLabel(ctx, kind, part) {
	const num = (n) => String(n).padStart(3, '0');
	const at = currentSound(ctx, kind, part, true);
	if (at) {
		const own = ownSlot(ctx, kind, at.bank, at.k);
		if (own != null)
			return own;
		const tag = at.bank.user ? at.bank.label : at.bank.id;
		return at.bank.count === 1 ? tag : `${tag}:${num(at.bank.num ? at.bank.num(at.k) : at.k + 1)}`;
	}
	// a JV-1080 reports its patch mode's patch by number
	const slot = ctx.machine.family.reportsSlot ? currentSlot(ctx, kind, part) : null;
	return slot != null ? `${banks(ctx, kind)[0].label}:${num(slot + 1)}` : null;
}

// a sound's category, by number in the model's list: a USER patch's from its common, a preset's from the names
// the names of a kind's categories, { abbr, full } by number (0 none): an XV's patch categories, the family's own
export function categoryNames(ctx, kind) {
	const F = ctx.machine.family, own = F.categoryNames ? F.categoryNames(ctx, kind) : null;
	if (own)
		return own;
	return kind === 'PATCHES' ? { abbr: ctx.map.names.categories || [], full: ctx.map.names.category_names || [] } : { abbr: [], full: [] };
}
const userCategory = (ctx, kind, bank, k) => {
	const at = entryAt(ctx, kind, k, bank);
	const name = ctx.machine.family.categoryParam || 'Patch Category';
	return at && kind === 'PATCHES' && ctx.map.has(at.id, name) ? ctx.store.get(at, name) : null;
};
export function categoryOf(ctx, kind, bank, k) {
	if (bank.category)
		return bank.category(k);
	if (bank.user)
		return userCategory(ctx, kind, bank, k);
	const rc = romCategories(ctx, kind, bank);
	return rc ? rc[k] : null;
}
export const hasCategories = (ctx, kind, bank) => !!bank.category || kind === 'PATCHES' && categoryNames(ctx, kind).abbr.length > 0
	&& (bank.user ? ctx.machine.family.userCategories : !!romCategories(ctx, kind, bank));

// USER's names (and any bank's with an address), read once and kept: the store holds them; a write or an import
// into one reads them again.  The slots read, by kind and bank
const userRead = {};
export const readSlots = (kind, bank = 'USER') => userRead[`${kind}:${bank}`] || (userRead[`${kind}:${bank}`] = new Set());
export function forgetUser(kind) {
	if (kind) {
		for (const k of Object.keys(userRead))
			if (k.startsWith(`${kind}:`))
				delete userRead[k];
	} else
		for (const k of Object.keys(userRead))
			delete userRead[k];
}
export async function readUserNames(ctx, kind, alive, progress, bank = banksOf(ctx, kind)[0]) {
	// (a bank that reads its own: a Sound Canvas's User Instruments, by their sources)
	if (bank.readNames)
		return !ctx.midi.connected() || bank.readNames(ctx, alive, progress);
	if (!kinds(ctx)[kind].common)
		return true;
	const read = readSlots(kind, bank.id);
	// (a bank whose names the emulated unit's memory holds: all of them from there, each time asked, with no port open
	// too)
	const F = ctx.machine.family, names = F.storedNames ? await F.storedNames(ctx, kind, bank) : null;
	if (names) {
		names.forEach((b, k) => {
			ctx.store.apply(ctx.store.leaf(entryAt(ctx, kind, k, bank)).base, b, false);
			read.add(k);
		});
		if (progress)
			progress();
		return true;
	}
	if (!ctx.midi.connected())
		return true;
	for (let k = 0; k < bank.count; k++) {
		if (read.has(k))
			continue;
		if (!alive())
			return false;
		const ok = await ctx.store.read(entryAt(ctx, kind, k, bank), nameBytes(ctx, kind));
		// (held: the rest read once the unit is back)
		if (isHeld(ok))
			return false;
		if (ok)
			read.add(k);
		else if (bank.id !== 'USER' && k === 0)
			return true;
		if (progress && k % 16 === 15)
			progress();
	}
	return true;
}
// what of a USER entry's common a name read takes: the name, and an XV patch's category after it
export const nameBytes = (ctx, kind) => ctx.machine.nameBytes[kind];

export function banksOf(ctx, kind) {
	const F = ctx.machine.family, K = kinds(ctx)[kind];
	// USER where the machine keeps sounds of the kind (the SD-90 keeps none)
	const user = K.user ? [{ id: 'USER', label: userLabel(ctx), count: K.count, user: true, area: (k) => ctx.map[K.user](k), sel: F.userSel(K) }] : [];
	return [...user, ...F.banks(ctx, kind, K, cardNumber)];
}
// what the machine calls its USER bank (the JV-880's INT)
export const userLabel = (ctx) => ctx.machine.family.userLabel || 'USER';

// a slot's area: the bank's own (USER's, a card's), USER's where no bank is given
function areaAt(ctx, kind, k, bank = null) {
	return bank && bank.area ? bank.area(k) : ctx.map[kinds(ctx)[kind].user](k);
}
// a slot's common, which holds its name; none where the kind has no name (the JV-880's rhythm sets)
export function entryAt(ctx, kind, k, bank = null) {
	if (bank && bank.entry)
		return bank.entry(k);
	const K = kinds(ctx)[kind];
	return K.common ? ctx.map.child(areaAt(ctx, kind, k, bank), K.common) : null;
}
// a slot's name as the store has it, none before it is read from a unit; a nameless kind's by its bank
export const slotName = (ctx, kind, bank, k) => {
	if (bank.name)
		return bank.name(k);
	const at = entryAt(ctx, kind, k, bank);
	if (!at)
		return `${bank.label} ${singular(kind)}`;
	return ctx.store.leaf(at).named || !ctx.midi.connected() ? ctx.store.name(at) : '';
};

// the part a kind's sound is edited on where WRITE named none: the family's (a Studio Canvas's, which has no patch
// mode: the part being edited, or the first that plays the kind), else the rhythm part for a rhythm set, else none
// (the patch mode's)
export function partFor(ctx, kind) {
	const F = ctx.machine.family;
	return F.partFor ? F.partFor(ctx, kind) : kind === 'RHYTHM SETS' ? F.rhythmPart(ctx) : null;
}

// a kind's edit buffer: a part's patch or rhythm set in the area of parts the editor is on (ctx), the patch mode's for
// no part, the performance or multitimbre itself
export function tempOf(ctx, kind, part) {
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

// an area's leaves as the unit has them: [[offset from the area's base, bytes]]; null where the unit did not answer
// for one of them
export async function readArea(ctx, area) {
	const S = ctx.store, leaves = soundLeaves(ctx, area), rows = [];
	for (const l of leaves) {
		if (ctx.midi.connected() && !(await S.read(l)))
			return null;
		ctx.status(`Reading ${rows.length + 1}/${leaves.length}…`);
		rows.push([l.base - area.base, [...S.leaf(l).bytes]]);
	}
	return rows;
}

// a file's sound's bytes for the leaves of an area of its kind: [[offset from the area's base, bytes]], a leaf its
// messages leave a byte of out left out
export function soundRows(ctx, s, area) {
	const byte = (a) => {
		for (const m of s.msgs)
			if (a >= m.addr && a < m.addr + m.data.length)
				return m.data[a - m.addr];
		return null;
	};
	const rows = [];
	for (const l of soundLeaves(ctx, area)) {
		const off = l.base - area.base, bytes = [...ctx.store.leaf(l).bytes];
		let all = true;
		for (let i = 0; i < bytes.length; i++) {
			const b = byte(s.area.base + off + i);
			if (b == null)
				all = false;
			else
				bytes[i] = b;
		}
		if (all)
			rows.push([off, bytes]);
	}
	return rows;
}

// leaves' bytes written into an area of the same kind, each at its offset there; false where there are none (a read
// that failed)
export async function writeArea(ctx, to, rows) {
	if (!rows)
		return false;
	const S = ctx.store, ids = new Map(soundLeaves(ctx, to).map((l) => [l.base - to.base, l.id]));
	let n = 0, first = null;
	await syx.settled(ctx);
	for (const [off, bytes] of rows) {
		if (!ids.has(off))
			continue;
		const dst = { base: to.base + off, id: ids.get(off) };
		if (ctx.midi.held) {
			ctx.midi.onDropped();
			return false;
		}
		S.apply(dst.base, bytes, true);
		S.leaf(dst).bytes.set(bytes);
		ctx.midi.dt1(dst.base, bytes);
		first = first || dst;
		ctx.status(`Writing ${++n}/${rows.length}…`);
		await platform.sleep(30);
	}
	// (done once the unit has taken them: what is read next is answered, not left behind the writes)
	if (n && ctx.midi.connected())
		await ctx.midi.taken(first.base, 5000, S.runs ? 1 : S.leaf(first).bytes.length);
	return true;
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

// copy one area's leaves onto another of the same kind; false where the source could not be read
async function copyArea(ctx, from, to) {
	return writeArea(ctx, to, await readArea(ctx, from));
}

// COPY FROM: another sound's data into the edit buffer, the buffer still the slot it came from (WRITE… selects it).
// A sound with an address is read where it lies; a preset or a board's sound is chosen, its buffer read, and the
// sound chosen before it chosen again for the bytes to go over.
export async function copyInto(ctx, kind, part, bank, k) {
	const p = whole(kind) ? null : part;
	const to = tempOf(ctx, kind, p);
	if (bank.file) {
		const snd = bank.sound(k);
		if (snd.set.map !== ctx.map)
			return ctx.status(`A ${snd.set.map.model}’s sound is not copied here.`);
		const rows = soundRows(ctx, snd, to);
		if (!rows.length)
			return ctx.status(`${snd.name || 'The sound'}: nothing of it in the file.`);
		if (!(await writeArea(ctx, to, rows)))
			return;
	} else if (bank.area) {
		if (!(await copyArea(ctx, bank.area(k), to))) {
			ctx.status('The unit did not answer: nothing copied.');
			return;
		}
	} else {
		const here = soundSlot(ctx, kind, p, p != null);
		// (the buffer as it is edited, kept: choosing the slot again brings the stored sound, and a copy that then
		// fails must leave the edits in the unit as the editor shows them)
		const kept = await readArea(ctx, to);
		if (!kept) {
			ctx.status('The unit did not answer: nothing copied.');
			return;
		}
		choose(ctx, kind, bank, k, p);
		await platform.sleep(300);
		const rows = await readArea(ctx, to);
		if (here) {
			choose(ctx, kind, here.bank, here.k, p, true);
			await platform.sleep(300);
		}
		// (the selection as the unit has it again: the copy is an edit of the sound it is on)
		await readSelection(ctx, { kind, part: p });
		if (!rows || !(await writeArea(ctx, to, rows))) {
			await writeArea(ctx, to, kept);
			ctx.status('The unit did not answer: nothing copied.');
			return;
		}
	}
	ctx.replaced(kind, p);
	ctx.status(`${bank.file ? bank.sound(k).name || 'The sound' : slotIn(ctx, kind, bank, k)} copied into the ${p != null ? `part ${p + 1}’s` : 'edit'} buffer.`);
	ctx.reload();
}

// The unit's own initial sounds, as its INIT leaves them (maps/init_<model>.json, captured from each unit): for each kind, [[offset from the edit buffer's base, bytes as hex]]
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
	// (not sent, the unit out of reach: nothing replaced)
	if (!(await writeArea(ctx, tempOf(ctx, kind, p), rows)))
		return;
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
	await writeDialog(ctx, { target: 'slots', what, banks: user, bank: Math.max(0, user.findIndex((b) => curBank && b.id === curBank.id)), cur,
		name: (b, k) => slotName(ctx, kind, b, k), num: (b, k) => listNumber(ctx, kind, b, k),
		match: (b, k, f) => ownMatch(ctx, kind, b, k, f), at: (b, k) => slotIn(ctx, kind, b, k),
		load: async (alive, update) => {
			for (const b of user)
				if (!(await readUserNames(ctx, kind, alive, update, b)))
					return;
		},
		write: async (b, k, at) => {
			ctx.state.writeFrom = { kind, part: p };
			if (!(await writeTo(ctx, kind, k, b)))
				return;
			choose(ctx, kind, b, k, p);
			ctx.written({ kind, part: p });
			ctx.status(`Written to ${at}.`);
			platform.timer(() => ctx.reload(), 250);
		} });
}

// The edit buffer written into slot k: whether the unit took it, by the slot read back and compared with what was written
// (a slot written with the name it had tells nothing by its name).  Where it did not, the status line says so, naming the card where the
// slot is a card's, and the editor's copy of the slot is left as it was.
export async function writeTo(ctx, kind, k, bank = null) {
	const S = ctx.store, from = tempArea(ctx, kind), to = areaAt(ctx, kind, k, bank);
	const rows = await readArea(ctx, from);
	if (!rows) {
		ctx.status('The unit did not answer: nothing written.');
		return false;
	}
	const leaves = soundLeaves(ctx, to), kept = leaves.map((l) => { const x = S.leaf(l); return { x, bytes: x.bytes.slice(), known: x.known, named: x.named, seen: x.seen }; });
	const at = entryAt(ctx, kind, k, bank), n = nameBytes(ctx, kind), K = kinds(ctx)[kind];
	const want = at ? S.name(ctx.map.child(from, K.common), n) : null;
	if (!(await writeArea(ctx, to, rows))) {
		ctx.status('The unit did not answer: nothing written.');
		return false;
	}
	let took = !at || ((await S.read(at, n)) === true && S.name(at, n) === want);
	for (const [off, bytes] of took ? rows : []) {
		const l = leaves.find((x) => x.base - to.base === off);
		if (!l || !took)
			continue;
		took = (await S.read(l)) === true && bytes.every((b, i) => S.leaf(l).bytes[i] === b);
	}
	const where = slotIn(ctx, kind, bank || banksOf(ctx, kind).find((b) => b.user), k);
	if (!took) {
		for (const { x, bytes, known, named, seen } of kept)
			Object.assign(x, { known, named, seen, shown: null }).bytes.set(bytes);
		ctx.status(`Not written: the unit did not take it into ${where}${bank && bank.card ? ', a slot of its card' : ''}. The edits are kept.`);
		return false;
	}
	ctx.status(`Written to ${where}.`);
	return true;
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
	// (what the edit buffers held is not taken as theirs now; a sound passed through one is put back over it)
	if (!passing && ctx.store)
		ctx.store.chose();
	return ctx.machine.family.choose(ctx, kind, [msb, lsb, pc], part, again, select, partAt);
}

// A long list of types browsed (typebrowser.js), in the sound browser's old shape: a tab a bank (none for one bank), a
// search, the categories in a column beside the list (a click shows one, again all), the list of number, name and
// category or description.  A click chooses (o.choose(row, say), which may take a while: the list waits, and where
// say(text) tells how far it is, it is dimmed with the text above it), a double-click chooses and closes.  The search
// takes the keyboard only while it is typed in.  The bank, search and category are kept for the next time, by o.key.
//   o.banks [{ id, label }], o.bank the one open first, o.cat the category shown first (else the last), o.rows(bank) [{ key, num, name, cat, desc, off }] (cat a category's
//   value or null; desc a line of what it is, shown in place of the category; off, where a row cannot be chosen, why: it is greyed, a click still goes to o.choose), o.note() a line under the title, o.categories [{ value, label }], o.catTitle, o.current() the key chosen, o.closed() told as it closes, o.load(alive, update)
//   what is read while it is open, o.extra(update, alive) nodes beside Close; o.preview(row) the chosen row shown at
//   its side (or under the list in a narrow window); o.keys: the arrow keys step through the list as it is shown, each
//   row chosen (the latest stepped to where choosing takes a while), Enter closes, Escape puts back what was chosen as
//   it opened (o.revert()) and closes; o.notes: the computer keys play notes while it is open; o.cls the dialog's class
const lb = {};
export function listBrowser(ctx, o) {
	const st = lb[o.key] || (lb[o.key] = { filter: '', cat: null, bank: null });
	if (o.cat !== undefined)
		st.cat = o.cat;
	let bankId = o.bank != null ? o.bank : st.bank != null && o.banks.some((b) => b.id === st.bank) ? st.bank : o.banks[0].id;
	let alive = true, scrolled = false, busy = null, choosing = false, want = null, pending = null, lastList = null;
	const choose = async (row) => {
		if (choosing)
			return;
		scrolled = true;
		choosing = true;
		d.update();
		try {
			await o.choose(row, (text) => { busy = text; d.update(); });
		} finally {
			choosing = false;
			busy = null;
			d.update();
		}
	};
	// a row stepped to by the keys: shown at once, chosen when what is being chosen is done
	const step = async (row) => {
		want = row.key;
		pending = row;
		scrolled = false;
		d.update();
		if (choosing)
			return;
		while (pending && alive) {
			const r = pending;
			pending = null;
			await choose(r);
		}
		want = null;
		if (alive)
			d.update();
	};
	const catOf = new Map((o.categories || []).map((c) => [c.value, c]));
	// the bank open, the rows found by the search, those of the category shown
	const listed = () => {
		const bank = o.banks.find((b) => b.id === bankId) || o.banks[0];
		const all = o.rows(bank), f = st.filter.trim().toLowerCase();
		const found = all.filter((r) => !f || (r.name || '').toLowerCase().includes(f) || r.num === f.padStart(r.num.length, '0') || String(+r.num) === f);
		const cat = st.cat != null && catOf.has(st.cat) ? st.cat : null;
		return { bank, all, found, cat, shown: cat == null ? found : found.filter((r) => r.cat === cat) };
	};
	const onKey = o.keys ? (e) => {
		if (e.key === 'Enter') {
			d.close();
			return true;
		}
		if (e.key === 'Escape') {
			pending = null;
			if (o.revert)
				o.revert();
			d.close();
			return true;
		}
		if (e.key !== 'ArrowUp' && e.key !== 'ArrowDown')
			return false;
		const { shown } = listed();
		if (shown.length) {
			const at = shown.findIndex((r) => r.key === (want ?? o.current()));
			const k = at < 0 ? 0 : Math.max(0, Math.min(shown.length - 1, at + (e.key === 'ArrowDown' ? 1 : -1)));
			if (shown[k].key !== (want ?? o.current()))
				step(shown[k]);
		}
		return true;
	} : null;
	const build = () => {
		const { bank, all, found, cat, shown } = listed();
		const counts = new Map();
		for (const r of found)
			counts.set(r.cat, (counts.get(r.cat) || 0) + 1);
		const cur = want ?? o.current();
		const cats = o.categories && o.categories.length ? h('div', { class: 'cats' }, o.catTitle ? h('div', { class: 'cath' }, o.catTitle) : null,
			h('div', { class: 'it' + (cat == null ? ' sel' : ''), key: 'all', onclick: () => { st.cat = null; d.update(); } },
				h('span', {}, 'All'), h('span', { class: 'c' }, String(found.length))),
			o.categories.map((c) => {
				const n = counts.get(c.value) || 0;
				return h('div', { class: 'it' + (c.value === cat ? ' sel' : '') + (n ? '' : ' off'), key: `c${c.value}`, title: c.label,
					onclick: () => { if (n || c.value === cat) { st.cat = c.value === cat ? null : c.value; d.update(); } } }, h('span', {}, c.label), h('span', { class: 'c' }, n ? String(n) : ''));
			})) : null;
		// another bank, category or search is another list: it starts at its top, and at the chosen row if it holds it
		const list = `${bank.id}\n${cat}\n${st.filter || ''}`;
		if (list !== lastList)
			scrolled = false;
		lastList = list;
		let marked = false;
		const rows = shown.map((r) => {
			const sel = r.key === cur;
			marked = marked || sel;
			const c = catOf.get(r.cat);
			return h('div', { class: 'it' + (sel ? ' sel' : '') + (r.off ? ' off' : ''), key: r.key, reveal: sel && !scrolled, title: r.off || r.desc || null,
				onclick: () => (o.keys ? step(r) : choose(r)), ondblclick: () => { if (!busy) d.close(); } },
			h('span', { class: 'n' }, r.num), h('span', {}, r.name || '—'), h('span', { class: 'c' }, r.desc != null ? r.desc : c && cat == null ? c.label : ''));
		});
		scrolled = scrolled || marked;
		const note = o.note ? o.note() : null;
		const narrow = window.innerWidth < 1200;
		const chosen = o.preview ? all.find((r) => r.key === cur) : null;
		return [h('h3', {}, o.title),
			note ? h('div', { class: 'hint lbnote' }, note) : null,
			o.banks.length > 1 ? h('div', { class: 'grid' }, o.banks.map((b) => h('button', { class: b.id === bank.id ? 'on' : '',
				onclick: () => { bankId = b.id; st.bank = b.id; d.update(); } }, `${b.label} (${o.rows(b).length})`))) : null,
			h('div', { class: 'grid', style: { margin: '8px 0' } },
				h('input', { type: 'text', placeholder: 'Search name or number', value: st.filter, spellcheck: 'false',
					oninput: (e) => { st.filter = e.value; d.update(); } }),
				h('span', { class: 'hint' }, busy || '')),
			h('div', { class: `browse${cats ? '' : ' flat'}${o.preview ? ' typed' : ''}${o.preview && narrow ? ' narrow' : ''}${choosing ? ' choosing' : ''}${busy ? ' busy' : ''}` }, cats,
				h('div', { class: `wavelist listed${narrow || o.preview ? ' one' : ''}`, key: list }, rows),
				o.preview && !narrow ? h('div', { class: 'tprev' }, chosen ? o.preview(chosen) : null) : null),
			o.preview && narrow ? h('div', { class: 'tprev under' }, chosen ? o.preview(chosen) : null) : null,
			h('div', { class: 'grid', style: { marginTop: '10px' } }, o.extra ? o.extra(() => alive && d.update(), () => alive) : null, h('span', { style: { flex: 1 } }),
				h('button', { class: 'on', onclick: () => d.close() }, 'Close'))];
	};
	const d = view.dialog(build, { cls: o.cls || 'wide', onClose: () => { alive = false; if (o.closed) o.closed(); }, onKey, notes: !!o.notes });
	if (o.load)
		o.load(() => alive, () => alive && d.update()).then(() => alive && d.update());
	return d;
}

// READ: the sound into the edit buffer it belongs in (a performance part's when one is being written from)
export async function readInto(ctx, kind, bank, k) {
	if (ownLib(ctx) && ownLib(ctx).readInto)
		return ownLib(ctx).readInto(ctx, kind, bank, k);
	const w = ctx.state.writeFrom;
	const F = ctx.machine.family, rhythm = kind === 'RHYTHM SETS' && !F.partFor ? F.rhythmPart(ctx) : null;
	await F.prepareRead(ctx, kind, rhythm != null ? rhythm : kind === 'PATCHES' && w && w.kind === kind ? w.part : null);
	const part = !whole(kind) && w && w.kind === kind ? w.part : F.partFor ? partFor(ctx, kind) : null;
	// (the buffer it goes into, whose edits it drops: asked first where it has any)
	const into = { kind, part: rhythm != null ? rhythm : part };
	if (ctx.dirty(into) && !(await platform.confirm(`Drop the edits and read ${slotIn(ctx, kind, bank, k)}?`)))
		return;
	ctx.loaded(into);
	choose(ctx, kind, bank, k, rhythm != null ? rhythm : part);
	libKept = null;
	ctx.status(`${slotIn(ctx, kind, bank, k)} read into the ${part != null ? `part ${part + 1}’s` : 'edit'} buffer.`);
	platform.timer(() => ctx.reload(), 200);
}

// the names of a bank that has no address: each sound chosen in turn and its name read back from the edit buffer,
// then the unit put back on what it was on.  Kept per model, kind, bank and board.
const nameKey = (ctx, kind, bank) => `xv-names:${ctx.map.model}:${kind}:${bank.label}`;
export function cachedNames(ctx, kind, bank) {
	// a bank that names its own (the favorites, a Studio Canvas's GM2 bank)
	if (bank.names)
		return bank.names();
	const rom = ctx.soundNames && ctx.soundNames[kind] && ctx.soundNames[kind][bank.id];
	if (rom)
		return rom.names;
	return platform.storage.get(nameKey(ctx, kind, bank));
}
const romCategories = (ctx, kind, bank) => {
	// (a file's patches, where they keep a category)
	if (bank.file !== undefined)
		return bank.categories;
	const rom = ctx.soundNames && ctx.soundNames[kind] && ctx.soundNames[kind][bank.id];
	return rom && rom.categories;
};
// Sounds that have no address passed through the edit buffer of their kind, one at a time: the buffers that hold the
// sound being edited read and kept first (the one passed through, the edited one where it is another, the part a
// rhythm set passes on), the unit put in the kind's mode, run(area, pass) given the buffer's area and pass(bank, k,
// ms), which chooses a sound into it so that the unit loads it even where it is on it already, and waits ms; then the
// sound it was on chosen again, the system put back as it was and the kept bytes over the buffers.  The page's reads
// are held meanwhile, and a dialog (o.shown: the caller's) keeps the page from being edited.  True when run ran
// through, else what stopped it in a few words: a read that failed stops it before anything is chosen.  Where the
// unit must change mode and the sound being edited is in another mode's buffer, a family whose system does not choose
// it back (F.modeKeepsSounds) refuses while there are edits.
let passing = null;
export const busyPassing = () => passing;
const MODE_OF = { PATCHES: 'PATCH', PERFORMANCES: 'PERFORMANCE', MULTITIMBRES: 'MULTITIMBRE', 'RHYTHM SETS': 'RHYTHM' };
const KEEP_EDITS = 'Write or drop the edits first: the unit would change mode.';
// why a sound of a kind cannot be passed through its edit buffer now, by the system as last read: the unit would change
// mode while another mode's sound has edits, on a family whose system does not choose it back; else null
export function passRefused(ctx, kind) {
	const F = ctx.machine.family, mode = ctx.N && ctx.N.soundMode, want = F.soundMode ? F.soundMode[MODE_OF[kind]] : null;
	if (!mode || want == null || F.modeKeepsSounds || !ctx.dirty() || ctx.store.get(ctx.sys, mode) === want)
		return null;
	const ed = editing(ctx), through = kind === 'RHYTHM SETS' ? F.rhythmPart(ctx) : null;
	return ed && tempOf(ctx, ed.kind, whole(ed.kind) ? null : ed.part).base !== tempOf(ctx, kind, through).base ? KEEP_EDITS : null;
}
export async function throughBuffer(ctx, kind, what, run, o = {}) {
	if (passing)
		return 'Another reading is running.';
	if (!ctx.midi.connected())
		return 'Not connected.';
	const S = ctx.store, sys = ctx.sys, F = ctx.machine.family, rhythm = F.rhythmPart(ctx);
	const through = kind === 'RHYTHM SETS' ? rhythm : null;
	const unread = 'The unit did not answer: nothing done.';
	passing = what;
	const held = ctx.holdReads ? ctx.holdReads() : null;
	const d = o.shown ? null : view.dialog(() => [h('h3', {}, what)], { onKey: () => true });
	try {
		if (!(await S.read(sys)))
			return unread;
		const back = S.leaf(sys).bytes.slice(), mode = ctx.N.soundMode, was = mode ? S.get(sys, mode) : null;
		const want = F.soundMode ? F.soundMode[MODE_OF[kind]] : null;
		const moves = !!mode && want != null && was !== want;
		const area = tempOf(ctx, kind, through);
		const ed = ctx.dirty() ? editing(ctx) : null;
		const edArea = ed ? tempOf(ctx, ed.kind, whole(ed.kind) ? null : ed.part) : null;
		const other = edArea && edArea.base !== area.base ? edArea : null;
		if (moves && other && !F.modeKeepsSounds)
			return KEEP_EDITS;
		const here = currentSound(ctx, kind, through);
		// (the buffer of a mode the unit is not in answers nothing there: on a family whose system chooses each mode's
		// sound, that mode's sound is chosen back by the system put back whole after)
		const allBack = moves && F.modeKeepsSounds;
		const kept = [], keepArea = !allBack;
		for (const l of [...(keepArea ? soundLeaves(ctx, area) : []), ...(other ? soundLeaves(ctx, other) : []), ...(through != null ? ctx.map.leaves(ctx.partAt(through)) : [])]) {
			if (!(await S.read(l)))
				return unread;
			kept.push([l.base, [...S.leaf(l).bytes]]);
		}
		await F.prepareRead(ctx, kind, through);
		if (moves && S.get(sys, mode) !== want) {
			S.set(sys, mode, want, false);
			S.flush();
			await platform.sleep(300);
		}
		let done = true;
		try {
			done = await run(area, async (bank, k, ms) => {
				choose(ctx, kind, bank, k, null, true);
				await platform.sleep(ms);
			});
		} finally {
			// back to what the unit was on, in the mode the sounds passed in: the sound, the family's own way; then the
			// system as it was, the mode with it, and the kept bytes over the buffers
			if (here)
				choose(ctx, kind, here.bank, here.k, null, true);
			F.restoreAfterScan(ctx, kind, back, choose);
			await platform.sleep(300);
			const moved = !!mode && S.get(sys, mode) !== was;
			const diff = [];
			for (let i = 0; i < back.length; i++)
				if (allBack || back[i] !== S.leaf(sys).bytes[i])
					diff.push(i);
			if (diff.length) {
				const lo = Math.min(...diff), hi = Math.max(...diff);
				ctx.midi.dt1(sys.base + lo, [...back.slice(lo, hi + 1)]);
				S.leaf(sys).bytes.set(back);
			}
			// (a mode the unit is put back in takes it a while)
			await platform.sleep(moved ? 3000 : 400);
			for (const [base, bytes] of kept) {
				S.apply(base, bytes, false);
				ctx.midi.dt1(base, bytes);
				await platform.sleep(20);
			}
			// (the unit taken through another mode and back: what the other buffers hold is not taken as theirs)
			if (moves || moved)
				S.chose();
		}
		return done === false ? 'The unit did not answer: the rest not done.' : true;
	} finally {
		passing = null;
		if (held)
			held.done();
		if (d)
			d.close();
	}
}

// the names of a bank that has no address: each sound chosen in turn and its name read back from the edit buffer.
// Kept per model, kind, bank and board.
export async function scanNames(ctx, kind, bank) {
	const S = ctx.store, names = [];
	const done = await throughBuffer(ctx, kind, `Reading the names of ${bank.label}…`, async (area, pass) => {
		const temp = ctx.map.child(area, kinds(ctx)[kind].common);
		let last = null, same = 0;
		for (let k = 0; k < bank.count; k++) {
			await pass(bank, k, whole(kind) ? 120 : 20);
			const ok = await S.read(temp, S.nameLen || 12);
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
	});
	if (done !== true)
		return ctx.status(done);
	platform.storage.set(nameKey(ctx, kind, bank), names);
	ctx.status(`${bank.label}: ${names.length} names read.`);
	ctx.reload();
}

// COPY TO SLOT: sounds into slots of a bank with an address, each [bank, k, to]: those with an address read where
// they lie, every one before the first is written (a slot may be both), those without passed through the edit buffer;
// each slot's name read back.  { n: the count written, why: what stopped it, or null }
export async function copySounds(ctx, kind, list, dst) {
	if (!ctx.midi.connected())
		return { n: 0, why: 'Not connected.' };
	if (ownLib(ctx) && ownLib(ctx).copySounds)
		return ownLib(ctx).copySounds(ctx, kind, list, dst);
	const files = list.filter(([b]) => b.file !== undefined);
	const direct = list.filter(([b]) => b.area), passed = list.filter(([b]) => !b.area && b.file === undefined);
	let n = 0, why = null;
	const said = () => ctx.status(`Copying ${n + 1} of ${list.length}…`);
	// a file's sounds sent where they go, nothing read
	if (files.length)
		n += await sendToSlots(ctx, kind, files, dst, (i) => ctx.status(`Sending ${i} of ${list.length}…`));
	const rows = [];
	for (const [b, k] of direct) {
		const r = await readArea(ctx, b.area(k));
		if (!r)
			return { n, why: 'The unit did not answer: nothing copied.' };
		rows.push(r);
	}
	for (let i = 0; i < direct.length; i++) {
		said();
		await writeArea(ctx, areaAt(ctx, kind, direct[i][2], dst), rows[i]);
		n++;
	}
	if (passed.length) {
		const done = await throughBuffer(ctx, kind, 'Copying…', async (area, pass) => {
			for (const [b, k, to] of passed) {
				said();
				await pass(b, k, 300);
				if (!(await writeArea(ctx, areaAt(ctx, kind, to, dst), await readArea(ctx, area))))
					return false;
				n++;
			}
			return true;
		}, { shown: true });
		if (done !== true)
			why = done;
	}
	const read = readSlots(kind, dst.id);
	for (const [, , to] of list) {
		const at = entryAt(ctx, kind, to, dst);
		if (at && await ctx.store.read(at, nameBytes(ctx, kind)))
			read.add(to);
	}
	ctx.reload();
	return { n, why };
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

export function exportSlots(ctx, kind, ks, bank = null) {
	const label = bank ? bank.label : userLabel(ctx);
	const one = ks.length === 1 && entryAt(ctx, kind, ks[0], bank);
	const name = ks.length === 1 ? (one && ctx.store.name(one)) || `${label} ${ks[0] + 1}` : `${ctx.map.model} ${label} ${kind.toLowerCase()} ${ks.map((k) => k + 1).join(',')}`.slice(0, 80);
	return exportAreas(ctx, ks.map((k) => areaAt(ctx, kind, k, bank)), name);
}

export function exportTemporary(ctx, kind) {
	const area = tempArea(ctx, kind);
	return exportAreas(ctx, [area], ctx.store.name(ctx.map.child(area, kinds(ctx)[kind].common)) || 'temporary');
}

export function exportBackup(ctx) {
	const areas = [ctx.map.system()];
	for (const [kind, K] of Object.entries(kinds(ctx)))
		for (let k = 0; k < K.count; k++)
			areas.push(ctx.map[K.user](k));
	return exportAreas(ctx, areas, `${ctx.map.model} backup`);
}

// another model's map, read once, and the unit's ports under its model ID, one view a Midi
const foreignMaps = {};
export const foreignMap = (id) => (foreignMaps[id] = foreignMaps[id] || AddressMap.load(id));
const foreignViews = new WeakMap();
export function foreignView(ctx, map) {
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
		sets.push({ map, areas: t.areas, places: t.places, msgs: msgs.filter(ofModel(map.modelId)), via: foreignView(ctx, map) });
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
		let options = [{ label: `its own place (${place(g.area.name)})`, name: g.area.name, shift: 0 },
			...temps.map((t) => ({ label: t.label, shift: t.at.base - g.area.base, temp: true })),
			...same.map((x) => ({ label: place(x.name), name: x.name, shift: x.base - g.area.base, base: x.base }))];
		// another model's sounds the unit takes at some of that model's places alone: those places, and of several
		// sounds none sent until chosen
		if (s.places) {
			options = options.filter((o) => o.name && s.places.test(o.name));
			r.held = rows.length > 1;
		}
		// one sound alone goes to an edit buffer: the unit's own, or another model's patch mode's, else its first
		const tempAt = foreign ? [/^Temporary .*\(Patch Mode\)$/, /^Temporary /].map((re) => options.findIndex((o) => re.test(o.name)))
			.find((i) => i >= 0) ?? -1 : 1;
		let def = rows.length === 1 && (foreign ? tempAt >= 0 : temps.length) ? tempAt : 0;
		if (slots && slots.kind && nextSlot < slots.list.length) {
			let want = null;
			// (the bank they were chosen in, a card's; another model's by its own USER)
			try { want = slots.bank && slots.bank.area && s.map === ctx.map ? slots.bank.area(slots.list[nextSlot]) : s.map[kinds(ctx)[slots.kind].user](slots.list[nextSlot]); } catch { /* past the other model's count */ }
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
			if (!(await syx.send(ctx, r.g.msgs, o.shift, (k, t) => ctx.status(`Sending ${name}: sound ${n + 1} of ${rows.length}, block ${k} of ${t}…`), r.s.via))) {
				forgetUser();
				ctx.status(`${name}: ${n} of ${rows.length} sound${rows.length === 1 ? '' : 's'} sent, the rest not: the ${ctx.machine.title} is out of reach.`);
				return;
			}
			n++;
		}
		forgetUser();
		ctx.status(`${name}: ${n} sound${n === 1 ? '' : 's'} sent${notes.map((x) => `; ${x}`).join('')}.`);
		ctx.reload();
	};
	if (!choose)
		return { rows, go };
	for (const r of rows) {
		r.options.push({ label: 'leave out', skip: true });
		if (r.held)
			r.choice = r.options.length - 1;
	}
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


// LIBRARY's sounds (soundbrowser.js): what can be done with the selected ones, in its foot.  Without the host's
// library (the browser's editor) bulk dumps are downloads and IMPORT… asks where each sound of a file goes.
function libraryTools(ctx, kind, src, sel) {
	if (src.file !== undefined)
		return fileTools(ctx, kind, src, sel);
	const st = ctx.state, one = sel[0] || null;
	// (ALL's sounds are of several banks: what can be done goes by the ones chosen)
	const chosen = src.all ? [...new Set(sel.map((r) => r.bank))] : src.banks;
	const user = src.user ? src.banks[0] : src.all && chosen.length === 1 && chosen[0].user ? chosen[0] : null;
	const w = st.writeFrom && st.writeFrom.kind === kind ? st.writeFrom : null;
	const from = w && w.part != null ? `part ${w.part + 1}’s ${singular(kind)}` : `the ${singular(kind)} being edited`;
	const slots = user ? sel.map((r) => r.k).sort((a, b) => a - b) : [];
	const copyable = banksOf(ctx, kind).some((b) => b.user) && chosen.every((b) => copies(ctx, kind, { bank: b }));
	const write = user ? h('button', { class: 'warm', disabled: !one, title: `Store ${from} here`, onclick: async () => {
		if (await platform.confirm(`Write ${from} into ${slotIn(ctx, kind, user, one.k)}?`)) { if (await writeTo(ctx, kind, one.k, user)) { libKept = null; ctx.written({ kind, part: w ? w.part : partFor(ctx, kind) }); ctx.reload(); } }
	} }, 'WRITE') : null;
	const head = [h('button', { class: 'on', disabled: !one, title: 'Into the edit buffer (double-click)', onclick: () => readInto(ctx, kind, one.bank, one.k) }, 'SELECT'),
		copyable ? h('button', { disabled: !sel.length || !!busyPassing(), onclick: () => copyToSlots(ctx, kind, picksOf(ctx, kind, sel)) }, 'COPY TO SLOT…') : null];
	if (filesHere(ctx) && platform.writePath) {
		const exportable = chosen.every((b) => b.area || copies(ctx, kind, { bank: b }));
		return [...head, write,
			exportable ? h('button', { disabled: !sel.length || !!busyPassing(), onclick: () => exportDialog(ctx, kind, picksOf(ctx, kind, sel)) }, 'EXPORT…') : null,
			user && canBackUp(ctx) ? [h('span', { class: 'sep' }),
				h('button', { class: 'unit', disabled: !ctx.midi.reaches(), onclick: () => backupDialog(ctx) }, 'BACKUP…'),
				h('button', { class: 'unit', disabled: !ctx.midi.reaches(), onclick: () => restorePicker(ctx) }, 'RESTORE…')] : null];
	}
	const importChosen = async () => {
		const f = await platform.openFile('.syx,.mid,.smf');
		if (f)
			await importFile(ctx, f.name, f.bytes, true, slots.length > 1 ? { kind, list: slots, bank: user } : null);
	};
	return [...head,
		user ? [h('span', { class: 'sep' }), write,
			h('button', { disabled: !one, onclick: () => exportSlots(ctx, kind, slots, user) }, slots.length > 1 ? `EXPORT ${slots.length} SLOTS…` : 'EXPORT SLOT…'),
			h('button', { onclick: () => exportTemporary(ctx, kind) }, 'EXPORT EDIT BUFFER…'),
			h('button', { onclick: () => exportSlots(ctx, kind, Array.from({ length: user.count }, (_, i) => i), user) }, 'EXPORT BANK…'),
			h('button', { onclick: () => exportBackup(ctx) }, 'BACKUP ALL…'),
			h('button', { title: 'A .syx or .mid file', onclick: importChosen }, slots.length > 1 ? `IMPORT INTO ${slots.length} SLOTS…` : 'IMPORT…')] : null,
	];
}

// The edit buffers as they were before LIBRARY first auditioned a file's sound in each, for PUT BACK, which returns
// them all; dropped once a sound is chosen or written
let libKept = null;
const kept = () => libKept || (libKept = keeper());
async function auditionHere(ctx, kind, r) {
	if (!(await keepFor(ctx, kept(), kind)))
		return ctx.status('The unit did not answer: nothing heard.');
	if (await audition(ctx, kind, r.bank, r.k))
		libKept.after = new Set(ctx.store.undoStack);
	ctx.render();
	ctx.reloadSoon(400);
}
async function putBackHere(ctx) {
	const K = kept(), names = [...K.kept.values()].map((k) => k.name).filter(Boolean).join(', ');
	// (edits made to the sounds heard are dropped with them)
	if (K.after && ctx.store.undoStack.some((e) => !K.after.has(e) && e.keys.some((k) => [...K.kept.values()].some((x) => x.edits && x.edits.key === k)))
		&& !(await platform.confirm('Drop the edits and put the sounds back?')))
		return;
	libKept = null;
	await putBack(ctx, K);
	ctx.status(`${names || 'The sounds'} put back.`);
}

// a file's or another profile's sounds: heard, sent to slots (or parts), exported, removed from a file
function fileTools(ctx, kind, src, sel) {
	const F = src.file, one = sel.length === 1 ? sel[0] : null;
	if (!F)
		return [];
	const picks = picksOf(ctx, kind, sel), off = !ctx.midi.reaches();
	const toParts = !banksOf(ctx, kind).some((b) => b.user && b.area) && ctx.map.parts && ctx.machine.family.partEdits;
	return [
		// (what reaches the unit marked so: greyed while it is out of reach)
		h('button', { class: 'on unit', disabled: !one || off, title: 'Into the edit buffer: nothing stored changes (double-click)', onclick: () => auditionHere(ctx, kind, one) }, 'AUDITION'),
		kept().kept.size ? h('button', { class: 'unit', title: 'The edit buffers as they were, edits and all', onclick: () => putBackHere(ctx) }, 'PUT BACK') : null,
		sendsToSlots(ctx, kind, F) ? h('button', { class: 'cool unit', disabled: !sel.length || off, onclick: () => copyToSlots(ctx, kind, picks) }, 'SEND TO SLOT…')
			: toParts && F.own ? h('button', { class: 'cool unit', disabled: !sel.length || off, onclick: () => sendToParts(ctx, kind, picks, (c, p) => partName(c, p)) }, 'SEND TO PART…') : null,
		platform.writePath ? h('button', { disabled: !sel.length, onclick: () => exportDialog(ctx, kind, picks) }, 'EXPORT…') : null,
		F.readOnly ? null : h('button', { disabled: !sel.length, onclick: () => removeFromFile(ctx, kind, picks) }, 'REMOVE FROM FILE'),
	];
}

// a source's banks that have no address and no names from the machine's memory: their names read by choosing each
// sound in turn, once, and kept
function nameReader(ctx, kind, src) {
	const unnamed = src.banks.filter((b) => !b.user && !b.fav && !((ctx.soundNames[kind] && ctx.soundNames[kind][b.id]) || b.names));
	if (!unnamed.length)
		return null;
	const missing = unnamed.filter((b) => !cachedNames(ctx, kind, b));
	return h('button', { disabled: !ctx.midi.connected() || !!busyPassing(), onclick: async () => {
		for (const b of missing.length ? missing : unnamed)
			await scanNames(ctx, kind, b);
	} }, missing.length ? 'READ NAMES' : 'READ NAMES AGAIN');
}

// the MEDIA pages the machine has (media.js), and whether the page is one; a machine with no sound kinds (a sampler)
// has those alone
const media = (ctx) => mediaGroup.pagesOf(ctx);
const onMedia = (ctx) => media(ctx).includes(ctx.state.sub.LIBRARY) || (!kinds(ctx) && !ctx.machine.libraryFiles && media(ctx).length > 0);
const libKind = (ctx) => (kinds(ctx)[ctx.state.libKind] ? ctx.state.libKind : (ctx.state.libKind = Object.keys(kinds(ctx))[0]));
// a machine's own groups of pages beside the sources (a Studio Canvas's FILES): machine.libraryFiles, one group or a
// list, each { group, pages } with pages an object of pages or a function of ctx giving one
const ownGroups = (ctx) => {
	const files = ctx.machine.libraryFiles;
	return (!files ? [] : Array.isArray(files) ? files : [files])
		.map((g) => ({ group: g.group, pages: typeof g.pages === 'function' ? g.pages(ctx) : g.pages }));
};
const ownPages = (ctx) => Object.assign({}, ...ownGroups(ctx).map((g) => g.pages));
// a machine's own page beside the sources
const ownPage = (ctx) => {
	const pages = ownPages(ctx), sub = ctx.state.sub.LIBRARY;
	if (!ctx.machine.libraryFiles)
		return null;
	if (pages[sub])
		return pages[sub];
	// a machine with no sound kinds opens on its own first page
	return !kinds(ctx) && !media(ctx).includes(sub) ? Object.values(pages)[0] : null;
};

const ownUnit = (ctx, page) => (typeof page.unit === 'function' ? !!page.unit(ctx) : !!page.unit);

// the files' and the profiles' groups shown a few at a time in the sidebar (the window's height is the machine's
// banks' and MEDIA's), the rest behind an entry that shows them all
const SHOWN = { 'PINNED FILES': [2, 'more files'], 'OTHER PROFILES': [1, 'more profiles'] };
const MORE = /^\d+ (more files|more profiles)…$/;
// the entry pressed: its group shown whole, the page its first source that was not shown
function takeMore(ctx) {
	const st = ctx.state, m = MORE.exec(st.sub.LIBRARY || '');
	if (!m || !kinds(ctx))
		return;
	const group = Object.keys(SHOWN).find((g) => SHOWN[g][1] === m[1]);
	st.libMore = { ...(st.libMore || {}), [group]: true };
	const hidden = librarySources(ctx, libKind(ctx)).filter((x) => x.group === group).slice(SHOWN[group][0]);
	st.sub.LIBRARY = hidden.length ? hidden[0].label : undefined;
}

// a source of the unit's own: its banks and the favorites, which choose its sounds
const unitSource = (src, ctx) => !!src && (!!src.fav || !!src.all || src.group === ctx.machine.title);

export const libraryPage = {
	nav: null,
	// (it needs the unit where it shows the unit's own sounds: its files, MEDIA and its own pages work without it)
	// (a machine's own page as it says, `unit` true or a function of ctx; live where it does not)
	unit: (ctx) => (ownPage(ctx) ? ownUnit(ctx, ownPage(ctx)) : !!kinds(ctx) && !onMedia(ctx) && unitSource(librarySource(ctx, libKind(ctx), ctx.state.sub.LIBRARY), ctx)),
	// the mode bar names the source and the kind here, not the edit buffer: no asterisk of its edits beside them
	unmarked: true,
	// a tab with nothing on it: no sound kinds and no media
	absent: (ctx) => !kinds(ctx) && !ctx.machine.libraryFiles && !media(ctx).length,
	first: (ctx) => (kinds(ctx) ? librarySource(ctx, libKind(ctx), null).label : undefined),
	// the sources under their headings, the machine's own pages, MEDIA
	navOf(ctx) {
		takeMore(ctx);
		const pages = media(ctx);
		const groups = [];
		if (kinds(ctx))
			for (const s of librarySources(ctx, libKind(ctx))) {
				const g = groups[groups.length - 1];
				if (g && g[0] === s.group)
					g[1].push(s.label);
				else
					groups.push([s.group, [s.label]]);
			}
		// (the one shown stays in view among the few)
		const sub = ctx.state.sub.LIBRARY, more = ctx.state.libMore || {};
		for (const g of groups) {
			const [max, word] = SHOWN[g[0]] || [];
			if (!max || more[g[0]] || g[1].length <= max)
				continue;
			const shown = g[1].slice(0, max);
			if (g[1].includes(sub) && !shown.includes(sub))
				shown[max - 1] = sub;
			g[1] = [...shown, `${g[1].length - shown.length} ${word}…`];
		}
		return [...groups, ...ownGroups(ctx).map((g) => [g.group, Object.keys(g.pages)]), ...(pages.length ? [[mediaGroup.group, pages]] : [])];
	},
	// MACHINE's Library Paths, where the library's folders are chosen, from the sidebar's foot
	navFoot(ctx) {
		const M = ctx.modes.MACHINE, to = M && M.libraryPaths ? M.libraryPaths(ctx) : null;
		return to ? { label: 'Library paths…', title: `The folders the library reads (MACHINE › ${to})`, go: () => ctx.goto('MACHINE', to) } : null;
	},
	// a source's count beside its name
	navNote(ctx, item) {
		if (!kinds(ctx) || media(ctx).includes(item))
			return null;
		const s = librarySources(ctx, libKind(ctx)).find((x) => x.label === item);
		return s ? `${s.mark ? `${s.mark} ` : ''}${sourceTotal(ctx, libKind(ctx), s)}` : null;
	},
	// another model's file or profile, which the machine converts, dim
	navClass(ctx, item) {
		if (!kinds(ctx) || media(ctx).includes(item))
			return null;
		const s = librarySources(ctx, libKind(ctx)).find((x) => x.label === item);
		return s && s.dim ? 'dim' : null;
	},
	build(ctx) {
		takeMore(ctx);
		if (onMedia(ctx))
			return mediaGroup.build(ctx, media(ctx).includes(ctx.state.sub.LIBRARY) ? ctx.state.sub.LIBRARY : media(ctx)[0]);
		if (ownPage(ctx))
			return ownPage(ctx).build(ctx);
		const kind = libKind(ctx), L = ownLib(ctx);
		// (a family's own tools: a Sound Canvas's)
		if (L && L.tools)
			return libraryBrowser(ctx, { bar: (src) => L.bar(ctx, kind, src), foot: (src, sel) => L.tools(ctx, kind, src, sel),
				head: (src) => (src.file !== undefined ? fileHead(ctx, src) : null), open: (src, r) => L.open(ctx, kind, src, r) });
		return libraryBrowser(ctx, { bar: (src) => nameReader(ctx, kind, src), foot: (src, sel) => libraryTools(ctx, kind, src, sel),
			head: (src) => (src.file !== undefined ? fileHead(ctx, src) : null),
			open: (src, r) => (src.file !== undefined ? (ctx.midi.reaches() ? auditionHere(ctx, kind, r) : null) : readInto(ctx, kind, r.bank, r.k)) });
	},
	// the tours' views of a source: a category chosen; on the source the page opens on, the picker and COPY TO SLOT…
	views(ctx) {
		if (onMedia(ctx) && ctx.state.sub.LIBRARY === 'Sysex' && filesHere(ctx) && platform.writePath)
			return [{ name: 'New file', show: () => newFileDialog(ctx) }];
		if (onMedia(ctx) || ownPage(ctx) || !kinds(ctx))
			return [];
		const st = ctx.state, kind = libKind(ctx), src = librarySource(ctx, kind, st.sub.LIBRARY), out = [];
		if (ownLib(ctx) && ownLib(ctx).views)
			return ownLib(ctx).views(ctx, kind, src);
		// a file's: its sounds sent to slots or parts, exported, the picker on it, a backup's restore
		if (src.file) {
			const b = src.banks[0], picks = [0, 1, 2].filter((k) => k < b.count).map((k) => ({ bank: b, k, name: b.names()[k] }));
			const part = ctx.machine.family.soundMode ? null : ctx.state.part ?? 0;
			if (picks.length) {
				if (sendsToSlots(ctx, kind, src.file))
					out.push({ name: 'Send to slot', show: () => copyToSlots(ctx, kind, picks) });
				else if (ctx.machine.family.partEdits && src.file.own)
					out.push({ name: 'Send to part', show: () => sendToParts(ctx, kind, picks, (c, p) => partName(c, p)) });
				if (platform.writePath)
					out.push({ name: 'Export', show: () => exportDialog(ctx, kind, picks.slice(0, 1)) });
			}
			out.push({ name: 'Picker', show: () => soundPicker(ctx, part, kind, { source: src.id }) });
			if (src.file.backup)
				out.push({ name: 'Restore', show: () => restoreDialog(ctx, src.file) });
			return out;
		}
		if (src.user && canBackUp(ctx) && platform.writePath)
			out.push({ name: 'Backup', show: () => backupDialog(ctx) });
		const cat = firstCategory(ctx, kind, src);
		if (cat != null)
			out.push({ name: 'Category', show: async () => {
				st.libCat = cat;
				await ctx.render(false);
				return { close: () => { st.libCat = null; ctx.render(false); } };
			} });
		if (src.label === librarySource(ctx, kind, null).label) {
			const part = ctx.machine.family.soundMode ? null : ctx.state.part ?? 0;
			out.push({ name: 'Picker', show: () => soundPicker(ctx, part, kind) });
			const b = src.banks[0];
			if (b && banksOf(ctx, kind).some((x) => x.user) && copies(ctx, kind, { bank: b }))
				out.push({ name: 'Copy to slot', show: () => copyToSlots(ctx, kind, [0, 1].filter((k) => k < b.count).map((k) => ({ bank: b, k,
					name: b.user ? slotName(ctx, kind, b, k) : (cachedNames(ctx, kind, b) || [])[k] || '' }))) });
		}
		return out;
	},
	reads(ctx) {
		if (onMedia(ctx))
			return [];
		if (ownPage(ctx))
			return ownPage(ctx).reads(ctx);
		const kind = libKind(ctx), src = librarySource(ctx, kind, ctx.state.sub.LIBRARY);
		revealAgain();
		if (ownLib(ctx) && ownLib(ctx).reads)
			return ownLib(ctx).reads(ctx, kind, src);
		// the favorites name their USER entries from the unit
		if (src.fav) {
			const user = banksOf(ctx, kind).find((b) => b.user);
			if (!user || !kinds(ctx)[kind].common)
				return [ctx.sys];
			const ks = favorites(ctx).filter((f) => f && f[3] === favFlag(kind))
				.map((f) => Array.from({ length: user.count }, (_, k) => k).find((k) => sameEntry(user.sel(k), f.slice(0, 3)))).filter((k) => k != null);
			return [ctx.sys, ...ks.map((k) => entryAt(ctx, kind, k, user)).filter(Boolean).map((at) => ({ at, n: ctx.store.nameLen || 12 }))];
		}
		// (ALL: each of its user banks; another source its own)
		const banks = src.banks.filter((b) => b.user).slice(0, src.all ? undefined : 1);
		if (!banks.length || !kinds(ctx)[kind].common)
			return [ctx.sys];
		// each slot's name once: the store keeps it; a card's first, the rest only where it answered (a card is in)
		const namesOf = (bank) => {
			const read = readSlots(kind, bank.id);
			const slot = (k) => ({ at: entryAt(ctx, kind, k, bank), n: nameBytes(ctx, kind), done: () => read.add(k) });
			const rest = () => Array.from({ length: bank.count }, (_, k) => k).filter((k) => !read.has(k)).map(slot);
			return bank.id === 'USER' || read.has(0) ? rest() : [slot(0), () => (read.has(0) ? rest() : [])];
		};
		return [ctx.sys, ...banks.flatMap(namesOf)];
	},
	title(ctx) {
		takeMore(ctx);
		if (onMedia(ctx))
			return media(ctx).includes(ctx.state.sub.LIBRARY) ? ctx.state.sub.LIBRARY : media(ctx)[0];
		if (ownPage(ctx))
			return ownPages(ctx)[ctx.state.sub.LIBRARY] ? ctx.state.sub.LIBRARY : Object.keys(ownPages(ctx))[0];
		const kind = libKind(ctx);
		return `${librarySource(ctx, kind, ctx.state.sub.LIBRARY).label} ${kind}`;
	},
};
