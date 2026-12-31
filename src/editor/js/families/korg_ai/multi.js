// A 03R/W's MULTI: its MULTI mode's sixteen tracks as a set of parts (parts.js), a track a part on the channel of its
// number, and MULTI's effects.  A track's program (bank A or G), level, pan, transpose, detune, bend range and program
// change filter go as their parameter changes, taken in MULTI mode alone (store.js); the tracks are in no dump, so
// they are read from the emulated unit's memory, and followed there while the tab is shown (a song's program changes,
// volumes, pans and tunings); over MIDI alone they are shown as the editor last set them, from the unit's GM
// defaults.  The effects are MULTI's setup, its one record the unit keeps, sent whole as an edit ends.  The channels
// and what else a timbre has (its key and velocity windows, its other filters) are not MULTI's to set.

import { h, toggle, live, watchStore, select } from '../../ui.js';
import { platform } from '../../platform.js';
import { kit as tkit } from '../../tonekit.js';
import { slider, mixerBox, mixStrip, stripSound, stripButtons, levelAlone, COLUMN } from '../../strips.js';
import { openPart, partsFrame, partList, setTab, partBoxes, partsViews } from '../../parts.js';
import { soundPicker } from '../../soundbrowser.js';
import { emulated } from '../../direct.js';
import { unitOf, korgOf } from './family.js';
import { korgEffectsPage, korgEffectsViews, korgTypeBrowser, typeAt, nameTypes } from './fx.js';
import { unitBanks, slotName, slotTitle, storedRead, storedDirect, readStored, cardAgain, romBank } from './copy.js';

const MULTI = 'MULTI';
const SUBS = ['Multi', 'Tracks', 'Mixer', 'Effects'];
const TRACKS = Array.from({ length: 16 }, (_, t) => t);
const Tn = (t, x) => `Track ${t + 1} ${x}`;
const tracksAt = (ctx) => ctx.map.top('Multi Tracks');
const setupAt = (ctx) => ctx.map.top('Multi Setup');
const tracksRec = (ctx) => ctx.store.records.find((r) => r.name === 'Multi Tracks');
const silent = (ctx) => !ctx.midi.connected() || unitOf(ctx).silent;
const isOff = (ctx, t) => !ctx.store.get(tracksAt(ctx), Tn(t, 'Switch'));

// the unit's GM defaults, as GM System On and the power-on set the tracks: G01 at 100, centred, bend range 2; track
// 10 G129, its program's own pan, bend range 0, deaf to program changes
function gmTracks() {
	const out = [];
	for (const t of TRACKS)
		out.push(t === 9 ? 228 : 100, 127, 0, 0, t === 9 ? 15 : 5, 127, 0, 127, 1, t === 9 ? 0xfe : 0xff, t);
	return [...out, ...TRACKS.map((t) => (t === 9 ? 0 : 2)), ...TRACKS.map(() => 100)];
}

// a track's program value as a slot: 0-99 bank A, 100 on the ROM bank's (G)
const romOf = (ctx) => Number(Object.keys(ctx.map.json.rom_banks || {})[0]);
const slotOf = (ctx, v) => (v >= 100 ? { bank: romOf(ctx), n: v - 100 } : { bank: 0, n: v });
const valueOf = (ctx, i, k) => (romBank(ctx, i) ? 100 + k : k);
function soundOf(ctx, t) {
	if (isOff(ctx, t))
		return { bank: '', name: 'OFF' };
	const at = slotOf(ctx, ctx.store.get(tracksAt(ctx), Tn(t, 'Program')));
	return { bank: slotName(ctx, at.bank, at.n), name: slotTitle(ctx, 'Program', at.bank, at.n) };
}

