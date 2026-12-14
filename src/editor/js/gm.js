// General MIDI mode: the unit's GM modes, the universal messages every GM2 module takes (the master volume, the
// global reverb and chorus), and on the XV machines the GS editor (gs.js) over the GS map their manual prints (model
// ID 42H): the system, the effects and each part.

import { h } from './ui.js';
import { slider } from './strips.js';
import { ownPage } from './tonepage.js';
import { sliderRows } from './tonekit.js';
import { gsPages, gsFrame, gmParts, gsParts } from './gs.js';
import { scEffectsViews } from './fx_sc.js';
import { item as fxItem, group as fxGroup } from './fx_synth.js';
import { partsFrame, partList, partsViews } from './parts.js';

// the sound modes that are GM ones, as the unit's own system parameter names them (none where the mode is no
// parameter: a Studio Canvas's are its family's)
function gmModes(ctx) {
	if (!ctx.N.soundMode)
		return [];
	const p = ctx.map.param(ctx.sys.id, ctx.N.soundMode);
	return p.fmt.labels.map((l, i) => ({ label: l, v: p.min + i })).filter((m) => /^G[MS]/.test(m.label));
}

// The universal messages every GM2 module takes, as a store of the controls' kind (store.js's param, get, set, text,
// bind): the master volume and the global reverb and chorus, sent as they are set and not read back, kept while the
// editor runs (state.gm2)
const GM2_REVERB = { 0: 'Small Room', 1: 'Medium Room', 2: 'Large Room', 3: 'Medium Hall', 4: 'Large Hall', 8: 'Plate' };
const GM2_CHORUS = ['Chorus 1', 'Chorus 2', 'Chorus 3', 'Chorus 4', 'FB Chorus', 'Flanger'];
const GM2 = {
	'Master Volume': { rest: 127, send: (m, v) => m.masterVolume(v) },
	'Reverb Type': { rest: 4, max: 8, labels: Array.from({ length: 9 }, (_, v) => GM2_REVERB[v] || ''), gap: (v) => !GM2_REVERB[v], send: (m, v) => m.gm2Global(1, 0, v) },
	'Reverb Time': { rest: 64, send: (m, v) => m.gm2Global(1, 1, v) },
	'Chorus Type': { rest: 2, max: 5, labels: GM2_CHORUS, send: (m, v) => m.gm2Global(2, 0, v) },
	'Chorus Mod Rate': { rest: 3, send: (m, v) => m.gm2Global(2, 1, v) },
	'Chorus Mod Depth': { rest: 19, send: (m, v) => m.gm2Global(2, 2, v) },
	'Chorus Feedback': { rest: 8, send: (m, v) => m.gm2Global(2, 3, v) },
	'Chorus Send To Reverb': { rest: 0, send: (m, v) => m.gm2Global(2, 4, v) },
};
// what a type sets on the unit, which it does not send back: the reverb's time, the chorus's rate, depth, feedback
// and send to the reverb
const GM2_TYPES = {
	'Reverb Type': { names: ['Reverb Time'], values: { 0: [44], 1: [50], 2: [56], 3: [64], 4: [64], 8: [50] } },
	'Chorus Type': { names: ['Chorus Mod Rate', 'Chorus Mod Depth', 'Chorus Feedback', 'Chorus Send To Reverb'],
		values: [[3, 5, 0, 0], [9, 19, 5, 0], [3, 19, 8, 0], [9, 16, 16, 0], [2, 24, 64, 0], [1, 5, 112, 0]] },
};
for (const [name, q] of Object.entries(GM2))
	Object.assign(q, { name, min: 0, max: q.max || 127, offset: 0, size: 1,
		fmt: { text: (v) => (q.labels ? q.labels[v] || `${v}` : `${v}`), labels: q.labels, gap: q.gap } });
