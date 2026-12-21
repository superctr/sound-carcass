// The unit's own system settings, the firmware's rather than the emulator's: sent over MIDI as any edit is, and
// kept in the unit's battery memory.  An own page of sections (tonepage.js ownPage), the same on every machine:
// MASTER, SYSTEM CONTROLS, MIDI, KEYBOARD, PEDALS, PREVIEW, SCALE TUNE, SYSTEM EQ, each with what the unit has of
// it (none the unit takes no notice of); whatever else the system holds under OTHER, so that none is left out.  The XVs' names,
// then the JV-1080's.

import { h, select, num, toggle, live, watchStore } from './ui.js';
import { word } from './words.js';
import { slider } from './strips.js';
import { roomOf } from './fxpage.js';
import { ownPage, groupsW, barW } from './tonepage.js';
import { kit, sliderRows, colsOf } from './tonekit.js';

// the system's settings shown elsewhere: the mode and what each mode plays
const ELSEWHERE = /^(Sound Mode|Panel mode|Performance number|Patch mode patch|.*Bank Select|.*Program Number)/;
const NOTES = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B'];
const view = { scale: 0 };

const present = (ctx, at, n) => ctx.map.has(at.id, n) && !ctx.store.param(at, n).absent;
const entries = (ctx) => ctx.map.block(ctx.map.system().id).entries || [];
const childOf = (ctx, name) => (entries(ctx).some((e) => e.name === name) ? ctx.map.child(ctx.map.system(), name) : null);

// the scale tunes, each twelve notes' names where they are: the patch mode's (the XVs' part 1, the JV-1080's own)
// and each part's, a block each; the JV-880's all in System Common
function scales(ctx) {
	const out = [];
	const notes = (at) => ctx.map.block(at.id).params.map((p) => p.name).filter((n) => /Scale Tune for /i.test(n));
	const jvPatch = childOf(ctx, 'Patch Mode Scale Tune');
	for (const e of entries(ctx)) {
		const m = /^(?:System Part \(Part (\d+)\)|Part (\d+) Scale Tune)$/.exec(e.name);
		if (m) {
			const at = ctx.map.child(ctx.map.system(), e.name);
			out.push({ label: m[1] || m[2], at, names: notes(at) });
		}
	}
	if (jvPatch)
		out.unshift({ label: 'PATCH', at: jvPatch, names: notes(jvPatch) });
	// the patch mode's in the system's own block (the Fantom's; its parts' are on their performances' and multitimbres')
	else if (!out.length && notes(ctx.common).length === 12)
		out.push({ label: 'PATCH', at: ctx.common, names: notes(ctx.common) });
	if (!out.length) {
		const inline = (who) => NOTES.map((n) => `Scale tune ${who} ${n}`).filter((n) => present(ctx, ctx.common, n));
		for (const who of ['patch', ...Array.from({ length: 16 }, (_, i) => `part ${i + 1}`)])
			if (inline(who).length === 12)
				out.push({ label: who === 'patch' ? 'PATCH' : who.slice(5), at: ctx.common, names: inline(who) });
	}
	return out;
}

export function systemReads(ctx) {
	// (a machine whose system lies elsewhere says what it reads)
	if (ctx.machine.systemReads)
		return ctx.machine.systemReads(ctx);
	const s = scales(ctx);
	return [...new Set([ctx.sys, ctx.common]), childOf(ctx, 'System EQ'), childOf(ctx, 'System Controller'),
		s.length ? s[Math.min(view.scale, s.length - 1)].at : null].filter(Boolean);
}

// a table of like rows: heads over its columns (none: no heads), each row its name at the left and its cells; widths
// the columns' in pixels, the name's first; corner what stands over the names (a switch of the whole table)
export function table(title, heads, rows, widths, corner = null) {
	const all = rows.filter((r) => r && r.slice(1).some(Boolean));
	if (!all.length)
		return null;
	// (the columns no row has a cell in left out)
	const keep = widths.map((_, c) => c === 0 || all.some((r) => r[c]));
	const rs = all.map((r) => r.filter((_, c) => keep[c]));
	widths = widths.filter((_, c) => keep[c]);
	heads = heads && heads.filter((_, c) => keep[c + 1]);
	const w = widths.reduce((a, x) => a + x, 0) + 8 * (widths.length - 1);
	return { title, cols: colsOf(w), h: (heads ? (corner ? 26 : 18) : 0) + 26 * rs.length, node: h('div', { class: 'assigns systab', style: { gridTemplateColumns: widths.map((x) => `${x}px`).join(' ') } },
		heads ? [corner || h('span'), heads.map((x) => h('label', {}, x))] : null,
		rs.map(([name, ...cells]) => [h('i', {}, name), cells.map((c) => c || h('span'))])) };
}

