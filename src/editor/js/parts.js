// A set of parts in the frame, the same on every machine: a performance's, a multitimbre's, a GS or GM map's.  Its
// head (the set's crumb, the part strip, its tabs), its sidebar, and its tabs PARTS (a part a thin row of its
// essentials, opened to its other values), MIDI (every part's channel and receive filters in one table) and SPLITS
// (every part's key range over one keyboard); and a rhythm set's keys in the frame.  What differs between machines
// is a description, D:
//
//   S            the store the parts are in
//   parts        the parts' numbers, from 0
//   at(p)        a part's leaf
//   info(p)      { n (as shown: "5", "A05"), ch, bank, name, rhythm, used }
//   watch(p)     the leaf a part's name follows (its sound's), or a watch of its own (ui.js), where it has one
//   cur(), choose(p)  the part chosen, where it is not the state's `part` (a GS map's)
//   pick(p, e)   its sound chosen (the sound browser, or a list under the box pressed: e.box)
//   edit(p)      its sound's pages opened; canEdit(p) whether it has them; rhythmWord what a rhythm part's is called
//                ("rhythm set"), soundWord another part's ("patch")
//   set          { pos, name, list() (its neighbours, where it has them) } the set's crumb; tops [[sub, label]...] its own tabs
//   sound(sub, crumbs, o)  the frame of a part's sound's pages (sub led by PART), or null where it has none
//   C, chan(p)   the channels' state (channels.js) and the channel a part takes, where its row shows its bend and
//                its meter
//   cols(h)      PARTS' columns between the part's number and the buttons, in their order: h.sound (its sound),
//                h.bend (its channel's pitch bend), h.meter (its activity, in what is left of the width), h.keys
//                (its key range small, where the set has SPLITS),
//                h.slider, h.pick and h.num (name, heading, width, priority: null where the part has no such
//                parameter), h.gap (what is left of the width), or a column of its own { t, w, pri, cell(row) }
//   mute(p), solo(p)  { on, toggle() } or null
//   extra(p)     nodes before mute and solo (an EFX button)
//   body(p)      an open row's tabs { NAME: () => cells }, the first (PART) what is set most, as boxes (partBoxes)
//   midi         MIDI's columns [{ q (a parameter, or q(p) each part's own), label, at(p) -> leaf or null }], rebind(render) what redraws it
//   tone         TONE's columns [[parameter name, heading]...]: a part's tuning and its offsets to its sound
//   splitTab     the tab its key ranges are on, where its tabs (tops) do not say (a description made for one tab)
//   split        { names (lower, upper, fadeLower, fadeUpper; or names(p) each part's own), color(p), soundT and soundW
//                (the sound's heading and width), cols (columns of its own before the key range, as cols' own), vel (a
//                part's velocity range's lower and upper, vel(p), where it has one: a column of its own after the keys) }
//   opened(p)    a row opened, where it needs more read from the unit
//   word         what a part is called in the headings ('Timbre'; 'Part' where not given)
//   listTab      the set's own tab (its first), where it shows the parts' rows under its own values: no part strip there

import { h, hasClass, live, watchStore, select, toggle, num, band, hslider } from './ui.js';
import { slider, soundBox, partStrip, partRows, GAP, splitStrip, splitKeys, splitScale, tabBar, drumStrip, meter, reserveBars, rowRange } from './strips.js';
import { pack, groupBoxes } from './fxpage.js';
import { ownPage } from './tonepage.js';
import { noteName } from './map.js';
import { channel } from './unit.js';

export const PART = 'Part › ';
export const KEY = 'Key › ';

// the tab each kind of item was last on (state.tabOf), gone back to when the item is
export const tabOf = (ctx) => ctx.state.tabOf || (ctx.state.tabOf = {});
// where the head's strips and rows are, kept while the editor runs
const stripAt = {};
export const stripOf = (k) => stripAt[k] || (stripAt[k] = {});
// the parts whose rows are open in PARTS
export const openParts = (ctx, tab) => { const o = ctx.state.open || (ctx.state.open = {}); return o[tab] || (o[tab] = []); };

