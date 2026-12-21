// The edit buffers: where a unit holds the sounds being edited (the patch mode's patch and rhythm set, each part's,
// the performance or multitimbre itself), each with its own edit state in the store
// (its history and marks, store.js).  A buffer is known by a key: its area's address ('@' and the base), or the name a
// family gives it; '' is everything in none (the system, a Sound Canvas's whole
// state).  The page in front acts on its own buffer, on the performance or multitimbre its part is in, and on ''.
//
// A family may name its buffers (family.buffers(ctx): [{ key, kind, part, area }]) and the one the page in front
// edits (family.buffer(ctx): { kind, part } or a key, null for none); else they are the map's temporary areas, and the
// page's the one editing() names.

import { editing, singular } from './unit.js';

const cache = new WeakMap();

// the map's temporary areas: the patch mode's patch and rhythm set, each part's in each area of parts, the areas
function mapBuffers(ctx) {
	const { map, machine } = ctx, out = [], seen = new Set();
	const add = (kind, part, f, multi) => {
		let area;
		try {
			area = f();
		} catch {
			return;
		}
		const key = `@${area.base}`;
		if (seen.has(key))
			return;
		seen.add(key);
		out.push({ key, kind, part, area, multi });
	};
	const areas = [...new Set([...Object.values(machine.multis || {}), 'Performance'])];
	for (const a of areas)
		add(a === 'Multitimbre' ? 'MULTITIMBRES' : 'PERFORMANCES', null, () => map.top(`Temporary ${a}`), a);
	for (const a of areas)
		for (const p of [null, ...Array.from({ length: 32 }, (_, i) => i)]) {
			add('PATCHES', p, () => map.tempPatch(p, a), p == null ? null : a);
			add('RHYTHM SETS', p, () => map.tempRhythm(p, a), p == null ? null : a);
		}
	return out;
}

// the buffers, and which each leaf (by its address) is in
function index(ctx) {
	let I = cache.get(ctx);
	if (I)
		return I;
	const F = ctx.machine.family, list = ctx.map ? (F.buffers ? F.buffers(ctx) : mapBuffers(ctx)) : [];
	const at = new Map();
	for (const b of list)
		for (const l of ctx.map.leaves(b.area))
			if (!at.has(l.base))
				at.set(l.base, b.key);
	I = { list, at, byKey: new Map(list.map((b) => [b.key, b])) };
	cache.set(ctx, I);
	return I;
}

// the buffer a leaf is in, '' where none
export const bufferOfLeaf = (ctx, at) => index(ctx).at.get(at.base) ?? '';

// a buffer's key: of a kind and part ({ kind, part }), a key as it is, the page's own where none is given
export function bufferKey(ctx, x) {
	if (x === undefined)
		x = ownBuffer(ctx);
	if (x == null || typeof x === 'string')
		return x ?? '';
	const I = index(ctx), whole = x.kind === 'PERFORMANCES' || x.kind === 'MULTITIMBRES';
	const want = (b) => b.kind === x.kind && (whole || b.part === x.part);
	const b = I.list.find(want);
	if (b)
		return b.key;
	// (a part whose buffer is another's: a JV's rhythm part's patch is the patch mode's)
	try {
		const area = x.kind === 'RHYTHM SETS' ? ctx.tempRhythm(x.part) : x.kind === 'PATCHES' ? ctx.tempPatch(x.part) : ctx.multiAt();
		return I.at.get(ctx.map.leaves(area)[0].base) ?? '';
	} catch {
		return '';
	}
}

// the buffer the page in front edits, { kind, part } (or a family's key), null where it edits none
export function ownBuffer(ctx) {
	const F = ctx.machine.family;
	if (!ctx.map)
		return null;
	return F.buffer ? F.buffer(ctx) : editing(ctx);
}

// the buffers the page in front acts on: its own first, then the area its part is in, then ''
export function frontKeys(ctx) {
	const own = ownBuffer(ctx), keys = [];
	if (own != null) {
		keys.push(bufferKey(ctx, own));
		if (typeof own === 'object' && own.part != null && ctx.multiAt)
			try {
				keys.push(bufferKey(ctx, { kind: ctx.multi === 'Multitimbre' ? 'MULTITIMBRES' : 'PERFORMANCES', part: null }));
			} catch {
				// (no area of parts)
			}
	}
	keys.push('');
	return [...new Set(keys)];
}

// a buffer as { kind, part } where it is a sound's, null for ''
export const bufferInfo = (ctx, key) => (key ? index(ctx).byKey.get(key) || null : null);

// the buffers a buffer's sound brings with it as it is chosen: a performance's (or multitimbre's) its parts'
export function withParts(ctx, key) {
	const b = bufferInfo(ctx, key);
	if (!b || b.part != null || !b.multi)
		return [key];
	return [key, ...index(ctx).list.filter((x) => x.part != null && x.multi === b.multi).map((x) => x.key)];
}

// a buffer in words: "part 3’s patch", "the performance", "the unit’s settings"
export function bufferName(ctx, key) {
	const b = bufferInfo(ctx, key);
	if (!b)
		return 'the unit’s settings';
	return b.part != null ? `part ${b.part + 1}’s ${singular(b.kind)}` : `the ${singular(b.kind)}`;
}
