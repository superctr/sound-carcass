// The SD-90's AFX (AUDIO › AFX), as blocks for fxpage.js: the mixer's four sources at the left, the AFX where the
// routing preset puts it (inserted on one source, on the whole mix, or fed by each source's send), REC OUT and MASTER
// at the right; the preset chosen on ROUTING under the AFX.  The AFX's parameters are its type's (maps/sd90_afx.json),
// a group each of the type's own blocks.

import { select, fxParam } from '../../ui.js';
import { platform } from '../../platform.js';
import { fxPage } from '../../fxpage.js';
import { item, group, ref, viewsOf } from '../../fx_synth.js';
import { routeOf, audioAt } from './pages.js';

const SOURCES = [['Analog', 'MIC/GT · LINE', 'The analog input: MIC/GUITAR or LINE.'],
	['Digital', 'DIGITAL IN', 'The digital input.'], ['Wave', 'WAVE (USB)', 'The computer’s audio over USB.'], ['Synth', 'INST', 'The instrument: the unit’s own parts.']];
// the routings a type is made for, as its name in the list says ("for Ins/Send/Mix"), and the one a preset is
const fitsOf = (label) => (/\(for ([^)]*)\)/.exec(label) || [, ''])[1].split('/');
const kindOf = (r) => (r.afx == null ? null : r.afx === 'send' ? 'Send' : r.afx === 'mix' ? 'Mix' : 'Ins');
const WHERE = { Ins: 'inserted on one source', Send: 'fed by the sources’ sends', Mix: 'on the whole mix' };