// the part whose row is scrolled into view, taken once: the one picked, or the one chosen on a tab just opened
const revealed = (ctx, D) => {
	const st = ctx.state, on = `${st.mode}/${st.sub[st.mode]}`, r = st.reveal;
	st.reveal = null;
	if (st.rowsOn === on)
		return r;
	st.rowsOn = on;
	return r ?? cur(ctx, D);
};

// the part chosen, and one chosen: the state's, or the description's own
const cur = (ctx, D) => (D && D.cur ? D.cur() : ctx.state.part);
const choose = (ctx, D, p) => { if (D && D.choose) D.choose(p); else ctx.state.part = p; };
const wordOf = (D) => D.word || 'Part';
// the number's column, as wide as its heading
const numW = (D) => Math.max(44, Math.round(7.5 * wordOf(D).length + 14));
const watchOf = (D, p) => { const w = D.watch && D.watch(p); return !w ? null : typeof w === 'function' ? w : watchStore(D.S, w); };

// PARTS opened with a part's row open, outlined and scrolled into view
export function openPart(ctx, tab, p, sub = 'Parts', D = null) {
	const st = ctx.state, open = openParts(ctx, tab);
	choose(ctx, D, p);
	st.reveal = p;
	if (!open.includes(p))
		st.open[tab] = [...open, p];
	ctx.goto(tab, sub);
}

// The frame of a set of parts: its crumb and, under it, the part's sound's; row 2 the part strip, or the sound's own
// strip; the sidebar the set and its parts.  o.parts and o.mixer the sub-pages PARTS and MIXER are (a part's right click opens it there)
export function partsFrame(ctx, tab, sub, D, o = {}) {
	const st = ctx.state, T = tabOf(ctx);
	const onPart = sub.startsWith(PART);
	if (!onPart)
		T[tab] = sub;
	const set = { pos: D.set.pos, name: D.set.name, list: D.set.list, sub: D.tops.some(([s]) => s === T[tab]) ? T[tab] : D.tops[0][0] };
	const nameOf = (p, i = D.info(p)) => i.name || (i.used ? '—' : '(no sound)');
	const here = cur(ctx, D);
	// (the tab a part's row opens on, as its tab is called)
	const rows = (D.tops.find(([s]) => s === (o.parts || 'Parts')) || [null, 'PARTS'])[1];
	const list = () => D.parts.map((p) => ({ pos: D.info(p).n, name: nameOf(p), sel: p === here, go: () => D.edit(p) }));
	let F;
	if (!onPart) {
		F = { crumbs: [set], tabs: D.tops, tabsFirst: true,
			strip: sub === D.listTab ? null : partStrip(D.parts.map((p) => {
				const i = D.info(p);
				return { n: i.n, ch: i.ch, bank: i.bank, name: i.name, rhythm: i.rhythm, idle: !i.used, here: here === p, word: wordOf(D).toUpperCase(),
					pick: () => { choose(ctx, D, p); st.reveal = p; ctx.render(); },
					menu: () => [{ label: `Open in ${rows[0]}${rows.slice(1).toLowerCase()}`, run: () => openPart(ctx, tab, p, o.parts || 'Parts', D) },
						{ label: 'Open in Mixer', run: () => { choose(ctx, D, p); ctx.goto(tab, o.mixer || 'Mixer'); } },
						D.edit && D.canEdit(p) ? { label: `Edit ${i.rhythm ? D.rhythmWord || 'rhythm set' : D.soundWord || 'patch'}`, run: () => D.edit(p) } : null,
						...[[D.mute, 'Mute', 'Unmute'], [D.solo, 'Solo', 'Unsolo']].filter(([f]) => f && f(p)).map(([f, on, off]) =>
							({ label: f(p).on ? off : on, run: () => { f(p).toggle(); ctx.render(); } }))].filter(Boolean) };
			}), stripOf(`parts:${tab}`)) };
	} else {
		const part = { part: here, pos: D.info(here).n, list };
		F = (D.sound && D.sound(sub, [set], part)) || { crumbs: [set, { pos: part.pos, name: nameOf(here), sub, list }], tabs: null, strip: null };
	}
	const onKey = onPart && sub.slice(PART.length).startsWith(KEY);
	// the tree: each part's info worked out once
	const tree = () => {
		const infos = new Map(D.parts.map((p) => [p, D.info(p)]));
		return [{ d: 0, pos: set.pos, name: set.name, sel: !onPart, open: true, go: () => ctx.goto(tab, set.sub) },
			...D.parts.filter((p) => st.showAll || infos.get(p).used || (onPart && p === here)).flatMap((p) => {
				const mine = onPart && p === here, i = infos.get(p);
				return [{ d: 1, pos: i.n, name: nameOf(p, i), sel: mine && !onKey, empty: !i.used, open: i.rhythm && D.sound && D.canEdit(p) ? mine : undefined,
					go: () => (D.sound && D.canEdit(p) ? D.edit(p) : openPart(ctx, tab, p, o.parts || 'Parts', D)) },
				...(mine && F.keys ? F.keys(2) : [])];
			})];
	};
	return { ...F, all: !!F.all || D.parts.some((p) => !D.info(p).used), tree };
}

