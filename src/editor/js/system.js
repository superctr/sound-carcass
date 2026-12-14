// The unit's own system settings, the firmware's rather than the emulator's: sent over MIDI as any edit is, and
// kept in the unit's battery memory.  Whatever the system holds is on a page, so that none is left out.  The XVs'
// names, then the JV-1080's.

import { h, section, knob, auto, select, num, live, watchStore } from './ui.js';
import { word } from './words.js';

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
			out.push({ label: `Part ${m[1] || m[2]}`, at, names: notes(at) });
		}
	}
	if (jvPatch)
		out.unshift({ label: 'Patch mode', at: jvPatch, names: notes(jvPatch) });
	// the patch mode's in the system's own block (the Fantom's; its parts' are on their performances' and multitimbres')
	else if (!out.length && notes(ctx.common).length === 12)
		out.push({ label: 'Patch mode', at: ctx.common, names: notes(ctx.common) });
	else if (out.length)
		out.unshift({ label: 'Patch mode (part 1)', at: out[0].at, names: out[0].names });
	if (!out.length) {
		const inline = (who) => NOTES.map((n) => `Scale tune ${who} ${n}`).filter((n) => present(ctx, ctx.common, n));
		for (const who of ['patch', ...Array.from({ length: 16 }, (_, i) => `part ${i + 1}`)])
			if (inline(who).length === 12)
				out.push({ label: who === 'patch' ? 'Patch mode' : `P${who.slice(1)}`, at: ctx.common, names: inline(who) });
	}
	return out;
}

export function systemReads(ctx) {
	const s = scales(ctx);
	return [...new Set([ctx.sys, ctx.common]), childOf(ctx, 'System EQ'), childOf(ctx, 'System Controller'),
		s.length ? s[Math.min(view.scale, s.length - 1)].at : null].filter(Boolean);
}

