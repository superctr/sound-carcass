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
//                ("rhythm set")
//   set          { pos, name, list() (its neighbours, where it has them) } the set's crumb; tops [[sub, label]...] its own tabs
//   sound(sub, crumbs, o)  the frame of a part's sound's pages (sub led by PART), or null where it has none
//   C, chan(p)   the channels' state (channels.js) and the channel a part takes, where its row shows its bend and
//                its meter
//   cols(h)      PARTS' columns between the part's number and the buttons, in their order: h.sound (its sound),
//                h.bend (its channel's pitch bend), h.meter (its activity, in what is left of the width),
//                h.slider, h.pick and h.num (name, heading, width, priority: null where the part has no such
//                parameter), h.gap (what is left of the width), or a column of its own { t, w, pri, cell(row) }
//   mute(p), solo(p)  { on, toggle() } or null
//   extra(p)     nodes before mute and solo (an EFX button)
//   body(p)      an open row's tabs { NAME: () => cells }
//   midi         MIDI's columns [{ q (a parameter, or q(p) each part's own), label, at(p) -> leaf or null }], rebind(render) what redraws it
//   tone         TONE's columns [[parameter name, heading]...]: a part's tuning and its offsets to its sound
//   split        { names (lower, upper, fadeLower, fadeUpper; or names(p) each part's own), color(p) }
//   opened(p)    a row opened, where it needs more read from the unit

