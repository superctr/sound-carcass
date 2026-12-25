// The sound tabs' pages of a synth whose patch is tones under one common block, whose performance (or multitimbre) is
// parts in one area and whose rhythm set is a tone, or a few waves, on each key: PATCH (the patch's own pages, a tone's
// on the tone page or PALETTE, its effects), PERFORMANCE and MULTITIMBRE (the area's own page over the parts' rows,
// PARTS, TONE, MIDI, SPLITS and the description's own, MIXER, EFFECTS, and a part's sound's pages) and RHYTHM (the
// set's own pages, a key's at a block, or its waves', or its own page, its effects).  No machine's knowledge here: a
// machine's description says what its pages hold, and these lay them out.
//
// patchPage(D), perfPage(D, tab), rhythmPage(D) -> the page for machine.sounds; patchPart(D), rhythmPart(D) a patch's
// and a rhythm set's pages under another page's.  D, the machine's description:
//   tones      { blocks, keyBlocks, from, keyFrom }: a tone's blocks and a rhythm key's on the tone page and PALETTE,
//              and the tabs PALETTE had before with the block that holds each (a place kept from them; keyFrom a key's
//              where it has waves); default the tone kit's blocks, none kept
//   tone       the tone pages' builders: { tone, palette, patch, chips, key, keyOwn, keyChips, keyTakers, keyPalette },
//              each (ctx, P or R, ..., H) with H what these pages know (knows below; D.knows more of it)
//   toneName(t) a tone's name (default "Tone 1")
//   patchAt(ctx, part), patchIn(ctx, at), rhythmAt(ctx, part), rhythmIn(ctx, at)
//              a patch's and a rhythm set's leaves, of a part (null: the patch or rhythm mode's) or in an area (default
//              common and tones; the rhythm part's set)
//   curve, filterOf, keyFilterOf
//              the velocity curve's picker and the filter's graph of a tone and of a rhythm key (ctx, at, o)
//   plays(ctx, p)   what part p plays, as COPY FROM…'s parts list names it
//   parts(ctx, kind) COPY FROM…'s parts list where the machine keeps its own (default: the performance's parts that
//              play the kind, the rhythm part alone a rhythm set)
//   joined     blocks that follow one another are read in one request (the unit answers it in messages as its
//              buffer fills)
//   nameLen    the characters of a performance's and a part's name (default the map's 12)
//   patch      { effects: { page(ctx, P), views(ctx, P) }, reads(ctx, s) -> more blocks read with the patch on its
//              sub-page s, or read(ctx, s, P) -> all of them; pages { name: { when(ctx), build(ctx, P, H), multi } } its
//              own pages besides Common and Effects, where present (multi: on a patch whose tones play no part);
//              multi(ctx, P) whether a patch's tones play no part, multiPages its pages then, strip(ctx, P) its row 2;
//              pos(ctx) the crumb's place; edited(ctx, at, p) the shell's edit hook }
//   perf       { parts (how many), voices (the unit's, for VOICE RESERVE), sections(ctx, C, kit, tab) (the area's own
//              page's sections beside its name), splits { names (or names(ctx, X)), hint, when(ctx) } (SPLITS: the parts'
//              key ranges), mixer [control...] (a strip's controls between its channel and its level: { pair: [[kind,
//              name, label], [kind, name, label]] } two small knobs or toggles side by side, { knob: [name, label] },
//              { list: name, labels, follow, off }), plays (a regex: the part's parameters that change what MIXER names
//              it by), bank(ctx, p) (what the part plays as its row and strip name it), partName(ctx, p) -> { at,
//              rhythm, name(), named (false: no name read), edits (false: nothing the editor can edit) } (default its
//              temporary patch's or rhythm set's), cols(H, S, X), body(ctx, at, kit) -> [group...] (an open row's
//              boxes), tone, midi (PARTS' and MIDI's columns: [[name, label]...]), effects: { page(ctx, X, tab),
//              views(ctx, X, tab) }, reads(ctx, X, sub) -> more blocks read on the area's own pages; and perfPage's
//              others (below) }
//   rhythm     { keys: [lo, hi], first (the key shown where the one kept is out of range; default lo), named (the
//              characters of a key's own name, where keys have one; true the map's), nameWatch (what names it),
//              name(ctx, R) (the set's name; default its common's), own(ctx, R, kit) and master(ctx, R, kit) -> lines of
//              the set's own page's RHYTHM SET and MASTER, or set(ctx, R) the page, tag (what the set is, in its bar),
//              effects { page(ctx, R, open), views(ctx, R, open) }, reads(ctx, list) -> what a set is read as, given its
//              keys' (default those), or read(ctx, s, R) all of it, waves { n, sub(w, block), of(tail) } (a key of
//              several waves), link(ctx, K) (an edit carried to the waves chosen together), pages { name: { when(ctx),
//              build(ctx, R, H) } } (the set's own pages besides Common, where present), setChips(ctx, R, ctl, H) (under
//              the key strip on them), pos(ctx) }
// Its layout options (perf.mixer, perf.cols, perf.body, perf.sections, rhythm.own and .master's lines) are listed with
// the rest in machine_kit.js.

import { h, knob, select, toggle, nameField, live, watchStore, paneHint } from './ui.js';
import { soundPicker } from './soundbrowser.js';
import { soundTools } from './head.js';
import { range, modeName } from './pagekit.js';
import { mixerBox, levels, mixStrip, stripSound, stripButtons } from './strips.js';
import { PART, KEY, tabOf, openPart, partsFrame, partList, midiTable, splitsTable, keysFrame, muteSolo, toneTable, setTab, partBoxes, partsViews } from './parts.js';
import { toneSub, toneOf, blockCrumb, KEY_BLOCKS, TONE_BLOCKS, copyLeads, fewOwn, kit as tkit } from './tonekit.js';