// a track's program chosen in the browser of bank A's programs and bank G's, the names read while it is open; a track
// that is off turned on with it
function pickProgram(ctx, t) {
	const S = ctx.store, T = tracksAt(ctx), name = Tn(t, 'Program');
	let update = () => {};
	const banks = () => unitBanks(ctx, 'Program', () => update()).filter((b) => b.i === 0 || b.rom);
	const src = () => ({ id: 'PROGRAMS', label: 'Programs', group: ctx.machine.title, banks: banks() });
	return soundPicker(ctx, null, 'PROGRAMS', { title: `Track ${t + 1}’s program`, channel: () => t,
		load: async (kind, alive, up) => { update = () => { if (alive()) up(); }; cardAgain(ctx); await unitOf(ctx).ask(); if (!silent(ctx)) await readStored(ctx, 'Program', true); update(); return true; },
		catalog: { kinds: ['PROGRAMS'], sources: () => [src()], opensBank: true,
			current: () => { const at = slotOf(ctx, S.get(T, name)), b = banks().find((x) => x.i === at.bank); return b ? { bank: b, k: at.n } : null; },
			offs: () => (b, k) => b.off(k),
			choose: async (kind, b, k) => {
				S.group(() => {
					S.set(T, name, valueOf(ctx, b.i, k));
					if (isOff(ctx, t))
						S.set(T, Tn(t, 'Switch'), 1);
				});
				return true;
			} } });
}

// EDIT: the track's program on PROGRAM, the unit put in PROG mode and the program chosen there
async function editProgram(ctx, t) {
	const U = unitOf(ctx), K = korgOf(ctx), { bank, n } = slotOf(ctx, ctx.store.get(tracksAt(ctx), Tn(t, 'Program')));
	if (ctx.dirty('Program') && !(await platform.confirm(`Drop the edits to the program and edit track ${t + 1}’s?`)))
		return;
	if (!silent(ctx)) {
		await U.setMode(2);
		await U.chooseInTurn(ctx.store.records.find((x) => x.name === 'Program'), n, bank);
	}
	K.number.Program = { bank, n };
	ctx.loaded('Program');
	ctx.goto('PROGRAM', 'Program');
}

// the tracks as parts.js lays them out
function tracksOf(ctx) {
	const S = ctx.store, st = ctx.state, T = tracksAt(ctx), { G, T: TG, V } = tkit(ctx);
	const sl = (t, w, pri, x) => ({ t, w, pri, cell: (r) => slider(S, T, Tn(r.n, x)) });
	return {
		S, parts: TRACKS, at: () => T, C: ctx.channels, chan: (t) => ctx.channels.at(0, t), word: 'Track',
		info: (t) => { const o = soundOf(ctx, t); return { n: String(t + 1), ch: `CH ${t + 1}`, bank: o.bank, name: o.name, rhythm: false, used: !isOff(ctx, t) }; },
		watch: (t) => (cb) => { watchStore(S, T, (q) => !q || q.name.startsWith(Tn(t, '')))(cb); storedRead.on(cb); },
		pick: (t) => { st.part = t; pickProgram(ctx, t); },
		edit: (t) => editProgram(ctx, t), canEdit: (t) => !isOff(ctx, t), soundWord: 'program',
		set: { pos: '', name: 'Multi' },
		tops: [['Multi', MULTI], ['Tracks', 'TRACKS']],
		listTab: 'Multi',
		cols: (H) => [{ t: 'On', w: 44, cell: (r) => toggle(S, T, Tn(r.n, 'Switch'), { label: '' }) }, H.sound,
			sl('Level', 120, 0, 'Level'), sl('Pan', 100, 0, 'Pan'), sl('Transpose', 76, 2, 'Transpose'), sl('Detune', 76, 3, 'Detune'), H.meter],
		// an open row: its bend range and whether it takes program changes
		body: (t) => ({ TRACK: () => [partBoxes(ctx, MULTI, G('Pitch', V(T, Tn(t, 'Bend Range'), 'Bend range')), G('Receive', TG(T, Tn(t, 'Program Change Filter'), 'Program')))] }),
	};
}

