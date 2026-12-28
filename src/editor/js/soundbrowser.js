// The sound browser: one list of a machine's sounds, in two places.  On LIBRARY's page its sources are the sidebar,
// the kinds, a search and a favorites filter over the list, and a foot of what can be done with the selected sounds;
// over an edit page it is the picker, a dialog of the sources, the list, Preview, Put back and Done.  Its parts, the
// same in both: the sources (the favorites, USER, the presets as one source of their banks, GM2, each board), the
// filter column (a source's banks, then the categories, each with its count), the list (a source of several banks
// one bank after another under its name), the foot.
//
// A source: { id, label, group (the sidebar's heading over it, null for none), banks }, each bank as library.js's
// banks() give them.  addSources(f) takes f(ctx, kind, o) giving more sources (a file's sounds, another profile's),
// listed after the machine's own under their groups (o.noFiles where only the machine's own are wanted); such a
// source may be dim (another model's, which the machine converts) with its model's mark, and its bank `file`: its
// sounds have no address and are heard through the edit buffer (libfiles.js).

import { h, live, signal, watchSignal, watchStore, heldNote, holdHandlers, previewNote, previewPick } from './ui.js';
import { channel, editing, singular } from './unit.js';
import { view } from './view.js';
import { platform } from './platform.js';
import {
	kinds, whole, banks, banksOf, currentSound, currentSlot, slotIn, listNumber, ownMatch, slotName, cachedNames,
	categoryOf, hasCategories, categoryNames, isKit, isFavorite, toggleFavorite, readUserNames, choose, tempOf, partFor, entryAt, readInto, copySounds, readSlots,
} from './library.js';
import { keeper, keepFor, putBack as putBackBuffer, audition, onMapsIn } from './libfiles.js';

const more = [];
export const addSources = (f) => { more.push(f); };

// what a source is called (a word, not the unit's tag): the presets are one source, the boards another; USER, the card and
// GM2 one each
const BOARD = /^(XP|EXP)-/;
const own = { USER: 'User', INT: 'Internal', CARD: 'Card' };
const PRESET = 'Preset';
export const FAVORITES = '★ Favorites';
const ALL = 'ALL', EXPANSION = 'EXP';

// the sources of a kind: o.gm with GM2 (a part's), o.fav with the favorites, o.lead banks before the machine's own, o.all
// with ALL after them (the picker's and LIBRARY's).  A
// bank that names its source (b.src: { id, label }) is one of that source's banks (a Sound Canvas's maps, its User
// Instruments' two banks)
export function sourcesOf(ctx, kind, o = {}) {
	const out = [], preset = { id: 'PRESET', label: PRESET, group: ctx.machine.title, banks: [] };
	for (const b of o.lead || [])
		out.push({ id: b.id, label: b.label, group: null, banks: [b] });
	for (const b of banks(ctx, kind, !!o.gm, !!o.fav)) {
		const had = b.src && out.find((x) => x.id === b.src.id);
		if (had)
			had.banks.push(b);
		else if (b.src)
			out.push({ id: b.src.id, label: own[b.src.label] || b.src.label, group: ctx.machine.title, banks: [b], user: !!b.user });
		else if (b.fav)
			out.push({ id: 'FAV', label: FAVORITES, group: null, banks: [b], fav: true });
		else if (BOARD.test(b.id)) {
			// (the fitted boards one source, Expansion, of a bank each)
			let x = out.find((y) => y.id === EXPANSION);
			if (!x)
				out.push(x = { id: EXPANSION, label: 'Expansion', group: ctx.machine.title, banks: [] });
			x.banks.push(b);
		}
		else if (b.user || b.gm || b.id === 'GM2')
			out.push({ id: b.id, label: own[b.label] || b.label, group: ctx.machine.title, banks: [b], user: !!b.user });
		else {
			if (!preset.banks.length)
				out.push(preset);
			preset.banks.push(b);
		}
	}
	for (const f of more)
		out.push(...f(ctx, kind, o));
	// (o.all: one source more after o.lead's, ALL, every bank of the machine's own sources but GM2 one after another, so
	// that a search goes through the presets, USER, the boards and the card at once)
	const machine = o.all ? out.filter((x) => x.group === ctx.machine.title && x.id !== 'GM2') : [];
	if (machine.length > 1)
		out.splice((o.lead || []).length, 0, { id: ALL, label: 'All', group: null, banks: machine.flatMap((x) => x.banks), all: true });
	return out;
}

// a bank's rows: { key, bank, k, num (as listed), name, cat, tag (the bank's own, in place of the category's), sel (its
// bank select and program, or null) }
const keyOf = (b, k) => `${b.id}:${k}`;
function bankRows(ctx, kind, b) {
	const names = b.user ? null : cachedNames(ctx, kind, b) || [];
	const count = b.user || !names.length ? b.count : names.length;
	const cats = hasCategories(ctx, kind, b);
	return Array.from({ length: count }, (_, k) => ({ key: keyOf(b, k), bank: b, k, num: listNumber(ctx, kind, b, k),
		name: (b.user ? slotName(ctx, kind, b, k) : names[k]) || '', cat: cats ? categoryOf(ctx, kind, b, k) : null, tag: b.tag ? b.tag(k) : null, sel: b.sel(k) }));
}
// a sound's slot as the list's foot names it: a board's by its tag (XP-A:001), not its name; a file's by its number
const slotText = (ctx, kind, b, k) => (b.slot ? b.slot(k) : b.file !== undefined ? b.num(k) : slotIn(ctx, kind, b.user || b.fav ? b : { ...b, label: b.id }, k));
const sameSel = (a, b) => !!a && !!b && a[0] === b[0] && a[1] === b[1] && a[2] === b[2];
// a number typed, its leading zeros dropped ("001/008" and "1/8" alike)
export const bare = (t) => String(t).replace(/(^|[/:])0+(?=\d)/g, '$1');

