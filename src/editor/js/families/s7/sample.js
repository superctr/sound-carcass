// The S-7xx samplers' SAMPLE tab: one sample of the volume on the tone page (tonepage.js), SAMPLE its own values (the
// name, the key and rate, how it loops) and WAVE its picture and points (wavepage.js over wave.js's s7Wave).  Its
// values are its record's, written as they are edited; WAVE's edits are held and APPLYed whole, where the unit takes
// them (the S-760 in scemu), else shown and searched alone.

import { h, live, watchStore, value, paneHint } from '../../ui.js';
import { tonePage } from '../../tonepage.js';
import { kit, blockCrumb } from '../../tonekit.js';
import { wavePage, frameGrid, FRAME_W } from '../../wavepage.js';
import { s7Wave, recordOf, facts, readBase, POINTS, SEGMENT } from './wave.js';
import { rec, nameOf, nameBox, listOf, pickRecord, readNames, here, num0, sel } from './pages.js';

export const S7_SAMPLE_BLOCKS = ['SAMPLE', 'WAVE'];
const T = { block: 'SAMPLE' };
const at = (ctx, n) => rec(ctx, 'sample', n);
const label = (ctx, n) => `${num0('sample', n)} ${nameOf(ctx.store, at(ctx, n)) || '—'}`;
const B = s7Wave({ rec: at, label });
const nm = (p) => (typeof p === 'object' ? p.name : p);
const ONE_SHOT = ['ONESHOT', 'REV ONE'];

// the points as frames from the sample's first word, a store for the boxes: the kept wave's (src), else none
const framesStore = (S, A, src) => ({
	param: (a, p) => ({ ...S.param(A, nm(p)), name: nm(p), min: 0, max: Math.max(0, src.frames || 1), fmt: { text: (v) => String(v) } }),
	get: (a, p) => (src.points ? src.points[POINTS.indexOf(nm(p))] : 0),
	text: (a, p) => (src.points ? String(src.points[POINTS.indexOf(nm(p))]) : '—'),
	bind: (a, fn) => S.bind(A, fn), begin: () => {}, end: () => {}, set: () => {},
});

// Start and the release loop as boxes: a value typed held as the wave's edit (W.hold), shown as the wave edited has it;
// a release loop typed to end before it starts refused, as the loop's boxes refuse one
function pointBoxes(ctx, S, A, W, why) {
	const shown = W.src.points ? W.src : W.kept;
	const fs = framesStore(S, A, shown);
	const one = (i, set) => (!why && shown.points ? value({ ...fs, set: (a, p, v) => set(Math.max(0, Math.round(v))) }, A, fs.param(A, POINTS[i]),
		{ cls: 'val', w: FRAME_W, title: `${POINTS[i]}: held until APPLY` })
		: h('span', { class: 'val', style: { minWidth: `${FRAME_W}px` }, title: why || '' }, shown.points ? String(shown.points[i]) : '—'));
	const p = () => (W.src.points || W.kept.points);
	const release = (a, z) => (z > a ? W.hold('release', a, z, 'RELEASE LOOP') : ctx.status('A loop ends after it starts.'));
	return frameGrid('Points', ['Start', 'End'], [
		['Start', one(0, (v) => W.hold('start', v, v, 'START')), h('span', { style: { minWidth: `${FRAME_W}px` } })],
		['Release', one(3, (v) => release(v, p()[4])), one(4, (v) => release(p()[3], v))]]);
}