export function systemPage(ctx) {
	const S = ctx.store, at = ctx.common, used = new Set();
	const take = (names) => {
		const n = [names].flat().find((x) => present(ctx, at, x));
		if (n)
			used.add(n);
		return n;
	};
	const K = (names, label) => { const n = take(names); return n ? knob(S, at, n, { label }) : null; };
	const A = (names, label, o = {}) => { const n = take(names); return n ? auto(S, at, n, { label, ...o }) : null; };
	const L = (names, label) => { const n = take(names); return n ? select(S, at, n, { label }) : null; };
	const row = (...kids) => (kids.flat(3).some(Boolean) ? h('div', { class: 'grid sysrow' }, kids) : null);
	const sec = (title, ...kids) => (kids.flat(3).some(Boolean) ? section(title, null, ...kids) : null);

	const master = sec('MASTER',
		row(K(['Master Tune', 'Master tune'], 'TUNE'), K('Master Key Shift', 'KEY SHIFT'), K('Master Level', 'LEVEL'), K(['System Tempo', 'System tempo'], 'TEMPO')),
		row(A(['System Clock Source', 'Clock source'], 'Clock'), A(['Patch Remain', 'Patch remain'], 'Patch remain'), A(['Mix/Parallel', 'Output mode'], 'Outputs'),
			A('Rhythm edit key', 'Rhythm edit key')),
		row(A(['MFX Switch', 'EFX switch'], ctx.machine.fxName), A(['Chorus Switch', 'Chorus switch'], 'Chorus'), A(['Reverb Switch', 'Reverb switch'], 'Reverb')));

	const sources = [row(ctx.machine.systemControls.map((n, i) => L(n, `System control ${i + 1}`))),
		row(A('Tap control source', 'Tap'), A('Hold control source', 'Hold'), A('Peak control source', 'Peak')),
		row(A('Volume control source', 'Volume'), A('Aftertouch source', 'Aftertouch'))];
	const controls = sources.some(Boolean) ? sec('SYSTEM CONTROLS',
		h('div', { class: 'hint' }, 'The sources a patch’s controls take as System control 1 to ' + `${ctx.machine.systemControls.length}.`), sources) : null;

	const midi = sec('MIDI',
		row(L(['Performance Control Channel', 'Control channel'], 'Performance control channel'), L('Multitimbre Control Channel', 'Multitimbre control channel'),
			L(['Patch Receive Channel', 'Patch receive channel'], 'Patch receive channel')),
		row(ctx.map.block(at.id).params.filter((p) => /^Receive /i.test(p.name)).map((p) => A(p.name, p.name.replace(/^Receive (.)/i, (_, c) => c.toUpperCase())))));

	// a scale: twelve notes' offsets, the patch mode's or a part's, and back to equal temperament
	const sc = scales(ctx);
	let scale = null;
	if (sc.length) {
		const cur = sc[Math.min(view.scale, sc.length - 1)];
		const names = cur.names;
		sc.forEach((x) => x.names.forEach((n) => used.add(n)));
		scale = sec('SCALE TUNE',
			row(A(['Scale Tune Switch', 'Scale tune switch'], 'On'),
				h('div', { class: 'ctl' }, h('label', {}, 'Scale'), h('select', { onchange: (e) => { view.scale = +e.value; ctx.render(true); } },
					sc.map((s, i) => h('option', { value: i, selected: i === view.scale }, s.label)))),
				h('button', { title: 'Every note back to equal temperament', onclick: () => S.group(() => names.forEach((n) => S.set(cur.at, n, 64))) }, 'EQUAL')),
			h('div', { class: 'grid scale' }, names.map((n, i) => knob(S, cur.at, n, { label: NOTES[i], size: 13 }))),
			h('div', { class: 'hint' }, 'Each note’s offset in cents from equal temperament, in every octave.'));
	}

	// the XV-5080's system EQ: a switch, and a low and a high shelf for each side of each output (EQ1 and EQ2 are
	// OUTPUT A's left and right, on to EQ7 and EQ8 for D's)
	const eqAt = childOf(ctx, 'System EQ');
	const side = (k, o, lr) => h('tr', { class: lr === 'L' ? 'first' : null },
		h('td', {}, lr === 'L' ? h('b', {}, `OUTPUT ${'ABCD'[o]}`) : null),
		h('td', { class: 'hint' }, lr),
		h('td', {}, select(S, eqAt, `EQ${k} Low Frequency`, { label: '', w: 90 })),
		h('td', {}, num(S, eqAt, `EQ${k} Low Gain`, { label: '', w: 52 })),
		h('td', {}, select(S, eqAt, `EQ${k} High Frequency`, { label: '', w: 90 })),
		h('td', {}, num(S, eqAt, `EQ${k} High Gain`, { label: '', w: 52 })));
	const outputs = eqAt ? [0, 1, 2, 3].filter((o) => present(ctx, eqAt, `EQ${2 * o + 2} Low Gain`)) : [];
	const eq = eqAt ? sec('SYSTEM EQ',
		row(auto(S, eqAt, 'EQ Switch', { label: 'EQ' })),
		h('table', { class: 'eq' }, h('tr', {}, ['', '', 'Low', 'Gain', 'High', 'Gain'].map((t) => h('th', {}, t))),
			outputs.map((o) => [side(2 * o + 1, o, 'L'), side(2 * o + 2, o, 'R')]))) : null;

	// the JV-1080's PREVIEW key: one note or a chord of four, each its key and velocity
	const preview = sec('PREVIEW',
		row(A('Preview sound mode', 'Mode')),
		row([1, 2, 3, 4].map((k) => [A(`Preview key set ${k}`, `Key ${k}`, { w: 64 }), A(`Preview velocity set ${k}`, `Velocity ${k}`, { w: 64 })])));

	// the setup's switches and key shifts, where the mode and selections are apart from the system (the Fantom's)
	const setupRest = ctx.sys !== at ? ctx.map.block(ctx.sys.id).params.filter((p) => !ELSEWHERE.test(p.name)) : [];
	const setup = sec('SETUP', row(setupRest.map((p) => auto(S, ctx.sys, p.name, { label: p.name.replace(/ (Value|Switch)$/, '') }))));

	// the keyboard, its pedals and the D Beam's sensitivity, and what the keyboard sends (the Fantom's)
	const kbAt = childOf(ctx, 'System Controller');
	const kb = (re) => (kbAt ? ctx.map.block(kbAt.id).params.filter((p) => re.test(p.name))
		.map((p) => (/Assign$/.test(p.name) ? select(S, kbAt, p.name, { label: p.name }) : auto(S, kbAt, p.name, { label: p.name }))) : []);
	const keyboard = kbAt ? sec('KEYBOARD AND PEDALS',
		row(kb(/^(Keyboard|Aftertouch|Beam) /)), row(kb(/Pedal/)), row(kb(/Transmit/))) : null;

	// what else the system holds
	const rest = ctx.map.block(at.id).params.filter((p) => !used.has(p.name) && !ELSEWHERE.test(p.name));
	// (by the unit's own short names where the map gives them)
	const other = sec(used.size ? 'OTHER' : 'SYSTEM', row(rest.map((p) => A(p.name, p.short || p.name))));

	return [h('div', { class: 'hint' }, 'The unit’s SYSTEM settings, sent to it as they change, as on its panel; it keeps them in its battery memory.'),
		h('div', { class: 'machine' }, master, setup, controls, scale, midi, keyboard, eq, preview, other)];
}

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
