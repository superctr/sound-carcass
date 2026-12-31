// The Korgs' INIT and COPY FROM… (the M1R's and the 01R/W's), which their own menus do not have.  INIT sets a program,
// a combination, a drum kit or a block of them as a unit started on a blank memory holds them (maps/init_<model>.json:
// kinds PROGRAMS, COMBINATIONS and DRUM KITS); COPY FROM… sets them
// from another: the unit's stored programs and combinations (read once a session by the dump of all of them, a WRITE
// putting the edit buffer into its slot there), a LIBRARY file's (its entries as the library reads them), the program
// being edited (for the other oscillator's block) and the combination's timbres' programs.  Each is one step to undo,
// and the store sends a record whose many values change as its dump (store.js).

import { signal } from '../../ui.js';
import { platform } from '../../platform.js';
import * as syx from '../../syx.js';
import { singular } from '../../unit.js';
import { hasInit, initData } from '../../library.js';
import { soundPicker } from '../../soundbrowser.js';
import { confirmCopy, copyPairs } from '../../strips.js';
import { initFrom, scratchArea, paired, choiceCopy } from '../../tonekit.js';
import { mediaLibrary } from '../../media.js';
import { unpack, pack } from './store.js';
import { drumFiles } from '../../dumps.js';
import { unitOf, korgOf } from './family.js';
import { emulated, unitRegion } from '../../direct.js';
import { syxName } from '../../libfiles.js';

const NAME = 10;
export const KIND = { Program: 'PROGRAMS', Combination: 'COMBINATIONS' };
const DUMP = { Program: 0x40, Combination: 0x49 };
const ENTRY = { Program: 'program', Combination: 'combi' };
const silent = (ctx) => !ctx.midi.connected() || unitOf(ctx).silent;
const pad = (n) => String(n).padStart(2, '0');
const recordOf = (ctx, name) => ctx.store.records.find((r) => r.name === name);
export const textOf = (b) => String.fromCharCode(...b.slice(0, NAME).map((c) => (c < 32 || c > 126 ? 32 : c))).trim();
// A bank in ROM (the map's rom_banks: a 03R/W's G, its General MIDI programs): { count, first (the number its first
// slot shows), names (its list's in the names file), records (those it holds), last (the bank select of its last) },
// by its bank's number, or null.  Its records are read only by choosing them; nothing is written to it
export const romBank = (ctx, i) => (ctx.map.json.rom_banks || {})[i] || null;
const romBanks = (ctx, name) => Object.keys(ctx.map.json.rom_banks || {}).map(Number).filter((i) => romBank(ctx, i).records.includes(name));
const romNames = (ctx, i) => (ctx.map.korgNames || {})[romBank(ctx, i).names] || [];
// a slot as the unit shows it: its bank's letter and its number (a ROM bank's from its first)
export const slotName = (ctx, bank, n) => `${ctx.map.json.banks[bank]}${pad(n + ((romBank(ctx, bank) || {}).first || 0))}`;
// a stored slot's name: a ROM bank's from the names file, another's from its bytes as read, else ''
export function slotTitle(ctx, name, bank, n) {
	if (romBank(ctx, bank))
		return romNames(ctx, bank)[n] || '';
	const b = storedAt(ctx, name, bank, n);
	return b ? textOf(b) : '';
}
// A record's every parameter, as [leaf, parameter] pairs, to set it from the bytes `from`: of those that share bits (a
// switch over both of an effect's channels) the first alone, so that each bit is set once; then a byte whole where
// bits of it are no parameter's, or a parameter of it does not read back as it is written (a switch's polarity while
// it is off, a value past the map's range) here or in `from`, so that the record is the source's to the bit and an
// UNDO puts back what was there
const wholeBytes = new Map();
function everyParam(ctx, at, from) {
	const S = ctx.store, here = [...S.leaf(at).bytes], taken = new Map(), whole = new Set();
	const size = S.records.find((r) => r.at.id === at.id).size;
	const faithful = (p, b) => {
		const v = S.decode(b, p), c = [...b];
		if (v < p.min || v > p.max)
			return false;
		S.encode(c, p, v);
		return c.every((x, i) => x === b[i]);
	};
	const ps = ctx.map.block(at.id).params.filter((p) => {
		const [lo, w] = p.field || [0, 8];
		const mask = p.size > 1 ? 255 : ((1 << w) - 1) << lo;
		const bytes = Array.from({ length: p.size || 1 }, (_, i) => p.offset + i);
		if (bytes.some((b) => (taken.get(b) || 0) & mask))
			return false;
		bytes.forEach((b) => taken.set(b, (taken.get(b) || 0) | mask));
		if (faithful(p, here) && faithful(p, from))
			return true;
		bytes.forEach((b) => whole.add(b));
		return false;
	});
	for (let b = 0; b < size; b++)
		if (whole.has(b) || (taken.get(b) || 0) !== 255) {
			const key = `${at.id}:${b}`;
			if (!wholeBytes.has(key))
				wholeBytes.set(key, { name: `\u0000byte ${b}`, offset: b, size: 1, bits: 8, min: 0, max: 255, fmt: { text: String, count: 256 } });
			ps.push(wholeBytes.get(key));
		}
	return ps.map((p) => [at, p]);
}

// ------------------------------------------------------------------ the unit's stored records