// The list as a filter leaves it, f { bank, cat, search, fav }: the banks of the source with each one's count, the
// categories with theirs in the bank (or banks) chosen, and the groups of rows shown; names the categories' (library.js
// categoryNames)
function model(ctx, kind, src, f, names = categoryNames(ctx, kind)) {
	const all = src.banks.map((b) => ({ bank: b, rows: bankRows(ctx, kind, b) }));
	const q = (f.search || '').trim().toLowerCase();
	const found = (r) => {
		if (q && !r.name.toLowerCase().includes(q)) {
			const mine = ownMatch(ctx, kind, r.bank, r.k, q);
			if (!(mine ?? (String(r.bank.num ? r.bank.num(r.k) : r.k + 1) === q || r.num === q || (!!r.tag && bare(r.tag) === bare(q)))))
				return false;
		}
		return !f.fav || (!!r.sel && isFavorite(ctx, kind, r.sel));
	};
	const bank = src.banks.length > 1 && src.banks.some((b) => b.id === f.bank) ? f.bank : null;
	const withCats = src.banks.some((b) => hasCategories(ctx, kind, b));
	const abbr = names.abbr, full = names.full;
	// (the categories the source has stay in the column whichever bank is chosen, those the bank lacks dimmed)
	const counts = new Map(), had = new Set();
	const banksOut = all.map((g) => {
		const rows = g.rows.filter(found);
		if (withCats)
			for (const r of rows) {
				had.add(r.cat);
				if (bank == null || g.bank.id === bank)
					counts.set(r.cat, (counts.get(r.cat) || 0) + 1);
			}
		return { ...g, found: rows };
	});
	const cat = withCats && f.cat != null ? f.cat : null;
	const groups = banksOut.filter((g) => bank == null || g.bank.id === bank)
		.map((g) => ({ bank: g.bank, total: g.rows.length, rows: cat == null ? g.found : g.found.filter((r) => r.cat === cat) }));
	const cats = withCats ? abbr.map((a, i) => ({ value: i, abbr: i ? a : '', name: full[i] || a, n: counts.get(i) || 0 }))
		.filter((c) => had.has(c.value) || c.value === cat) : [];
	return {
		multi: src.banks.length > 1, bank, cat, withCats, cats, abbr,
		// (what the family calls its banks and categories: a Sound Canvas's maps and groups)
		words: names.words || ['BANK', 'CATEGORY'],
		banks: banksOut.map((g) => ({ id: g.bank.id, label: g.bank.label, n: g.found.length, total: g.rows.length })),
		groups, total: all.reduce((a, g) => a + g.rows.length, 0),
		inBank: banksOut.filter((g) => bank == null || g.bank.id === bank).reduce((a, g) => a + g.found.length, 0),
		shown: groups.reduce((a, g) => a + g.rows.length, 0),
		found: banksOut.reduce((a, g) => a + g.found.length, 0),
	};
}

// the list's columns in a width: as many as hold a row of at least `min` pixels
const COL_GAP = 12;
export const colsIn = (w, min) => Math.max(1, Math.floor((w + COL_GAP) / (min + COL_GAP)));

// The filter column: a source's banks (All banks, then each), a line, then its categories (All, then each by its
// abbreviation and name), each with its count
function filterColumn(M, set) {
	if (!M.multi && !M.withCats)
		return null;
	const item = (on, abbr, label, n, pick, off = false) => h('div', { class: `cat${on ? ' on' : ''}${off ? ' none' : ''}`, reveal: on, title: label, onclick: pick },
		h('b', {}, abbr), h('span', {}, label), h('small', {}, n == null ? '' : String(n)));
	const all = M.banks.reduce((a, b) => a + b.n, 0);
	const inBank = M.inBank;
	const [B, Cw] = M.words;
	// (wider where the names are long)
	const wide = M.cats.some((c) => c.name.length > 22);
	return h('div', { class: `section sbcat${wide ? ' wide' : ''}` }, h('h3', {}, M.multi && M.withCats ? `${B} · ${Cw}` : M.multi ? B : Cw),
		h('div', { class: 'sbscroll' },
			M.multi ? [item(M.bank == null, '', `All ${B.toLowerCase()}s`, all, () => set({ bank: null })),
				M.banks.map((b) => item(M.bank === b.id, '', b.label, b.n, () => set({ bank: b.id }), !b.n))] : null,
			M.multi && M.withCats ? h('div', { class: 'catsep' }) : null,
			M.withCats ? [item(M.cat == null, '', 'All', inBank, () => set({ cat: null })),
				M.cats.map((c) => item(M.cat === c.value, c.abbr, c.name, c.n, () => set({ cat: M.cat === c.value ? null : c.value }), !c.n))] : null));
}

// the filter column folded, where the picker is narrow: its two lists as dropdowns
function filterSelects(M, set) {
	const [B, Cw] = M.words.map((w) => w.toLowerCase()), cap = (w) => w[0].toUpperCase() + w.slice(1);
	return [M.multi ? h('select', { title: cap(B), onchange: (e) => set({ bank: e.value === '' ? null : e.value }) },
		h('option', { value: '', selected: M.bank == null }, `All ${B}s`),
		M.banks.map((b) => h('option', { value: b.id, selected: M.bank === b.id }, `${b.label} (${b.n})`))) : null,
	M.withCats ? h('select', { title: cap(Cw), onchange: (e) => set({ cat: e.value === '' ? null : +e.value }) },
		h('option', { value: '', selected: M.cat == null }, Cw === 'category' ? 'All categories' : `All ${Cw}s`),
		M.cats.map((c) => h('option', { value: c.value, selected: M.cat === c.value }, c.abbr ? `${c.abbr} ${c.name}` : c.name))) : null];
}

// the list: a bank's rows in columns down then across, under the bank's name where the source has several
// (row(r) a row's node)
export function listNodes(M, cols, row) {
	const out = [];
	for (const g of M.groups) {
		if (M.multi && M.bank == null) {
			if (!g.rows.length)
				continue;
			out.push(h('div', { class: 'sbgroup', key: `g:${g.bank.id}` }, h('span', {}, g.bank.label),
				h('small', {}, g.rows.length === g.total ? String(g.total) : `${g.rows.length} of ${g.total}`)));
		}
		const per = Math.max(1, Math.ceil(g.rows.length / cols));
		out.push(h('div', { class: 'sbgrid', key: `l:${g.bank.id}`, style: { gridTemplateColumns: `repeat(${cols}, minmax(0, 1fr))`, gridTemplateRows: `repeat(${per}, auto)` } },
			g.rows.map(row)));
	}
	return out;
}