// ------------------------------------------------------------------ what the pages share

// a patch's leaves in an area that holds one (an edit buffer, a USER slot), a rhythm set's
export const patchIn = (ctx, at) => ({ at, common: ctx.map.child(at, 'Patch Common'), tones: range(4).map((t) => ctx.map.child(at, `Patch Tone (Tone ${t + 1})`)) });
export const rhythmIn = (ctx, at) => ({ at, common: ctx.map.block(at.id).entries.some((e) => e.name === 'Rhythm Common') ? ctx.map.child(at, 'Rhythm Common') : null,
	key: (n) => ctx.map.child(at, `Rhythm Note (Key # ${n})`) });
// a part's patch's leaves (part null: the patch mode's), as the description has them
const patchAt = (ctx, D, part = ctx.part) => (D.patchAt ? D.patchAt(ctx, part) : patchIn(ctx, ctx.map.tempPatch(part)));
// a rhythm set's leaves: the description's for a part (part null: the rhythm mode's), else the rhythm part's
const rhythmAt = (ctx, D, part = ctx.part) => (D.rhythmAt ? D.rhythmAt(ctx, part) : rhythmIn(ctx, ctx.map.tempRhythm(ctx.map.rhythmPart)));

// Blocks that follow one another read in one request: the unit answers a long request in messages as its buffer
// fills, where a request a block costs a message and the unit's wait after it each.  Their leaves are made first, so
// that what arrives has somewhere to go.
function rangeOf(ctx, ats) {
	const ls = ats.map((at) => ctx.store.leaf(at)), first = ls[0], last = ls[ls.length - 1];
	return { range: [first.base, last.base + last.bytes.length - first.base] };
}
const readAll = (ctx, D, ats) => (D.joined ? [rangeOf(ctx, ats)] : ats);

// MIXER, part p chosen (none: the one chosen stays)
export const openMixer = (ctx, p) => { if (p != null) ctx.state.part = ctx.state.revealPart = p; ctx.goto('PERFORMANCE', 'Mixer'); };

// a tone's or a rhythm key's wave by its name, where the machine's tables name its group's waves
export function waveName(ctx, at) {
	const S = ctx.store, g = S.get(at, 'Wave group'), n = S.get(at, 'Wave number');
	const id = ctx.map.has(at.id, 'Wave group ID') ? S.get(at, 'Wave group ID') : (ctx.waveGroups().find((x) => x.type === g) || { id: 1 }).id;
	const names = ctx.waveNames(g, id);
	return names && names[n] ? names[n] : `${S.text(at, 'Wave group')} ${n + 1}`;
}

// ------------------------------------------------------------------ the tone pages

// a machine's tone pages' blocks where its description gives none
const TONES = { blocks: TONE_BLOCKS, keyBlocks: KEY_BLOCKS, from: {} };
const tonesOf = (D) => D.tones || TONES;

// whether a patch's tones are shown all at once, a tone a column (PALETTE), or one at a time (the tone page)
export const palette = (ctx) => !!ctx.state.palette;
const subNow = (ctx) => (ctx.state.sub[ctx.state.mode] || '').replace(PART, '');
// the block the tone pages are on: the one shown, else the one last shown; a rhythm key's likewise
const blockNow = (ctx) => { const T = toneOf(subNow(ctx)); return T ? T.block : ctx.state.toneBlock || 'WG'; };
// (where a key has waves, the block its wave's page is on)
const keyBlockNow = (ctx, D) => {
	const k = subNow(ctx).startsWith(KEY) ? subNow(ctx).slice(KEY.length) : null, V = D.rhythm.waves;
	if (V) { const w = V.of(k); return w ? w.block : ctx.state.keyBlock || 'WG'; }
	return tonesOf(D).keyBlocks.includes(k) ? k : ctx.state.keyBlock || 'WG';
};
// whether a patch is one whose tones play no part (its own pages patch.multiPages, no PALETTE)
const isMulti = (ctx, D, P) => !!(D.patch.multi && D.patch.multi(ctx, P));
// a patch's sub-pages (a part's: part): its own page and the description's others present, a tone's at the block
// shown, its effects; a patch whose tones play no part the description's list
function patchNames(ctx, D, part = ctx.part) {
	if (D.patch.multi && isMulti(ctx, D, patchAt(ctx, D, part)))
		return D.patch.multiPages;
	const own = Object.keys(D.patch.pages || {}).filter((k) => !D.patch.pages[k].multi && (!D.patch.pages[k].when || D.patch.pages[k].when(ctx)));
	return ['Common', ...own, ...[0, 1, 2, 3].map((t) => toneSub(t, blockNow(ctx))), 'Effects'];
}
// a sub-page's label on its tab: the first names the item
export const tabLabel = (sub, first) => (sub === 'Common' ? first : sub.toUpperCase());
// a rhythm key's pages: the key at the block shown, then the key's own page; where a key has waves (rhythm.waves { n,
// sub(w, block), of(tail) -> { w, block } }) its own page, then each wave's at the block shown
const keyTails = (ctx, D) => {
	const V = D.rhythm.waves;
	return V ? ['Key', ...Array.from({ length: V.n }, (_, w) => V.sub(w, keyBlockNow(ctx, D)))] : [keyBlockNow(ctx, D), 'Key'];
};
// every page a key may have (keysFrame's keyTails)
const allTails = (D) => (D.rhythm.waves ? ['Key', ...Array.from({ length: D.rhythm.waves.n }, (_, w) => tonesOf(D).keyBlocks.map((b) => D.rhythm.waves.sub(w, b))).flat()]
	: [...tonesOf(D).keyBlocks, 'Key']);