export function afxEffects(ctx) {
	const S = ctx.store, st = ctx.state, A = audioAt(ctx), sel = st.fxSel;
	const r = routeOf(S.get(A.preset, 'Mixer Preset')), kind = kindOf(r);
	const on = !!S.get(A.mixer, 'AFX SW') && r.afx != null;
	const blocks = [], wires = [];
	const it = (at, n, label, o) => item(S, at, n, label, o);

	// ---------------------------------------------------------------- the sources
	SOURCES.forEach(([k, title, description], i) => {
		const id = `s${i}`, muted = S.get(A.mixer, `${k} Mute`) === 1;
		blocks.push({ id, title, kind: 'source', off: muted, tag: muted ? 'muted' : '',
			levels: [ref(S, A.mixer, `${k} Vol`, 'Vol'), ...(r.afx === 'send' ? [ref(S, A.mixer, `${k} Send`, 'Send')] : [])], description,
			groups: [group('Level', [it(A.mixer, `${k} Vol`, 'Volume', { knob: true }), it(A.mixer, `${k} Mute`, 'Mute'),
				r.afx === 'send' ? it(A.mixer, `${k} Send`, 'Send', { knob: true }) : null])] });
		const ins = r.afx === i || r.afx === 'mix';
		wires.push([id, ins ? 'afx' : 'master', ins ? 'ins' : 'out']);
		if (r.afx === 'send' && (sel === id || S.get(A.mixer, `${k} Send`)))
			wires.push([id, 'afx', 'send']);
		if (r.rec === 'mix' && !ins)
			wires.push([id, 'rec', 'out']);
		if (r.rec !== 'mix' && r.rec.src === i)
			wires.push([r.rec.wet ? 'afx' : id, 'rec', 'out']);
	});

	// ---------------------------------------------------------------- the AFX and the routing
	const types = (ctx.afx && ctx.afx.types) || [];
	const typeP = S.param(A.afx, 'AFX Type');
	const value = S.get(A.afx, 'AFX Type');
	const ty = types.find((t) => t.value === value);
	const label = typeP.fmt.text(value), name = String(label).replace(/\s*\(for .*\)$/, ''), fits = fitsOf(label);
	const typeLabels = { ...typeP, fmt: { ...typeP.fmt, labels: Array.from({ length: typeP.max - typeP.min + 1 }, (_, v) => {
		const t = typeP.fmt.text(typeP.min + v), f = fitsOf(t), nm = t.replace(/\s*\(for .*\)$/, '');
		return kind && !f.includes(kind) ? `${nm} (not for this routing)` : `${nm} — ${f.join(', ')}`;
	}) } };
	const groups = ty ? ty.sections.map((sec) => group(sec.title, sec.params.map((d) => item(S, A.afx, fxParam(S, A.afx, `AFX Parameter ${d.n}`, d), d.short,
		{ key: `afx:${d.n}`, knob: !(d.values && d.values.length <= 24) })))) : [];
	blocks.push({ id: 'afx', title: 'AFX', kind: 'insert', on: ref(S, A.mixer, 'AFX SW'), off: !on, type: { store: S, at: A.afx, p: typeLabels },
		dtag: name, description: `${name}, for a routing ${fits.map((f) => WHERE[f] || f).join(', or ')}.`,
		groups: [...groups, ...(ty ? [] : [group('Type', [it(A.afx, 'AFX Type', 'Type')])])] });
	const where = r.afx == null ? 'no AFX' : r.afx === 'send' ? 'AFX fed by the sends' : r.afx === 'mix' ? 'AFX on the mix' : `AFX on ${SOURCES[r.afx][1]}`;
	const rec = r.rec === 'mix' ? 'the mix' : `${SOURCES[r.rec.src][1]}, ${r.rec.wet ? 'after' : 'before'} the AFX`;
	blocks.push({ id: 'route', title: 'ROUTING', kind: 'control', lines: [['', where], ['', `REC OUT: ${rec}`]],
		description: 'A routing preset: where the AFX sits and what REC OUT takes.',
		groups: [{ title: 'Preset', node: select(S, A.preset, 'Mixer Preset', { label: '', w: 260, labels: (t, v) => `${String(v).padStart(2, '0')} ${t}` }), cols: 4, h: 60 }] });
	if (r.afx != null) {
		wires.push(['afx', 'master', 'out']);
		if (r.rec === 'mix')
			wires.push(['afx', 'rec', 'out']);
	}

	// ---------------------------------------------------------------- the outputs
	blocks.push({ id: 'rec', title: 'REC OUT', kind: 'output', levels: [ref(S, A.common, 'Rec Vol', 'Vol')], description: 'What goes to the computer.',
		groups: [group('Level', [it(A.common, 'Rec Vol', 'Volume', { knob: true }), it(A.common, 'Rec Monitor SW', 'Monitor')])] });
	blocks.push({ id: 'master', title: 'MASTER', kind: 'output', levels: [ref(S, A.common, 'Master Volume', 'Vol')], description: 'OUTPUT 1, the mix.',
		groups: [group('Level', [it(A.common, 'Master Volume', 'Volume', { knob: true }), it(A.common, 'Mixer Mute', 'Mute')])] });
	const ids = new Set(blocks.map((b) => b.id));
	return {
		key: `${ctx.machine.id}:AFX`, blocks,
		chain: [SOURCES.map((_, i) => [`s${i}`]), [['afx']], [['rec'], ['master']]],
		links: false, under: { route: 'afx' },
		wires: wires.filter(([x, y]) => ids.has(x) && ids.has(y)),
		selected: ids.has(sel) ? sel : 'afx',
		choose: (id) => { st.fxSel = id; ctx.render(false); },
		again: () => ctx.render(false),
		move: null,
	};
}

// the page, drawn again where the routing changes; a preset's levels and a type's parameters read back once the unit
// has set them
export function afxEffectsPage(ctx) {
	const S = ctx.store, A = audioAt(ctx);
	S.bind(A.preset, (q) => {
		if (q && q.name === 'Mixer Preset') {
			platform.cancel(ctx.own.presetRead);
			ctx.own.presetRead = platform.timer(async () => { await S.read(A.mixer); ctx.render(false); }, 300);
			ctx.render(false);
		}
	});
	S.bind(A.afx, (q) => {
		if (q && q.name === 'AFX Type') {
			platform.timer(() => S.read(A.afx).then(() => ctx.render(false)), 300);
			ctx.render(false);
		}
	});
	const zero = new Map();
	S.bind(A.mixer, (q) => {
		if (q && / Mute$|^AFX SW$/.test(q.name))
			return ctx.render(false);
		if (q && / Send$/.test(q.name)) {
			const z = !S.get(A.mixer, q.name);
			if (zero.has(q.name) && zero.get(q.name) !== z)
				ctx.render(false);
			zero.set(q.name, z);
		}
	});
	return [fxPage(afxEffects(ctx))];
}
export const afxEffectsViews = (ctx) => viewsOf(ctx, afxEffects(ctx));