// a row: number, name, star, category; o: { sel, cur, off, reveal, star (a node), handlers }
export function rowNode(M, r, o) {
	const tag = r.tag != null ? r.tag : r.cat ? M.abbr[r.cat] || '' : '';
	return h('div', { class: `sbrow${o.sel ? ' sel' : ''}${o.cur ? ' cur' : ''}${o.off ? ' off' : ''}${tag.length > 4 ? ' wtag' : ''}`, key: r.key, reveal: !!o.reveal,
		title: o.off || (r.cat ? (M.cats.find((c) => c.value === r.cat) || {}).name || '' : ''), ...o.handlers },
	h('span', { class: 'no' }, r.num), h('span', { class: 'nm' }, r.name || '—'), o.star || h('span'), h('span', { class: 'tag' }, tag));
}

// a row's star: a click registers the sound as a favorite or removes it
function starNode(ctx, kind, sel, after) {
	if (whole(kind) || !sel)
		return null;
	const on = isFavorite(ctx, kind, sel);
	return h('span', { class: `star${on ? ' on' : ''}`, title: 'Favorite',
		onclick: (e) => { e.stopPropagation(); if (toggleFavorite(ctx, kind, sel)) after(); }, ondblclick: (e) => e.stopPropagation() }, '★');
}

// the list's head: the source, the bank and category chosen; how many of how many
function listHead(ctx, kind, src, M) {
	const what = [src.label, M.bank != null ? (M.banks.find((b) => b.id === M.bank) || {}).label : null,
		M.cat != null ? (M.cats.find((c) => c.value === M.cat) || {}).name : null].filter(Boolean).join(' · ').toUpperCase();
	const word = M.total === 1 ? singular(kind) : kind.toLowerCase();
	return h('h3', {}, h('span', {}, what), h('small', {}, M.shown === M.total ? `${M.total} ${word}` : `${M.shown} of ${M.total} ${word}`));
}

// the sources as a column (the picker's), grouped under their headings
export function sourceColumn(srcs, on, count, pick, head = 'FROM') {
	const out = [];
	let group;
	for (const s of srcs) {
		if (s.group !== group && s.group)
			out.push(h('h4', {}, s.group.toUpperCase()));
		group = s.group;
		out.push(h('a', { class: `${s.id === on ? 'on' : ''}${s.dim ? ' dim' : ''}`.trim() || null, title: s.dim ? `${s.mark}: converted by the machine` : null, onclick: () => pick(s) },
			h('span', {}, s.label), h('small', {}, s.mark ? `${s.mark} ${count(s)}` : count(s))));
	}
	return h('div', { class: 'section sbsrc' }, h('h3', {}, head), h('div', { class: 'sbscroll src' }, out));
}
// (a bank whose names are read only once it is opened: its count alone)
const bankCount = (ctx, kind, b) => (b.user || b.lazy ? b.count : (cachedNames(ctx, kind, b) || []).length || b.count);
const sourceCount = (ctx, kind) => (s) => (s.pending ? '…' : String(s.banks.reduce((a, b) => a + bankCount(ctx, kind, b), 0)));

// the source a kind opens on where it says (a Sound Canvas's instruments: its maps, not its User Instruments)
const homeSource = (ctx, kind, all) => {
	const id = ((ctx.machine.kinds || {})[kind] || {}).home;
	return id ? all.find((s) => s.id === id) : null;
};

// ---- The picker ----