// a part's sound in its row: the mixer's name box on one line, following its sound's name
const soundOf = (D, p) => {
	const box = () => { const i = D.info(p); return soundBox(i.bank, i.name, i.rhythm, (e) => D.pick(p, e), 'Choose what the part plays'); };
	return watchOf(D, p) ? live(watchOf(D, p), box) : box();
};

// a part's control on the channel it takes, drawn again when it takes another
const onChannel = (D, p, f) => live(watchStore(D.S, D.at(p), (q) => !q || /channel|MIDI Ch$|^Receive (MIDI|PORT)/i.test(q.name)), () => { const c = D.chan(p); return c ? f(c) : h('span'); });

// a part's M and S, in its row or its mixer strip: those the machine has, or null for neither
// D.msWatch(p): what the two are drawn again on, where nothing else on the page follows them (else the page is)
export function muteSolo(ctx, D, p) {
	if (!(D.mute && D.mute(p)) && !(D.solo && D.solo(p)))
		return null;
	const press = (x) => (e) => { e.stopPropagation(); x.toggle(); if (!D.msWatch) ctx.render(); };
	const build = () => {
		const m = D.mute && D.mute(p), s = D.solo && D.solo(p);
		return h('div', { class: 'ms' }, m ? h('button', { class: 'm' + (m.on ? ' on' : ''), title: m.title || 'Mute', onclick: press(m) }, 'M') : null,
			s ? h('button', { class: 's' + (s.on ? ' on' : ''), title: 'Solo', onclick: press(s) }, 'S') : null);
	};
	return D.msWatch ? live(D.msWatch(p), build, { lazy: true }) : build();
}

// An open row's groups (fxpage.js's: tonekit.js's kit makes them) as boxes, packed on the rows' width, a line's boxes
// sharing what it leaves where they take most of it
export function partBoxes(ctx, tab, ...groups) {
	const w = (stripOf(`rows:${tab}`).w || 1344) - 54, gs = groups.flat(3).filter(Boolean);
	// (a line's boxes share what it leaves only where they take most of it: a few small boxes keep their size)
	const cols = (l) => l.reduce((a, g) => a + (g.n || g.cols || (g.items || []).reduce((b, i) => b + (i.cols || 1), 0)), 0);
	return gs.length ? h('div', { class: 'tgroups' }, groupBoxes(pack(gs, w), undefined, (l) => cols(l) * 68 >= 0.7 * w)) : null;
}

// PARTS' views for the tours (pageshots.js, pagetrees.js): a part's row open, on each of its tabs in turn
export function partsViews(ctx, tab, D, p = D.parts[0]) {
	if (!D.body)
		return [];
	const st = ctx.state;
	return Object.keys(D.body(p)).map((t) => ({ name: `Open ${t.replace(/[^A-Za-z0-9]+/g, ' ').trim()}`, show: () => {
		(st.open || (st.open = {}))[tab] = [p];
		st.partTab = t;
		ctx.render();
		if (D.opened)
			D.opened(p);
	} }));
}