// a rhythm set's own pages besides Common, where present (rhythm.pages { name: { when(ctx), build(ctx, R, H) } })
const setPages = (ctx, D) => Object.keys(D.rhythm.pages || {}).filter((k) => !D.rhythm.pages[k].when || D.rhythm.pages[k].when(ctx));
// a rhythm set's: its own pages, a key's
const rhythmNames = (ctx, D) => ['Common', ...setPages(ctx, D), ...keyTails(ctx, D).map((k) => KEY + k)];
// a key's first page
const keyFirst = (ctx, D) => KEY + keyTails(ctx, D)[0];

// the banks before COPY FROM…'s own: the performance's other parts that play the kind (the rhythm part alone a rhythm
// set), each by what it plays, and the patch mode's own patch
function partsLeads(ctx, kind, D) {
	return copyLeads(ctx, kind, (p) => D.plays(ctx, p), { parts: () => range(ctx.map.parts).filter((p) => (p === ctx.map.rhythmPart) === (kind === 'RHYTHM SETS')) });
}
// what the tone pages are told: pre the sub-pages' lead ('Part › ' on a performance's part)
const knows = (ctx, pre, D, key = false) => ({ curve: D.curve, filterOf: key ? D.keyFilterOf : D.filterOf, waveName, ...(D.knows || {}),
	patchIn: (at) => (D.patchIn ? D.patchIn(ctx, at) : patchIn(ctx, at)), rhythmIn: (at) => (D.rhythmIn ? D.rhythmIn(ctx, at) : rhythmIn(ctx, at)), parts: (kind) => (D.parts ? D.parts(ctx, kind) : partsLeads(ctx, kind, D)),
	go: (t, block) => ctx.goto(ctx.state.mode, pre + toneSub(t, block || blockNow(ctx))), goCommon: () => ctx.goto(ctx.state.mode, pre + 'Common'),
	goController: () => ctx.goto(ctx.state.mode, pre + 'Controller'), goKey: (block) => ctx.goto(ctx.state.mode, pre + KEY + block),
	// (a key's waves: go(w, block) a wave's block, the one shown and the wave last shown where none is said; goKey() the
	// key's own page)
	...(key && D.rhythm.waves ? { go: (w, block) => ctx.goto(ctx.state.mode, pre + KEY + D.rhythm.waves.sub(w ?? ctx.state.waveSel ?? 0, block || keyBlockNow(ctx, D))),
		goKey: () => ctx.goto(ctx.state.mode, pre + KEY + 'Key') } : {}) });

// PALETTE thrown: a patch's place is the same on either kind of page (a tone and its block), a rhythm key's pages the
// tone page's either way.  A sub-page (a part's led by PART) as either kind of page has it; the pages' mapSub, for a
// place in the history
// (W.keyFrom: a rhythm key's tabs PALETTE had before, where a key has waves, each the block that holds it on the wave
// last shown)
const paletteSubOf = (W, D) => (ctx, sub) => {
	const pre = sub.startsWith(PART) ? PART : '', s = sub.slice(pre.length);
	if (W.keyFrom && s.startsWith(KEY)) {
		const k = s.slice(KEY.length);
		return pre + KEY + (W.keyFrom[k] ? D.rhythm.waves.sub(ctx.state.waveSel || 0, W.keyFrom[k]) : k);
	}
	return pre + (W.from[s] ? toneSub(ctx.state.toneSel || 0, W.from[s]) : s);
};
const togglePalette = (ctx, sub, W, D) => {
	ctx.state.palette = !ctx.state.palette;
	ctx.goto(ctx.state.mode, paletteSubOf(W, D)(ctx, sub), 'replace');
};
// the tone page's blocks as its views, on the first tone's page; a rhythm key's on its page, on its first wave's where
// it has waves (the tours')
const viewsOf = (W, D) => (ctx) => {
	const tab = ctx.state.mode, s = ctx.state.sub[tab] || '', pre = s.startsWith(PART) ? PART : '', T = toneOf(s.slice(pre.length));
	if (T)
		return T.t ? [] : W.blocks.filter((b) => b !== T.block).map((b) => ({ name: b, show: () => ctx.goto(tab, pre + toneSub(0, b)) }));
	const k = s.slice(pre.length).startsWith(KEY) ? s.slice(pre.length + KEY.length) : null, V = D.rhythm && D.rhythm.waves;
	if (V) {
		const w = V.of(k);
		return !w || w.w ? [] : W.keyBlocks.filter((b) => b !== w.block).map((b) => ({ name: b, show: () => ctx.goto(tab, pre + KEY + V.sub(0, b)) }));
	}
	return W.keyBlocks.includes(k) ? W.keyBlocks.filter((b) => b !== k).map((b) => ({ name: b, show: () => ctx.goto(tab, pre + KEY + b) })) : [];
};

// a patch's page built: a tone's (on the tone page, or PALETTE: every tone a column), one of the description's own
// pages, its effects, else the patch's own page (a page of the other kind of patch is that)
function buildPatch(ctx, sub, pre, D) {
	const P = patchAt(ctx, D), T = toneOf(sub), multi = isMulti(ctx, D, P);
	if (T && !multi) {
		ctx.state.toneBlock = T.block;
		ctx.state.toneSel = T.t;
		if (!palette(ctx))
			return [D.tone.tone(ctx, P, T.t, T.block, knows(ctx, pre, D))];
		return D.tone.palette(ctx, P, T.t, T.block, knows(ctx, pre, D));
	}
	const own = (D.patch.pages || {})[sub];
	if (own && patchNames(ctx, D).includes(sub))
		return own.build(ctx, P, knows(ctx, pre, D));
	if (sub === 'Effects')
		return D.patch.effects.page(ctx, P);
	return [D.tone.patch(ctx, P, knows(ctx, pre, D), multi)];
}