// A sound chosen from every source by name: what a performance part plays (part 0-31), or the patch mode's patch or
// rhythm set, or the performance (part null, `only` the kind).  A press chooses it and is heard while held; the arrow
// keys choose the one above or below, Enter or Done closes, Escape or Put back chooses again what was chosen as it
// opened and closes.  While it is open the page under it is not read (shell holdReads): only what the mode bar shows,
// the sound's name where the list does not know it, and the page once as it closes.
//   With o.copy the unit is left as it is: a press marks a sound, COPY (or a double-click) hands it to o.copy(bank, k).
// A copy of part of a sound adds: o.title, o.lead(kind) banks before the unit's (PARTS: { id, label, count, names(),
// num(k), sel() -> null, area(k) }), o.off(bank, k) why a sound cannot be read (greyed, not marked), o.pick(bank, k,
// update, alive) a sound marked (alive() while the picker is open), o.unpick() the mark dropped as another source or
// kind is shown, o.side(update) a node beside the list (what of the
// sound is copied), o.foot() a line of what the copy does, o.ready() whether COPY may (o.ok its word; o.more [{ label, ready(), copy(bank, k) }] other copies beside it), o.load(kind, alive, update, banks)
// what is read while it is open (o.loadShown: a copy's, asked as each source is shown, banks the source's, alive() false
// once another is).  It opens on the source the sound being edited is in, else USER; a copy with lead
// banks on the first of them.  The dialog is returned.
//   o.noFiles the machine's own sounds alone; o.restore() as it opens gives what Put back runs in place of choosing
// again the sound it opened on (a family's keepPart(ctx, part) for a part's, where it has one: a Sound Canvas's
// part's very bytes), also where o.touched() says the side changed the sound with no row chosen; o.channel() the channel a press is heard on (else the page's);
// o.head(kind, update) a node in the head (a part's drum map); o.closed() told as it closes; o.busy() what it is
// doing that takes a while (a sound read through the edit buffer), shown in its foot, nothing taken meanwhile; o.files
// a copy's sources with the files' and the other profiles'.  o.catalog, sounds that
// are no kind of the machine's (a GM mode's, a User Instrument's source): { kinds, sources(kind), current(kind) ->
// { bank, k }, choose(kind, bank, k), categories(kind) (library.js categoryNames' shape), opensBank (the list opened
// on the bank of the sound chosen) }; its sources' banks as library.js's, nothing in an edit buffer, no favorites.
// A catalog's choose may take a while and answer false where nothing was chosen (a press waits for the one under way,
// the latest kept); C.offs(kind) -> (bank, k) why a sound cannot be chosen, worked out once a drawing (greyed; a press
// goes to C.offPress, which says why); C.quiet: no note heard; C.aside: it chooses for something else than
// the unit, so the page's reads go on.  o.cat the category shown first.
const pk = { kind: null, source: null, search: '' };
export function soundPicker(ctx, part, only = null, o = {}) {
	const C = o.catalog || null;
	const kindsHere = C ? C.kinds : only ? [only] : ctx.machine.family.partKinds(ctx, part);
	// (the GM2 sounds: a part's, and the patch mode's where the family's plays them)
	const gm = part != null || !!ctx.machine.family.patchGm;
	// (a file's sound is heard from the edit buffer of its kind: none where the kind has none, a Sound Canvas's)
	// (a copy reads a file's sound from the file: o.files lists them)
	const noFiles = (k) => !!o.noFiles || (o.copy ? !o.files : !(kinds(ctx) || {})[k] || !kinds(ctx)[k].temp);
	const srcs = (k) => (C ? C.sources(k) : sourcesOf(ctx, k, { gm, fav: true, all: true, lead: o.lead ? o.lead(k) : [], noFiles: noFiles(k) }));
	const cur = (k) => (C ? C.current(k) : currentSound(ctx, k, whole(k) ? null : part, gm));
	const catNames = (k) => (C && C.categories ? C.categories(k) : categoryNames(ctx, k));
	const opensBank = C ? !!C.opensBank : !!ctx.machine.family.pickerOpensBank;
	let kind = kindsHere.find((k) => cur(k)) || (pk.kind && kindsHere.includes(pk.kind) ? pk.kind : kindsHere[0]);
	const here = cur(kind);
	// (a JV-1080 reports a USER patch by its number alone)
	const slot = !here && !o.copy && !C && ctx.machine.family.reportsSlot ? currentSlot(ctx, kind, whole(kind) ? null : part) : null;
	const start = o.copy ? null : here ? { kind, bank: here.bank, k: here.k } : slot != null ? { kind, bank: banks(ctx, kind)[0], k: slot } : null;
	const at = (b, k) => ({ key: keyOf(b, k), sel: b.sel(k), bank: b, k });
	// the sound chosen (or, copying, marked), and the one being edited, outlined
	let chosen = start ? at(start.bank, start.k) : null;
	const F = ctx.machine.family;
	const restore = o.copy ? null : o.restore ? o.restore() : !C && part != null && F.keepPart ? F.keepPart(ctx, part) : null;
	const edited = o.copy ? (() => { const e = editing(ctx), s = e && e.kind === kind ? cur(kind) : null; return s ? s.bank.sel(s.k) : null; })() : null;
	const inSource = (k, b) => srcs(k).find((s) => !s.all && s.banks.some((x) => x.id === b.id));
	const firstSource = (k) => {
		const all = srcs(k);
		if (o.copy && o.lead && o.lead(k).length)
			return all[0];
		return all.find((s) => s.id === (o.source || pk.source)) || homeSource(ctx, k, all) || all.find((s) => s.user) || all.find((s) => !s.fav && !s.all) || all[0];
	};
	const f = { source: (start && !o.source ? inSource(kind, start.bank) : null) || firstSource(kind), bank: null, cat: o.cat ?? null, search: pk.search, fav: false };
	// (a source of several banks opened on the sound's, where the machine's lists are long: a Sound Canvas's maps)
	if (opensBank && start && f.source && f.source.banks.length > 1 && f.source.banks.some((b) => b.id === start.bank.id))
		f.bank = start.bank.id;
	let alive = true, scrolled = false, picked = false, held = null, rows = [], cols = 0, measured = false;
	// a file's sound heard from the edit buffer: each buffer kept first, by kind, and the edits as they were when the
	// picker opened, for Put back
	const kept = keeper();
	kept.edits = o.copy || C ? null : ctx.editState();
	let fromFile = false, machinePicked = false;
	const hold = heldNote(ctx.midi), PATCH_MS = 200;
	let down = false, asked = false;
	// a sound chosen into the edit buffer itself (not a part's) drops its edits: asked once a browsing
	const loading = async () => {
		if (o.copy || C || part != null && !whole(kind))
			return true;
		const into = { kind, part: whole(kind) ? null : part };
		if (!asked && ctx.dirty(into)) {
			// the question takes the press's release, so the press plays nothing
			down = false;
			if (!(await platform.confirm(`Drop the edits to the ${singular(kind)} and choose another?`)))
				return false;
		}
		asked = true;
		ctx.loaded(into);
		return true;
	};
	// (a catalog's choice under way, and the one pressed meanwhile, chosen after it; idle() once neither is left)
	let choosing = null, queued = null, waiters = [];
	const settle = () => {
		if (!choosing && !queued)
			waiters.splice(0).forEach((f) => f());
	};
	const idle = () => new Promise((res) => { waiters.push(res); settle(); });
	const chooseCatalog = async (kd, b, k) => {
		if (choosing) {
			queued = [kd, b, k];
			return choosing;
		}
		let ok = false;
		choosing = (async () => {
			try {
				ok = (await C.choose(kd, b, k)) !== false;
			} catch (e) {
				// (a choice that failed: nothing after it is chosen)
				queued = null;
				ctx.status(`Not chosen: ${e && e.message ? e.message : e}`);
			}
			if (ok) {
				picked = true;
				if (held)
					held.chose([]);
			}
		})();
		alive && d.update();
		try {
			await choosing;
		} finally {
			choosing = null;
		}
		if (queued) {
			const q = queued;
			queued = null;
			return chooseCatalog(...q);
		}
		settle();
		// (not chosen: the row of the sound the unit is on)
		const now = ok ? null : C.current(kd);
		if (now && alive && kd === kind)
			chosen = at(now.bank, now.k);
		alive && d.update();
		return ok;
	};
	// a sound chosen on the unit: the page read once the picker closes; the edit buffer's name, which the mode bar
	// shows, from the list where it knows it, else asked of the unit
	const chooseHere = (kd, b, k) => {
		if (C)
			return chooseCatalog(kd, b, k);
		picked = true;
		choose(ctx, kd, b, k, whole(kd) ? null : part);
		if (!held) {
			platform.timer(() => ctx.reload(), 250);
			return;
		}
		const ed = editing(ctx), K = kinds(ctx)[kd];
		const into = whole(kd) ? null : part ?? partFor(ctx, kd);
		const name = bankRows(ctx, kd, b)[k]?.name || null;
		const na = ed && K && K.common && ed.kind === kd && (whole(kd) || ed.part === into) ? ctx.map.child(tempOf(ctx, kd, ed.part), K.common) : null;
		if (na && name && ctx.midi.connected())
			ctx.store.showName(na, name);
		held.chose(na && !name ? [{ at: na, n: ctx.store.nameLen || 12 }] : []);
	};
	const quiet = !!(C && C.quiet);
	const hear = () => (quiet ? null : hold.press(() => (o.channel ? o.channel() : channel(ctx)), previewNote(isKit(kind) ? 'drum' : 'tone'), PATCH_MS));
	// a file's sound into the edit buffer: the buffer kept the first time (unless a sound of the machine was chosen
	// over it already, which Put back chooses again; its edits were dropped with the question)
	const hearFile = async (r) => {
		if (!machinePicked && !(await keepFor(ctx, kept, kind, whole(kind) ? null : part))) {
			ctx.status('The unit did not answer: nothing heard.');
			return false;
		}
		if (!(await audition(ctx, kind, r.bank, r.k, whole(kind) ? null : part)))
			return false;
		picked = true;
		fromFile = true;
		// (the mode bar's name: the sound's own, which the edit buffer now holds)
		const K = kinds(ctx)[kind], ed = editing(ctx);
		const na = ed && K && K.common && ed.kind === kind ? ctx.map.child(tempOf(ctx, kind, ed.part), K.common) : null;
		if (na && r.name)
			ctx.store.showName(na, r.name);
		if (held)
			held.chose([]);
		return true;
	};
	const pickRow = async (r) => {
		if (r.bank.file)
			return hearFile(r);
		fromFile = false;
		machinePicked = true;
		if (C)
			return chooseHere(kind, r.bank, r.k);
		chooseHere(kind, r.bank, r.k);
		return true;
	};
	const press = async (r) => {
		down = true;
		scrolled = true;
		// (a catalog asks nothing first: its choice starts with the press, the list marked as choosing at once)
		if (!C && !(await loading()))
			return;
		chosen = at(r.bank, r.k);
		if (o.copy) {
			if (o.pick)
				o.pick(r.bank, r.k, () => alive && d.update(), () => alive);
			d.update();
			return;
		}
		if (!(await pickRow(r)))
			return d.update();
		// heard while held, where the button is still down once the sound is chosen (not after a question)
		if (down)
			hear();
		d.update();
	};
	// what was there as it opened: the sound chosen again, and the edit buffer as it was kept
	const putBack = async () => {
		// (a choice still under way counts as made: the start is chosen after it)
		const made = picked || !!choosing;
		if (restore && (made || (o.touched && o.touched()))) {
			chosen = start ? at(start.bank, start.k) : null;
			restore();
		} else if (made && start && start.bank) {
			chosen = at(start.bank, start.k);
			await chooseHere(start.kind, start.bank, start.k);
			if (C)
				await idle();
		}
		if (kept.kept.size) {
			if (picked)
				await platform.sleep(300);
			await putBackBuffer(ctx, kept);
		}
		d.close();
	};
	// (copying: another source or kind shown leaves nothing marked, the side nothing of the sound it showed)
	const unmark = () => {
		if (!o.copy || !chosen)
			return;
		chosen = null;
		if (o.unpick)
			o.unpick();
	};
	// (the sound marked, whether a filter shows it or not)
	const copy = () => {
		if (!chosen || (o.ready && !o.ready()))
			return;
		d.close();
		o.copy(chosen.bank, chosen.k);
	};
	// the arrow keys: the row above or below chosen and heard a moment; Enter closes; Escape puts back
	let stepped = null;
	const onKey = o.copy ? null : (e) => {
		if (e.key === 'Enter') {
			d.close();
			return true;
		}
		if (e.key === 'Escape') {
			putBack();
			return true;
		}
		if (e.key !== 'ArrowUp' && e.key !== 'ArrowDown' || !rows.length)
			return false;
		const i = rows.findIndex((r) => chosen && r.key === chosen.key);
		const r = rows[i < 0 ? 0 : Math.max(0, Math.min(rows.length - 1, i + (e.key === 'ArrowDown' ? 1 : -1)))];
		if (i >= 0 && rows[i] === r)
			return true;
		(async () => {
			if (!(await loading()))
				return;
			chosen = at(r.bank, r.k);
			scrolled = false;
			if (!(await pickRow(r)))
				return d.update();
			hear();
			const mine = stepped = {};
			platform.timer(() => { if (stepped === mine) hold.release(); }, PATCH_MS + 500);
			d.update();
		})();
		return true;
	};
	const set = (x) => {
		Object.assign(f, x);
		if ('search' in x)
			pk.search = x.search;
		d.update();
	};
	const what = o.title ? o.title : o.copy ? `Copy a ${singular(only)} from` : whole(only) ? `The ${singular(only)}` : part != null ? `Part ${part + 1}` : only === 'RHYTHM SETS' ? 'The rhythm set' : 'The patch';
	const build = () => {
		const all = srcs(kind);
		const src = all.find((s) => s.id === f.source.id) || all[0];
		f.source = src;
		const M = model(ctx, kind, src, f, catNames(kind));
		const narrow = window.innerWidth < 1200;
		rows = M.groups.flatMap((g) => g.rows);
		cols = cols || colsIn(Math.min(1240, window.innerWidth * 0.94) - 200 - (narrow ? 0 : 200) - (o.side ? 312 : 0) - 70, 200);
		let marked = false;
		const offOf = o.off || (C && C.offs ? C.offs(kind) : null);
		const row = (r) => {
			const off = offOf ? offOf(r.bank, r.k) : null;
			const sel = !off && !!chosen && (r.key === chosen.key || sameSel(r.sel, chosen.sel));
			const isCur = o.copy ? sameSel(r.sel, edited) : sel;
			const reveal = sel && !scrolled && !marked;
			marked = marked || sel;
			return rowNode(M, r, { sel, cur: isCur, off, reveal, star: C ? null : starNode(ctx, kind, r.sel, () => d.update()),
				handlers: off ? (C && C.offPress ? { onclick: () => C.offPress(kind, r.bank, r.k) } : {})
					: { ...holdHandlers(() => press(r), () => { down = false; hold.release(); }), ondblclick: () => (o.copy ? copy() : d.close()) } });
		};
		const list = listNodes(M, cols, row);
		scrolled = scrolled || marked;
		const filters = filterColumn(M, set);
		const busy = o.busy ? o.busy() : null;
		return [h('div', { class: `sbpick${narrow ? ' narrow' : ''}${busy ? ' busy' : ''}` },
			h('div', { class: 'sbhead' }, h('h3', {}, what),
				kindsHere.length > 1 ? h('div', { class: 'chips' }, kindsHere.map((k) => h('button', { class: k === kind ? 'on' : '',
					onclick: () => { if (k !== kind) unmark(); kind = k; pk.kind = k; Object.assign(f, { source: firstSource(k), bank: null, cat: null }); load(); } }, k))) : null,
				o.head ? o.head(kind, () => alive && d.update(), () => alive) : null,
				h('input', { type: 'text', placeholder: 'Search name or number', value: f.search, spellcheck: 'false', autofocus: true,
					oninput: (e) => set({ search: e.value }) }),
				narrow && filters ? filterSelects(M, set) : null,
				fromFile && !o.copy ? h('span', { class: 'sbheard' }, 'Heard from the edit buffer: WRITE… keeps it.') : null),
			h('div', { class: 'sbbody' },
				sourceColumn(all, src.id, sourceCount(ctx, kind), (s) => {
					const other = s.id !== src.id;
					if (other)
						unmark();
					// (ALL a search's view, not a place the next picker opens on)
					if (!s.all)
						pk.source = s.id;
					Object.assign(f, { source: s, bank: null, cat: null });
					scrolled = false;
					if (o.copy && other)
						load(true);
					else
						d.update();
				}),
				narrow ? null : filters,
				h('div', { class: `section sblist${choosing ? ' choosing' : ''}` }, listHead(ctx, kind, src, M),
					h('div', { class: 'sbscroll', key: `${kind}\n${src.id}\n${M.bank}\n${M.cat}`, onbox: (b) => {
						const c = colsIn(b.width - 24, 200);
						if (b.width && c !== cols) {
							// (the first measure: the list brought to the sound again in its columns)
							if (!measured)
								scrolled = false;
							cols = c;
							alive && d.update();
						}
						measured = measured || !!b.width;
					} }, list.length ? list : h('p', { class: 'hint mempty' }, 'Nothing matches.'))),
				o.side ? o.side(() => alive && d.update()) : null),
			h('div', { class: 'sbfoot' }, busy ? h('span', { class: 'sfoot' }, busy) : o.foot ? h('span', { class: 'sfoot' }, o.foot()) : quiet ? null : previewPick(isKit(kind) ? 'drum' : 'tone'),
				h('span', { style: { flex: 1 } }),
				o.copy ? [h('button', { disabled: !!busy, onclick: () => d.close() }, 'Cancel'),
					(o.more || []).map((m) => h('button', { disabled: !!busy || !chosen || !m.ready(), onclick: () => { if (chosen && m.ready()) { d.close(); m.copy(chosen.bank, chosen.k); } } }, m.label)),
					h('button', { class: 'cool', disabled: !!busy || !chosen || (o.ready && !o.ready()), onclick: copy }, o.ok || 'COPY')]
					: [h('button', { title: 'Esc', onclick: putBack }, 'Put back'), h('button', { class: 'on', onclick: () => d.close() }, 'Done')]))];
	};
	// USER's names are read from the unit the first time, and the reading stops when the picker closes or another kind
	// is shown.  A copy reads only what the source shown lists, and stops as another is shown (again: a source shown,
	// o.load asked again only where o.loadShown, which takes the source's banks)
	let loads = 0;
	const load = async (again = false) => {
		d.update();
		const g = ++loads, here = () => alive && g === loads, shown = o.copy ? f.source : null;
		const mine = (b) => !shown || !!shown.fav || shown.banks.some((x) => x.id === b.id);
		if (o.load && (!again || o.loadShown)) {
			const live = o.loadShown ? here : () => alive;
			if (!(await o.load(kind, live, () => live() && d.update(), shown ? shown.banks : null)))
				return;
		}
		for (const b of (C ? srcs(kind).flatMap((s) => s.banks) : banks(ctx, kind, gm)).filter((x) => x.user && mine(x)))
			if (!(await readUserNames(ctx, kind, here, () => here() && d.update(), b)))
				return;
		here() && d.update();
	};
	// (a copy into the page's sound closes as the tab changes under it: what it would copy into is no longer the page's)
	const unwatch = o.copy && ctx.watchMode ? ctx.watchMode(() => d.close()) : null;
	// (a file's sounds, a card bank's among them, named once the maps they are read by are in)
	const unmaps = onMapsIn(() => alive && d.update());
	// (while o.busy() says what it is doing, no key reaches it: Escape does not close it then)
	const d = view.dialog(build, { cls: 'sbdialog', onKey: o.busy ? (e) => !!o.busy() || (onKey ? onKey(e) : false) : onKey, onClose: () => {
		alive = false;
		unmaps();
		if (unwatch)
			unwatch();
		hold.stop();
		if (o.closed)
			o.closed();
		// (the page read once a choice under way is done: a double-click closes it while the unit still loads)
		if (held && (choosing || queued))
			idle().then(() => held.done());
		else if (held)
			held.done();
		else if (!o.copy && picked && !(C && C.aside))
			ctx.reload();
	} });
	if (!o.copy && !(C && C.aside) && ctx.holdReads)
		held = ctx.holdReads();
	load();
	return d;
}