// PARTS: the parts as thin rows of their essentials, each opened to its other values under tabs of their own, one
// tab for every open row (state.partTab), a row as tall on every tab
export function partList(ctx, tab, D) {
	const S = D.S, st = ctx.state, open = openParts(ctx, tab);
	const first = D.at(D.parts[0]);
	const has = (n) => S.map.has(first.id, n) && !S.map.param(first.id, n).absent;
	const splitsTab = D.splitTab || (D.tops.find(([s]) => /^Splits$/i.test(s)) || [])[0];
	const H = {
		// (a send at nothing is dimmed, as a value about a middle is at its middle)
		slider: (n, t, w, pri, o) => (has(n) ? { t, w, pri, cell: (p) => slider(S, D.at(p.n), n, { ...(/chorus|reverb|delay|send/i.test(n) ? { def: S.param(D.at(p.n), n).min } : {}), ...o }) } : null),
		pick: (n, t, w, pri, o = {}) => (has(n) ? { t, w, pri, cell: (p) => select(S, D.at(p.n), n, { label: '', ...o }) } : null),
		num: (n, t, w, pri) => (has(n) ? { t, w, pri, cell: (p) => num(S, D.at(p.n), n, { label: '', w: w - 24 }) } : null),
		sound: { t: 'Sound', w: 270, flex: true, least: 150, cell: (p) => soundOf(D, p.n) },
		// its channel's: drawn again when the part takes another
		bend: D.chan ? { t: 'Bend', w: 80, pri: 0.3, cell: (p) => onChannel(D, p.n, (c) => hslider(D.C, c, 'Bend', { label: '', w: 68, spring: 8192, title: `Pitch bend, channel ${c.ch + 1}` })) } : null,
		meter: D.chan ? { t: '', w: 'gap', min: 110, pri: 0.1, cell: (p) => onChannel(D, p.n, (c) => meter(D.C, c)) } : GAP,
		// its key range small, where the set's parts have one: a click goes to SPLITS, the part chosen
		keys: D.split && splitsTab ? { t: 'Keys', w: 100, pri: 1, cell: (p) => {
			const N = typeof D.split.names === 'function' ? D.split.names(p.n) : D.split.names, at = D.at(p.n);
			const v = (n) => (n && !S.param(at, n).absent ? S.get(at, n) : 0);
			return rowRange(S, at, () => { const lo = v(N.lower), hi = v(N.upper) + 1; return [lo / 128, hi / 128, (lo - v(N.fadeLower)) / 128, (hi + v(N.fadeUpper)) / 128]; },
				D.split.color ? D.split.color(p.n) : null, () => { choose(ctx, D, p.n); st.reveal = p.n; ctx.goto(tab, splitsTab); });
		} } : null,
		gap: GAP,
	};
	const all = [
		{ t: wordOf(D), w: numW(D), cell: (p) => h('span', { class: 'pno' }, D.info(p.n).n) },
		...D.cols(H),
		D.extra ? { t: '', w: 52, cell: (p) => D.extra(p.n) } : null,
		D.mute || D.solo ? { t: '', w: D.mute && D.solo ? 60 : 34, cell: (p) => muteSolo(ctx, D, p.n) } : null,
		D.edit ? { t: '', w: 56, cell: (p) => (D.canEdit(p.n) ? h('button', { class: 'go', title: 'Edit what the part plays', onclick: () => D.edit(p.n) }, 'EDIT') : null) } : null,
	].filter(Boolean);
	const reveal = revealed(ctx, D);
	const body = (p) => {
		const built = Object.entries(D.body(p)).map(([t, f]) => [t, [f()].flat(3).filter(Boolean)]).filter(([, cells]) => cells.length);
		if (!built.length)
			return [];
		const on = built.find(([t]) => t === st.partTab) || built[0];
		// (a tab of boxes stands as it is, not in a band)
		const boxes = on[1].length === 1 && hasClass(on[1][0], 'tgroups');
		// (one tab alone needs no bar)
		return [built.length > 1 ? tabBar(built.map(([t]) => [t, t]), on[0], (t) => { st.partTab = t; ctx.render(); }) : null, boxes ? on[1][0] : band(null, ...on[1])];
	};
	return [partRows(all, D.parts.map((p) => ({ key: p, n: p, open: open.includes(p), here: cur(ctx, D) === p, idle: !D.info(p).used, reveal: reveal === p,
		toggle: D.body ? () => {
			const was = open.includes(p);
			st.open[tab] = was ? open.filter((x) => x !== p) : [...open, p];
			ctx.render();
			if (!was && D.opened)
				D.opened(p);
		} : null,
		body: D.body ? () => body(p) : null })), stripOf(`rows:${tab}`))];
}