// MIXER: a strip a track, its level as a fader, its pan, its notes
function mixer(ctx) {
	const S = ctx.store, st = ctx.state, T = tracksAt(ctx), D = tracksOf(ctx);
	return [mixerBox(D.parts.map((t) => {
		const i = D.info(t), ch = ctx.channels.at(0, t);
		const name = live(D.watch(t), () => { const o = D.info(t); return stripSound('Click to choose the track’s program', (e) => { e.stopPropagation(); D.pick(t, e); }, o.bank, o.name || '—'); });
		return mixStrip({ sel: st.part === t, idle: !i.used, head: `TRACK ${t + 1}`, onclick: () => { if (st.part !== t) { st.part = t; ctx.render(); } } }, name,
			h('div', { class: 'opt dim' }, `Channel ${t + 1}`),
			h('div', { class: 'opt' }, select(S, T, Tn(t, 'Pan'), { label: '', w: 60 })),
			levelAlone(S, T, Tn(t, 'Level'), 'Level', ctx.channels, ch),
			stripButtons({ label: 'TRACK', title: 'TRACKS, this track’s row open', run: () => openPart(ctx, MULTI, t, 'Tracks', D) },
				D.canEdit(t) ? { label: 'EDIT', title: 'Edit the track’s program', run: () => D.edit(t) } : null));
	}))];
}

// EFFECTS: the tracks by where their pans send them, into MULTI's effects
function multiEffects(ctx) {
	const S = ctx.store, T = tracksAt(ctx);
	const parts = TRACKS.filter((t) => !isOff(ctx, t)).map((t) => ({ p: t, label: String(t + 1), name: soundOf(ctx, t).name, pan: S.text(T, Tn(t, 'Pan')) }));
	return { at: setupAt(ctx), where: 'Multi', also: T, sources: { kind: 'tracks', parts, open: (t) => { ctx.state.part = t; ctx.goto(MULTI, 'Mixer'); } } };
}

// an effect's type picker, as COMBINATION's
const typePicker = (ctx, at, e, label, w) => {
	nameTypes(ctx);
	const p = ctx.store.param(at, `Effect ${e} Type`);
	return { node: select(ctx.store, at, p, { label, w, ...(typeAt(ctx, p.min) ? { open: korgTypeBrowser(ctx, at, e) } : {}) }), cols: Math.ceil((w + 8) / COLUMN), h: 50 };
};

// GM RESET: GM System On, every track at the unit's GM defaults (the effects are kept)
function gmReset(ctx) {
	ctx.midi.send([0xf0, 0x7e, 0x7f, 0x09, 0x01, 0xf7]);
	ctx.status(`GM System On sent: the ${ctx.machine.title}’s tracks at their GM defaults.`);
	if (!emulated(ctx))
		ctx.store.apply(tracksAt(ctx).base, gmTracks(), false);
}

// MULTI's own: what the unit keeps of it (the effects' types and placement) and what is not set here
function multiOwn(ctx, D) {
	const S = ctx.store, C = setupAt(ctx), { W, G } = tkit(ctx);
	const fx = { id: 'EFFECTS', title: 'EFFECTS', tag: () => S.text(C, 'Effect Placement'), watch: watchStore(S, C, (q) => !q || q.name === 'Effect Placement'),
		forms: [{ lines: [[G('Effects', typePicker(ctx, C, 1, 'Effect 1', 190), typePicker(ctx, C, 2, 'Effect 2', 190), W(C, 'Effect Placement', 'Placement'))]] }] };
	const note = h('div', { class: 'opt dim', style: { whiteSpace: 'normal' } }, emulated(ctx) ? 'Track n on channel n. Kept: the effects alone.' : 'Track n on channel n. The unit sends no tracks: as last set.');
	return setTab(ctx, MULTI, D, { key: `multiown:${ctx.machine.id}`, shown: 'Multi', title: MULTI,
		tools: [{ label: 'GM RESET', title: 'GM System On: every track at the unit’s GM defaults', run: () => gmReset(ctx) }],
		name: { node: note, cols: 4, h: 50 }, sections: [fx] });
}