// ---- COPY TO SLOT… ----

// A dialog of a user bank's slots: a press chooses where the first sound goes, the others follow, each slot showing
// what arrives and what it replaces; "Only into empty slots" passes over the named ones.  COPY writes them.
// picks [{ bank, k, name }]
const EMPTY = /^\s*$|^INIT\b/i;
export function copyToSlots(ctx, kind, picks) {
	const user = banksOf(ctx, kind).filter((b) => b.user);
	if (!user.length || !picks.length)
		return null;
	let bankIx = 0, first = 0, onlyEmpty = false, alive = true, busy = false;
	// the banks whose names are in (COPY waits for the one shown)
	const named = new Set();
	const plural = picks.length === 1 ? singular(kind) : kind.toLowerCase();
	// a file's sounds are sent, the machine's own copied
	const sends = picks.some((p) => p.bank.file !== undefined);
	// a slot whose name the unit gave; empty where it is read and its name says so
	const isRead = (b, k) => readSlots(kind, b.id).has(k);
	const isEmpty = (b, k) => isRead(b, k) && EMPTY.test(slotName(ctx, kind, b, k));
	// where each goes, from the first slot on
	const plan = () => {
		const b = user[bankIx], out = new Map();
		let to = first;
		for (const p of picks) {
			while (to < b.count && onlyEmpty && !isEmpty(b, to))
				to++;
			if (to >= b.count)
				break;
			out.set(to++, p);
		}
		return out;
	};
	const go = async () => {
		const b = user[bankIx], P = plan();
		busy = true;
		d.update();
		let r = { n: 0, why: 'Nothing copied.' };
		try {
			r = await copySounds(ctx, kind, [...P].map(([to, p]) => [p.bank, p.k, to]), b);
		} finally {
			busy = false;
			d.close();
		}
		const did = sends ? 'sent' : 'copied';
		ctx.status(r.why ? (r.n ? `${r.n} of ${P.size} ${did}. ${r.why}` : r.why) : `${r.n} ${r.n === 1 ? singular(kind) : kind.toLowerCase()} ${did} to ${b.label}.`);
	};
	const cols = window.innerWidth < 1200 ? 2 : 4;
	const build = () => {
		const b = user[bankIx], P = plan();
		const per = Math.ceil(b.count / cols);
		const slots = Array.from({ length: b.count }, (_, k) => {
			const was = slotName(ctx, kind, b, k), p = P.get(k), read = isRead(b, k);
			return h('div', { class: `sbrow${p ? ' new' : ''}${k === first ? ' cur' : ''}${read ? '' : ' unread'}`, key: `s${k}`, onclick: () => { first = k; d.update(); } },
				h('span', { class: 'no' }, listNumber(ctx, kind, b, k)), h('span', { class: 'nm' }, p ? p.name || '—' : read ? was || '—' : 'unread'), h('span'),
				h('span', { class: 'tag' }, p ? (read ? (was ? `replaces ${was}` : '') : 'replaces an unread slot') : ''));
		});
		const why = !ctx.midi.connected() ? 'Not connected.' : !ctx.midi.reaches() ? (ctx.reach ? ctx.reach.why() : 'Out of reach.') : !named.has(b.id) ? 'Reading the slots…' : null;
		return [h('div', { class: 'sbsend' },
			h('h3', {}, `${sends ? 'Send' : 'Copy'} ${picks.length === 1 ? `${picks[0].name || 'a sound'}` : `${picks.length} ${plural}`} to ${sends ? `the ${ctx.machine.title}` : b.label}`),
			user.length > 1 ? h('div', { class: 'chips' }, user.map((x, i) => h('button', { class: i === bankIx ? 'on' : '', disabled: busy, onclick: () => { bankIx = i; first = 0; d.update(); } }, x.label))) : null,
			h('div', { class: 'hint' }, `From ${slotIn(ctx, kind, b, first)} on${P.size < picks.length ? `: ${picks.length - P.size} left out` : ''}.`),
			h('div', { class: 'sbslots' }, h('div', { class: 'sbgrid', style: { gridTemplateColumns: `repeat(${cols}, minmax(0, 1fr))`, gridTemplateRows: `repeat(${per}, auto)` } }, slots)),
			h('div', { class: 'sbfoot' }, h('div', { class: `toggle${onlyEmpty ? ' on' : ''}`, onclick: () => { onlyEmpty = !onlyEmpty; d.update(); } }, h('div', { class: 'sw' }), h('span', {}, 'Only into empty slots')),
				h('span', { style: { flex: 1 } }), h('span', { class: 'hint' }, busy ? (sends ? 'Sending…' : 'Copying…') : why || ''),
				h('button', { disabled: busy, onclick: () => d.close() }, 'Cancel'),
				h('button', { class: 'warm', disabled: busy || !!why || !P.size, onclick: go }, sends ? 'SEND' : 'COPY')))];
	};
	// (the keys taken while it copies: Escape does not close it then)
	const d = view.dialog(build, { cls: 'sbdialog send', onKey: () => busy, onClose: () => { alive = false; } });
	(async () => {
		for (const b of user) {
			if (!(await readUserNames(ctx, kind, () => alive, () => alive && d.update(), b)))
				return;
			named.add(b.id);
			alive && d.update();
		}
	})();
	return d;
}