// a patch's frame: its crumb after `crumbs` (and the tone's on a tone's page), its tabs led by `pre` (a part's
// 'Part › '); row 2 is the patch's chip and its tones' (PALETTE's tiles in their place on a tone's page; the patch's own
// pages' chip the one shown), and the patch's own pages alone have tabs, none where it has a controller (a chip); a
// patch whose tones play no part has the description's row 2 (patch.strip) and no PALETTE
function patchFrame(ctx, sub, pre, crumbs, o, D) {
	const s = sub.slice(pre.length), P = patchAt(ctx, D, o.part), multi = isMulti(ctx, D, P), T = multi ? null : toneOf(s);
	tabOf(ctx).patch = s;
	const name = D.toneName || ((i) => `Tone ${i + 1}`);
	const tone = T ? { name: name(T.t), sub, list: () => [0, 1, 2, 3].map((i) => ({ pos: '', name: name(i), sel: i === T.t, go: () => ctx.goto(ctx.state.mode, pre + toneSub(i, T.block)) })) } : null;
	return { crumbs: [...crumbs, { pos: o.pos, name: ctx.store.name(P.common), sub: pre + 'Common', list: o.list }, tone,
		T ? blockCrumb(T.block, tonesOf(D).blocks, sub, (b) => ctx.goto(ctx.state.mode, pre + toneSub(T.t, b))) : null].filter(Boolean),
		strip: multi ? D.patch.strip(ctx, P) : T && palette(ctx) ? null : D.tone.chips(ctx, P, T ? T.t : null, knows(ctx, pre, D), s === 'Controller' ? 'CONTROLLER' : 'PATCH'),
		tabs: T || (!multi && P.controller) ? null : patchNames(ctx, D, o.part).filter((n) => n !== 'Effects' && !toneOf(n)).map((n) => [pre + n, tabLabel(n, 'PATCH')]),
		switches: multi ? null : [{ label: 'PALETTE', on: palette(ctx), title: 'Every tone at once, a tone a column', run: () => togglePalette(ctx, sub, tonesOf(D), D) }] };
}

// a rhythm set in the frame (parts.js keysFrame): its keys lo to hi, each named by its own name where keys have one
// (rhythm.named: its characters, true the map's; nameWatch what names it), else by its wave while its tone is on.  A
// key's blocks are its sub-pages, its chip under the key strip, its own page (KEY) the key's crumb's; a key that is one
// tone has no PALETTE.  Where a key has waves, its waves' chips follow its own (PALETTE's tiles in their place on a
// wave's page), the crumbs end in the wave and its block, and PALETTE shows a key's waves at once; the set's own pages
// besides Common are tabs, or chips under the key strip where the description gives them (rhythm.setChips)
function keysOf(ctx, sub, pre, crumbs, o, D) {
	const W = tonesOf(D), S = ctx.store, R = rhythmAt(ctx, D, o.part), [lo, hi] = D.rhythm.keys, n = D.rhythm.named, V = D.rhythm.waves;
	if (ctx.state.key < lo || ctx.state.key > hi)
		ctx.state.key = D.rhythm.first ?? lo;
	const tail = sub.slice(pre.length), onKey = tail.startsWith(KEY), own = tail === KEY + 'Key';
	const go = (x) => ctx.goto(ctx.state.mode, pre + x);
	const wv = V && onKey ? V.of(tail.slice(KEY.length)) : null;
	const block = V ? null : onKey && W.keyBlocks.includes(tail.slice(KEY.length)) ? tail.slice(KEY.length) : null;
	const wave = wv ? { name: `Wave ${wv.w + 1}`, sub, list: () => Array.from({ length: V.n }, (_, i) => ({ pos: '', name: `Wave ${i + 1}`, sel: i === wv.w, go: () => go(KEY + V.sub(i, wv.block)) })) } : null;
	const pages = setPages(ctx, D);
	const F = keysFrame(ctx, sub, pre, crumbs, { S, name: setName(ctx, D, R), pos: o.pos, list: o.list, lo, hi,
		keyName: n ? (k) => S.name(R.key(k), n === true ? undefined : n) : (k) => (S.get(R.key(k), 'Tone switch') ? waveName(ctx, R.key(k)) : ''),
		watch: n ? (k) => watchStore(S, R.key(k), (q) => !q || (D.rhythm.nameWatch || /^Rhythm key name/).test(q.name)) : (k) => watchStore(S, R.key(k), (q) => !q || /^(Tone switch|Wave)/.test(q.name)),
		setTabs: [['Common', 'RHYTHM SET'], ...pages.map((k) => [k, k.toUpperCase()])], keyTabs: null, keyTails: allTails(D), keyOwn: 'Key',
		crumb: block ? [blockCrumb(block, W.keyBlocks, sub, (b) => go(KEY + b))] : wv ? [wave, blockCrumb(wv.block, W.keyBlocks, sub, (b) => go(KEY + V.sub(wv.w, b)))] : null,
		chips: onKey && !(wv && palette(ctx)) ? () => D.tone.keyChips(ctx, R, R.key(ctx.state.key), knows(ctx, pre, D, true), own, wv ? wv.w : null) : null,
		takers: onKey ? (at) => D.tone.keyTakers(ctx, R, R.key(ctx.state.key), at, wv ? wv.w : null) : null,
		...(V ? { setChips: R.controller && D.rhythm.setChips ? () => D.rhythm.setChips(ctx, R, tail === 'Controller', { goCommon: () => go('Common'), goController: () => go('Controller') }) : null } : {}) });
	if (!V)
		return F;
	// (PALETTE on a wave's page takes the sidebar's width for its pictures)
	return { ...F, side: wv && palette(ctx) ? false : undefined,
		switches: [{ label: 'PALETTE', on: palette(ctx), title: 'Every wave of a key at once, a wave a column', run: () => togglePalette(ctx, sub, W, D) }] };
}
const setName = (ctx, D, R) => (D.rhythm.name ? D.rhythm.name(ctx, R) : ctx.store.name(R.common));

