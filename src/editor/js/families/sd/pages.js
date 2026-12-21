// The SD-90's audio (AUDIO): its mixer and its audio effect (AFX).  The mixer takes four sources (the analog input,
// MIC/GUITAR or LINE as the unit's system chooses, the digital input, the computer's audio over USB, and the
// instrument), mixes them to MASTER (OUTPUT 1) and sends a mix or one source to the computer (REC OUT); one of 19
// routing presets says how, and where the AFX sits: inserted on one source, on the whole mix, or fed by each source's
// send.  Choosing a preset sets the sources' levels, sends and mutes and the AFX switch to its own; the AFX's type
// keeps.  The AFX's parameters are named by its type (maps/sd90_afx.json, from the owner's manual's AFX parameter
// list); choosing a type sets them to the type's own, which the page reads back (afx.js).  None of it is kept by
// the unit over a power cycle.

import { h, band, cell, line, grow, fader, knob, toggle, select, picture, watchStore } from '../../ui.js';
import { perfAt, partName, range } from '../../pagekit.js';
import { exportAreas, importFile, banksOf, slotName, listNumber, readUserNames } from '../../library.js';
import { dumpAreas } from '../../libfiles.js';
import { platform } from '../../platform.js';
import { afxEffectsPage, afxEffectsViews } from './afx.js';

const SOURCES = [['Analog', 'MIC/GT · LINE'], ['Digital', 'DIGITAL IN'], ['Wave', 'WAVE (USB)'], ['Synth', 'INST']];

// a routing preset's shape: where the AFX sits (null none, 'send' fed by the sends, 'mix' on the mix, or the source it
// is inserted on) and what REC OUT takes (the mix, or one source, before the AFX or after it)
export function routeOf(p) {
	if (p === 0)
		return { afx: null, rec: 'mix' };
	if (p <= 4)
		return { afx: null, rec: { src: p - 1, wet: false } };
	if (p === 5)
		return { afx: 'send', rec: 'mix' };
	if (p === 6)
		return { afx: 'mix', rec: 'mix' };
	const s = (p - 7) % 4, k = Math.floor((p - 7) / 4);
	return { afx: s, rec: k === 0 ? 'mix' : { src: s, wet: k === 1 } };
}

export function audioAt(ctx) {
	const at = ctx.map.top('Audio');
	const c = (n) => ctx.map.child(at, n);
	return { common: c('Audio Common'), preset: c('Audio Common Mixer Preset Mode'), mixer: c('Audio Common Mixer Free Edit Mode'),
		afx: c('Audio Common AFX Parameter') };
}