// VOICE RESERVE's bars, taller by the title row their box does without
export const RESERVE_H = 58 + 21;

// A set's own tab (D.listTab): its own values as sections in one row (tonepage.js's own page), over its parts' rows
// as PARTS has them.  o:
//   key, shown   the page's name and what it shows (tonepage.js ownPage)
//   title        the first section's (PERFORMANCE), name its name's item { node, cols, h } (or its items, an array),
//                tools its bar's buttons
//   sections     the sections after it (MASTER), each as ownPage takes them
//   flush        a row of one section as wide as the page (ownPage's)
//   reserve      { S, at, names (a part's parameter each), of (the unit's voices, where the sum is told against them) }:
//                VOICE RESERVE, a bar a part in a box with no title, last in the row and the first to go under it
export function setTab(ctx, tab, D, o) {
	const R = o.reserve && o.reserve.names.length ? o.reserve : null;
	const own = { id: 'OWN', title: o.title, tools: o.tools || [], forms: [{ lines: [[{ title: o.title[0] + o.title.slice(1).toLowerCase(), items: Array.isArray(o.name) ? o.name : [o.name] }]] }] };
	const reserve = R ? { id: 'RESERVE', title: 'VOICE RESERVE', watch: watchStore(R.S, R.at, (q) => !q || R.names.includes(q.name)),
		tag: () => { const n = R.names.reduce((a, x) => a + R.S.get(R.at, x), 0); return R.of ? `${n} of ${R.of} voices kept` : `${n} voices kept`; },
		forms: [{ lines: [[{ title: false, node: h('div', { class: 'ctl tgrow' }, reserveBars(R.S, R.at, R.names, { h: RESERVE_H })),
			cols: Math.max(R.names.length > 8 ? 6 : 3, Math.ceil(R.names.length * 14 / 68)), h: 58 }]] }] } : null;
	const top = [own, ...(o.sections || [])].filter(Boolean);
	return [ownPage({ key: o.key, shown: o.shown, top: true, flush: !!o.flush, rows: [[...top, reserve].filter(Boolean)], narrow: [top, ...(reserve ? [[reserve]] : [])],
		again: () => ctx.render(false) }), ...partList(ctx, tab, D)];
}

// a table's first columns, kept at its left: the part and its sound, its bank small before its name
const leadCols = (D, w = 230) => {
	const name = (p) => () => { const i = D.info(p); return h('div', { class: 'pname' }, h('small', { class: i.rhythm ? 'rhy' : null }, i.bank || ''), h('span', {}, i.name || '—')); };
	return [{ t: wordOf(D), w: numW(D), lead: true, cell: (p) => h('span', { class: 'pno' }, D.info(p.n).n) },
		{ t: 'Sound', w, lead: true, cell: (p) => (watchOf(D, p.n) ? live(watchOf(D, p.n), name(p.n)) : name(p.n)()) }];
};

// a table's column of switches headed by its label, which sets or clears the column (set); name the switches'
export const colSwitch = (name, label, set) => h('span', { class: 'colsw', title: `${name}: set or clear the column`, onclick: set }, label);

// MIDI: every part's channel, receive switch and receive filters in one table, a part a row, a filter a column of
// toggles, in groups (the part's own, what it receives; a description's column may name its own, g); a column's
// heading sets or clears the column
export function midiTable(ctx, D) {
	const S = D.S, st = ctx.state;
	const two = (q) => q.max - q.min === 1;
	// a column's parameter: one for every part, or each part's own (q(p): the parts in one block, a parameter a part)
	const col = ({ q, at, label }) => {
		const Q = (p) => (typeof q === 'function' ? q(p) : q), q0 = Q(D.parts[0]), own = typeof q === 'function';
		const all = () => D.parts.filter((p) => at(p)).filter((p, i, l) => own || l.findIndex((x) => at(x).base === at(p).base) === i);
		return { t: label, w: two(q0) ? 56 : 76, cls: 'tc', tip: own ? label : q0.name,
			head: two(q0) ? colSwitch(own ? label : q0.name, label, () => {
				const on = all().some((p) => !S.get(at(p), Q(p)));
				S.group(() => all().forEach((p) => S.set(at(p), Q(p), on ? Q(p).max : Q(p).min)));
			}) : null,
			cell: (p) => { const a = at(p.n), x = Q(p.n); return !a ? null : two(x) ? toggle(S, a, x, { label: '' }) : select(S, a, x, { label: '', dim: (v, t) => t === 'OFF' }); } };
	};
	// (a column's group: the description's, else the part's own before what it receives)
	const cols = [...leadCols(D, 190), ...D.midi.map((m) => ({ ...col(m), g: m.g || (/^(Channel|Receive|Switch|MIDI ?\d|MIDI port)$/i.test(m.label) ? 'Part' : 'Receives') }))];
	const reveal = revealed(ctx, D);
	return [partRows(cols, D.parts.map((p) => ({ key: p, n: p, here: cur(ctx, D) === p, idle: !D.info(p).used, reveal: reveal === p })), {}, { spread: true, cls: 'midi' })];
}