// a rhythm set's page built: its effects, a key at a block or its own page (KEY), the set's own page (RHYTHM SET, and
// MASTER beside it where the description gives one)
function buildRhythm(ctx, sub, pre, D) {
	const st = ctx.state, R = rhythmAt(ctx, D), [lo, hi] = D.rhythm.keys, W = tonesOf(D), V = D.rhythm.waves;
	if (sub === 'Effects' && D.rhythm.effects)
		return D.rhythm.effects.page(ctx, R, rhythmOpen(ctx, D));
	if (st.key < lo || st.key > hi)
		st.key = D.rhythm.first ?? lo;
	if ((D.rhythm.pages || {})[sub] && setPages(ctx, D).includes(sub))
		return D.rhythm.pages[sub].build(ctx, R, knows(ctx, pre, D, true));
	if (sub.startsWith(KEY)) {
		const k = sub.slice(KEY.length), K = R.key(st.key), H = knows(ctx, pre, D, true);
		// a wave's page (the tone page, or PALETTE: every wave a column), else the key's own
		const wv = V ? V.of(k) : null;
		if (wv) {
			st.keyBlock = wv.block;
			st.waveSel = wv.w;
			if (!palette(ctx))
				return [D.tone.key(ctx, R, K, wv.block, H, wv.w)];
			D.rhythm.link(ctx, K);
			return D.tone.keyPalette(ctx, R, K, wv.w, wv.block, H);
		}
		if (k === 'Key' || V)
			return [D.tone.keyOwn(ctx, R, K, H)];
		const block = W.keyBlocks.includes(k) ? k : st.keyBlock || 'WG';
		st.keyBlock = block;
		return [D.tone.key(ctx, R, K, block, H)];
	}
	if (D.rhythm.set)
		return [D.rhythm.set(ctx, R)];
	const k = tkit(ctx);
	return [fewOwn(ctx, { key: `setown:${ctx.machine.id}`, shown: `${R.at.base}`, kind: 'RHYTHM SETS', title: 'RHYTHM SET', tag: D.rhythm.tag,
		own: D.rhythm.own(ctx, R, k), master: D.rhythm.master ? D.rhythm.master(ctx, R, k) : [] })];
}
// a key's page opened from the set's effects
const rhythmOpen = (ctx, D) => (n) => { ctx.state.key = n; ctx.goto(ctx.state.mode, keyFirst(ctx, D)); };

// what a patch's page s reads: its common and tones and what the description adds (patch.reads), or all the
// description says (patch.read)
function readsPatch(ctx, D, s = subNow(ctx)) {
	const P = patchAt(ctx, D);
	if (D.patch.read)
		return D.patch.read(ctx, s, P);
	return [...readAll(ctx, D, [P.common, ...P.tones]), ...(D.patch.reads ? D.patch.reads(ctx, s) : [])];
}
// what a rhythm set's page s reads: its common and keys, as the description reads them (rhythm.reads), or all the
// description says (rhythm.read)
function readsRhythm(ctx, D, s = subNow(ctx)) {
	const R = rhythmAt(ctx, D), [lo, hi] = D.rhythm.keys, keys = [];
	if (D.rhythm.read)
		return D.rhythm.read(ctx, s, R);
	for (let n = lo; n <= hi; n++)
		keys.push(R.key(n));
	const list = readAll(ctx, D, [...(R.common ? [R.common] : []), ...keys]);
	return D.rhythm.reads ? D.rhythm.reads(ctx, list) : list;
}

// ------------------------------------------------------------------ PATCH

// the patch mode on a GM2 sound (the family's gmPlayed names it): no edit buffer holds it, so nothing is edited
const gmOn = (ctx) => { const F = ctx.machine.family; return F.gmPlayed && ctx.part == null ? F.gmPlayed(ctx) : null; };
function gmIdle(ctx) {
	const name = gmOn(ctx);
	return name == null ? null : [h('div', {}), paneHint(`The patch mode plays the GM2 sound “${name}”, which has no edit buffer to edit.`)];
}
// (its frame the sound's name alone: the edit buffer's tones and pages are not what plays)
const gmFrame = (ctx, F) => (gmOn(ctx) == null ? F : { ...F, crumbs: F.crumbs.slice(0, 1), strip: null, tabs: null, switches: null });

export function patchPage(D) {
	const views = viewsOf(tonesOf(D), D);
	return {
		get nav() { return null; },
		navOf(ctx) { return [['PATCH', patchNames(ctx, D)]]; },
		mapSub: paletteSubOf(tonesOf(D), D),
		over: () => [['Effects', 'EFFECTS']],
		frame(ctx, sub) {
			const F = gmFrame(ctx, patchFrame(ctx, sub, '', [], { part: ctx.part, pos: D.patch.pos ? D.patch.pos(ctx) : '' }, D));
			return { ...F, tree: () => [{ d: 0, pos: F.crumbs[0].pos, name: F.crumbs[0].name, sel: true }] };
		},
		build(ctx) { return gmIdle(ctx) || buildPatch(ctx, ctx.state.sub.PATCH || 'Common', '', D); },
		reads: (ctx) => (gmOn(ctx) != null ? [] : readsPatch(ctx, D, ctx.state.sub.PATCH || 'Common')),
		// EFFECTS with each of its blocks chosen, for the page tours
		views: (ctx) => (ctx.state.sub.PATCH === 'Effects' ? D.patch.effects.views(ctx, patchAt(ctx, D)) : views(ctx)),
		title(ctx) { return ctx.store.name(patchAt(ctx, D).common); },
		...(D.patch.edited ? { edited: D.patch.edited } : {}),
	};
}

