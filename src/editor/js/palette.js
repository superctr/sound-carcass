// PALETTE: every item of a set at once (a patch's tones), an item a column under its tile, a parameter a row, in
// sections that fold to their first row.  The chosen section's pictures stand at the right of the columns while the
// pane has the width; without it the columns share the width.  No machine's knowledge here: a machine's page
// describes its sections and hands them over.
//
// palettePage(d) -> [the tiles (pinned: the frame's head takes them), the pane's node].  d:
//   key        the page's name, under which the pane's size is kept
//   own        { label, name, go }: the set's own tile, over the rows' names
//   items      [{ label, color, on, sw (a node), text (a node or text), go, linked }]: a tile and a column each
//   link(i, range)  a tile clicked with Ctrl held, or with Shift (range) (none: it chooses as any click): the item
//              chosen with the chosen one, or no longer, or every item from the chosen one to it, for editing together
//              (linked: chosen so, its tile outlined as the chosen one's)
//   cur        the chosen item's number
//   sections   [section...] in the order they stand
//   selected   the chosen section's id; pick(id) chooses another, or folds and unfolds the chosen one
//   open(id)   whether a section is unfolded
//   pictures(w) -> [{ title, tag, tools (nodes), h (a fixed height; none: it takes what is left), draw(w, h) -> node }]:
//              the chosen section's, w pixels wide
//   carry      what the tiles and the sections' names carry and take (tonepage.js carrying: 'own', `chip:<i>`,
//              `card:<id>`)
//   again()    draws the page again
// A section: id, title, color (its dot), tools [{ label, title, run, below (on a line of its own under the others) }] (under the chosen item's column while it is
// chosen), rows, fold (the row it shows folded; none: its first that is neither a heading nor tall).  A row:
//   { sub }                    a heading among the rows (no words: a rule alone)
//   { label, cells }           a control an item (null: none)
//   { label, cells, tall }     the same, as tall as a row of faders
//   { label, all }             one control for the whole set, a column wide under the first item's (tall: as tall as
//                              a row of faders); all a list: several, across the columns (a folded section's row)
//   { lead, cells }            a node in the names' column in place of a name (what the set shares of a row)

import { h } from './ui.js';
import { roomOf, trackRoom, chosenAnew, redrawer } from './fxpage.js';
import { area } from './carry.js';
import { lifts, takes, carryLook } from './tonepage.js';

// the names' column; a fader and an item's column, which holds nine of them (the longest envelope: five levels, four
// times), each wide enough for three figures over it; the gap between columns and before the pictures; the least
// width the pictures are shown at, and the least the names keep where a window is too narrow for the columns
export const FADER = 20;
const LABEL = 164, COL = 8 + 9 * FADER, GAP = 4, FLOAT_GAP = 12, PIC_MIN = 400, LABEL_MIN = 140;
// a picture's bar and frame, the room a scroll bar takes beside the sheet; the least height a picture that shares
// what is left keeps beside one of a fixed height, and the least it is drawn at
const BAR = 29, FRAME = 16, SCROLL = 14, PIC_LEAST = 120, PIC_SMALLEST = 40;
// what the sheet takes besides its columns: its sections' borders, its own padding, its scroll bar
const EDGE = 2 + 3 + SCROLL;

// the columns on W pixels for n items: beside the pictures at their own width, else sharing the width
function columns(n, W) {
	const full = LABEL + n * (COL + GAP);
	if (W - full - EDGE - FLOAT_GAP >= PIC_MIN)
		return { label: LABEL, col: COL, pics: true, sheet: full + EDGE };
	let label = LABEL, col = Math.floor((W - EDGE - label) / n) - GAP;
	if (col < COL) {
		label = Math.max(LABEL_MIN, W - EDGE - n * (COL + GAP));
		col = Math.min(COL, Math.floor((W - EDGE - label) / n) - GAP);
	}
	return { label, col, pics: false, sheet: W };
}