// the routing drawn as the manual draws it: the sources at the left, the AFX where the preset puts it, the mix bus,
// REC OUT and MASTER at the right
function routingPicture(ctx, A) {
	const S = ctx.store;
	const H = 230, W = 620;
	const draw = (g) => {
		const r = routeOf(S.get(A.preset, 'Mixer Preset'));
		const muted = (i) => S.get(A.mixer, `${SOURCES[i][0]} Mute`) === 1;
		const rowY = (i) => 30 + i * 42;
		const srcW = 150, afxX = Math.round(0.3 * W), afxW = 96, busX = Math.round(0.56 * W), postX = Math.round(0.62 * W);
		const outX = Math.round(0.82 * W), outW = Math.round(0.16 * W);
		// the outputs either side of the middle of the sources (between DIGITAL IN and WAVE), where the mix's AFX sits too
		const midY = (rowY(1) + rowY(2)) / 2, recY = midY - 50, masterY = midY + 50;
		const G = 'green', BL = 'accent', O = 'orange';
		const wire = (pts, color, dash) => g.path('M' + pts.map((q) => q.join(',')).join(' L'), { fill: 'none', stroke: color, width: 1.5, dash, opacity: 0.85 });
		const box = (x, y, w, label, o = {}) => {
			const it = g.rect(x, y - 13, w, 26, { rx: 4, fill: o.fill || 'pane2', stroke: o.stroke || 'line2', cursor: o.click ? 'pointer' : null });
			const t = g.text(x + 8, y + 5, label, { role: 'route-text', cursor: o.click ? 'pointer' : null, ...(o.color ? { fill: o.color, weight: 'bold' } : {}) });
			if (o.click)
				it.on = t.on = { click: o.click };
		};
		const afxClick = () => { ctx.state.sub.AUDIO = 'AFX'; ctx.render(true); };
		const afxBox = (x, y) => box(x, y, afxW, 'AFX', { fill: 'mfx-node', stroke: 'accent', color: 'accent', click: afxClick });
		const sendY = rowY(4);
		const busBottom = r.afx === 'send' ? sendY : rowY(3);
		// the mix bus, and from it MASTER, and REC OUT where it takes the mix
		const mixOut = r.afx === 'mix' ? postX + afxW : busX;
		wire([[busX, rowY(0)], [busX, busBottom]], G);
		if (r.afx === 'mix') {
			wire([[busX, midY], [postX, midY]], G);
			afxBox(postX, midY);
		}
		const toOut = (y, color) => wire([[mixOut, r.afx === 'mix' ? midY : y], [outX - 20, r.afx === 'mix' ? midY : y], [outX - 20, y], [outX, y]], color);
		toOut(masterY, r.afx === 'mix' ? BL : G);
		if (r.rec === 'mix')
			toOut(recY, r.afx === 'mix' ? BL : G);
		SOURCES.forEach(([, label], i) => {
			const y = rowY(i);
			box(0, y, srcW, label + (muted(i) ? '  (muted)' : ''), { stroke: muted(i) ? 'dim' : 'line2' });
			const ins = r.afx === i;
			if (ins) {
				wire([[srcW, y], [afxX, y]], G);
				afxBox(afxX, y);
				wire([[afxX + afxW, y], [busX, y]], BL);
			} else
				wire([[srcW, y], [busX, y]], G);
			if (r.afx === 'send')
				wire([[srcW + 24, y], [srcW + 24, sendY]], O, '5,4');
			// REC OUT taking this source alone: before the AFX or after it, along a lane above the sources
			if (r.rec !== 'mix' && r.rec.src === i) {
				const tapX = r.rec.wet ? afxX + afxW + 16 : srcW + 12;
				wire([[tapX, y], [tapX, 8], [outX - 30, 8], [outX - 30, recY], [outX, recY]], r.rec.wet ? BL : G);
			}
		});
		if (r.afx === 'send') {
			wire([[srcW + 24, sendY], [afxX, sendY]], O, '5,4');
			afxBox(afxX, sendY);
			wire([[afxX + afxW, sendY], [busX, sendY]], BL);
		}
		box(outX, recY, outW, 'REC OUT', { stroke: 'line2' });
		box(outX, masterY, outW, 'MASTER', { stroke: 'line2' });
	};
	return picture({ w: W, h: H, cls: 'graph', draw, watch: [watchStore(S, A.preset), watchStore(S, A.mixer)] });
}

function mixerPage(ctx) {
	const S = ctx.store, A = audioAt(ctx);
	const r = routeOf(S.get(A.preset, 'Mixer Preset'));
	const strip = (title, ...kids) => h('div', { class: 'strip' }, h('div', { class: 'head' }, title), ...kids);
	// a fader as tall as its strip leaves it, the strips as tall as the page
	const vol = (at, name) => h('div', { class: 'grow' }, fader(S, at, name, { label: 'Vol', h: 80, fill: true }));
	const strips = SOURCES.map(([k, label]) => strip(label,
		vol(A.mixer, `${k} Vol`),
		toggle(S, A.mixer, `${k} Mute`, { label: 'Mute' }),
		// a source's send feeds the AFX only in the send/return routing
		r.afx === 'send' ? knob(S, A.mixer, `${k} Send`, { label: 'Send', size: 12 }) : h('div', { class: 'hint' }, 'no send')));
	// the room the sources' send takes (its knob, or its line), so the six faders end level
	const none = () => (r.afx === 'send' ? h('div', { style: { visibility: 'hidden' } }, knob(S, A.mixer, 'Analog Send', { label: 'Send', size: 12 }))
		: h('div', { class: 'hint' }, '\u00a0'));
	const outs = [strip('REC OUT', vol(A.common, 'Rec Vol'), toggle(S, A.common, 'Rec Monitor SW', { label: 'Monitor' }), none()),
		strip('MASTER', vol(A.common, 'Master Volume'), toggle(S, A.common, 'Mixer Mute', { label: 'Mute' }), none())];
	// a preset chosen sets the levels, sends and mutes: read back once the unit has
	S.bind(A.preset, (q) => {
		if (q && q.name === 'Mixer Preset') {
			platform.cancel(ctx.own.presetRead);
			ctx.own.presetRead = platform.timer(async () => { await S.read(A.mixer); ctx.render(false); }, 300);
		}
	});
	return [band('ROUTING', cell('Preset', select(S, A.preset, 'Mixer Preset', { label: '', w: 220, labels: (t, v) => `${String(v).padStart(2, '0')} ${t}` })),
		cell('AFX', toggle(S, A.mixer, 'AFX SW', { label: 'On' }))),
	// the routing beside the strips
	h('div', { class: 'audio-row' },
		h('div', { class: 'graph-at' }, routingPicture(ctx, A)),
		h('div', { class: 'mixerwrap' }, h('div', { class: 'mixer', style: { gridTemplateColumns: 'repeat(6, minmax(90px, 1fr))' } }, strips, outs)))];
}