// The unit's programs (or combinations) as stored, by value (I00 or A00 the first): a promise of the list of records,
// or null where the unit did not answer.  Where the editor runs on the emulated unit they are read from its memory
// (direct.js, STORED), at once and again as a picker opens (`fresh`), so that a write on the unit's panel is seen; else
// by the dump of all of them, once a session.  The programs' names are the combination's timbres' too
// (korgOf(ctx).names)
export const storedRead = signal();
export function readStored(ctx, name, fresh = false) {
	const K = korgOf(ctx), U = unitOf(ctx);
	K.stored = K.stored || {};
	const had = K.stored[name];
	if (had && !(fresh && had.list && emulated(ctx)))
		return had.p;
	if (silent(ctx))
		return Promise.resolve(null);
	const size = recordOf(ctx, name).size, e = { list: null, p: null };
	const took = (list) => {
		e.list = list;
		if (name === 'Program')
			K.names = list.map(textOf);
		storedRead.emit();
		return list;
	};
	const dump = () => {
		// (a list read before is kept: nothing dumped again)
		if (had)
			return had.list;
		// (said as it goes out: the unit sends it some 5 s on an M1R, 12.6 s on a 01R/W, and plays nothing meanwhile)
		const said = () => ctx.status(`Reading the ${ctx.machine.title}’s ${singular(KIND[name])}s: it plays nothing until they are in…`);
		return (name === 'Program' ? U.programs(0, said) : U.combinations(0, said)).then((bytes) => {
			if (!bytes)
				return null;
			ctx.status(`Read the ${Math.floor(bytes.length / size)} ${singular(KIND[name])}s.`);
			return Array.from({ length: Math.floor(bytes.length / size) }, (_, i) => bytes.slice(i * size, (i + 1) * size));
		});
	};
	// (an M1R's places by its memory allocation: its mode data first)
	e.p = (allocKnown(ctx) ? Promise.resolve() : U.ask()).then(() => storedInMemory(ctx, name)).then((list) => (list != null ? list : dump())).then((list) => {
		if (!list) {
			if (K.stored[name] === e)
				delete K.stored[name];
			return null;
		}
		return took(list);
	});
	// (a list read before stays in use while it is read again)
	if (had)
		e.list = had.list;
	K.stored[name] = e;
	return e.p;
}
// What the unit stores replaced from elsewhere (a bank's dump or a write it took that the editor did not send, or
// LIBRARY's SEND… of whole banks): the stored ones as read dropped, a moment after the last such answer, and on the
// emulated unit read again from its memory at once (its card too: an M1R's dumps may fill it); over MIDI the next
// picker or COPY FROM… reads them by the dump of all of them.  The names and pickers drawn again
const AGAIN_MS = 300;
export function storedAgain(ctx) {
	const K = korgOf(ctx);
	platform.cancel(K.again);
	K.again = platform.timer(() => {
		K.again = null;
		const had = Object.keys(K.stored || {});
		K.stored = {};
		delete K.names;
		if (!ctx.map.json.bank_select) {
			K.cards = {};
			K.asking = {};
			K.agreed = {};
		}
		storedRead.emit();
		ctx.render(false);
		if (emulated(ctx))
			for (const name of had)
				storedDirect(ctx, name);
	}, AGAIN_MS);
}
// the stored ones read from the emulated unit's memory alone, where they are not read yet (a page's names and slot
// number at once), the memory card's banks too; nothing is asked of the unit (an M1R's not before its mode data has
// told its memory allocation)
export function storedDirect(ctx, name) {
	const K = korgOf(ctx);
	if (!emulated(ctx) || silent(ctx) || !allocKnown(ctx))
		return null;
	for (const b of cardBanks(ctx))
		if (!cardOf(ctx, name, b.i))
			cardDirect(ctx, name, b);
	if ((K.stored || {})[name])
		return null;
	return readStored(ctx, name);
}
// a card bank read from the emulated unit's card alone, told as the stored ones are; nothing kept where it cannot be
function cardDirect(ctx, name, b) {
	const K = korgOf(ctx), key = `${name}:${b.i}`, e = { list: null, p: null, done: 0 };
	e.p = cardInMemory(ctx, name, b.i, b.count).then((list) => {
		if (!list) {
			if (K.cards[key] === e)
				delete K.cards[key];
			return null;
		}
		e.list = list;
		storedRead.emit();
		return list;
	});
	K.cards[key] = e;
}

// a name as the units keep it: text, a zero shown as a space, not blank
const isName = (b) => b.slice(0, NAME).every((c) => c === 0 || (c >= 32 && c < 127)) && b.slice(0, NAME).some((c) => c > 32 && c < 127);
// count records of `size` bytes from `at` in bytes b, or null where a name is not one
const recordsIn = (b, at, count, size) => {
	if (!b || b.length < at + count * size)
		return null;
	const list = Array.from({ length: count }, (_, k) => [...b.slice(at + k * size, at + (k + 1) * size)]);
	return list.every(isName) ? list : null;
};
const sizeOf = (ctx, name) => recordOf(ctx, name).size;
// whether the unit's memory allocation is known (an M1R's, from its mode data; a 01R/W has none)
const allocKnown = (ctx) => !!ctx.map.json.bank_select || unitOf(ctx).channel != null;
// The units' programs and combinations as the emulated unit keeps them (direct.js's regions): a 01R/W's battery memory
// ('user-memory', raw) holds banks A and B as a card holds C and D, A in its even bytes and B in its odd ones, led by
// "KORG" in A's (B's own first bytes are blank on a memory the unit filled itself, and taken as they are); a 03R/W's
// ('user-memory', raw) its bank A as a card holds one; an M1R's (both its OSs) its 100 combinations and 100 programs
// as regions of their own ('user-combinations', 'user-programs'), as its dumps send them under its usual memory
// allocation (one with 50 of each is dumped).  null where the unit gives none of it or it holds something else
const MEMORY_01 = 0x10000, REGION = { Program: 'user-programs', Combination: 'user-combinations' };
async function storedInMemory(ctx, name) {
	const size = sizeOf(ctx, name);
	try {
		if (!ctx.map.json.bank_select)
			return !allocKnown(ctx) || unitOf(ctx).alloc ? null : recordsIn(await unitRegion(ctx, REGION[name], 100 * size), 0, 100, size);
		// (a 03R/W's one bank, A, a card bank's image as it is)
		if (ctx.map.json.internal_banks === 1) {
			const one = await unitRegion(ctx, 'user-memory', null, 0, MEMORY_01 / 2);
			return one && String.fromCharCode(...one.slice(0, 4)) === 'KORG' ? recordsIn(one, CARD.korg01[name], 100, size) : null;
		}
		const b = await unitRegion(ctx, 'user-memory', null, 0, MEMORY_01);
		if (!b)
			return null;
		const halves = [0, 1].map((h) => [...b].filter((_, j) => (j & 1) === h));
		if (String.fromCharCode(...halves[0].slice(0, 4)) !== 'KORG')
			return null;
		const lists = halves.map((x) => recordsIn(x, CARD.korg01[name], 100, size));
		return lists.every(Boolean) ? lists.flat() : null;
	} catch (err) {
		return null;
	}
}
const storedNow = (ctx, name) => ((korgOf(ctx).stored || {})[name] || {}).list || null;