// how far each page's sheet is scrolled, the section it had chosen when last drawn, and the section to bring into view
// until the sheet is first scrolled (a page read again after it is drawn draws it anew)
const places = new Map(), chosen = new Map(), showing = new Map();

const px = (v) => `${v}px`;
const stop = (e) => { if (e && e.stopPropagation) e.stopPropagation(); };

function tiles(d, A) {
	const C = d.carry, carry = (k) => (C ? { ...lifts(C, k), ...takes(C, k) } : {});
	return h('div', { class: 'paltiles pinned' },
		h('div', { class: 'paltile own', style: { width: px(A.label) }, onclick: d.own.go, ...carry('own') },
			h('b', {}, d.own.label), h('span', { class: 'nm' }, d.own.name || '—'), C ? carryLook(C, 'own') : null),
		d.items.map((it, i) => h('div', { class: `paltile${i === d.cur ? ' sel' : ''}${it.on ? '' : ' off'}${it.linked ? ' linked' : ''}`, style: { width: px(A.col) },
			title: d.link ? `Shift+click or Ctrl+click to select multiple${d.carry ? ', drag to copy' : ''}` : d.carry ? 'Drag to copy' : null,
			onclick: (e) => (d.link && e && (e.shiftKey || e.ctrlKey || e.metaKey) ? d.link(i, !!e.shiftKey) : it.go()), ...carry(`chip:${i}`) },
			h('div', { class: 'top' }, h('b', {}, it.label), it.sw ? h('div', { class: 'sw', onclick: stop }, it.sw) : null),
			h('div', { class: 'nm' }, it.text || ''), h('i', { class: 'bar', style: { background: `var(--${it.color})` } }),
			C ? carryLook(C, `chip:${i}`) : null)));
}

function section(d, s, A, fresh) {
	const open = d.open(s.id), sel = s.id === d.selected, C = d.carry, k = `card:${s.id}`;
	const first = s.fold || s.rows.find((r) => r.sub == null && !r.tall);
	const rows = open ? s.rows : first ? [first] : [];
	const headAt = rows.findIndex((r) => r.sub == null);
	// (a control pressed in a column that is not chosen chooses its item, alone, once the press is let go and the list
	// it may have dropped is closed: the page drawn again would end the drag, and close the list)
	const choose = (i) => () => {
		const doc = typeof document !== 'undefined' ? document : null;
		if (!doc)
			return;
		const go = () => (doc.querySelector('.drop') ? setTimeout(go, 100) : d.items[i].go());
		const up = () => {
			doc.removeEventListener('pointerup', up, true);
			doc.removeEventListener('pointercancel', up, true);
			setTimeout(go, 0);
		};
		doc.addEventListener('pointerup', up, true);
		doc.addEventListener('pointercancel', up, true);
	};
	const cellOf = (n, i, tall) => h('div', { class: `palc${tall ? ' tall' : ''}${d.items[i].on ? '' : ' off'}`, style: { width: px(A.col) },
		onpointerdown: n && i !== d.cur && !d.items[i].linked ? choose(i) : null }, n);
	const row = (r, i) => {
		if (r.sub != null)
			return i < headAt ? null : h('div', { class: `palrow sub${r.sub ? '' : ' bare'}` }, h('div', { class: 'palrl', style: { width: px(A.label) } }, h('span', { class: 'rn' }, r.sub)), h('div', { class: 'palrule' }));
		const head = i === headAt;
		const name = h('div', { class: `palrl${head ? ' first' : ''}${r.tall ? ' tall' : ''}`, style: { width: px(A.label) }, ...(head ? { onclick: () => d.pick(s.id), ...(C ? { ...lifts(C, k), ...takes(C, k) } : {}) } : {}) },
			head ? [h('span', { class: 'ct' }, open ? '▾' : '▸'), s.color ? h('i', { class: 'dot', style: { background: `var(--${s.color})` } }) : null, h('b', {}, s.title)] : null,
			r.lead ? h('div', { class: 'lead', onclick: stop }, r.lead) : h('span', { class: 'rn' }, r.label || ''),
			head && C ? carryLook(C, k) : null);
		return h('div', { class: `palrow${r.tall ? ' tall' : ''}` }, name,
			r.all ? (Array.isArray(r.all) ? h('div', { class: 'palc all wide' }, r.all) : h('div', { class: `palc all${r.tall ? ' tall' : ''}`, style: { width: px(A.col) } }, r.all))
				: d.items.map((_, n) => cellOf(r.cells[n], n, r.tall)));
	};
	// (the chosen section's tools under the chosen item's column: they act on its block)
	const tools = open && sel && (s.tools || []).length ? h('div', { class: 'palrow foot' }, h('div', { class: 'palrl', style: { width: px(A.label) } }),
		d.items.map((_, n) => cellOf(n === d.cur ? s.tools.map((t) => [t.below ? h('i', { class: 'brk' }) : null, h('button', { title: t.title || null, onclick: (e) => { stop(e); t.run(); } }, t.label)]) : null, n, false))) : null;
	// (a section just chosen is brought into view)
	return h('div', { class: `palsec${open ? ' open' : ''}${sel ? ' sel' : ''}`, key: `p${s.id}`, reveal: sel && fresh }, rows.map(row), tools);
}