// ---- LIBRARY's page ----

// the sources LIBRARY's sidebar lists: the favorites, the machine's own
export const librarySources = (ctx, kind) => sourcesOf(ctx, kind, { fav: true, all: true });
// the source a page name is, else USER, else the first that is not the favorites
export function librarySource(ctx, kind, sub) {
	const all = librarySources(ctx, kind);
	return all.find((s) => s.label === sub) || homeSource(ctx, kind, all) || all.find((s) => s.user) || all.find((s) => !s.fav && !s.all) || all[0];
}
export const sourceTotal = (ctx, kind, s) => sourceCount(ctx, kind)(s);
// the category most of a source's sounds are in, for the tours
export function firstCategory(ctx, kind, src) {
	const M = model(ctx, kind, src, {});
	return M.cats.filter((c) => c.value).sort((a, b) => b.n - a.n)[0]?.value ?? null;
}

// the sound LIBRARY outlines: the one the edit buffer READ goes to holds
function libraryCurrent(ctx, kind) {
	const w = ctx.state.writeFrom;
	const part = whole(kind) ? null : w && w.kind === kind ? w.part : partFor(ctx, kind);
	const at = currentSound(ctx, kind, part, false);
	if (at)
		return at.bank.sel(at.k);
	const slot = ctx.machine.family.reportsSlot ? currentSlot(ctx, kind, part) : null;
	return slot != null ? banks(ctx, kind)[0].sel(slot) : null;
}