// A patch's pages under another page's (a part's on a tab of parts, led by `pre`): its page, frame, sub-pages, reads and
// views, for a page of parts the description builds itself
export const patchPart = (D) => ({
	build: (ctx, sub, pre) => buildPatch(ctx, sub, pre, D),
	frame: (ctx, sub, pre, crumbs, o) => patchFrame(ctx, sub, pre, crumbs, o, D),
	names: (ctx, part) => patchNames(ctx, D, part),
	reads: (ctx, sub) => readsPatch(ctx, D, sub),
	views: (ctx) => viewsOf(tonesOf(D), D)(ctx),
	mapSub: paletteSubOf(tonesOf(D), D),
});

// ------------------------------------------------------------------ PERFORMANCE

export const perfIn = (ctx, n) => {
	const at = ctx.map.tempPerformance();
	return { at, common: ctx.map.child(at, 'Performance Common'), parts: range(n).map((p) => ctx.map.child(at, `Performance Part (Part ${p + 1})`)) };
};
// a part's name: its patch's or the rhythm set's, read from its temporary area
export const partNameOf = (ctx, p) => {
	const rhythm = p === ctx.map.rhythmPart;
	const at = rhythm ? ctx.map.child(ctx.map.tempRhythm(p), 'Rhythm Common') : ctx.map.child(ctx.map.tempPatch(p), 'Patch Common');
	return { at, rhythm, name: () => ctx.store.name(at) };
};

// a strip's controls between its channel and its level, as the description lists them: { pair: [[kind, name, label],
// [kind, name, label]] } two small knobs or toggles side by side, { knob: [name, label] }, { list: name, labels(ctx, t)
// its choices' words, follow: a name it is drawn again by, off(S, at) where it is greyed } (none where the part lacks it)
function mixerControls(ctx, S, at, list) {
	const one = ([kind, n, label]) => (kind === 'toggle' ? toggle(S, at, n, { label }) : knob(S, at, n, { label, size: 11, value: false }));
	const pick = (c) => {
		if (c.follow)
			return S.param(at, c.list).absent ? null : live(watchStore(S, at, (q) => !q || q.name === c.follow), () => select(S, at, c.list, { label: '', disabled: c.off(S, at) }));
		return select(S, at, c.list, { label: '', ...(c.labels ? { labels: (t) => c.labels(ctx, t) } : {}) });
	};
	return list.map((c) => (c.pair ? h('div', { class: 'grid opt', style: { gap: '2px', justifyContent: 'center' } }, ...c.pair.map(one))
		: c.knob ? h('div', { class: 'opt' }, knob(S, at, c.knob[0], { label: c.knob[1], size: 12 })) : pick(c)));
}