export function systemPage(ctx) {
	const S = ctx.store, k = kit(ctx), used = new Set();
	const eqAt = childOf(ctx, 'System EQ'), kbAt = childOf(ctx, 'System Controller');
	// the leaves the system's values are on: its own block, the setup's where it is apart (the Fantom's), its keyboard's
	const leaves = [...new Set([ctx.common, ctx.sys, kbAt].filter(Boolean))];
	const find = (ns) => {
		for (const n of [ns].flat())
			for (const a of leaves)
				if (k.has(a, n)) {
					used.add(n);
					return [a, n];
				}
		return null;
	};
	const by = (f) => (ns, ...r) => { const x = find(ns); return x ? f(x[0], x[1], ...r) : null; };
	const K = by(k.K), T = by(k.T), W = by(k.W), L = by(k.L), V = by(k.V), A = by(k.A), { G, SW, lines } = k;
	const sel = (ns, w) => { const x = find(ns); return x ? select(S, x[0], x[1], { label: '', w }) : null; };
	const box = (ns) => { const x = find(ns); return x ? num(S, x[0], x[1], { label: '', w: 44 }) : null; };
	const sw = (ns) => { const x = find(ns); return x ? toggle(S, x[0], x[1], { label: '' }) : null; };
	const sec = (id, title, forms, o = {}) => (forms[0].lines.length ? { id, title, forms, ...o } : null);
	const all = (...ls) => [{ lines: lines(...ls) }];
	// switches one above another, two columns of them where there are more than four
	const switches = (title, ts) => {
		const its = ts.filter(Boolean);
		if (its.length <= 4)
			return G(title, SW(...its));
		const half = Math.ceil(its.length / 2), a = SW(...its.slice(0, half)), b = SW(...its.slice(half));
		return G(title, { node: h('div', { class: 'swcols' }, a.node, b.node), cols: 4, h: a.h });
	};

	// MASTER: the unit's master values as sliders, how it runs, its effects' switches
	const sliders = [['Tune', ['Master Tune', 'Master tune']], ['Key shift', 'Master Key Shift'], ['Level', 'Master Level'],
		['Attenuation', 'Master Attenuation'], ['Tempo', ['System Tempo', 'System tempo']]].map(([l, ns]) => {
		const x = find(ns);
		return x ? [l, slider(S, x[0], x[1])] : null;
	}).filter(Boolean);
	const master = G('Master', sliders.length ? sliderRows(1, sliders) : null);
	const unit = G('Unit', A(['System Clock Source', 'Clock source'], 'Clock'), A(['Parallel', 'Mix/Parallel', 'Output mode'], 'Outputs'),
		T(['Patch Remain', 'Patch remain'], 'Patch remain'), A(['Rhythm edit key', 'Rhythm edit source'], 'Rhythm edit'), A('Rhythm output', 'Rhythm output'),
		A('Power up mode', 'Power up'));
	const fx = switches('Effects', [T(['MFX Switch', 'EFX switch', 'MFX Sw'], ctx.machine.fxName || 'MFX'), T(['Chorus Switch', 'Chorus switch', 'Chorus Sw'], 'Chorus'),
		T(['Reverb Switch', 'Reverb switch', 'Reverb Sw'], 'Reverb'), T('Delay switch', 'Delay'), T('Group A switch', 'Group A')]);
	const mixEq = G('Mix-out EQ', L('Mix-out EQ low', 'Low', 70), L('Mix-out EQ mid', 'Mid', 70), L('Mix-out EQ high', 'High', 70));
	const display = G('Display', A('LCD contrast', 'Contrast'), A('Character style', 'Characters'));
	const MASTER = sec('MASTER', 'MASTER', all([master, unit, fx], [mixEq, display]));

	// SYSTEM CONTROLS: the sources a patch's SYS controls take, the JVs' other control sources, the JD-990's peak holds
	const sys = table('Sources', null, (ctx.machine.systemControls || []).map((n, i) => [`SYS${i + 1}`, sel(n, 150)]), [36, 150]);
	const other = G('Controls', L('Tap control source', 'Tap', 96), L('Hold control source', 'Hold', 96), L('Peak control source', 'Peak', 96),
		W('Volume control source', 'Volume'), W('Aftertouch source', 'Aftertouch'));
	const peak = switches('Peak hold', [T('Peak hold:Tone control source 1', 'Tone 1'), T('Peak hold:Tone control source 2', 'Tone 2'),
		T('Peak hold:Effects control source 1', 'Effects 1'), T('Peak hold:Effects control source 2', 'Effects 2')]);
	const CONTROLS = sec('CONTROLS', 'SYSTEM CONTROLS', all([sys, other, peak]));

	// MIDI: the channels the unit listens and is controlled on, what it receives, what its keyboard sends
	const channels = table('Channels', null, [['Performance', sel(['Performance Control Channel', 'Control channel'], 72)],
		['Multitimbre', sel('Multitimbre Control Channel', 72)], ['Patch', sel(['Patch Receive Channel', 'Patch receive channel'], 72)],
		['Rhythm', sel('Rhythm receive channel', 72)], ['Control', sel('Control Channel', 72)]], [80, 72]);
	const receives = leaves.flatMap((a) => ctx.map.block(a.id).params.filter((p) => /^Receive /i.test(p.name)).map((p) => p.name));
	const receive = switches('Receive', receives.map((n) => T(n, n.replace(/^Receive (.)/i, (_, c) => c.toUpperCase()))));
	const transmit = G('Transmit', A(['Patch Transmit Channel', 'Patch transmit channel'], 'Channel'), T(['Transmit Program Change', 'Transmit program change'], 'Program change'),
		T(['Transmit Bank Select', 'Transmit bank select'], 'Bank select'));
	const MIDI = sec('MIDI', 'MIDI', all([channels, receive, transmit]));

	// KEYBOARD: its transpose, velocity and sensitivities, the D Beam's
	const transpose = G('Transpose', T('Transpose switch', 'Switch'), A(['Transpose Value', 'Transpose value'], 'Value'), A(['Octave Shift', 'Octave shift'], 'Octave'));
	const keys = G('Keyboard', V(['Keyboard Velocity', 'Keyboard velocity'], 'Velocity'), A(['Keyboard Sens', 'Keyboard sens'], 'Sens'),
		V(['Aftertouch Sens', 'Aftertouch sens'], 'Aftertouch'), A('Beam Sens', 'D Beam'), L('Panic Key', 'Panic key', 72));
	const KEYBOARD = sec('KEYBOARD', 'KEYBOARD', all([transpose, keys]));

	// PEDALS: a row each pedal and controller: what it is assigned, where it goes, its polarity
	const pedal = (name, lead) => [name, sel([`${lead} assign`, `${lead} Assign`], 120), sel([`${lead} output mode`], 92),
		sel([`${lead} polarity`, `${lead} Polarity`], 92)];
	const pedals = table('Pedals', ['Assign', 'Output', 'Polarity'], [...[1, 2, 3, 4].map((i) => pedal(`Pedal ${i}`, `Pedal ${i}`)),
		pedal('C1', 'C1'), pedal('C2', 'C2'), ['Hold', null, sel('Hold pedal output mode', 92), sel(['Hold pedal polarity', 'Hold Pedal Polarity'], 92)]], [56, 120, 92, 92]);
	const hold = G('Hold', T('Continuous Hold Pedal', 'Continuous'));
	const PEDALS = sec('PEDALS', 'PEDALS', all([pedals, hold]));

	// SCALE TUNE: the scale chosen on its tabs (the patch mode's or a part's; on the XVs part 1's is the patch mode's),
	// its twelve notes' offsets as upright faders
	const sc = scales(ctx);
	let SCALE = null;
	if (sc.length) {
		const i = Math.min(view.scale, sc.length - 1), cur = sc[i];
		sc.forEach((x) => x.names.forEach((n) => used.add(n)));
		const notes = { title: 'Notes', cols: 6, h: 120, node: h('div', { class: 'palfads sysfads' },
			cur.names.map((n, j) => h('div', { class: 'fbox' }, slider(S, cur.at, n, { upright: true, nowheel: true, tag: NOTES[j] })))) };
		const tabs = sc.length > 1 ? { names: sc.map((x) => x.label), at: i, show: (j) => { view.scale = j; ctx.render(true); } } : null;
		SCALE = sec('SCALE', 'SCALE TUNE', all([G('Scale', T(['Scale Tune Switch', 'Scale tune switch'], 'On')), notes]),
			{ tag: sc[0].label !== 'PATCH' && !i ? 'patch mode' : null, tabs,
				tools: [{ label: 'EQUAL', title: 'Every note of the scale to zero', run: () => S.group(() => cur.names.forEach((n) => S.set(cur.at, n, 64))) }] });
	}

	// PREVIEW: the PREVIEW key's one note or chord of four, each its key and velocity
	const pmode = G('Mode', W(['Preview sound mode', 'Preview mode'], 'Mode'));
	const pnotes = table('Notes', ['Key', 'Velocity'], [1, 2, 3, 4].map((i) => [String(i), box([`Preview key set ${i}`, `Preview note number ${i}`]),
		box([`Preview velocity set ${i}`, `Preview velocity ${i}`])]), [14, 48, 48]);
	const PREVIEW = sec('PREVIEW', 'PREVIEW', all([pmode, pnotes]));

	// SYSTEM EQ: a low and a high shelf for each side of each output (EQ1 and EQ2 are OUTPUT A's left and right, on to
	// EQ7 and EQ8 for D's)
	let EQ = null;
	if (eqAt) {
		const outs = [0, 1, 2, 3].filter((o) => present(ctx, eqAt, `EQ${2 * o + 2} Low Gain`));
		const sides = outs.flatMap((o) => [[o, 'L', 2 * o + 1], [o, 'R', 2 * o + 2]]);
		const row = (name, what, f) => [name, ...sides.map(([, , e]) => f(`EQ${e} ${what}`))];
		const freq = (x) => select(S, eqAt, x, { label: '', w: 64 }), gain = (x) => num(S, eqAt, x, { label: '', w: 44 });
		const eqs = table('EQ', sides.map(([o, lr]) => `${'ABCD'[o]} ${lr}`), [row('Low', 'Low Frequency', freq), row('Gain', 'Low Gain', gain),
			row('High', 'High Frequency', freq), row('Gain', 'High Gain', gain)], [40, ...sides.map(() => 64)],
			present(ctx, eqAt, 'EQ Switch') ? toggle(S, eqAt, 'EQ Switch', { label: '' }) : null);
		EQ = sec('EQ', 'SYSTEM EQ', all([eqs]));
	}

	// OTHER: what else the system holds, by the unit's own short names where the map gives them
	const rest = leaves.flatMap((a) => ctx.map.block(a.id).params.filter((p) => !used.has(p.name) && !ELSEWHERE.test(p.name) && k.has(a, p.name)).map((p) => [a, p]));
	const restGroups = [];
	for (let i = 0; i < rest.length; i += 6)
		restGroups.push(G('', ...rest.slice(i, i + 6).map(([a, p]) => k.A(a, p.name, p.short || p.name))));
	const OTHER = sec('OTHER', 'OTHER', [{ lines: lines(...restGroups.map((g) => [g])) }]);

	return systemOwn(ctx, [MASTER, CONTROLS, MIDI, KEYBOARD, PEDALS, PREVIEW, SCALE, EQ, OTHER]);
}