// the search box keeps the keys while the page is drawn again for each letter typed
let typing = false;
// the list brought to the sound outlined once a source is opened (again each time the page is read anew)
let revealed = null;
export const revealAgain = () => { revealed = null; };
const lib = { cols: 0 };
export function libraryBrowser(ctx, o) {
	const st = ctx.state, kind = st.libKind;
	const src = librarySource(ctx, kind, st.sub.LIBRARY);
	const f = { bank: st.libBank ?? null, cat: typeof st.libCat === 'number' ? st.libCat : null, search: st.libFilter || '', fav: !!st.libFav && !whole(kind) };
	const M = model(ctx, kind, src, f);
	const rowsAll = M.groups.flatMap((g) => g.rows);
	const byKey = new Map(rowsAll.map((r) => [r.key, r]));
	// the selection: keys of the source's rows; where none of them is shown, the sound outlined or the first
	const curSel = libraryCurrent(ctx, kind);
	const here = rowsAll.find((r) => sameSel(r.sel, curSel));
	st.libSel = (st.libSel || []).filter((k) => typeof k === 'string' && byKey.has(k));
	const where = `${kind}\n${src.id}`;
	const opened = revealed !== where;
	revealed = where;
	if (!st.libSel.length && rowsAll.length)
		st.libSel = [(here || rowsAll[0]).key];
	const picked = signal();
	// the rows the list shows now (it is drawn again as USER's names arrive under a search or a category); the
	// selected ones in its order, as COPY TO SLOT… and EXPORT take them
	let shown = rowsAll;
	const chosen = () => shown.filter((r) => st.libSel.includes(r.key));
	const pick = (r, e) => {
		if (e.shiftKey && st.libSel.length) {
			const a = shown.findIndex((x) => x.key === st.libSel[0]), b = shown.findIndex((x) => x.key === r.key);
			st.libSel = a < 0 || b < 0 ? [r.key] : shown.slice(Math.min(a, b), Math.max(a, b) + 1).map((x) => x.key);
			if (b < a)
				st.libSel.reverse();
		} else if (e.ctrlKey || e.metaKey)
			st.libSel = st.libSel.includes(r.key) ? st.libSel.filter((x) => x !== r.key) : [...st.libSel, r.key];
		else
			st.libSel = [r.key];
		picked.emit();
	};
	const set = (x) => {
		if ('bank' in x)
			st.libBank = x.bank;
		if ('cat' in x)
			st.libCat = x.cat;
		ctx.render();
	};
	const cols = lib.cols || colsIn(window.innerWidth - 200 - 32 - (M.multi || M.withCats ? 202 : 0) - 24 - 12, 200);
	// a row is drawn again alone when the selection changes or its name arrives (a USER slot's, read as the page opens)
	const row = (r) => {
		const named = r.bank.user ? entryAt(ctx, kind, r.k, r.bank) : null;
		const reveal = opened && (here ? r === here : st.libSel[0] === r.key);
		return live([watchSignal(picked), named ? watchStore(r.bank.store || ctx.store, named) : null], () => {
			const now = r.bank.user ? { ...r, name: slotName(ctx, kind, r.bank, r.k), cat: r.cat != null || hasCategories(ctx, kind, r.bank) ? categoryOf(ctx, kind, r.bank, r.k) : null } : r;
			return rowNode(M, now, { sel: st.libSel.includes(r.key), cur: sameSel(r.sel, curSel), reveal,
				star: starNode(ctx, kind, r.sel, () => (src.fav || f.fav ? ctx.render() : picked.emit())),
				handlers: { onclick: (e) => pick(r, e), ondblclick: () => (o.open ? o.open(src, r) : readInto(ctx, kind, r.bank, r.k)) } });
		}, { lazy: true });
	};
	// USER's names as they are read: the list itself drawn again only while a search or a category chooses by them
	const choosing = !!f.search || f.cat != null || f.fav;
	const userEntries = src.banks.filter((b) => b.user).flatMap((b) => Array.from({ length: b.count }, (_, k) => entryAt(ctx, kind, k, b)).filter(Boolean));
	const userStore = (src.banks.find((b) => b.user) || {}).store || ctx.store;
	const named = () => userEntries.map((at) => watchStore(userStore, at));
	const list = live(choosing ? named() : [], () => {
		const L = choosing && userEntries.length ? model(ctx, kind, src, f) : M;
		shown = L.groups.flatMap((g) => g.rows);
		const nodes = listNodes(L, cols, row);
		return h('div', {}, nodes.length ? nodes : h('p', { class: 'hint mempty' }, 'Nothing matches.'));
	});
	// the categories' counts follow USER's names as they are read
	const filters = M.multi || M.withCats ? live(userEntries.length && M.withCats ? named() : [], () => filterColumn(userEntries.length ? model(ctx, kind, src, f) : M, set)) : null;
	const bar = h('div', { class: 'sbbar' },
		h('div', { class: 'chips' }, Object.keys(kinds(ctx)).map((k) => h('button', { class: kind === k ? 'on' : '',
			onclick: () => { st.libKind = k; st.libSel = []; st.libCat = null; st.libBank = null; ctx.render(true); } }, k))),
		h('input', { type: 'text', placeholder: 'Search name or number', value: f.search, spellcheck: 'false', autofocus: typing,
			oninput: (e) => { st.libFilter = e.value; typing = true; ctx.render(); } }),
		whole(kind) ? null : h('div', { class: 'chips' }, h('button', { class: f.fav ? null : 'on', onclick: () => { st.libFav = false; ctx.render(); } }, 'ALL'),
			h('button', { class: f.fav ? 'on' : null, title: 'Favorites', onclick: () => { st.libFav = true; ctx.render(); } }, '★')),
		h('span', { class: 'right' }, o.bar ? o.bar(src) : null));
	typing = false;
	const body = h('div', { class: 'sbbody' }, filters,
		h('div', { class: 'section sblist' }, listHead(ctx, kind, src, M), o.head ? o.head(src) : null,
			h('div', { class: 'sbscroll', key: `${kind}\n${src.id}\n${M.bank}\n${M.cat}`, onbox: (b) => {
				const c = colsIn(b.width - 24, 200);
				if (b.width && c !== lib.cols) {
					lib.cols = c;
					revealed = null;
					ctx.render();
				}
			} }, list)));
	// (a USER slot's name as it arrives)
	const footWatch = chosen().filter((r) => r.bank.user).slice(0, 8).map((r) => [r.bank.store || ctx.store, entryAt(ctx, kind, r.k, r.bank)]).filter(([, at]) => at).map(([S, at]) => watchStore(S, at));
	const foot = live([watchSignal(picked), ...footWatch], () => {
		const sel = chosen();
		const one = sel.length === 1 ? sel[0] : null;
		const name = (r) => (r.bank.user ? slotName(ctx, kind, r.bank, r.k) : r.name) || '—';
		const about = one ? [h('b', {}, `${slotText(ctx, kind, one.bank, one.k)} ${name(one)}`.trim()),
			h('span', {}, [src.file !== undefined ? src.label : one.bank.label, one.cat != null && one.cat !== 0 ? (M.cats.find((c) => c.value === one.cat) || {}).name : null].filter(Boolean).join(' · '))]
			: [h('b', {}, `${sel.length} ${kind.toLowerCase()} selected`), h('span', {}, sel.slice(0, 8).map(name).join(' · '))];
		return h('div', { class: 'sbfoot' }, h('div', { class: 'about' }, about), o.foot(src, sel));
	});
	return [bar, body, foot];
}
// the selected rows' sounds, as COPY TO SLOT… takes them
export const picksOf = (ctx, kind, sel) => sel.map((r) => ({ bank: r.bank, k: r.k, name: (r.bank.user ? slotName(ctx, kind, r.bank, r.k) : r.name) }));
// whether a sound can be copied to a slot: one with an address always, one without where the family passes sounds
// through its edit buffer (one with a mode to choose them in)
export const copies = (ctx, kind, r) => !!r.bank.area || !!(ctx.machine.family.soundMode && !r.bank.parts);