// A tab of parts (tab: PERFORMANCE, MULTITIMBRE; ctx.multi the map's word for its area), as the description's perf
// says.  Beside what the header lists, perf may give:
//   at(ctx)          the area's leaves (default perfIn: its common and parts), its parts ctx.map.parts where it gives no
//                    count (parts)
//   channel, level   a part's receive channel and level, by name (default 'MIDI channel', 'Part level'); levelWatch what
//                    its strip's meter follows; on(at) whether a part is used (default its receive switch)
//   pages            { name: { when(ctx), build(ctx, X, tab) } } its own pages beside the shared ones, where present
//                    (Zones, Controller); splits.when(ctx) whether SPLITS is (default: where splits is given)
//   pos(ctx)         the area's place on its crumb (default none); mute(ctx, X), solo(ctx, X) PARTS' mute and solo
//   tabs(ctx, tab, X, p) an open row's tabs (default PART: body's boxes); midiCols(ctx, X) PARTS' and MIDI's columns
//                    of receive filters (default midi's)
//   editTitle(ctx)   the strip's EDIT button's words; idle(ctx, nm, p) what a part's pages say where it plays nothing
//                    the editor can edit (nm.edits false)
//   read(ctx, tab, sub, X, H) all a page reads (H.patch(s), H.rhythm(s) a part's sound's); reselect(ctx, tab, X, chans)
//   sections(ctx, C, kit, tab), reserve(ctx, C) the voice reserve's parameters (default each part's)
export function perfPage(D, tab = 'PERFORMANCE') {
	const X = D.perf, W = tonesOf(D), views = viewsOf(W, D);
	const count = (ctx) => X.parts || ctx.map.parts;
	const perfAt = (ctx) => (X.at ? X.at(ctx) : perfIn(ctx, X.parts));
	const partName = (ctx, p) => (X.partName ? X.partName(ctx, p) : partNameOf(ctx, p));
	const shown = (ctx, k) => !X.pages || !X.pages[k] || !X.pages[k].when || X.pages[k].when(ctx);
	const splits = (ctx) => !!X.splits && (!X.splits.when || X.splits.when(ctx));
	const subs = (ctx) => ['Common', 'Parts', 'Tone', 'MIDI', ...(splits(ctx) ? ['Splits'] : []), ...Object.keys(X.pages || {}).filter((k) => shown(ctx, k)), 'Mixer', 'Effects'];
	const partSubs = (ctx) => (partName(ctx, ctx.state.part).rhythm ? rhythmNames(ctx, D) : patchNames(ctx, D, ctx.state.part).filter((n) => n !== 'Effects'));
	const rhythmFrame = (ctx, sub, pre, crumbs, o) => keysOf(ctx, sub, pre, crumbs, o, D);
	const chan = X.channel || 'MIDI channel', on = X.on || ((S, at) => !!S.get(at, 'MIDI receive switch'));

	// the area's parts as parts.js lays them out
	function partsOf(ctx, A) {
		const S = ctx.store, st = ctx.state;
		const edit = (p) => {
			st.part = p;
			// (a patch on the page kept where it has it, else its Common; a rhythm set on its own page)
			const want = PART + ((!partName(ctx, p).rhythm && tabOf(ctx).patch) || 'Common');
			ctx.goto(tab, partSubs(ctx).map((s) => PART + s).includes(want) ? want : PART + 'Common');
		};
		const q = (n) => ctx.map.param(A.parts[0].id, n);
		const mute = X.mute ? X.mute(ctx, A) : (p) => ({ on: !S.get(A.parts[p], 'MIDI receive switch'), title: 'MIDI receive switch off',
			toggle: () => S.set(A.parts[p], 'MIDI receive switch', S.get(A.parts[p], 'MIDI receive switch') ? 0 : 1) });
		return {
			S, parts: range(count(ctx)), at: (p) => A.parts[p], C: ctx.channels, chan: (p) => ctx.partChannel(p),
			info: (p) => {
				const at = A.parts[p], nm = partName(ctx, p);
				return { n: String(p + 1), ch: `CH ${S.text(at, chan)}`, name: nm.name(), rhythm: nm.rhythm, used: on(S, at, ctx, p), bank: X.bank(ctx, p) };
			},
			watch: (p) => partName(ctx, p).at,
			pick: (p) => { st.part = p; soundPicker(ctx, p); },
			edit, canEdit: () => true,
			set: { pos: X.pos ? X.pos(ctx) : '', name: S.name(A.common) },
			tops: subs(ctx).filter((n) => n !== 'Mixer' && n !== 'Effects').map((n) => [n, tabLabel(n, ctx.multi.toUpperCase())]), listTab: 'Common',
			sound: (sub, crumbs, o) => {
				const nm = partName(ctx, st.part);
				return nm.edits === false ? null : nm.rhythm ? rhythmFrame(ctx, sub, PART, crumbs, o) : patchFrame(ctx, sub, PART, crumbs, o, D);
			},
			cols: (H) => X.cols(H, S, A),
			mute,
			...(X.solo ? { solo: X.solo(ctx, A) } : {}),
			// an open row: its boxes, as the description gives them
			body: (p) => (X.tabs ? X.tabs(ctx, tab, A, p) : { PART: () => [partBoxes(ctx, tab, ...X.body(ctx, A.parts[p], tkit(ctx)))] }),
			tone: X.tone,
			midi: X.midiCols ? X.midiCols(ctx, A) : X.midi.filter(([n]) => ctx.map.has(A.parts[0].id, n)).map(([n, label]) => ({ q: q(n), label, at: (p) => A.parts[p] })),
			...(X.splits ? { split: { names: typeof X.splits.names === 'function' ? X.splits.names(ctx, A) : X.splits.names, color: (p) => (partName(ctx, p).rhythm ? 'orange' : null) } } : {}),
		};
	}

	const PAGES = {
		// the area's own values as sections in a row, over its parts' rows
		Common: (ctx, A) => {
			const S = ctx.store, C = A.common;
			return setTab(ctx, tab, partsOf(ctx, A), { key: `perfown:${ctx.machine.id}:${tab}`, shown: `${tab}:${S.name(C)}`, title: ctx.multi.toUpperCase(),
				name: { node: nameField(S, C, 'Name', D.nameLen), cols: 3, h: 50 }, tools: soundTools(ctx, ctx.multi === 'Multitimbre' ? 'MULTITIMBRES' : 'PERFORMANCES'),
				sections: X.sections ? X.sections(ctx, C, tkit(ctx), tab) : undefined,
				reserve: { S, at: C, names: X.reserve ? X.reserve(ctx, C) : range(count(ctx)).map((p) => `Part ${p + 1} voice reserve`), ...(X.voices ? { of: X.voices } : {}) } });
		},
		Mixer: (ctx, A) => {
			const S = ctx.store, st = ctx.state;
			return [mixerBox(range(count(ctx)).map((p) => {
				const at = A.parts[p], nm = partName(ctx, p);
				const watch = X.plays ? [watchStore(S, nm.at), watchStore(S, at, (q) => !q || X.plays.test(q.name))] : watchStore(S, nm.at);
				const name = live(watch, () => stripSound('Click to choose what the part plays', (e) => { e.stopPropagation(); st.part = p; soundPicker(ctx, p); },
					X.bank(ctx, p), nm.name() || '—', nm.rhythm));
				return mixStrip({ sel: st.part === p, reveal: st.revealPart === p ? 'x' : false, head: `PART ${p + 1}`,
					onclick: () => { st.revealPart = null; if (st.part !== p) { st.part = p; ctx.render(); } } }, name,
					select(S, at, chan, { label: '', labels: (t) => `Channel ${t}` }),
					...mixerControls(ctx, S, at, X.mixer),
					levels(ctx, p, at, X.level || 'Part level', X.levelWatch || /^MIDI channel$/),
					muteSolo(ctx, partsOf(ctx, A), p),
					stripButtons({ label: 'PART', title: 'PARTS, this part’s row open', run: () => openPart(ctx, tab, p) },
						{ label: 'EDIT', title: X.editTitle ? X.editTitle(ctx) : `Edit the part’s patch (part ${ctx.map.rhythmPart + 1}: the rhythm set)`, run: () => partsOf(ctx, A).edit(p) }));
			}))];
		},
		Splits: (ctx, A) => [...(X.splits.hint ? [h('div', { class: 'hint' }, X.splits.hint)] : []), ...splitsTable(ctx, partsOf(ctx, A))],
		Parts: (ctx, A) => partList(ctx, tab, partsOf(ctx, A)),
		Tone: (ctx, A) => toneTable(ctx, partsOf(ctx, A)),
		MIDI: (ctx, A) => {
			// (a channel chosen anew: the row shows that channel's filters)
			if (X.midiFollows)
				A.parts.forEach((at) => ctx.store.bind(at, (q) => { if (q && X.midiFollows.test(q.name)) ctx.render(); }));
			return midiTable(ctx, partsOf(ctx, A));
		},
		Effects: (ctx, A) => X.effects.page(ctx, A, tab),
	};
	const pageOf = (ctx, sub) => (X.pages && X.pages[sub] && shown(ctx, sub) ? (c, A) => X.pages[sub].build(c, A, tab) : PAGES[sub] || PAGES.Common);

	return {
		nav: null,
		first: 'Common',
		navOf(ctx) {
			const st = ctx.state;
			if (st.part > count(ctx) - 1)
				st.part = 0;
			return [[modeName(ctx, tab), subs(ctx)], ['PART', partSubs(ctx).map((s) => PART + s)]];
		},
		over: () => [['Mixer', 'MIXER'], ['Effects', 'EFFECTS']],
		frame(ctx, sub) { return partsFrame(ctx, tab, sub, partsOf(ctx, perfAt(ctx))); },
		...(X.reselect ? { reselect: (ctx, chans) => X.reselect(ctx, tab, perfAt(ctx), chans) } : {}),
		build(ctx) {
			const sub = ctx.state.sub[tab] || 'Common';
			if (sub.startsWith(PART)) {
				const nm = partName(ctx, ctx.state.part), s = sub.slice(PART.length);
				if (nm.edits === false)
					return [h('div', { class: 'hint' }, X.idle(ctx, nm, ctx.state.part))];
				return nm.rhythm ? buildRhythm(ctx, s, PART, D) : buildPatch(ctx, s, PART, D);
			}
			return pageOf(ctx, sub)(ctx, perfAt(ctx));
		},
		reads(ctx) {
			const A = perfAt(ctx);
			const sub = ctx.state.sub[tab] || 'Common';
			if (X.read)
				return X.read(ctx, tab, sub, A, { patch: (s) => readsPatch(ctx, D, s), rhythm: (s) => readsRhythm(ctx, D, s) });
			const names = range(count(ctx)).map((p) => partName(ctx, p)).filter((nm) => nm.named !== false).map((nm) => ({ at: nm.at, n: D.nameLen || 12 }));
			if (sub.startsWith(PART))
				return [A.common, A.parts[ctx.state.part], ...names, ...(partName(ctx, ctx.state.part).rhythm ? readsRhythm(ctx, D) : readsPatch(ctx, D))];
			return [...readAll(ctx, D, [A.common, ...A.parts]), ...names, ...(X.reads ? X.reads(ctx, A, sub) : [])];
		},
		views: (ctx) => (ctx.state.sub[tab] === 'Parts' ? partsViews(ctx, tab, partsOf(ctx, perfAt(ctx))) : ctx.state.sub[tab] === 'Effects' ? X.effects.views(ctx, perfAt(ctx), tab) : views(ctx)),
		mapSub: paletteSubOf(W, D),
		// (on a part's pages the part's sound)
		title(ctx) { return ctx.part != null ? partName(ctx, ctx.part).name() : ctx.store.name(perfAt(ctx).common); },
	};
}