// The memory card's banks of programs and combinations, as the unit's mode data tells them (KorgUnit.cardBanks): each
// { i (its bank's number), count, protect }, none without a card or with one of songs alone.  A bank is read the first
// time it is listed: from the card's memory where the editor runs on the emulated unit, at once and the unit untouched;
// else an M1R's by the dump of all programs (or combinations) asked of the card, and a 01R/W's, whose dumps hold the
// internal banks alone, slot by slot (cardSlots).  A card put in or taken out (the mode data's card byte changed) drops
// what was read of it.
export const cardBanks = (ctx) => (silent(ctx) ? [] : unitOf(ctx).cardBanks());
const cardOf = (ctx, name, i) => {
	const K = korgOf(ctx), U = unitOf(ctx);
	if (K.cardSeen !== U.cardByte) {
		K.cardSeen = U.cardByte;
		K.cards = {};
		K.asking = {};
		K.agreed = {};
	}
	K.cards = K.cards || {};
	return K.cards[`${name}:${i}`] || null;
};
const cardNow = (ctx, name, i) => (cardOf(ctx, name, i) || {}).list || null;
// The memory card put in or taken out of the emulated unit, as its host tells it (family.js): what was read of the card
// dropped at once, a card taken out no bank from then on; for a card put in, the unit's mode data asked again once its
// firmware has looked at the slot (again a moment later where it has told no card yet).  The names and pickers drawn
// again each time
const CARD_SEEN_MS = [400, 1500];
export async function cardMoved(ctx, path) {
	const K = korgOf(ctx), U = unitOf(ctx);
	const drop = () => {
		K.cardSeen = U.cardByte;
		K.cards = {};
		K.asking = {};
		K.agreed = {};
		storedRead.emit();
		ctx.render(false);
	};
	const moved = (K.cardMoves = (K.cardMoves || 0) + 1);
	if (!path)
		U.cardByte = 0;
	drop();
	if (!path)
		return;
	for (const ms of CARD_SEEN_MS) {
		await platform.sleep(ms);
		if (K.cardMoves !== moved || silent(ctx))
			return;
		const had = U.cardByte;
		await U.ask();
		if (K.cardMoves !== moved)
			return;
		if (U.cardByte !== had)
			drop();
		if (U.cardByte)
			return;
	}
}
// A 01R/W's card bank whose read would leave the unit on another number (its slot not known) is read once a slot of
// it is pressed in the picker, which its greyed slots and the status line say: cardPress the catalog's offPress.
// Looked at again as a picker opens (cardAgain)
export const cardAgain = (ctx) => { korgOf(ctx).asking = {}; };
const asking = (ctx, name, i) => !!(korgOf(ctx).asking || {})[`${name}:${i}`];
export const cardPress = (ctx, name, told = () => {}) => (kind, b, k) => {
	const K = korgOf(ctx);
	if (!b.card || !asking(ctx, name, b.i))
		return;
	delete K.asking[`${name}:${b.i}`];
	(K.agreed = K.agreed || {})[`${name}:${b.i}`] = true;
	readCard(ctx, name, b.i, told);
	told();
};
export function readCard(ctx, name, i, told = () => {}) {
	const K = korgOf(ctx), U = unitOf(ctx), had = cardOf(ctx, name, i), b = cardBanks(ctx).find((x) => x.i === i);
	const key = `${name}:${i}`;
	if (had)
		return had.p;
	if (!b || asking(ctx, name, i))
		return Promise.resolve(null);
	const r = recordOf(ctx, name), e = { list: null, p: null, done: 0 };
	const label = `${ctx.map.json.banks[i]}`;
	const viaMidi = async () => {
		if (!ctx.map.json.bank_select) {
			ctx.status(`Reading the card’s ${singular(KIND[name])}s (bank ${label})…`);
			const bytes = await (name === 'Program' ? U.programs(1) : U.combinations(1));
			return bytes ? Array.from({ length: Math.min(b.count, Math.floor(bytes.length / r.size)) }, (_, k) => bytes.slice(k * r.size, (k + 1) * r.size)) : null;
		}
		// (one bank at a time)
		const run = (K.slotRun || Promise.resolve()).then(() => cardSlots(ctx, name, i, b.count, label, (n) => { e.done = n; told(); }));
		K.slotRun = run.catch(() => null);
		return run;
	};
	e.p = cardInMemory(ctx, name, i, b.count).then((list) => (list != null ? list : viaMidi())).then((list) => {
		if (!list) {
			delete K.cards[key];
			if (e.asking)
				(K.asking = K.asking || {})[key] = true;
			told();
			return null;
		}
		e.list = list;
		ctx.status(`Read the card’s ${list.length} ${singular(KIND[name])}s (bank ${label}).`);
		told();
		return list;
	});
	K.cards[key] = e;
	return e.p;
}