const AUDIO_PAGES = { Mixer: mixerPage, AFX: afxEffectsPage };

export const audioPage = {
	nav: [['AUDIO', Object.keys(AUDIO_PAGES)]],
	// in the frame: the mixer and the AFX its two tabs
	frame: () => ({ crumbs: [{ pos: '', name: 'Audio', sub: 'Mixer' }], strip: null, tabs: Object.keys(AUDIO_PAGES).map((n) => [n, n.toUpperCase()]), tree: null }),
	build(ctx) { return (AUDIO_PAGES[ctx.state.sub.AUDIO] || mixerPage)(ctx); },
	// AFX with each of its blocks chosen, for the page tours
	views: (ctx) => (ctx.state.sub.AUDIO === 'AFX' ? afxEffectsViews(ctx) : []),
	reads(ctx) {
		const A = audioAt(ctx);
		return [A.common, A.preset, A.mixer, A.afx];
	},
	title: () => 'Audio',
	where: () => 'The unit’s audio mixer and AFX',
};

// LIBRARY's FILES: the multitimbre (its own blocks and every part's patch or rhythm set), one part's
// patch or rhythm set, and the SD-90's audio, each written to a .syx file from the unit; and a file's sounds sent back,
// each to its own place or another of its kind (another part's, a USER slot) as the import asks
function partSound(ctx, p) {
	const nm = partName(ctx, p);
	return nm.edits ? { at: nm.rhythm ? ctx.tempRhythm(p) : ctx.tempPatch(p), name: nm.name(), rhythm: nm.rhythm } : null;
}
const fileName = (ctx, what) => `${ctx.map.model} ${what}`;

// the multitimbre's own blocks and every part's patch or rhythm set
const multitimbreAreas = (ctx) => [perfAt(ctx).at, ...range(ctx.map.parts).map((i) => partSound(ctx, i)).filter(Boolean).map((x) => x.at)];

function filesPage(ctx) {
	const st = ctx.state, X = perfAt(ctx);
	const p = Math.min(st.part, ctx.map.parts - 1);
	const parts = h('select', { onchange: (e) => { st.part = +e.value; ctx.render(); } }, range(ctx.map.parts).map((i) => {
		const nm = partName(ctx, i);
		return h('option', { value: i, selected: i === p }, `Part ${i + 1}: ${nm.name() || '—'}${nm.rhythm ? ' (rhythm set)' : ''}`);
	}));
	const multitimbre = () => exportAreas(ctx, multitimbreAreas(ctx), fileName(ctx, 'multitimbre'));
	const part = async () => {
		const x = partSound(ctx, p);
		if (!x)
			return ctx.status(`Part ${p + 1} plays nothing with an edit buffer.`);
		await exportAreas(ctx, [x.at], x.name || fileName(ctx, `part ${p + 1}`));
	};
	const audio = ctx.map.hasTop('Audio') ? async () => exportAreas(ctx, [ctx.map.top('Audio')], fileName(ctx, 'audio')) : null;
	const importChosen = async () => {
		const f = await platform.openFile('.syx,.mid,.smf');
		if (f)
			await importFile(ctx, f.name, f.bytes, true);
	};
	return [band('EXPORT',
		cell('Multitimbre', h('button', { onclick: multitimbre, title: 'The multitimbre’s own settings and effects, with every part’s patch or rhythm set' }, 'EXPORT MULTITIMBRE…')),
		cell('Part', h('div', { class: 'grid' }, parts, h('button', { onclick: part, title: 'The part’s patch or rhythm set' }, 'EXPORT PART…'))),
		audio ? cell('Audio', h('button', { onclick: audio, title: 'The mixer and the AFX' }, 'EXPORT AUDIO…')) : null),
	band('IMPORT', cell('A .syx or .mid file', h('button', { class: 'on', onclick: importChosen }, 'IMPORT…')))];
}