// TONE: every part's tuning and its offsets to its sound (the filter, the envelope, the vibrato) in one table, a part
// a row, a slider each, the columns in groups that share the width
export function toneTable(ctx, D) {
	const S = D.S, first = D.at(D.parts[0]);
	// (a column's group by what it is: a description's third value names another)
	const group = (t) => (/^(Coarse|Fine|Octave|Shift|Key shift)$/i.test(t) ? 'Tune' : /^(Cutoff|Reso)/i.test(t) ? 'Filter' : /^(Attack|Decay|Release)$/i.test(t) ? 'Envelope'
		: /^Vib/i.test(t) ? 'Vibrato' : /^Vel/i.test(t) ? 'Velocity' : '');
	const cols = [...leadCols(D), ...D.tone.filter(([n]) => n && S.map.has(first.id, n) && !S.map.param(first.id, n).absent).map(([n, t, g]) =>
		({ t: t.replace(/^(Vib|Vel) /i, '').replace(/^./, (c) => c.toUpperCase()), g: g ?? group(t), w: 76, cell: (p) => slider(S, D.at(p.n), n) }))];
	const reveal = revealed(ctx, D);
	return [partRows(cols, D.parts.map((p) => ({ key: p, n: p, here: cur(ctx, D) === p, idle: !D.info(p).used, reveal: reveal === p })), {}, { spread: true, cls: 'tone' })];
}

// SPLITS: a part a row, its number, channel and sound, then its key range over all 128 keys, under one keyboard in
// the heading row, and its velocity range over 1 to 127 where it has one, the keys narrower beside it
const VEL_W = 256;
export function splitsTable(ctx, D) {
	const S = D.S, st = ctx.state;
	const name = (p) => () => { const i = D.info(p); return h('div', { class: 'pname' }, h('small', { class: i.rhythm ? 'rhy' : null }, i.bank), h('span', {}, i.name || '—')); };
	const namesOf = (p) => (typeof D.split.names === 'function' ? D.split.names(p) : D.split.names);
	const fades = !!namesOf(D.parts[0]).fadeLower, vel = D.split.vel, kw = vel ? 976 - VEL_W : 976;
	const grab = (p) => () => choose(ctx, D, p);
	const cols = [
		{ t: wordOf(D), w: numW(D), cell: (p) => h('span', { class: 'pno' }, D.info(p.n).n) },
		{ t: 'Ch', w: 56, cell: (p) => h('span', { class: 'pno' }, D.info(p.n).ch.replace(/^CH /, '')) },
		{ t: D.split.soundT || 'Sound', w: D.split.soundW || 220, cell: (p) => (watchOf(D, p.n) ? live(watchOf(D, p.n), name(p.n)) : name(p.n)()) },
		...(D.split.cols || []),
		{ t: 'Key range', w: kw, head: h('div', {}, splitKeys({ w: kw - 16, title: fades ? 'Key range and fades: drag an end, or a fade’s dot' : 'Key range: drag an end' })),
			cell: (p) => splitStrip(S, D.at(p.n), namesOf(p.n), { w: kw - 16, color: D.split.color ? D.split.color(p.n) : null, grab: grab(p.n) }) },
		vel ? { t: 'Velocity', w: VEL_W, head: h('div', {}, splitScale({ w: VEL_W - 16, lo: 1, hi: 127, title: 'Velocity range: drag an end' })),
			cell: (p) => splitStrip(S, D.at(p.n), vel(p.n), { w: VEL_W - 16, lo: 1, hi: 127, color: D.split.color ? D.split.color(p.n) : null, grab: grab(p.n) }) } : null,
	].filter(Boolean);
	const reveal = revealed(ctx, D);
	return [partRows(cols, D.parts.map((p) => ({ key: p, n: p, here: cur(ctx, D) === p, idle: !D.info(p).used, reveal: reveal === p })), {}, { fixed: true, cls: 'splits' })];
}

