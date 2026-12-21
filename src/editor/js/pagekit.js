// What the pages of several machines share: a range of numbers, a tab's and a thing's name as the machine calls
// them, and the area of parts being edited (a performance or a multitimbre) with what each part plays.

import { toAddr } from './map.js';

export const range = (n) => Array.from({ length: n }, (_, i) => i);

// a tab as the machine names it (machine.modeNames), and what it calls the things the pages name (machine.words)
export const modeName = (ctx, m) => (ctx.machine.modeNames || {})[m] || m;
export const word = (ctx, w) => (ctx.machine.words || {})[w] ?? w;

// the blocks of the area of parts being edited, a performance or a multitimbre (ctx.multi): its common, its effects
// (one MFX that several take when their source is the set's own, or an MFX each), its parts, and its MIDI channels
// (a port's 16 each), as the map lists them
// (the same leaves whenever it is asked, so kept by map and area: every part's name asks for them)
const perfs = new WeakMap();
export function perfAt(ctx) {
	const kept = perfs.get(ctx.map) || perfs.set(ctx.map, {}).get(ctx.map);
	return kept[ctx.multi] || (kept[ctx.multi] = perfOf(ctx));
}
function perfOf(ctx) {
	const at = ctx.multiAt(), w = ctx.multi;
	const c = (n) => ctx.map.child(at, n);
	const entries = ctx.map.block(at.id).entries;
	const own = entries.filter((e) => / Common MFX\d$/.test(e.name)).map((e) => ({ base: at.base + toAddr(e.addr), id: e.block }));
	const midi = entries.filter((e) => / MIDI \(/.test(e.name));
	const sub = (e) => ({ base: at.base + toAddr(e.addr), id: e.block });
	const controller = entries.find((e) => / Controller$/.test(e.name));
	return {
		at, common: c(`${w} Common`), mfx: own[0] || c(`${w} Common MFX`), mfxs: own.length ? own : null,
		chorus: c(`${w} Common Chorus`), reverb: c(`${w} Common Reverb`),
		parts: range(ctx.map.parts).map((p) => c(`${w} Part (Part ${p + 1})`)),
		midi: midi.map((e) => ({ base: at.base + toAddr(e.addr), id: e.block })),
		// each MIDI block's channel and port, as its entry names them
		midiNames: midi.map((e) => /\((.*)\)$/.exec(e.name)[1]),
		// a performance's keyboard zones, a channel each, and its controllers
		zones: entries.filter((e) => / Zone \(/.test(e.name)).map(sub),
		controller: controller ? sub(controller) : null,
	};
}

// whether a part plays a rhythm set, the common block that names what it plays, and its name: a GM2 sound's
// (MSB 120 and 121) from the names read at start, since no edit buffer holds it.  Only a part whose bank select
// names a patch or a rhythm set (MSB 86-93) has an edit buffer the unit answers for (`edits`); one that names
// nothing (127, a performance bank) plays nothing.
export function partName(ctx, p) {
	const S = ctx.store, part = perfAt(ctx).parts[p], F = ctx.machine.family;
	const msb = S.get(part, 'Patch Bank Select MSB (CC# 0)');
	// a sound the family names itself (in a GS mode, by a GS bank select)
	const own = F.namedSound ? F.namedSound(ctx, p, msb, S.get(part, 'Patch Bank Select LSB (CC# 32)'), S.get(part, 'Patch Program Number (PC)')) : null;
	const rhythm = own ? own.rhythm : F.isRhythm(msb);
	const edits = !own && F.partEdits(msb);
	const at = rhythm ? ctx.map.child(ctx.tempRhythm(p), 'Rhythm Common') : ctx.map.child(ctx.tempPatch(p), 'Patch Common');
	let gm = own ? own.name : null;
	// a GM2 sound named from the names read at start, where no edit buffer holds it
	if (!own && (msb === 120 || msb === 121) && !edits) {
		const g = ((ctx.soundNames || {})[rhythm ? 'RHYTHM SETS' : 'PATCHES'] || {}).GM2;
		const lsb = S.get(part, 'Patch Bank Select LSB (CC# 32)'), pc = S.get(part, 'Patch Program Number (PC)');
		const k = g ? g.sel.findIndex((x) => x[1] === (rhythm ? 0 : lsb) && x[2] === pc) : -1;
		gm = k >= 0 ? g.names[k] : '';
	}
	return { at, rhythm, gm, edits, name: () => (gm != null ? gm : edits ? S.name(at) : '') };
}
