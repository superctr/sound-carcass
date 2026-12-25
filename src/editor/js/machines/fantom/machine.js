// The Fantom: its description (the machine's entry, below) and its ways: the XV-5080's patch mode, performance and
// parts, and a multitimbre beside the performance, each a sound mode of its own.  The mode and what each mode plays are
// its setup's (Sound Mode, and a bank select and program for the multitimbre, the performance and the patch); the
// channels that choose them are the system's.  A part's patch or rhythm set answers only while the part plays one, GM2
// sounds having no edit buffer.

import { xv } from '../../families/xv/family.js';
import { GM2_MSB } from '../../banks.js';
import { readNamed, boards } from '../../tables.js';
import { XV, XV_KINDS, XV_PATCH_RANKS } from '../../families/xv/base.js';
import { boardBanks } from '../../families/xv/family.js';
import { mtPage } from '../../families/xv/pages.js';

// the bank selects (MSB) of rhythm sets: USER and the preset, the boards', GM2's; a patch's are one above, GM2's 121
const RHYTHM_MSB = [86, 88, 90, 92, 120];
// a board's tag by its socket: EXP A holds an SR-JV80, B and C an SRX
const XP_TAGS = ['XP-A', 'XP-B', 'XP-C'];
const xpTag = (sock) => XP_TAGS['aef'.indexOf(sock)] || `XP-${sock.toUpperCase()}`;
// a bank select's LSB: USER, the patches' preset groups (the rhythm sets' one, 71, is PRST)
const GROUPS = { 0: 'USER', 71: 'PR-A', 72: 'PR-B', 73: 'PR-C', 74: 'PR-D', 75: 'PR-E' };
const SEL = (pre) => [`${pre} Bank Select MSB (CC# 0)`, `${pre} Bank Select LSB (CC# 32)`, `${pre} Program Number (PC)`];
const PRE = { PATCHES: 'Patch', 'RHYTHM SETS': 'Patch', PERFORMANCES: 'Performance', MULTITIMBRES: 'Multitimbre' };
// the channel that chooses a performance or multitimbre by program change
const CONTROL = { PERFORMANCES: 'Performance Control Channel', MULTITIMBRES: 'Multitimbre Control Channel' };