// the chosen section's pictures in a column h pixels tall: those of a fixed height, the rest sharing what is left; where
// that leaves the rest less than their least, the fixed ones are given up, and then the rest made smaller to fit
function pictures(d, w, hh) {
	let ps = d.pictures ? d.pictures(w - FRAME - 2) : [];
	const left = (qs) => hh - qs.reduce((a, p) => a + (p.h || 0), 0) - qs.length * (BAR + FRAME + 2) - GAP * 2 * (qs.length - 1);
	const free = (qs) => Math.max(1, qs.filter((p) => !p.h).length);
	while (ps.some((p) => p.h) && ps.some((p) => !p.h) && left(ps) / free(ps) < PIC_LEAST)
		ps = ps.filter((p) => p !== ps.find((q) => q.h));
	if (!ps.length)
		return null;
	const each = Math.max(PIC_SMALLEST, Math.floor(left(ps) / free(ps)));
	return ps.map((p) => { const ph = p.h || each;
		return h('div', { class: 'palpic' }, h('div', { class: 'tbar' }, h('b', {}, p.title), p.tag ? h('span', { class: 'ty' }, p.tag) : null, p.tools ? h('div', { class: 'tools' }, p.tools) : null),
			h('div', { class: 'pbox', style: { height: px(ph) } }, p.draw(w - FRAME - 2, ph - 2))); });
}

export function palettePage(d) {
	chosenAnew(d.key, d.selected);
	const room = roomOf(d.key), n = d.items.length, A = columns(n, room.w);
	const sig = (r) => { const m = columns(n, r.w); return `${m.label} ${m.col} ${m.pics} ${r.w} ${m.pics ? r.h : ''}`; };
	const redo = redrawer(d, sig(room), sig);
	const fw = room.w - A.sheet - FLOAT_GAP;
	if (chosen.get(d.key) !== d.selected || (globalThis.document && !document.querySelector('.palsheet')))
		showing.set(d.key, d.selected);
	const fresh = showing.get(d.key) === d.selected;
	chosen.set(d.key, d.selected);
	// (the sheet an area things are carried in, as the head with the tiles is; the chosen section brought into view where
	// it was just chosen, or the page was not PALETTE)
	return [tiles(d, A), h('div', { class: 'palroot', onbox: trackRoom(d.key, redo), ...(d.carry ? area(null) : {}) },
		// (the sheet is drawn anew with the page: it is put back where it was scrolled to)
		h('div', { class: 'palsheet', key: 'psheet', style: { width: px(A.sheet) }, scrollto: places.get(d.key) || null, onbox: (b) => { places.set(d.key, b.top); if (b.top) showing.delete(d.key); } },
			d.sections.map((s) => section(d, s, A, fresh))),
		A.pics ? h('div', { class: 'palfloat', style: { width: px(fw) } }, pictures(d, fw, room.h)) : null)];
}