const GM2_AT = { id: 'gm2', base: 'gm2' };
function gm2Store(ctx) {
	const st = ctx.state, v = st.gm2 || (st.gm2 = Object.fromEntries(Object.entries(GM2).map(([n, q]) => [n, q.rest])));
	const binds = st.gm2Binds || (st.gm2Binds = new Set());
	const param = (at, name) => (typeof name === 'object' ? name : GM2[name]);
	return { param, get: (at, name) => v[param(at, name).name], text: (at, name) => { const p = param(at, name); return p.fmt.text(v[p.name]); },
		set(at, name, x) {
			const p = param(at, name);
			x = Math.max(p.min, Math.min(p.max, Math.round(x)));
			if (v[p.name] === x)
				return;
			v[p.name] = x;
			p.send(ctx.midi, x);
			binds.forEach((f) => f(p));
			const t = GM2_TYPES[p.name], to = t && t.values[x];
			if (to)
				t.names.forEach((n, i) => { v[n] = to[i]; binds.forEach((f) => f(GM2[n])); });
		},
		bind: (at, fn) => binds.add(fn), begin() {}, end() {}, group: (f) => f() };
}

// The GM2 reverb and chorus as groups of EFFECTS' REVERB and CHORUS panels (fx_sc.js), sent and not read back
function gm2Groups(ctx) {
	const U = gm2Store(ctx), it = (n, label, o) => fxItem(U, GM2_AT, n, label, o);
	return { rev: [fxGroup('GM2 reverb', [it('Reverb Type', 'Type'), it('Reverb Time', 'Time', { knob: true })])],
		cho: [fxGroup('GM2 chorus', [it('Chorus Type', 'Type'), it('Chorus Mod Rate', 'Rate', { knob: true }), it('Chorus Mod Depth', 'Depth', { knob: true }),
			it('Chorus Feedback', 'Feedback', { knob: true }), it('Chorus Send To Reverb', 'To reverb', { knob: true })])] };
}

// The mode page as an own page of sections (tonepage.js): MODE (the unit's GM modes, the resets), MASTER and the GS
// system's master values where the unit has a GS map, as sliders, in one row; under them the parts' rows, as PARTS
// has them.  The GM2 reverb and chorus are EFFECTS' (gm2Groups).  The GM2 values the editor sends
// and does not read back.
const item = (node, cols, hh) => ({ node, cols, h: hh });
// buttons side by side, each [label, attributes], on the columns their labels take
const buttons = (bs) => item(h('div', { class: 'grid mid' }, bs.map(([l, o]) => h('button', o, l))), Math.max(1, Math.ceil(bs.reduce((a, [l]) => a + l.length * 8 + 36, 0) / 68)), 30);
const PAGES = {
	Mode: (ctx) => {
		const S = ctx.store, G = ctx.gs, F = ctx.machine.family;
		const mode = ctx.N.soundMode ? S.get(ctx.sys, ctx.N.soundMode) : null;
		const U = gm2Store(ctx);
		const sent = (what, kind) => () => { ctx.status(`${what} sent.`); ctx.unitReset(); ctx.modeSent(kind); };
		const button = (label, o) => [label, o];
		// a family's own modes, each set by its message, the editor following the unit after it (a Studio Canvas's)
		const modes = F.gmModes
			? [[{ title: 'Mode', items: [buttons(F.gmModes(ctx).map((m) => button(m.label, { class: m.on ? 'on' : '', title: 'Set by its reset message: every part to the mode’s sounds',
				onclick: () => { m.send(); ctx.status(`${m.label} mode set.`); ctx.unitReset(); ctx.modeSent(m.kind); } })))] }]]
			: [[{ title: 'Sound mode', items: [buttons(gmModes(ctx).map((m) => button(m.label, { class: mode === m.v ? 'on' : '', title: 'The unit’s sound mode',
				onclick: () => { S.set(ctx.sys, ctx.N.soundMode, m.v); S.flush(); ctx.render(); } })))] },
			{ title: 'Reset: every part to the mode’s sounds', items: [buttons([
				button('GM SYSTEM ON', { onclick: () => { ctx.midi.gmOn(1); sent('GM System On', 'gm1')(); } }),
				button('GM2 SYSTEM ON', { onclick: () => { ctx.midi.gmOn(2); sent('GM2 System On', 'gm2')(); } }),
				G ? button('GS RESET', { onclick: () => { G.store.set(G.system, 'Mode Set', 0, false, true); G.store.flush(); sent('GS Reset', 'gs')(); } }) : null].filter(Boolean))] }]];
		const gsM = G ? G.map.block(G.system.id).params.filter((p) => /^Master/.test(p.name)) : [];
		const gs = G ? { title: 'Master', items: [sliderRows(Math.min(2, gsM.length), gsM.map((p) => [p.name.replace(/^Master /, ''), slider(G.store, G.system, p.name)]))] } : null;
		const sec = (id, title, tag, lines) => ({ id, title, tag, forms: [{ lines }] });
		const own = sec('MODE', 'MODE', null, modes);
		const gsSys = gs ? sec('GS', 'GS SYSTEM', 'not read back', [[gs]]) : null;
		const master = sec('MASTER', 'MASTER', 'not read back', [[{ title: 'Master', items: [sliderRows(1, [['Volume', slider(U, GM2_AT, 'Master Volume')]])] }]]);
		return [ownPage({ key: `gmown:${ctx.machine.id}`, shown: 'gm', top: true, rows: [[own, master, gsSys].filter(Boolean)],
			narrow: [[own], [master, gsSys].filter(Boolean)], again: () => ctx.render(false) }),
		...(G ? gsPages.Parts(ctx, G) : partList(ctx, ctx.state.mode, gmParts(ctx)))];
	},
};