export const fantom = {
	...xv,
	id: 'fantom',
	// the setup: the sound mode and the three selections
	sys: (map) => map.top('Setup'),
	// the system's own settings and channels, read with the setup
	common: (map) => map.child(map.system(), 'System Common'),
	sysMore: (map) => [map.child(map.system(), 'System Common')],
	isRhythm: (msb) => RHYTHM_MSB.includes(msb),
	bankName(msb, lsb, pc) {
		if (msb === 127)
			return { kind: '', text: 'no sound' };
		const num = String(pc + 1).padStart(3, '0');
		// a GS bank select (GS mode): its variation and program
		if (msb < 64)
			return { kind: 'GS', text: `${String(msb).padStart(3, '0')}:${num}` };
		if (GM2_MSB.includes(msb))
			return { kind: 'GM', text: `GM2:${num}${msb === 121 && lsb ? `.${lsb}` : ''}` };
		const kind = RHYTHM_MSB.includes(msb) ? 'RHY' : RHYTHM_MSB.includes(msb - 1) ? 'PAT' : `${msb}`;
		// the rhythm sets' one preset group
		return { kind, text: `${kind === 'RHY' && lsb === 71 ? 'PRST' : GROUPS[lsb] || lsb}:${num}` };
	},
	soundMode: { PERFORMANCE: 0, PATCH: 1, MULTITIMBRE: 2, RHYTHM: 1 },
	// the GM modes are the multitimbre's too: GM1, GM2 System On and GS Reset load its GM2 Template into it, and the GS
	// map's messages land in its parameters, so MULTITIMBRE is their tab and the unit is left in them
	keeps: (tab, v) => tab === 'MULTITIMBRE' && v >= 2 && v <= 5,
	// the modes the multitimbre plays in, each set by its message; back to MULTI reloads the multitimbre the setup names
	multiModes(ctx) {
		const S = ctx.store, sys = ctx.sys, v = S.get(sys, 'Sound Mode');
		const setMode = (n) => () => { S.set(sys, 'Sound Mode', n, false, true); S.flush(); };
		return [{ label: 'MULTI', on: v === 2, kind: 'multi', send: setMode(2) },
			{ label: 'GM1', on: v === 3, kind: 'gm1', send: () => ctx.midi.gmOn(1) },
			{ label: 'GM2', on: v === 4, kind: 'gm2', send: () => ctx.midi.gmOn(2) },
			{ label: 'GS', on: v === 5, kind: 'gs', send: () => ctx.midi.send([0xf0, 0x41, ctx.midi.device, 0x42, 0x12, 0x40, 0x00, 0x7f, 0x00, 0x41, 0xf7]) }];
	},
	select(ctx, tab, want) {
		if (want !== 1)
			return false;
		const S = ctx.store, sys = ctx.sys, state = ctx.state, names = SEL('Patch');
		const sel = names.map((n) => S.get(sys, n));
		const rhythm = RHYTHM_MSB.includes(sel[0]);
		if (rhythm)
			state.lastRhythm = sel;
		else
			state.lastPatch = sel;
		const to = tab === 'RHYTHM' && !rhythm ? state.lastRhythm || [86, 71, 0] : tab === 'PATCH' && rhythm ? state.lastPatch || [87, 71, 0] : null;
		if (!to)
			return false;
		names.forEach((n, i) => S.set(sys, n, to[i], false, true));
		return true;
	},
	tabFor(ctx, v) {
		return v === 0 ? 'PERFORMANCE' : v >= 2 && v <= 5 ? 'MULTITIMBRE' : RHYTHM_MSB.includes(ctx.store.get(ctx.sys, SEL('Patch')[0])) ? 'RHYTHM' : 'PATCH';
	},
	playsRhythm(ctx, part, area) {
		const at = ctx.partAt(part, area), msb = ctx.store.get(at, 'Patch Bank Select MSB (CC# 0)');
		return msb < 64 ? part === 9 : this.isRhythm(msb);
	},
	// a part on a GS bank select (MSB 0-63, in GS mode), which has no edit buffer: the GM2 sound it plays, the one of
	// its program with the highest GS number at or below its MSB (names/fantom.json's gs, the GS map's variations);
	// part 10 a drum set, the GM2 set of its program or the one below
	namedSound(ctx, part, msb, lsb, pc) {
		if (msb >= 64)
			return null;
		const names = ctx.soundNames || {};
		if (part === 9) {
			const r = (names['RHYTHM SETS'] || {}).GM2;
			const k = r ? r.sel.reduce((best, s, i) => (s[2] <= pc && (best < 0 || s[2] > r.sel[best][2]) ? i : best), -1) : -1;
			return { rhythm: true, name: k >= 0 ? r.names[k] : '' };
		}
		const g = (names.PATCHES || {}).GM2;
		let k = -1;
		if (g && g.gs)
			g.sel.forEach((s, i) => { if (s[2] === pc && g.gs[i] <= msb && (k < 0 || g.gs[i] > g.gs[k])) k = i; });
		return { rhythm: false, name: k >= 0 ? g.names[k] : '' };
	},
	// the wave group of a board in a socket: an SR-JV80's 1, an SRX's 2 (group 3 plays nothing)
	groupName: (type, id) => (type === 0 ? 'INT' : type === 3 ? 'NONE' : `XP-${'ABC'[type - 1]} ${id}`),
	partKinds: () => ['PATCHES', 'RHYTHM SETS'],
	// the presets, each a bank of the sounds its names file lists (maps/names/fantom.json: their bank selects and
	// names, as the unit gives them); GM2's on a part; then the fitted boards' (XP-A the SR-JV80's, XP-B and XP-C the
	// SRX's), named from what the host lists of their images
	banks(ctx, kind, K, cardNumber) {
		const known = (ctx.soundNames || {})[kind] || {};
		// GM2's is the browser's own bank, a board's is the board's
		const presets = Object.keys(known).filter((id) => id !== 'GM2' && !XP_TAGS.includes(id)).map((id) => ({ id, label: id, count: known[id].names.length,
			sel: (k) => known[id].sel[k], names: () => known[id].names }));
		return [...presets, ...boardBanks(ctx, kind, cardNumber, xpTag)];
	},
	currentSlot(ctx, kind, part) {
		const S = ctx.store;
		const at = part == null || !PRE[kind].startsWith('Patch') ? ctx.sys : ctx.partAt(part);
		const [msb, lsb, pc] = SEL(part == null ? PRE[kind] : 'Patch').map((n) => S.get(at, n));
		return msb === ctx.machine.kinds[kind].msb && lsb === 0 ? pc : null;
	},
	// a sound chosen: by the setup's selection, or a part's (an edit of the performance or multitimbre, one step to
	// undo); `again` by bank select and program change on its channel, which the unit takes even for the sound it is on
	choose(ctx, kind, [msb, lsb, pc], part, again, select, partAt) {
		const S = ctx.store, sys = ctx.sys, common = ctx.common;
		// a multitimbre loads only by program change on its control channel (the setup's selection is kept but not
		// loaded): the channel taken for the moment where it is off
		if (kind === 'MULTITIMBRES') {
			const ch = S.get(common, CONTROL[kind]);
			if (ch <= 15)
				return select(ch);
			S.set(common, CONTROL[kind], 15, false, true);
			S.flush();
			select(15);
			S.set(common, CONTROL[kind], ch, false, true);
			S.flush();
			return undefined;
		}
		if (again)
			return select(CONTROL[kind] ? S.get(common, CONTROL[kind]) : part != null ? S.get(partAt(part), 'Receive Channel') : S.get(common, 'Patch Receive Channel'));
		if (part == null || CONTROL[kind]) {
			SEL(PRE[kind]).forEach((n, i) => S.set(sys, n, [msb, lsb, pc][i], false, true));
		} else {
			const at = partAt(part);
			S.group(() => SEL('Patch').forEach((n, i) => S.set(at, n, [msb, lsb, pc][i], true, true)));
		}
		S.flush();
		return undefined;
	},
	// the patch mode's channel; a part's on a tab of parts (unit.js)
	patchChannel: (ctx) => ctx.store.get(ctx.common, 'Patch Receive Channel'),
};