// What WRITE… saves as a file (write.js, its file target), by kind: the multitimbre with its parts' sounds, each
// part's own parameters, the SD-80's user patches and rhythm sets (all of each first), the SD-90's audio; each read
// from the unit as the file is made
export function sdSaves(ctx) {
	const X = perfAt(ctx), title = ctx.machine.title, out = [];
	// (the multitimbre's effects, its parts' edit buffers and the user memory answer in native mode alone)
	const off = ctx.state.sdMode && ctx.state.sdMode !== 'native' ? 'In native mode alone (the NATIVE tab)' : null;
	const read = (areas, what) => () => dumpAreas(ctx, areas, `Reading ${what}`);
	out.push({ id: 'multi', label: 'Multitimbre', items: () => [{ key: 'multi', num: '', name: ['The multitimbre', ctx.store.name(X.common, 12)].filter(Boolean).join(': '), file: fileName(ctx, 'multitimbre'),
		bytes: () => dumpAreas(ctx, multitimbreAreas(ctx), 'Reading the multitimbre'), off }] });
	const parts = range(ctx.map.parts);
	out.push({ id: 'parts', label: 'Parts', items: () => parts.map((p) => ({ key: `P${p}`, num: String(p + 1), name: partName(ctx, p).name() || '',
		file: fileName(ctx, `part ${p + 1}`), bytes: read([X.parts[p]], `part ${p + 1}`) })),
	load: async (alive, update) => {
		for (const p of parts) {
			if (!alive() || !ctx.midi.reaches())
				return;
			await ctx.store.read(X.parts[p], null, ['Patch Bank Select MSB (CC# 0)', 'Patch Bank Select LSB (CC# 32)', 'Patch Program Number (PC)'], alive);
			const nm = partName(ctx, p);
			if (nm.edits)
				await ctx.store.read(nm.at, 12, null, alive);
			update();
		}
	} });
	for (const [kind, label] of [['PATCHES', 'User Patches'], ['RHYTHM SETS', 'User Rhythm Sets']]) {
		const b = banksOf(ctx, kind).find((x) => x.user && x.area && x.count);
		if (!b)
			continue;
		const word = label.toLowerCase();
		out.push({ id: kind, label, items: () => [
			{ key: 'all', num: '', name: `All ${b.count} ${word}`, file: fileName(ctx, word), bytes: read(range(b.count).map((k) => b.area(k)), word), off },
			...range(b.count).map((k) => ({ key: `U${k}`, num: listNumber(ctx, kind, b, k), name: slotName(ctx, kind, b, k), file: slotName(ctx, kind, b, k) || fileName(ctx, `${word} ${k + 1}`),
				bytes: read([b.area(k)], `${word} ${k + 1}`), off }))],
		load: (alive, update) => (off ? Promise.resolve() : readUserNames(ctx, kind, alive, update, b)) });
	}
	if (ctx.map.hasTop('Audio'))
		out.push({ id: 'audio', label: 'Audio', items: () => [{ key: 'audio', num: '', name: 'The mixer and the AFX', file: fileName(ctx, 'audio'),
			bytes: read([ctx.map.top('Audio')], 'the audio') }] });
	return out;
}

export const sdFiles = {
	group: 'FILES',
	pages: {
		'Export · Import': {
			// (read from and sent to the unit: greyed while it is out of reach)
			unit: true,
			build: filesPage,
			// the parts' names for the list: each part's selection, then its sound's name
			reads(ctx) {
				const X = perfAt(ctx);
				return [...X.parts, () => range(ctx.map.parts).filter((p) => partName(ctx, p).edits).map((p) => ({ at: partName(ctx, p).at, n: 12 }))];
			},
		},
	},
};