// A rhythm set's (a drum set's) frame: its crumb after `crumbs` and, on a key's pages, the key's; row 2 its keys, each
// named on a slant; a played key chooses the key while the page follows the keys.  keys(d): its keys as the sidebar's
// rows.  The sub-pages are led by `pre` (a part's 'Part › '), a key's by KEY after it.
//   R: { S, name (the set's), pos, lo, hi (its keys), keyName(n), watch(n) (the leaf a key's name follows), setTabs
//        [[tail, label]...], keyTabs [[tail, label]...] (tails after KEY; null: a key's pages have none), first (the
//        set's first tail), list }
//   and where a key's pages are not its tabs: keyTails (every tail a key's page may have, the first gone to where the
//   key's last is not among them), keyOwn (the tail the key's crumb goes to), crumb (one, or several, after the key's), chips() (a
//   row under the keys on a key's pages), takers(at) (on a key's pages, the keys as takers of what row 2 and the
//   pipeline carry: tonepage.js keyTakers); setChips() (a row under the keys on the set's own pages, in place of its
//   tabs)
export function keysFrame(ctx, sub, pre, crumbs, R) {
	const st = ctx.state, T = tabOf(ctx);
	const tail = sub.slice(pre.length), onKey = tail.startsWith(KEY);
	if (onKey)
		T.key = tail.slice(KEY.length);
	const all = Array.from({ length: R.hi - R.lo + 1 }, (_, i) => R.lo + i);
	const tails = R.keyTails || R.keyTabs.map(([k]) => k);
	const at = stripOf(`keys:${st.mode}:${pre}`), takers = onKey && R.takers ? R.takers(at) : {};
	const keySub = () => pre + KEY + (tails.includes(T.key) ? T.key : tails[0]);
	const goKey = (n, play = true) => {
		st.key = n;
		// (a key followed as it is played is the place shown changed, not a new one)
		ctx.goto(st.mode, keySub(), play ? false : 'replace');
		if (play)
			ctx.audition(n);
	};
	// the sidebar's rows: the keys with a name, every key where the unassigned are shown
	const keys = (d) => all.filter((n) => !d || st.showAll || R.keyName(n) || (onKey && n === st.key))
		.map((n) => ({ d, pos: noteName(n), name: R.keyName(n), sel: onKey && n === st.key, empty: !R.keyName(n), go: () => goKey(n) }));
	return {
		crumbs: [...crumbs, { pos: R.pos, name: R.name, sub: pre + R.setTabs[0][0], list: R.list },
			...(onKey ? [{ pos: noteName(st.key), name: R.keyName(st.key), sub: R.keyOwn ? pre + KEY + R.keyOwn : keySub(), list: () => keys(0) }] : []),
			...(onKey && R.crumb ? [R.crumb].flat() : [])],
		strip: ((strip) => (onKey && R.chips ? [strip, R.chips()] : !onKey && R.setChips ? [strip, R.setChips()] : strip))(drumStrip({ lo: R.lo, hi: R.hi, name: R.keyName, cur: onKey ? st.key : null, pick: goKey,
			at, ...takers, watch: R.watch ? all.map((n) => R.watch(n)).filter(Boolean) : [] })),
		tabs: onKey ? R.keyTabs && R.keyTabs.map(([k, l]) => [pre + KEY + k, l]) : R.setChips ? null : R.setTabs.map(([k, l]) => [pre + k, l]),
		keys, all: all.some((n) => !R.keyName(n)),
		heard: (n, ch, port) => { if (onKey && n !== st.key && n >= R.lo && n <= R.hi && channel(ctx) === port * 16 + ch) goKey(n, false); },
	};
}