// the Fantom's effects are the XV-5080's with GM2's chorus and reverb (make_fx.py fantom), their controls the same; the
// fitted boards' waves and sounds are read off their images (an SR-JV80's waves in group 1, an SRX's in group 2)
export async function readFantom(model, cards, say = () => {}) {
	const out = await readNamed('fantom', model, 'xv5080');
	out.names = Object.fromEntries(Object.entries(out.names).map(([k, v]) => [k, { ...v }]));
	await boards('fantom', cards, out, say, (srx) => (srx ? 2 : 1), xpTag);
	return out;
}

// its default keys (keys.js): the lines of its section, over the keys of every model
const KEYS = `
ctrl+e = none
ctrl+p = none
ctrl+g = none
space = stop-play
f1 = favorite-1
f2 = favorite-2
f3 = favorite-3
f4 = favorite-4
f5 = favorite-5
f6 = favorite-6
f7 = favorite-7
f8 = favorite-8
backspace = exit
escape = mode
enter = favorite-8
tab = menu
ctrl = jump
shift+m = mode
shift+l = list
shift+j = jump
shift+a = arpeggio
shift+r = rhythm
shift+d = dbeam
shift+1 = rtc-1
shift+2 = rtc-2
shift+3 = rtc-3
shift+4 = rtc-4
`;

// the Fantom: the XV's patch mode, performance and rhythm sets, and a multitimbre beside the performance
// (MULTITIMBRE); its presets named from maps/names/fantom.json, its effects from maps/fx_fantom.json.  Its
// keyboard is a MIDI port of its own (KEYBOARD, port 1), E1 to G7, which the editor's keyboard plays with the
// bender, modulation and hold
// (its GM modes are the multitimbre's: no GM tab)
export const machine = { ...XV, family: fantom, id: 'fantom', title: 'Fantom', keys: KEYS, modes: ['PERFORMANCE', 'MULTITIMBRE', 'PATCH', 'RHYTHM', 'LIBRARY', 'MACHINE'],
	sounds: { ...XV.sounds, MULTITIMBRE: mtPage }, multis: { PERFORMANCE: 'Performance', MULTITIMBRE: 'Multitimbre' },
	kinds: { PATCHES: { ...XV_KINDS.PATCHES }, PERFORMANCES: { ...XV_KINDS.PERFORMANCES },
		MULTITIMBRES: { count: 16, user: 'userMultitimbre', common: 'Multitimbre Common', temp: 'tempMultitimbre', msb: 85 },
		'RHYTHM SETS': { ...XV_KINDS['RHYTHM SETS'], count: 16 } },
	nameBytes: { PATCHES: 13, PERFORMANCES: 12, MULTITIMBRES: 12, 'RHYTHM SETS': 12 },
	compact: false, strip: null, tables: readFantom, mfxNumbered: true, memory: 'USER patches, performances, multitimbres and rhythm sets', mameNvram: false,
	keyboard: { port: 1, lo: 28, hi: 103 }, txEditName: 'Tx Edit Data (System Edit › MIDI)',
	layout: { patch: { ranks: XV_PATCH_RANKS }, key: { ranks: { bend: 1, voices: 2, env: 3, vel: 4, rx: 5 } } },
	// MACHINE: a floppy made formatted as a computer's
	media: { floppy: { formatted: [{ label: 'DOS', word: 'dos', what: 'A DOS floppy, as a computer formats one.', name: 11 }] } } };