// Where a card keeps its programs and combinations, as the units format it: a 01R/W's banks C and D each in a half of
// its 64 KB; an M1R's card of 100 of each (one of 50 and songs is read by its dump).  Its first bytes are "KORG"
const CARD = {
	korg01: { half: 0x8000, Combination: 2692, Program: 15492 },
	m1: { half: 0, Combination: 1241, Program: 13641 },
};
// a card bank's records on the emulated unit's card (direct.js's region 'card', its image raw): its "KORG" first, then
// the bank's at the card's places (an M1R's card of 100 of each alone); null where there is no card to read so
async function cardInMemory(ctx, name, i, count) {
	const m1 = !ctx.map.json.bank_select, at = CARD[m1 ? 'm1' : 'korg01'], size = sizeOf(ctx, name);
	try {
		const head = await unitRegion(ctx, 'card', null, 0, 4);
		if (!head || String.fromCharCode(...head) !== 'KORG' || !(ctx.map.json.bank_select || count === 100))
			return null;
		return recordsIn(await unitRegion(ctx, 'card', null, (m1 ? 0 : (i - 2) * at.half) + at[name], count * size), 0, count, size);
	} catch (err) {
		return null;
	}
}

// A 01R/W's card bank read slot by slot: each chosen by its bank select and program change and its edit buffer read
// (some 30 s a bank).  The unit is then left as it was: the slot it was on chosen again in the mode read, that
// record's edit buffer sent back with its edits (the editor's bytes where it holds the record), its mode set back and
// that mode's edit buffer sent back.  Where the slot the unit is on is not known (its buffer edited and not chosen
// here, or as stored in two slots), it would be left on another number: the read waits for a slot of the bank pressed
// (cardPress).  Edits made meanwhile are held and go after it (store.js), WRITE… waits for it; where the buffers cannot
// be read first nothing is read
const SETTLE = 60;
async function cardSlots(ctx, name, bank, count, label, step) {
	const U = unitOf(ctx);
	if (U.reading)
		return null;
	U.reading = true;
	ctx.barChanged();
	try {
		return await cardSlotsHeld(ctx, name, bank, count, label, step);
	} finally {
		U.reading = false;
		ctx.store.soon(0);
		ctx.barChanged();
	}
}
async function cardSlotsHeld(ctx, name, bank, count, label, step) {
	const U = unitOf(ctx), K = korgOf(ctx), r = recordOf(ctx, name), mode = name === 'Program' ? 2 : 0;
	const what = singular(KIND[name]), e = K.cards[`${name}:${bank}`];
	// (the stored ones read first: a buffer as stored tells its slot)
	if (!K.number[name])
		await readStored(ctx, name);
	const back = slotNow(ctx, name);
	if (!back && !(K.agreed || {})[`${name}:${bank}`]) {
		e.asking = true;
		ctx.status(`Card ${label} not read: it leaves the ${ctx.machine.title} on another ${what} number. Press a slot to read it.`);
		return null;
	}
	delete (K.agreed || {})[`${name}:${bank}`];
	const was = U.mode, wasRec = [0, 1].includes(was) ? 'Combination' : [2, 3].includes(was) ? 'Program' : null;
	if (ctx.store.dirty.size)
		ctx.store.sendDirty();
	const keep = {};
	for (const x of new Set([name, wasRec].filter(Boolean))) {
		keep[x] = await U.request(recordOf(ctx, x));
		if (!keep[x]) {
			ctx.status(`Card ${label} not read: the ${ctx.machine.title} did not send its edit buffer.`);
			return null;
		}
	}
	// (what goes back: the editor's own where it holds the record, with what was edited while the card was read)
	const mine = (x) => { const rx = recordOf(ctx, x); ctx.store.dirty.delete(rx); return ctx.store.known(rx) ? ctx.store.bytesOf(rx) : keep[x]; };
	ctx.status(`Reading the card’s ${what}s (bank ${label})…`);
	if (U.mode !== mode)
		await U.setMode(mode);
	const list = [];
	// (a request sent at once with the program change is now and then answered with the buffer of before; 20 ms after,
	// never in a hundred)
	for (let k = 0; k < count; k++) {
		U.choose(k, bank);
		await platform.sleep(SETTLE);
		const bytes = await U.request(r);
		if (!bytes)
			break;
		list.push(bytes);
		step(k + 1);
	}
	if (back) {
		U.choose(back.n, back.bank);
		await platform.sleep(SETTLE);
	}
	await U.dump(r, mine(name));
	if (was != null && was !== U.mode)
		await U.setMode(was);
	if (wasRec && wasRec !== name)
		await U.dump(recordOf(ctx, wasRec), mine(wasRec));
	return list.length === count ? list : null;
}

// a stored slot's bytes as read (bank, n), or null: an internal bank's from the dump of all, a card's from its own read
export function storedAt(ctx, name, bank, n) {
	if (cardBanks(ctx).some((b) => b.i === bank))
		return (cardNow(ctx, name, bank) || [])[n] || null;
	return (storedNow(ctx, name) || [])[bank * 100 + n] || null;
}
// the slot a combination's timbre plays (its program value v): an M1R's 100 up the card's (bank C); a 01R/W's banks A
// and B, which a combination stored on the card takes as C and D; a 03R/W's 100 up its ROM bank's, and below that the
// programs of the combination's bank (A, or C or D on the card)
export function timbreSlot(ctx, v) {
	const here = (slotNow(ctx, 'Combination') || {}).bank || 0, card = ctx.map.json.bank_select && here >= 2;
	const rom = romBanks(ctx, 'Program')[0];
	if (rom != null)
		return v >= 100 ? { bank: rom, n: v - 100 } : { bank: card ? here : 0, n: v };
	return { bank: Math.floor(v / 100) + (card ? 2 : 0), n: v % 100 };
}
// the value a timbre takes for a slot (bank i, k): timbreSlot's other way
export function timbreValue(ctx, i, k) {
	if (romBanks(ctx, 'Program').length)
		return romBank(ctx, i) ? 100 + k : k;
	return ctx.map.json.bank_select ? (i % 2) * 100 + k : i * 100 + k;
}
// every stored slot read: [{ bank, n, bytes }]
function storedAll(ctx, name) {
	const out = (storedNow(ctx, name) || []).map((bytes, j) => ({ bank: Math.floor(j / 100), n: j % 100, bytes }));
	for (const b of cardBanks(ctx))
		(cardNow(ctx, name, b.i) || []).forEach((bytes, n) => out.push({ bank: b.i, n, bytes }));
	return out;
}