// the tracks followed on the emulated unit while the tab is shown: its memory read a few times a second, what a song or
// its panel changed taken, unless an edit of the editor's is on its way
function follow(ctx) {
	const K = korgOf(ctx);
	if (K.following || !emulated(ctx))
		return;
	K.following = true;
	const tick = async () => {
		const S = ctx.store, U = unitOf(ctx), r = tracksRec(ctx);
		if (ctx.state.mode !== MULTI || !emulated(ctx)) {
			K.following = false;
			return;
		}
		if (!U.changes.size && !S.held && S.memory) {
			const got = await S.memory(r), now = S.bytesOf(r);
			if (got && !U.changes.size && got.some((b, i) => b !== now[i]))
				S.apply(r.at.base, got, false);
		}
		platform.timer(tick, 300);
	};
	tick();
}

const sub = (ctx) => (SUBS.includes(ctx.state.sub[MULTI]) ? ctx.state.sub[MULTI] : 'Multi');
export const korgMultiPage = {
	nav: null,
	first: 'Multi',
	navOf: () => [[MULTI, SUBS]],
	over: () => [['Mixer', 'MIXER'], ['Effects', 'EFFECTS']],
	title: () => 'Multi',
	where: (ctx) => `The ${ctx.machine.title}’s MULTI mode`,
	// (the tracks from the emulated unit's memory; over MIDI the GM defaults until the editor sets them)
	reads: (ctx) => (silent(ctx) ? [] : [setupAt(ctx), ...(emulated(ctx) ? [tracksAt(ctx)] : [])]),
	// the keyboard's channel on Auto: the chosen track's
	channel: (ctx) => Math.min(ctx.state.part || 0, 15),
	bar(ctx) {
		const S = ctx.store;
		return {
			pos: 'MULTI', posTitle: 'The unit’s MULTI mode', pick: null, dirty: false,
			undo: { can: S.canUndo(), run: () => S.undo() },
			redo: { can: S.canRedo(), run: () => S.redo() },
			read: { label: 'READ', title: emulated(ctx) ? 'Read the tracks and the effects again' : 'Read the effects again: the unit sends no tracks', can: !silent(ctx), run: async () => {
				await Promise.all([S.read(setupAt(ctx)), emulated(ctx) ? S.read(tracksAt(ctx)) : null]);
				ctx.render(true);
			} },
			write: { label: 'WRITE…', title: 'MULTI keeps its effects as they are set; its tracks are not kept', can: false, run: () => {} },
		};
	},
	frame(ctx, s) {
		if (ctx.state.part == null || ctx.state.part > 15)
			ctx.state.part = 0;
		const D = tracksOf(ctx), tabs = D.tops.map(([x]) => x);
		return { ...partsFrame(ctx, MULTI, tabs.includes(s) || s === 'Mixer' || s === 'Effects' ? s : 'Multi', D, { parts: 'Tracks' }), tree: null };
	},
	build(ctx) {
		const S = ctx.store, T = tracksAt(ctx), s = sub(ctx);
		// (the program names at once from the emulated unit's memory; the tracks the GM defaults where nothing told them)
		storedDirect(ctx, 'Program');
		if (!S.leaf(T).known && !emulated(ctx))
			S.apply(T.base, gmTracks(), true);
		follow(ctx);
		S.bind(T, (q) => { if (q && / Switch$/.test(q.name)) platform.timer(() => ctx.render(false), 0); });
		const D = tracksOf(ctx);
		if (s === 'Tracks')
			return partList(ctx, MULTI, D);
		if (s === 'Mixer')
			return mixer(ctx);
		if (s === 'Effects')
			return korgEffectsPage(ctx, multiEffects(ctx));
		return multiOwn(ctx, D);
	},
	views: (ctx) => (sub(ctx) === 'Tracks' ? partsViews(ctx, MULTI, tracksOf(ctx)) : sub(ctx) === 'Effects' ? korgEffectsViews(ctx, multiEffects(ctx)) : []),
};