// ------------------------------------------------------------------ RHYTHM

export function rhythmPage(D) {
	const W = tonesOf(D), views = viewsOf(W, D), E = D.rhythm.effects;
	return {
		get nav() { return null; },
		navOf(ctx) { return [['RHYTHM SET', [...rhythmNames(ctx, D), ...(E ? ['Effects'] : [])]]]; },
		first: (ctx) => keyFirst(ctx, D),
		mapSub: paletteSubOf(W, D),
		...(E ? { over: () => [['Effects', 'EFFECTS']] } : {}),
		// EFFECTS with each of its blocks chosen, for the page tours
		views: E ? (ctx) => (ctx.state.sub.RHYTHM === 'Effects' ? E.views(ctx, rhythmAt(ctx, D), rhythmOpen(ctx, D)) : views(ctx)) : views,
		frame(ctx, sub) {
			const F = keysOf(ctx, sub, '', [], { part: ctx.part, pos: D.rhythm.pos ? D.rhythm.pos(ctx) : '' }, D);
			if (gmOn(ctx) != null)
				return gmFrame(ctx, { ...F, tree: null });
			return { ...F, tree: () => [{ d: 0, pos: F.crumbs[0].pos, name: F.crumbs[0].name, sel: F.crumbs.length === 1, open: true, go: () => ctx.goto('RHYTHM', 'Common') }, ...F.keys(1)] };
		},
		build(ctx) { return gmIdle(ctx) || buildRhythm(ctx, ctx.state.sub.RHYTHM || keyFirst(ctx, D), '', D); },
		reads: (ctx) => (gmOn(ctx) != null ? [] : readsRhythm(ctx, D, ctx.state.sub.RHYTHM || keyFirst(ctx, D))),
		title(ctx) { return setName(ctx, D, rhythmAt(ctx, D)); },
	};
}

// A rhythm set's pages under another page's (a part's on a tab of parts, led by `pre`), as patchPart's
export const rhythmPart = (D) => ({
	build: (ctx, sub, pre) => buildRhythm(ctx, sub, pre, D),
	frame: (ctx, sub, pre, crumbs, o) => keysOf(ctx, sub, pre, crumbs, o, D),
	names: (ctx) => [...rhythmNames(ctx, D), ...(D.rhythm.effects ? ['Effects'] : [])],
	reads: (ctx, sub) => readsRhythm(ctx, D, sub),
});