// The slot the edit buffer is in, { bank, n }, or null: the one chosen or written here, unless an INIT or COPY FROM… of
// the whole record has filled it since (and is not undone); else the one stored slot whose bytes the buffer holds,
// where the stored ones are read
const sameBytes = (a, b) => a.length === b.length && a.every((x, i) => x === b[i]);
export function slotNow(ctx, name) {
	const K = korgOf(ctx), S = ctx.store, r = recordOf(ctx, name);
	if (((K.replaced || {})[name] || []).some((e) => S.undoStack.includes(e)))
		return null;
	if (K.number[name])
		return K.number[name];
	if (!storedNow(ctx, name) || !S.known(r))
		return null;
	const bytes = S.bytesOf(r), at = storedAll(ctx, name).filter((x) => sameBytes(x.bytes, bytes));
	const found = at.length === 1 ? { bank: at[0].bank, n: at[0].n } : null;
	// (a buffer as loaded found in its slot: the slot it stays in through the edits after)
	if (found && !ctx.dirty(name))
		K.number[name] = found;
	return found;
}
// the unit's panel chose another: the slot kept where the buffer still holds its bytes, else found again
export function soundChanged(ctx, name) {
	const K = korgOf(ctx), n = K.number[name], r = recordOf(ctx, name), was = n && storedAt(ctx, name, n.bank, n.n);
	if (!(was && sameBytes(was, ctx.store.bytesOf(r))))
		K.number[name] = null;
	if (K.replaced)
		K.replaced[name] = null;
}
// the edit buffer written into a slot (bank, n): its bytes there, where the read holds that slot
export function putStored(ctx, name, slot, bytes) {
	const card = cardBanks(ctx).some((b) => b.i === slot.bank);
	const list = card ? cardNow(ctx, name, slot.bank) : storedNow(ctx, name), i = card ? slot.n : slot.bank * 100 + slot.n;
	if (list && i < list.length)
		list[i] = [...bytes];
	if (!card && name === 'Program' && korgOf(ctx).names)
		korgOf(ctx).names[i] = textOf(bytes);
}

// ------------------------------------------------------------------ a LIBRARY file's

// The machine's files of messages on LIBRARY that hold programs (or combinations), each read the first time it is
// listed: its entries as the library reads them (library-view, library-tree), each entry's dump (library-syx).  One
// file is read at a time; told(update) once each is in.
const files = new Map();
let reading = Promise.resolve();
const fileKey = (x) => `${x.path}:${x.size}:${x.mtime || 0}`;
function fileOf(ctx, x, name, told) {
	const key = `${fileKey(x)}:${name}`;
	if (files.has(key))
		return files.get(key);
	const F = { names: [], bytes: [], read: false, why: null };
	files.set(key, F);
	reading = reading.then(async () => {
		const L = mediaLibrary();
		const size = recordOf(ctx, name).size;
		try {
			let s = L.ask(`library-view ${x.path}`) || {};
			for (let n = 0; s.state === 'reading' && n < 200; n++) {
				await platform.sleep(50);
				s = L.ask(`library-view ${x.path}`) || {};
			}
			const tree = (L.ask('library-tree') || {}).entries || [];
			for (let i = 0; i < tree.length; i++) {
				if (tree[i].k !== ENTRY[name])
					continue;
				if (F.bytes.length % 16 === 15)
					await platform.sleep(0);
				const r = L.ask(`library-syx ${i}\n${x.path}`);
				const m = r && r.hex ? syx.exclusivesOf(Uint8Array.from(r.hex.match(/../g).map((b) => parseInt(b, 16)))).find((d) => d[4] === DUMP[name]) : null;
				const bytes = m ? unpack([...m].slice(5, -1)).slice(0, size) : null;
				if (bytes && bytes.length === size) {
					F.names.push(tree[i].n || textOf(bytes));
					F.bytes.push(bytes);
				}
			}
		} catch (e) {
			F.why = 'The file cannot be read';
		}
		F.read = true;
		told();
	});
	return F;
}
// the files as sources: { id, label, group, banks: [a bank of the file's records] }
function fileSources(ctx, name, o) {
	const L = mediaLibrary();
	if (!L)
		return [];
	const word = name === 'Program' ? /\bprograms?\b/ : /\bcombinations?\b/;
	return L.items('sysex').filter((x) => x.type && !x.added && word.test(x.contents || '')).map((x) => {
		let F = null;
		const file = () => F || (F = fileOf(ctx, x, name, () => o.update()));
		const bank = { id: `F:${x.path}`, label: x.name, get count() { return file().bytes.length; }, names: () => file().names,
			num: (k) => String(k + 1).padStart(3, '0'), own: (k) => String(k + 1).padStart(3, '0'), said: (k) => `${x.name} ${k + 1}`, sel: () => null,
			bytes: (k) => file().bytes[k] || null, off: () => (file().read ? null : 'Reading…') };
		// (read once it is chosen: until then its count is not known)
		return { id: bank.id, label: x.name, group: 'LIBRARY', banks: [bank], get pending() { return !F || !F.read; } };
	});
}

// ------------------------------------------------------------------ the sources of a copy