// A system page of sections (as ownPage takes them) side by side, in the order given, while the pane's width holds
// them: each in the first row with room for it, a row's sections as tall as the row and ending flush
export function systemOwn(ctx, secs) {
	const key = `system:${ctx.machine.id}`, W = roomOf(key).w, rows = [];
	for (const x of secs.filter(Boolean)) {
		const w = Math.max(groupsW(x.forms[0]), barW(x)) + 2;
		const r = rows.find((y) => y.w + 12 + w <= W);
		if (r) {
			r.xs.push(x);
			r.w += 12 + w;
		} else
			rows.push({ xs: [x], w });
	}
	return [ownPage({ key, shown: 'system', top: true, flush: true, rows: rows.map((r) => r.xs),
		narrow: rows.flatMap((r) => r.xs.map((x) => [x])), again: () => ctx.render(false) })];
}

// A section of a system page: its title, a few words of what it is set to (tag), its groups on one line (none: null)
export const sysSection = (title, tag, ...groups) => { const gs = groups.filter(Boolean); return gs.length ? { id: title, title, tag, forms: [{ lines: [gs] }] } : null; };
// a group of a section, its items those given
export const sysGroup = (title, ...items) => { const its = items.filter(Boolean); return its.length ? { title, items: its } : null; };
// a control as a group's item, w its width in pixels
export const sized = (node, w) => (node ? { node, cols: colsOf(w), h: 50 } : null);
// a value the editor knows and does not set, as a value box shows it
export const known = (label, text, title = null, w = 44) => sized(h('div', { class: 'ctl' }, h('label', {}, label),
	h('span', { class: 'val', title, style: { minWidth: `${w}px` } }, text == null ? '?' : String(text))), w);

// the system controls as a patch's page shows them, with the way to change them
export function systemControls(ctx) {
	const S = ctx.store, at = ctx.common;
	const names = ctx.machine.systemControls;
	if (!names.every((n) => present(ctx, at, n)))
		return null;
	return h('div', { class: 'section syscontrols' },
		h('b', {}, 'SYSTEM CONTROLS'),
		live(watchStore(S, at), () => h('span', { class: 'grid' }, names.map((n, i) =>
			h('span', {}, h('span', { class: 'hint' }, `System control ${i + 1}: `), word(S.text(at, n)))))),
		h('span', { class: 'hint' }, 'set for the whole unit'),
		h('button', { title: 'The unit’s system settings, on MACHINE', onclick: () => ctx.goto('MACHINE', 'System') }, 'SYSTEM SETTINGS…'));
}