export const gmPage = {
	nav: null,
	navOf(ctx) { return [['GENERAL MIDI', ctx.gs ? ['Mode', 'Parts', 'Tone', 'MIDI', 'Splits', 'Mixer', 'Effects'] : ['Mode', 'Parts', 'Mixer']]]; },
	first: 'Mode',
	// in the frame as a performance: the GS map's parts where the unit has one, else the MIDI channels as parts; the
	// mixer, and a GS map's effects, over them
	over: (ctx) => (ctx.gs ? [['Mixer', 'MIXER'], ['Effects', 'EFFECTS']] : [['Mixer', 'MIXER']]),
	frame(ctx, sub) {
		const set = { pos: '', name: this.title(ctx) };
		if (!ctx.gs)
			return partsFrame(ctx, ctx.state.mode, sub, gmParts(ctx, { set, tops: [['Mode', 'GM'], ['Parts', 'PARTS']] }));
		return gsFrame(ctx, ctx.gs, sub, { set, tops: [['Mode', 'GM'], ['Parts', 'PARTS'], ['Tone', 'TONE'], ['MIDI', 'MIDI'], ['Splits', 'SPLITS']] });
	},
	build(ctx) {
		const sub = ctx.state.sub.GM || 'Mode';
		if (!ctx.gs && sub === 'Parts')
			return partList(ctx, ctx.state.mode, gmParts(ctx));
		if (sub === 'Mode' || !gsPages[sub] || !ctx.gs && sub !== 'Mixer')
			return PAGES.Mode(ctx);
		return gsPages[sub](ctx, ctx.gs, sub === 'Effects' ? gm2Groups(ctx) : undefined);
	},
	// a unit in a GM mode answers no requests: the system is what the editor last set or read
	reads() { return []; },
	// EFFECTS with each of its blocks chosen, for the page tours
	views: (ctx) => ((ctx.state.sub.GM || 'Mode') === 'Effects' && ctx.gs ? scEffectsViews(ctx, ctx.gs)
		: ctx.state.sub.GM === 'Parts' && ctx.gs ? partsViews(ctx, ctx.state.mode, gsParts(ctx, ctx.gs)) : []),
	title(ctx) {
		const F = ctx.machine.family;
		if (F.gmModes) {
			const m = F.gmModes(ctx).find((x) => x.on);
			return m ? `${m.label} mode` : 'General MIDI';
		}
		const m = gmModes(ctx).find((x) => x.v === ctx.store.get(ctx.sys, ctx.N.soundMode));
		return m ? `${m.label} mode` : 'General MIDI';
	},
};