// The sources COPY FROM… lists for a program (or combination): o.here the one being edited (another oscillator's block
// copied from), o.timbres() the combination's timbres' programs [{ t, v }], the unit's stored ones, the LIBRARY files'.
// A bank: { id, label, count, names(), num(k), own(k), said(k), sel(), bytes(k), off(k), area(k) the record held where it
// is read (blockFrom's) }
function sources(ctx, name, o) {
	const at = ctx.map.top(name), list = () => storedNow(ctx, name);
	const timbre = (v) => {
		const t = timbreSlot(ctx, v);
		if (cardBanks(ctx).some((c) => c.i === t.bank) && !cardOf(ctx, 'Program', t.bank))
			readCard(ctx, 'Program', t.bank, () => o.update());
		return storedAt(ctx, 'Program', t.bank, t.n);
	};
	const held = (b) => (k) => (b.bytes(k) ? scratchArea(ctx, { id: at.id, base: 0 }, [[0, b.bytes(k)]]) : null);
	const out = [];
	if (o.here) {
		const b = { id: 'HERE', label: 'This program', count: 1, names: () => [ctx.store.name(at, NAME)], num: () => '', own: () => '', said: () => 'This program',
			sel: () => null, bytes: () => ctx.store.bytesOf(recordOf(ctx, name)), off: () => null, area: () => at };
		out.push({ id: 'HERE', label: 'This program', group: null, banks: [b] });
	}
	if (o.timbres) {
		const ts = o.timbres();
		const b = { id: 'TIMBRES', label: 'Timbres', count: ts.length, names: () => ts.map(({ v }) => (timbre(v) ? textOf(timbre(v)) : '')),
			num: (k) => String(ts[k].t + 1), own: (k) => String(ts[k].t + 1), said: (k) => `Timbre ${ts[k].t + 1}`, sel: () => null,
			bytes: (k) => timbre(ts[k].v), off: (k) => (list() ? (timbre(ts[k].v) ? null : 'Not in the unit’s memory read') : 'Reading…') };
		b.area = held(b);
		if (ts.length)
			out.push({ id: 'TIMBRES', label: 'Combination’s timbres', group: null, banks: [b] });
	}
	const unit = unitBanks(ctx, name, () => o.update()).filter((b) => !b.rom);
	unit.forEach((b) => { b.area = held(b); });
	out.push({ id: 'UNIT', label: 'Memory', group: ctx.machine.title, banks: unit });
	for (const s of fileSources(ctx, name, o)) {
		s.banks[0].area = held(s.banks[0]);
		out.push(s);
	}
	return out;
}
// The unit's stored programs (or combinations) as a picker's banks: the internal ones the dump of all of them holds (an
// M1R's bank I, a 01R/W's A and B, a 03R/W's A; 100 each until it is read), a ROM bank (a 03R/W's G, named from the
// names file, chosen but not copied from or written to), then the card's where one is in (an M1R's C, a 01R/W's and a
// 03R/W's C and D), each read the first time its names are asked for, told(update) as it comes.  A bank: { id, i (the
// bank's number, as a write request or a bank select gives it), card, rom, protect, label, count, names(), num(k),
// own(k), said(k), sel(k), bytes(k), off(k) }
export function unitBanks(ctx, name, told = () => {}) {
	const list = () => storedNow(ctx, name), banks = ctx.map.json.banks;
	const bank = (i, count, card, read) => {
		const b = { id: `U${i}`, i, card: !!card, lazy: !!card, protect: !!(card && card.protect), label: `${card ? 'Card' : 'Bank'} ${banks[i]}`, get count() { return count(); },
			names: () => { read(); return Array.from({ length: b.count }, (_, k) => slotTitle(ctx, name, i, k)); },
			num: (k) => slotName(ctx, i, k), own: (k) => slotName(ctx, i, k), said: (k) => slotName(ctx, i, k), sel: (k) => [name, i, k],
			bytes: (k) => storedAt(ctx, name, i, k),
			off: () => {
				if (silent(ctx))
					return 'The unit does not answer';
				const e = card ? cardOf(ctx, name, i) : (korgOf(ctx).stored || {})[name];
				if (card && !e && asking(ctx, name, i))
					return `Press to read: the ${ctx.machine.title} is left on another number`;
				return e && e.list ? null : card && e && e.done ? `Reading… ${e.done} of ${card.count}` : 'Reading…';
			} };
		return b;
	};
	const internal = Array.from({ length: list() ? Math.ceil(list().length / 100) : ctx.map.json.internal_banks || (banks.length > 2 ? 2 : 1) }, (_, i) =>
		bank(i, () => (list() ? Math.min(100, list().length - i * 100) : 100), null, () => {}));
	const rom = romBanks(ctx, name).map((i) => Object.assign(bank(i, () => romBank(ctx, i).count, null, () => {}), { rom: true, protect: true, label: `Bank ${banks[i]} (ROM)`,
		bytes: () => null, off: () => (silent(ctx) ? 'The unit does not answer' : null) }));
	return [...internal, ...rom, ...cardBanks(ctx).map((c) => bank(c.i, () => c.count, c, () => { if (!cardOf(ctx, name, c.i)) readCard(ctx, name, c.i, told); }))];
}

// what a copy's picker takes (soundbrowser.js's, or blockFrom's): the sources as its catalog, why a sound cannot be
// copied from yet, and what is read while it is open (the unit's stored records; a file once it is chosen)
export function copyFrom(ctx, name, o = {}) {
	let update = () => {};
	return {
		catalog: { kinds: [KIND[name]], sources: () => sources(ctx, name, { ...o, update: () => update() }), current: () => null, choose: async () => false,
			offPress: (kind, b, k) => cardPress(ctx, name, () => update())(kind, b, k) },
		off: (b, k) => (b.off ? b.off(k) : null),
		load: async (kind, alive, up) => {
			update = () => { if (alive()) up(); };
			cardAgain(ctx);
			await unitOf(ctx).ask();
			await readStored(ctx, name, true);
			update();
			return true;
		},
	};
}