import { h, live, watchStore, select, toggle, num, band, line, hslider } from './ui.js';
import { slider, soundBox, partStrip, partRows, GAP, splitStrip, splitKeys, tabBar, drumStrip, meter } from './strips.js';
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
	const list = () => D.parts.map((p) => ({ pos: D.info(p).n, name: nameOf(p), sel: p === here, go: () => D.edit(p) }));
	let F;
	if (!onPart) {
		F = { crumbs: [set], tabs: D.tops,
			strip: partStrip(D.parts.map((p) => {
				const i = D.info(p);
				return { n: i.n, ch: i.ch, bank: i.bank, name: i.name, rhythm: i.rhythm, idle: !i.used, here: here === p,
					pick: () => { choose(ctx, D, p); st.reveal = p; ctx.render(); },
					menu: () => [{ label: 'Open in Parts', run: () => openPart(ctx, tab, p, o.parts || 'Parts', D) },
						{ label: 'Open in Mixer', run: () => { choose(ctx, D, p); ctx.goto(tab, o.mixer || 'Mixer'); } },
						D.edit && D.canEdit(p) ? { label: `Edit ${i.rhythm ? D.rhythmWord || 'rhythm set' : 'patch'}`, run: () => D.edit(p) } : null,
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

// PARTS: the parts as thin rows of their essentials, each opened to its other values under tabs of their own, one
// tab for every open row (state.partTab), a row as tall on every tab
export function partList(ctx, tab, D) {
	const S = D.S, st = ctx.state, open = openParts(ctx, tab);
	const first = D.at(D.parts[0]);
	const has = (n) => S.map.has(first.id, n) && !S.map.param(first.id, n).absent;
	const H = {
		slider: (n, t, w, pri, o) => (has(n) ? { t, w, pri, cell: (p) => slider(S, D.at(p.n), n, o) } : null),
		pick: (n, t, w, pri, o = {}) => (has(n) ? { t, w, pri, cell: (p) => select(S, D.at(p.n), n, { label: '', ...o }) } : null),
		num: (n, t, w, pri) => (has(n) ? { t, w, pri, cell: (p) => num(S, D.at(p.n), n, { label: '', w: w - 24 }) } : null),
		sound: { t: 'Sound', w: 280, cell: (p) => soundOf(D, p.n) },
		// its channel's: drawn again when the part takes another
		bend: D.chan ? { t: 'Bend', w: 96, cell: (p) => onChannel(D, p.n, (c) => hslider(D.C, c, 'Bend', { label: '', w: 84, spring: 8192, title: `Pitch bend, channel ${c.ch + 1}` })) } : null,
		meter: D.chan ? { t: '', w: 'gap', cell: (p) => onChannel(D, p.n, (c) => meter(D.C, c)) } : GAP,
		gap: GAP,
	};
	const all = [
		{ t: 'Part', w: 44, cell: (p) => h('span', { class: 'pno' }, D.info(p.n).n) },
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
		const on = built.find(([t]) => t === st.partTab) || built.find(([t]) => t === 'TONE') || built[0];
		return [tabBar(built.map(([t]) => [t, t]), on[0], (t) => { st.partTab = t; ctx.render(); }), band(null, ...on[1])];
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

// MIDI: every part's channel, receive switch and receive filters in one table, a part a row, a filter a column of
// toggles; a column's heading sets or clears the column
export function midiTable(ctx, D) {
	const S = D.S, st = ctx.state;
	const two = (q) => q.max - q.min === 1;
	// a column's parameter: one for every part, or each part's own (q(p): the parts in one block, a parameter a part)
	const col = ({ q, at, label }) => {
		const Q = (p) => (typeof q === 'function' ? q(p) : q), q0 = Q(D.parts[0]), own = typeof q === 'function';
		const all = () => D.parts.filter((p) => at(p)).filter((p, i, l) => own || l.findIndex((x) => at(x).base === at(p).base) === i);
		return { t: label, w: two(q0) ? 64 : 84, cls: 'tc', tip: own ? label : q0.name,
			head: two(q0) ? h('span', { class: 'colsw', title: `${own ? label : q0.name}: set or clear the column`, onclick: () => {
				const on = all().some((p) => !S.get(at(p), Q(p)));
				S.group(() => all().forEach((p) => S.set(at(p), Q(p), on ? Q(p).max : Q(p).min)));
			} }, label) : null,
			cell: (p) => { const a = at(p.n), x = Q(p.n); return !a ? null : two(x) ? toggle(S, a, x, { label: '' }) : select(S, a, x, { label: '' }); } };
	};
	const name = (p) => () => h('div', { class: 'pname' }, D.info(p).name || '—');
	const cols = [
		{ t: 'Part', w: 44, cell: (p) => h('span', { class: 'pno' }, D.info(p.n).n) },
		{ t: 'Sound', w: 200, cell: (p) => (watchOf(D, p.n) ? live(watchOf(D, p.n), name(p.n)) : name(p.n)()) },
		...D.midi.map(col),
	];
	const reveal = revealed(ctx, D);
	return [partRows(cols, D.parts.map((p) => ({ key: p, n: p, here: cur(ctx, D) === p, idle: !D.info(p).used, reveal: reveal === p })), {}, { fixed: true, cls: 'midi' })];
}

// TONE: every part's tuning and its offsets to its sound (the filter, the envelope, the vibrato) in one table, a part
// a row, a slider each
export function toneTable(ctx, D) {
	const S = D.S, first = D.at(D.parts[0]);
	const name = (p) => () => h('div', { class: 'pname' }, D.info(p).name || '—');
	const cols = [
		{ t: 'Part', w: 44, cell: (p) => h('span', { class: 'pno' }, D.info(p.n).n) },
		{ t: 'Sound', w: 200, cell: (p) => (watchOf(D, p.n) ? live(watchOf(D, p.n), name(p.n)) : name(p.n)()) },
		...D.tone.filter(([n]) => n && S.map.has(first.id, n) && !S.map.param(first.id, n).absent).map(([n, t]) => ({ t, w: 104, cell: (p) => slider(S, D.at(p.n), n) })),
	];
	const reveal = revealed(ctx, D);
	return [partRows(cols, D.parts.map((p) => ({ key: p, n: p, here: cur(ctx, D) === p, idle: !D.info(p).used, reveal: reveal === p })), {}, { fixed: true, cls: 'tone' })];
}

// SPLITS: a part a row, its number, channel and sound, then its key range over all 128 keys, under one keyboard in
// the heading row
export function splitsTable(ctx, D) {
	const S = D.S, st = ctx.state;
	const name = (p) => () => { const i = D.info(p); return h('div', { class: 'pname' }, h('small', { class: i.rhythm ? 'rhy' : null }, i.bank), h('span', {}, i.name || '—')); };
	const namesOf = (p) => (typeof D.split.names === 'function' ? D.split.names(p) : D.split.names);
	const fades = !!namesOf(D.parts[0]).fadeLower;
	const cols = [
		{ t: 'Part', w: 44, cell: (p) => h('span', { class: 'pno' }, D.info(p.n).n) },
		{ t: 'Ch', w: 56, cell: (p) => h('span', { class: 'pno' }, D.info(p.n).ch.replace(/^CH /, '')) },
		{ t: 'Sound', w: 220, cell: (p) => (watchOf(D, p.n) ? live(watchOf(D, p.n), name(p.n)) : name(p.n)()) },
		{ t: 'Key range', w: 976, head: h('div', {}, splitKeys({ title: fades ? 'Key range and fades: drag an end, or a fade’s dot' : 'Key range: drag an end' })),
			cell: (p) => splitStrip(S, D.at(p.n), namesOf(p.n), { color: D.split.color ? D.split.color(p.n) : null, grab: () => choose(ctx, D, p.n) }) },
	];
	const reveal = revealed(ctx, D);
	return [partRows(cols, D.parts.map((p) => ({ key: p, n: p, here: cur(ctx, D) === p, idle: !D.info(p).used, reveal: reveal === p })), {}, { fixed: true, cls: 'splits' })];
}

// A rhythm set's (a drum set's) frame: its crumb after `crumbs` and, on a key's pages, the key's; row 2 its keys, each
// named on a slant; a played key chooses the key while the page follows the keys.  keys(d): its keys as the sidebar's
// rows.  The sub-pages are led by `pre` (a part's 'Part › '), a key's by KEY after it.
//   R: { S, name (the set's), pos, lo, hi (its keys), keyName(n), watch(n) (the leaf a key's name follows), setTabs
//        [[tail, label]...], keyTabs [[tail, label]...] (tails after KEY), first (the set's first tail), list }
export function keysFrame(ctx, sub, pre, crumbs, R) {
	const st = ctx.state, T = tabOf(ctx);
	const tail = sub.slice(pre.length), onKey = tail.startsWith(KEY);
	T.rhythm = tail;
	if (onKey)
		T.key = tail.slice(KEY.length);
	const all = Array.from({ length: R.hi - R.lo + 1 }, (_, i) => R.lo + i);
	const keySub = () => pre + KEY + (R.keyTabs.some(([k]) => k === T.key) ? T.key : R.keyTabs[0][0]);
	const goKey = (n, play = true) => {
		st.key = n;
		ctx.goto(st.mode, keySub());
		if (play)
			ctx.audition(n);
	};
	// the sidebar's rows: the keys with a name, every key where the unassigned are shown
	const keys = (d) => all.filter((n) => !d || st.showAll || R.keyName(n) || (onKey && n === st.key))
		.map((n) => ({ d, pos: noteName(n), name: R.keyName(n), sel: onKey && n === st.key, empty: !R.keyName(n), go: () => goKey(n) }));
	return {
		crumbs: [...crumbs, { pos: R.pos, name: R.name, sub: pre + R.setTabs[0][0], list: R.list },
			...(onKey ? [{ pos: noteName(st.key), name: R.keyName(st.key), sub: keySub(), list: () => keys(0) }] : [])],
		strip: drumStrip({ lo: R.lo, hi: R.hi, name: R.keyName, cur: onKey ? st.key : null, pick: goKey, at: stripOf(`keys:${st.mode}:${pre}`),
			watch: R.watch ? all.map((n) => R.watch(n)).filter(Boolean) : [] }),
		tabs: onKey ? R.keyTabs.map(([k, l]) => [pre + KEY + k, l]) : R.setTabs.map(([k, l]) => [pre + k, l]),
		keys, all: all.some((n) => !R.keyName(n)),
		heard: (n, ch, port) => { if (onKey && n !== st.key && n >= R.lo && n <= R.hi && channel(ctx) === port * 16 + ch) goKey(n, false); },
	};
}