function samplePage(ctx) {
	const S = ctx.store, n = sel(ctx).sample || 0, A = at(ctx, n);
	if (!A)
		return [h('div', {}), paneHint('No sample.')];
	const { K, W: SW, L, G, lines } = kit(ctx);
	const watch = [watchStore(S, A)];
	const f = S.leaf(A).known ? facts(recordOf(S, A)) : null;
	const src0 = B.source(ctx, n);
	const WP = wavePage(ctx, n, B, { S: framesStore(S, A, src0), at: A, names: [POINTS[1], POINTS[2]], loopOn: () => !ONE_SHOT.includes(S.text(A, 'Loop Mode')),
		known: () => !!src0.points, unitFrames: () => src0.frames || 0, tempo: () => 0, title: `Find a loop in ${label(ctx, n)}`, watch,
		loopWord: 'held until APPLY', loopWhyNot: 'not read', picTitle: 'Wave' });
	const ro = B.readOnly(ctx);
	const secs = (frames) => (f ? `${(frames / f.rate).toFixed(2)} s` : '—');
	const segs = () => (f ? `${f.segments} segment${f.segments === 1 ? '' : 's'}` : '—');
	const own = G('Sample', { cols: 3, h: 50, node: nameBox(S, A) }, K(A, 'Original Key', 'Original key'), L(A, 'Sampling Frequency', 'Rate', 90),
		L(A, 'Sampling Mode', 'Mode', 90));
	const loopG = G('Loop', SW(A, 'Loop Mode', 'Mode', 2), K(A, 'Sustain Loop Tune', 'Sustain tune'), K(A, 'Release Loop Tune', 'Release tune'));
	const blocks = [
		{ id: 'SAMPLE', title: 'SAMPLE', kind: 'own', watch, tag: () => `${label(ctx, n)}${f ? ` · ${(f.rate / 1000).toFixed(f.rate % 1000 ? (f.rate % 100 ? 2 : 1) : 0)} kHz` : ''}`,
			card: { waves: [live(watch, () => h('b', {}, nameOf(S, A) || '—'))], rows: [['Key', live(watch, () => h('b', {}, S.text(A, 'Original Key')))]] },
			lines: lines([own, loopG]) },
		{ id: 'WAVE', title: 'WAVE', kind: 'path', watch, tag: () => `${segs()} · ${secs(f ? f.segments * SEGMENT : 0)}`,
			card: { rows: [['Length', live(watch, () => h('b', {}, secs(f ? f.segments * SEGMENT : 0)))]], thumb: WP.thumb },
			lines: lines([WP.frames, pointBoxes(ctx, S, A, WP, ro)]), cols: 6, picture: WP.picture,
			foot: ro ? { h: 34, node: () => h('div', { class: 'tabout' }, h('p', {}, `${ro}.`)) } : WP.foot },
	];
	return tonePage({ key: 's7sample', blocks, selected: T.block, choose: (id) => { T.block = id; ctx.goto('SAMPLE', id); }, again: () => ctx.render(false) });
}

const blockOf = (sub) => (S7_SAMPLE_BLOCKS.includes(sub) ? (T.block = sub) : T.block);
const chooseSample = (ctx) => (k) => { sel(ctx).sample = k; ctx.goto('SAMPLE'); };

// SAMPLE: any sample of the volume, the volume's samples in the sidebar
export const s7SamplePage = {
	nav: null,
	navOf: () => [['SAMPLE', [T.block]]],
	first: 'SAMPLE',
	mapSub: (ctx, sub) => blockOf(sub),
	frame(ctx, sub) {
		const n = sel(ctx).sample || 0, list = () => listOf(ctx, 'sample', n, chooseSample(ctx)), b = blockOf(sub);
		return { crumbs: [{ pos: num0('sample', n), name: nameOf(ctx.store, at(ctx, n)), sub: b, list },
			blockCrumb(b, S7_SAMPLE_BLOCKS, b, (x) => ctx.goto('SAMPLE', x))], strip: null, tabs: null,
			tree: () => list().map((r) => ({ d: 0, pos: r.pos, name: r.name, sel: r.sel, go: r.go })), all: false };
	},
	build: samplePage,
	reads: (ctx) => [at(ctx, sel(ctx).sample || 0), { task: () => readNames(ctx, 'sample', here(ctx)) }, { task: () => readBase(ctx) }].filter(Boolean),
	views: (ctx) => S7_SAMPLE_BLOCKS.filter((x) => x !== T.block).map((x) => ({ name: x, show: () => ctx.goto('SAMPLE', x) })),
	title: (ctx) => nameOf(ctx.store, at(ctx, sel(ctx).sample || 0)),
	namePick: (ctx) => ({ title: 'Choose the sample', run: () => pickRecord(ctx, null, 'sample', sel(ctx).sample || 0, chooseSample(ctx)) }),
};