// ------------------------------------------------------------------ a DRUMS program's file, with its kit

// The record the drum kits are sent in (an M1R's global data with its four kits, a 01R/W's drum kits), and its kits as
// places in it: [{ name, at, off, size }]
export const kitRecordOf = (ctx) => recordOf(ctx, ctx.map.hasTop('Drum Kits') ? 'Drum Kits' : 'Global Data');
function kitPlaces(ctx) {
	const top = kitRecordOf(ctx).at;
	return ctx.map.block(top.id).entries.filter((e) => /^Drum Kit /.test(e.name)).map((e) => {
		const at = ctx.map.child(top, e.name);
		return { name: e.name.replace(/^Drum /, ''), at, off: at.base - top.base, size: ctx.map.block(at.id).entries.length * 7 };
	});
}
const offsetOf = (ctx, n) => ctx.map.param(ctx.map.top('Program').id, n).offset;
export const isDrums = (ctx, bytes) => bytes[offsetOf(ctx, 'Oscillator Mode')] === 2;
// the kit a program's bytes play in a bank (an M1R's one of four; a 01R/W's one of the two of its bank's side; a
// 03R/W's one of its two, or null for one in ROM)
export function kitOf(ctx, bytes, bank) {
	const v = bytes[offsetOf(ctx, 'OSC1 Multisound')], places = kitPlaces(ctx);
	if ((ctx.map.korgNames || {}).kits)
		return v < places.length ? places[v] : null;
	return places[ctx.map.hasTop('Drum Kits') ? Math.min(1, v) + (bank === 1 ? 2 : 0) : Math.min(3, v)];
}
const message = (ctx, r, bytes) => [...unitOf(ctx).head(r.dump), ...(r.bank ? [0] : []), ...pack(bytes), 0xf7];
// the bank the edit buffer's program is in, as far as the editor knows
const programBank = (ctx) => ((slotNow(ctx, 'Program') || korgOf(ctx).number.Program || {}).bank || 0);

// SAVE…: the program (or combination) being edited into a file of the unit's messages: its dump, and a DRUMS
// program's then the kits' as the unit sends them (an M1R's global data, a 01R/W's drum kits dump); each as the editor
// holds it, else asked of the unit
export async function saveFile(ctx, name) {
	const U = unitOf(ctx), S = ctx.store, r = recordOf(ctx, name);
	const held = (x) => (S.known(x) ? S.bytesOf(x) : U.request(x));
	const bytes = await held(r);
	if (!bytes)
		return ctx.status(`No answer from the ${ctx.machine.title}: nothing saved.`);
	const msgs = [message(ctx, r, bytes)];
	if (name === 'Program' && isDrums(ctx, bytes)) {
		const kr = kitRecordOf(ctx), kits = await held(kr);
		if (!kits)
			return ctx.status(`The ${ctx.machine.title} did not send its drum kits: nothing saved.`);
		msgs.push(message(ctx, kr, kits));
	}
	const file = syxName(textOf(bytes) || singular(KIND[name]));
	const got = await platform.saveFile(file, Uint8Array.from(msgs.flat()));
	if (got === false)
		ctx.status(`${file}: not written.`);
	else if (got)
		ctx.status(`${typeof got === 'string' ? got : file} saved.`);
}
export const saveTool = (ctx, name) => ({ label: 'SAVE…', title: name === 'Program' ? 'The program into a file, a DRUMS program’s with its drum kit' : 'The combination into a file', run: () => saveFile(ctx, name) });

// A file's program and kits ({ program, kits }: their bytes), where the file is a DRUMS program's: its program dump and
// one kits' dump, nothing else; else null
export function drumFile(ctx, msgs) {
	const kr = kitRecordOf(ctx), pr = recordOf(ctx, 'Program');
	if (msgs.length !== 2 || msgs[0][4] !== pr.dump || msgs[1][4] !== kr.dump)
		return null;
	const program = unpack([...msgs[0]].slice(5, -1)).slice(0, pr.size), kits = unpack([...msgs[1]].slice(6, -1)).slice(0, kr.size);
	return program.length === pr.size && kits.length === kr.size && isDrums(ctx, program) ? { program, kits } : null;
}
// The kit a file's DRUMS program plays (in the bank the edit buffer's program is in), against the unit's: where they
// differ, asked whether it is loaded too.  Answers null (nothing to load: the same kit, declined, or no answer), or
// { place, bytes (the kit's), record (the unit's kits' record as read, the kit put in) }
export async function kitAsked(ctx, file) {
	const U = unitOf(ctx), kr = kitRecordOf(ctx), P = kitOf(ctx, file.program, programBank(ctx));
	if (!P)
		return null;
	const mine = file.kits.slice(P.off, P.off + P.size), now = await U.request(kr);
	if (!now) {
		ctx.status(`The ${ctx.machine.title} did not send its drum kits: the file’s ${P.name} is not loaded.`);
		return null;
	}
	if (sameBytes(now.slice(P.off, P.off + P.size), mine))
		return null;
	if (!(await platform.confirm(`Load the file’s ${P.name} too? The program plays it; every other program that plays ${P.name} changes with it.`)))
		return null;
	const record = [...now];
	record.splice(P.off, P.size, ...mine);
	return { place: P, bytes: mine, record };
}
// a file's DRUMS program sent whole by LIBRARY (its program in the edit buffer, sent before): its kit asked for and
// sent alone, the unit's other kits and global settings kept
export async function sendKitOf(ctx, file) {
	const got = await kitAsked(ctx, file);
	if (!got)
		return;
	if (await unitOf(ctx).dump(kitRecordOf(ctx), got.record)) {
		ctx.status(`${got.place.name} loaded with the program.`);
		ctx.render(false);
	} else
		ctx.status(`The ${ctx.machine.title} did not take ${got.place.name}.`);
}
drumFiles({ file: drumFile, sendKit: sendKitOf });
// the file a LIBRARY source's program comes from, as a DRUMS program's file, or null
function fileOfSource(ctx, b) {
	if (!b || !/^F:/.test(b.id))
		return null;
	const r = mediaLibrary() && mediaLibrary().ask(`library-syx -1\n${b.id.slice(2)}`);
	if (!r || !r.hex)
		return null;
	const msgs = syx.exclusivesOf(Uint8Array.from(r.hex.match(/../g).map((x) => parseInt(x, 16))));
	return drumFile(ctx, msgs.filter((m) => unitOf(ctx).own(m)));
}

// ------------------------------------------------------------------ INIT and COPY FROM… of a whole record

// a record (or a drum kit's keys) set from bytes as one step to undo: rows [[offset from base, bytes]]
// (each value as given: none brings others with it, as an effect's type its initial values)
const setFrom = (ctx, rows, base, list, done) => {
	initFrom(ctx, rows, base, list, true);
	ctx.status(done);
};

// the edit buffer filled whole by fn: in no slot while that step, or another that filled it, stands (none where fn
// made no step: the unit out of reach, which heard nothing)
function inNoSlot(ctx, name, fn) {
	const K = korgOf(ctx), S = ctx.store, was = S.topOf([name]);
	fn();
	const top = S.topOf([name]);
	K.replaced = K.replaced || {};
	if (top && top !== was)
		K.replaced[name] = [...(K.replaced[name] || []).filter((e) => S.undoStack.includes(e) || S.redoStack.includes(e)), top];
}

// INIT and COPY FROM… of the program or the combination being edited, as head.js's soundActions takes them; o.timbres
// as sources takes it
export function wholeActions(ctx, name, o = {}) {
	const kind = KIND[name], what = singular(kind), at = ctx.map.top(name);
	const init = () => confirmCopy(`Initialise the ${what}?`, `Every parameter of it, as the INIT ${what} has it.`, async () => {
		const rows = await initData(ctx, kind);
		if (rows) {
			inNoSlot(ctx, name, () => setFrom(ctx, rows, at.base, everyParam(ctx, at, rows[0][1]), `The ${what} initialised.`));
		}
	}, 'INIT');
	const copy = () => soundPicker(ctx, null, kind, { title: `Copy a ${what} from`, ...copyFrom(ctx, name, o),
		copy: async (b, k) => {
			const bytes = b.bytes(k);
			if (!bytes)
				return;
			// (a DRUMS program from a file with its kit: the kit asked for, then both one step to undo)
			const file = name === 'Program' && isDrums(ctx, bytes) ? fileOfSource(ctx, b) : null;
			const kit = file && sameBytes(file.program, bytes) ? await kitAsked(ctx, file) : null;
			if (kit)
				await ctx.store.read(kitRecordOf(ctx).at);
			inNoSlot(ctx, name, () => ctx.store.group(() => {
				setFrom(ctx, [[0, bytes]], at.base, everyParam(ctx, at, bytes), `${b.said(k)} ${textOf(bytes)} copied into the edit buffer${kit ? `, ${kit.place.name} with it` : ''}.`);
				if (kit) {
					// (a row a key, as the kit's leaves lie)
					const base = kitRecordOf(ctx).at.base, keys = ctx.map.block(kit.place.at.id).entries.map((e) => ctx.map.child(kit.place.at, e.name));
					setFrom(ctx, keys.map((a) => [a.base - base, kit.bytes.slice(a.base - kit.place.at.base, a.base - kit.place.at.base + 7)]), base, kitPairs(ctx, kit.place), '');
				}
			}));
			if (kit)
				ctx.status(`${b.said(k)} ${textOf(bytes)} copied into the edit buffer, ${kit.place.name} with it.`);
		} });
	return { init, copy, can: hasInit(ctx, kind) };
}

// ------------------------------------------------------------------ a drum kit's

// a kit's every value, as [leaf, parameter] pairs (kit: { at })
const kitPairs = (ctx, kit) => ctx.map.block(kit.at.id).entries.map((e) => ctx.map.child(kit.at, e.name)).flatMap((a) => ctx.map.block(a.id).params.map((p) => [a, p]));

// INIT and COPY FROM… of a drum kit (kit: { name, at }; kits the unit's all): its every key as the INIT drum kit has
// them, or as another kit has them, one step to undo
export function kitTools(ctx, kit, kits) {
	const keys = (k) => ctx.map.block(k.at.id).entries.map((e) => ctx.map.child(k.at, e.name));
	const pairs = (k) => keys(k).flatMap((a) => ctx.map.block(a.id).params.map((p) => [a, p]));
	const label = (k) => k.name.replace(/^Drum /, '');
	const copy = () => choiceCopy({ title: `Copy a drum kit into ${label(kit)}`,
		items: kits.filter((k) => k.name !== kit.name).map((k) => ({ label: label(k), kit: k })),
		copy: async ({ kit: from }) => {
			if (!(await copyPairs(ctx.store, paired(pairs(from), pairs(kit)))))
				return ctx.status('The unit did not answer.');
			ctx.status(`${label(from)} copied into ${label(kit)}.`);
		} });
	const init = () => confirmCopy(`Initialise ${label(kit)}?`, 'Every key of it, as the INIT drum kit has it.', async () => {
		const rows = await initData(ctx, 'DRUM KITS');
		if (rows)
			setFrom(ctx, rows, kit.at.base, pairs(kit), `${label(kit)} initialised.`);
	}, 'INIT');
	return [{ label: 'COPY FROM…', title: 'Another drum kit’s keys into this one', run: copy },
		...(hasInit(ctx, 'DRUM KITS') ? [{ label: 'INIT', title: 'Every key as the INIT drum kit has it', run: init }] : [])];
}
