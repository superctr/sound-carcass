// The tone page: one tone of a patch at a time.  The pipeline, a card a block in the order the
// signal runs and what moves them after it on the same row, their wires on lanes under the cards; under it the
// chosen block's section, its groups at the left and its picture taking the room left, then its neighbours' while the
// pane does not have to scroll.  No machine's knowledge here: a machine's page describes its blocks and hands them over.
//
// tonePage(d) -> [the rail (pinned: the frame's head takes it), the pane's node].  d:
//   key        the page's name, under which the pane's size and the groups' heights are kept
//   blocks     [block...] in the pipeline's order
//   selected   the chosen block's id; choose(id) chooses another; again() draws the page again
//   carry      what its cards carry and take (carrying below), a card's key `card:<id>`
//   cols       the columns every block's groups take beside its picture, where the block gives none (BLOCK where
//              neither does), or 'fit': the fewest that hold every block's placed lines; a machine's layout option
//              (layout.tone.cols), the same for each block so that the pictures stand at the same place
// A block:
//   id, title, kind ('path', 'mod', or 'own': an item's own values, a card before the path, set apart)
//   color      its dot (and an envelope's); wire the colour of a mover's wire (dim: dotted)
//   tag        a few words of what it is set to: the card's line, the section's bar
//   shared     the block another item's are shared with: "(shared)" on its card, "(shared by the …)" in its bar
//   card       { waves: [node], rows: [[label, node]], lines: [[n, text, off]] (or a function giving them), thumb(w, h) -> node }
//   to         [id], or a function giving them: the blocks a mover has a depth on (its wires drawn again as they
//              change, b.watch telling when; its lane kept whether it reaches any or not)
//   tools      [{ label, title, run }]: the bar's buttons
//   lines      the section's groups as placed, a line an array of groups (fxpage.js's: { title, items: [{ node, cols,
//              h }] } or { title, node, cols, h }): beside a picture each line on its columns (cols); a section with
//              no picture keeps them where its width holds them; else they are packed on the width (as groups, a flat
//              array of them, always are).  Every line's boxes fill the width (fillGroups)
//   cols       the columns its groups take beside a picture, which takes the rest: BLOCK where not given
//   picture    { title, tools, env (an envelope: its place kept from block to block), min, low (its least height under
//              the groups: none, min), tall, wrap (its tools may go under its title where both do not fit), draw(w, h)
//              -> node, under() -> node, underH }
//   foot       { node() -> node, h }: under the groups, at the foot of their column beside a picture

import { h, picture, live, addClass, watchSignal } from './ui.js';
import { lift, take, carried, carryChanged } from './carry.js';
import { metrics } from './theme.js';
import { pack, orth, roomOf, trackRoom, chosenAnew, redrawer, groupBoxes, groupCells, linesHeight, CELL_GAP, tabShown, showTab, offerTabs, tabRow, tabsWidth, namesIn,
	pageNames } from './fxpage.js';

const COLUMN = metrics.column;
// the cards: the gaps between them and between the path and its movers, the least width of a card and of a line
// with its words, its head, its rows; the lanes under them
const GX = 22, GM = 34, CARD_MIN = 150, BARE = 130, HEAD = 26, LANE = 8;
const ROW = { wave: 20, row: 18, line: 15, thumb: 34 };
// the sections: the gap over each, the bar, a picture's frame (padding, title row), its least and greatest heights;
// the columns of groups beside a picture where a section gives none and the most boxes on one of their lines, the least
// width of the picture beside them; a picture's padding
const GAP = 12, BAR = 29, PIC_CHROME = 43, PIC_UNDER = 260, TALL = 520;
const BLOCK = 10, BOXES = 4, PIC_MIN = 480, PIC_PAD = 22;
// the width columns of groups take beside a picture (their boxes' borders and gaps, the groups' padding, their rule);
// a section's columns there
const gwOf = (cols) => cols * COLUMN + 2 * BOXES + CELL_GAP * (BOXES - 1) + 20 + 1;
const colsOf = (d, b) => b.cols || d.cols || BLOCK;
// a card's name in pixels, as its head draws it (bold capitals, spaced), with its dot and padding
const nameW = (b) => Math.ceil(b.title.length * 8.2 + (b.color ? 13 : 0) + 18);

// the groups' heights as measured, by page, block and width
const heights = new Map();

// ------------------------------------------------------------------ the pipeline

// a block's few words (tag: text, or a function of what b.watch follows), in a span of class cls
const tagOf = (b, cls) => (typeof b.tag === 'function' ? live(b.watch, () => h('span', { class: cls }, b.tag())) : b.tag ? h('span', { class: cls }, b.tag) : null);

// a card's lines: given, or a function giving them (drawn again as b.watch tells, as many whatever they say)
const linesOfCard = (c) => (typeof c.lines === 'function' ? c.lines() : c.lines || []);
const cardRows = (b) => {
	const c = b.card || {}, rows = [...(c.waves || []).map(() => ROW.wave), ...(c.rows || []).map(() => ROW.row), ...linesOfCard(c).map(() => ROW.line)];
	if (c.thumb)
		rows.push(ROW.thumb);
	return rows;
};
const cardBody = (b) => { const r = cardRows(b); return r.length ? 7 + r.reduce((a, x) => a + x, 0) + 5 * (r.length - 1) + 8 : 0; };

// the rail laid out at a density: the cards' boxes, the lanes, its height
function rail(d, W, dens) {
	const own = d.blocks.filter((b) => b.kind === 'own'), path = d.blocks.filter((b) => b.kind === 'path'), mods = d.blocks.filter((b) => b.kind === 'mod');
	const n = d.blocks.length;
	// (the gaps narrower where the names alone would not fit)
	const need = d.blocks.reduce((a, b) => a + nameW(b), 0);
	const gx = dens === 'bare' && W - need < GX * (n + 1) ? 10 : GX, gm = gx === GX ? GM : 16;
	const gaps = gx * (n - 1) + (own.length && path.length ? gm - gx : 0) + (mods.length && path.length ? gm - gx : 0);
	const cw = Math.floor((W - gaps) / n);
	// names alone: each card as wide as its name and an even share of what is left, where an even width would cut one
	const wOf = dens === 'bare' && cw < Math.max(...d.blocks.map(nameW))
		? (b) => nameW(b) + Math.max(0, Math.floor((W - gaps - need) / n)) : () => cw;
	const ch = dens === 'open' ? HEAD + 2 + Math.max(0, ...d.blocks.map(cardBody)) : HEAD;
	const pos = new Map();
	let x = 0;
	[own, path, mods].forEach((row) => {
		if (!row.length)
			return;
		if (x)
			x += gm - gx;
		for (const b of row) {
			pos.set(b.id, { x, y: 0, w: wOf(b), h: ch });
			x += wOf(b) + gx;
		}
	});
	const movers = mods.filter((b) => b.to);
	return { cw, ch, pos, movers, path, h: ch + (movers.length ? 10 + LANE * (movers.length - 1) + 3 : 0) };
}

function card(b, dens, box, sel, choose, C) {
	const c = b.card || {}, open = dens === 'open';
	const cls = ['fxc', 'tcard', b.kind === 'mod' ? 'control' : null, b.kind === 'own' ? 'own' : null, open ? 'open' : 'chip', dens === 'bare' ? 'bare' : null, b.id === sel ? 'sel' : null];
	const k = `card:${b.id}`;
	const head = h('div', { class: 'bh', ...(C ? lifts(C, k) : {}) }, b.color ? h('i', { class: 'dot', style: { background: `var(--${b.color})` } }) : null, h('span', { class: 'bn' }, b.title),
		b.shared && dens !== 'bare' ? h('span', { class: 'tag' }, '(shared)') : null,
		!open && dens !== 'bare' ? tagOf(b, 'ty') : null);
	const style = { left: `${box.x}px`, top: `${box.y}px`, width: `${box.w}px`, height: `${box.h}px` };
	// (a card is lifted by its head, and takes what is let go anywhere on it)
	const at = { class: cls.filter(Boolean).join(' '), style, key: b.id, ...(C ? takes(C, k) : {}), onclick: () => { if (b.id !== sel) choose(b.id); } };
	if (!open)
		return h('div', at, head, C ? carryLook(C, k) : null);
	// (a card's own controls are used where the card is: they do not choose its block, whose section may not fit
	// them; a row's label, a reading and the card's empty room do)
	const reading = (n) => { const q = n && n.tag === 'live' ? n.build() : n; return !q || (['b', 'span', 'i'].includes(q.tag) && !q.attrs.onclick); };
	const own = (n) => (reading(n) ? n : h('div', { class: 'own', onclick: (e) => e.stopPropagation() }, n));
	const body = [...(c.waves || []).map((w) => h('div', { class: 'wrow' }, own(w))),
		...(c.rows || []).map(([l, node]) => h('div', { class: 'lvrow' }, h('span', {}, l), own(node))),
		linesOfCard(c).length ? live(typeof c.lines === 'function' ? b.watch : null, () => h('div', { class: 'lines' },
			linesOfCard(c).map(([k, t, off]) => [h('i', {}, k), h('span', { class: off ? 'off' : null }, t)]))) : null,
		c.thumb ? h('div', { class: 'thumb' }, c.thumb(box.w - 18, ROW.thumb - 2)) : null];
	return h('div', at, head, h('div', { class: 'bb' }, body), C ? carryLook(C, k) : null);
}

// the wires: the path's from head to head; a mover's down to a lane of its own under the cards and up into each
// block it moves
const toOf = (b) => (typeof b.to === 'function' ? b.to() : b.to || []);
function wires(R) {
	return picture({ w: Math.max(...[...R.pos.values()].map((p) => p.x + p.w)), h: R.h, cls: 'fxwires', watch: R.movers.flatMap((m) => [m.watch].flat().filter(Boolean)), draw: (g) => {
		R.path.slice(1).forEach((b, i) => {
			const a = R.pos.get(R.path[i].id), z = R.pos.get(b.id), y = 13;
			g.path(`M${a.x + a.w},${y} L${z.x - 6},${y}`, { fill: 'none', stroke: 'dim', width: 1.5 });
			g.path(`M${z.x - 7},${y - 3.5} L${z.x - 7},${y + 3.5} L${z.x},${y} Z`, { fill: 'dim', stroke: 'none' });
		});
		R.movers.forEach((m, i) => {
			const q = R.pos.get(m.id), c = m.wire || m.color || 'dim', dash = c === 'dim' ? '2,3' : null;
			const ly = R.ch + 10 + i * LANE, mx = q.x + 18;
			const tos = toOf(m).filter((id) => R.pos.has(id)).map((id) => R.pos.get(id));
			if (!tos.length)
				return;
			const xs = tos.map((t) => t.x + 20 + i * 12), x0 = Math.min(...xs);
			g.path(orth([[mx, q.y + q.h], [mx, ly], [x0, ly]], 3), { fill: 'none', stroke: c, width: 1.3, dash });
			g.circle(mx, q.y + q.h, 2.4, { fill: c, stroke: 'none' });
			xs.forEach((x, k) => {
				const yb = tos[k].y + tos[k].h;
				g.path(`M${x},${ly} L${x},${yb + 6}`, { fill: 'none', stroke: c, width: 1.3, dash });
				g.path(`M${x - 3.5},${yb + 6.5} L${x + 3.5},${yb + 6.5} L${x},${yb + 0.5} Z`, { fill: c, stroke: 'none' });
				if (x !== x0)
					g.circle(x, ly, 1.8, { fill: c, stroke: 'none' });
			});
		});
	} });
}

// ------------------------------------------------------------------ the sections

// a block's groups on w pixels, their height as measured, else as reckoned: beside a picture its lines on BLOCK
// columns, under one packed on the width, in a section with none its lines where they fit the width
function groupsOf(d, b, w, side) {
	const F = fillGroups(b, w, { cols: side ? colsOf(d, b) : 0, pack: !side && !!b.picture });
	const k = `${d.key}|${b.id}|${side ? 'side' : Math.round(w)}`;
	return { ...F, gh: heights.has(k) ? heights.get(k) : F.h, k };
}

// A section at w pixels wide, given the room the pane leaves it (its bar included).  Beside a picture the groups take
// its columns' width, the picture the rest; where the picture would have less than PIC_MIN it goes under the groups, which take
// the pane's width.  The sections with an envelope are one size on a page, whichever is chosen: the same height of
// groups, so the picture stays where it is from block to block.
function sectionOf(d, b, w, room) {
	const p = b.picture, fh = b.foot ? b.foot.h : 0;
	if (!p) {
		w = naturalW(b, w);
		const G = groupsOf(d, b, w - 2, false);
		return { b, w, side: false, G, gw: w - 2, body: G.gh + fh, h: BAR + G.gh + fh + 2 };
	}
	const GW = gwOf(colsOf(d, b)), side = w - 2 - GW >= PIC_MIN;
	const under = p.under ? (p.underH || 84) + 7 : 0, least = PIC_CHROME + under + (p.min || 150);
	const envs = p.env ? d.blocks.filter((x) => x.picture && x.picture.env) : [b];
	const gw = side ? GW : w - 2;
	const Gs = envs.map((x) => groupsOf(d, x, gw, side)), gh = Math.max(...Gs.map((G) => G.gh)), G = Gs[envs.indexOf(b)];
	if (side) {
		const nat = Math.max(least, gh + fh);
		const body = Math.max(nat, Math.min(p.env ? TALL : p.tall || TALL, room) - BAR - 2);
		return { b, w, side, G, gw, gh, body, ph: body - PIC_CHROME - under, pw: w - 2 - gw, h: BAR + body + 2, nat: BAR + nat + 2 };
	}
	const low = p.low || p.min || 150;
	const ph = Math.max(low, Math.min(PIC_UNDER, room - BAR - 2 - gh - fh - PIC_CHROME - under));
	const body = gh + fh + PIC_CHROME + under + ph;
	return { b, w, side, G, gw, gh, body, ph, pw: w - 2, h: BAR + body + 2, nat: BAR + gh + fh + least - (p.min || 150) + low + 2 };
}

// a section with no picture as wide as its placed lines (and a group beside them), or its groups on one line, at most w
function naturalW(b, w) {
	return Math.min(w, Math.max(300, groupsW(b)));
}
// the width a description's groups take as placed, else all on one line
// (slack a box: the grid may give a control one more column than reckoned)
export function groupsW(x, slack = COLUMN) {
	const L = linesOf(x), l = L.length ? null : pack(flatOf(x), 1e5)[0] || [], s = sideOf(x);
	const lw = L.length ? Math.max(...L.map((y) => lineW(y) + y.length * slack)) : lineW(l) + l.length * slack;
	return lw + (s ? sideW(s) + slack : 0) + 2;
}

function section(d, S, sel, redo) {
	const b = S.b, p = b.picture;
	const bar = h('div', { class: 'tbar' }, b.color ? h('i', { class: 'dot', style: { background: `var(--${b.color})` } }) : null, h('b', {}, b.title),
		b.shared ? h('span', { class: 'sh' }, `(shared by the ${b.shared})`) : null, tagOf(b, 'ty'),
		(b.tools || []).length ? h('div', { class: 'tools' }, b.tools.map((t) => h('button', { title: t.title || null, onclick: (e) => { if (e && e.stopPropagation) e.stopPropagation(); t.run(); } }, t.label))) : null);
	// the groups' height as drawn, kept for the next drawing where it is not as reckoned
	const measure = (box) => {
		const hh = Math.round(box.height);
		if (!hh || Math.abs(hh - S.G.gh) < 4)
			return;
		heights.set(S.G.k, hh);
		redo();
	};
	const boxes = S.G.node(measure);
	const foot = b.foot ? h('div', { class: 'tfoot' }, b.foot.node()) : null;
	const groups = boxes || foot ? h('div', { class: 'tgroups', style: { width: `${S.gw}px`, ...(S.gh && !S.side ? { minHeight: `${S.gh + (foot ? b.foot.h : 0)}px` } : {}) } }, boxes, foot) : null;
	const pic = p ? h('div', { class: 'tpic', style: { width: `${S.pw}px` } },
		h('div', { class: p.wrap ? 't wrap' : 't' }, h('span', {}, p.title || ''), p.tools ? h('div', { class: 'tl' }, p.tools) : null),
		h('div', { class: 'pbox', style: { height: `${S.ph}px` } }, p.draw(S.pw - PIC_PAD, S.ph - 2)),
		p.under ? p.under() : null) : null;
	return h('div', { class: `tsec${b.id === sel ? ' sel' : ''}`, key: `s${b.id}`, style: { width: `${S.w}px` }, onclick: b.id === sel ? null : () => d.choose(b.id) },
		bar, h('div', { class: `tbody${S.side ? ' side' : ''}${p ? '' : ' plain'}`, style: { minHeight: `${S.body}px` } }, groups, pic));
}

// ------------------------------------------------------------------ groups filling a width

// a description's groups as its lines place them (its groups beside them after), or all of them in a row
const sidesOf = (x) => [x.side].flat().filter(Boolean);
const flatOf = (x) => [...(x.lines ? x.lines.flat() : x.groups || []), ...sidesOf(x)].filter(Boolean);
// a placed line's cells, each group whole; a line's width in pixels, its boxes' borders and gaps and the groups'
// padding with it
const placed = (l) => pack(l.filter(Boolean), 1e5)[0] || [];
const lineW = (l) => l.reduce((a, x) => a + x.n * COLUMN + 2, 0) + CELL_GAP * Math.max(0, l.length - 1) + 20;
const linesOf = (x) => (x.lines || []).map(placed).filter((l) => l.length);
// the groups beside the lines, one under another, placed (none: null), and the width they take with the gap before them
const sideOf = (x) => { const ss = sidesOf(x).map((g) => placed([g])[0]).filter(Boolean); return ss.length ? ss : null; };
const sideW = (ss) => CELL_GAP + Math.max(...ss.map((c) => c.n)) * COLUMN + 2;
// a packed last line less full than this keeps its own width
const FULL = 0.6;

// Groups filling w pixels, each line of boxes ending flush at the right: the boxes share what a line leaves by their
// columns, their controls kept where the grid puts them.  desc { lines: [[group...]...], side } as placed by hand
// (side: a group at their right, as tall as they are, or several one under another, the last taking what the others
// leave; a group's `wide`, the same in another form, packed in its
// place where there is no picture beside), or { groups: [group...] } to be packed; o.cols the columns
// placed lines must keep within, o.pack: packed whatever the lines.  Placed lines are kept where every one fits (with
// the group beside them), else the groups are packed on the width, a last line less than FULL of it not stretched.
// -> { lines, h (reckoned), node(onbox) }
export function fillGroups(desc, w, o = {}) {
	const L = linesOf(desc), S = sideOf(desc), cols = (l) => l.reduce((a, x) => a + x.n, 0);
	const sw = S ? sideW(S) : 0;
	const keep = L.length && !o.pack && L.every((l) => lineW(l) + sw <= w && (!o.cols || cols(l) <= o.cols));
	// (packed under a picture, a group's wide form where it has one)
	const g = keep ? null : flatOf(desc).map((x) => (x.wide && !o.cols ? x.wide : x));
	const lines = keep ? L : g.length ? pack(g, w - 20) : [];
	const grow = (l, i) => keep || i < lines.length - 1 || lineW(l) >= FULL * w;
	return { lines, h: Math.max(linesHeight(lines), keep && S ? linesHeight(S.map((c) => [c])) : 0), node: (onbox) => {
		const n = keep && S ? besideBoxes(lines, S) : groupBoxes(lines, undefined, grow);
		if (n && onbox)
			n.attrs.onbox = onbox;
		return n;
	} };
}
// lines of boxes ending flush with boxes beside them all, as tall as they are (the last beside them takes what the
// others leave)
function besideBoxes(lines, side) {
	const row = (l, fix) => {
		const cells = groupCells(l);
		cells.forEach((c, k) => addClass(c, `g${Math.max(1, Math.min(12, l[k].n))}`));
		return h('div', { class: fix ? 'line fix' : 'line' }, cells);
	};
	return h('div', { class: 'groups' }, h('div', { class: 'band beside' }, h('div', { class: 'lines' }, lines.map((l) => row(l))),
		h('div', { class: 'lines side' }, side.map((c, i) => row([c], i < side.length - 1)))));
}

// the order the blocks are reached in from the chosen one: nearest first, the one after before the one before
function nearest(d, sel) {
	const ids = d.blocks.map((b) => b.id), at = ids.indexOf(sel), out = [];
	for (let k = 1; k < ids.length; k++)
		for (const i of [at + k, at - k])
			if (i >= 0 && i < ids.length)
				out.push(d.blocks[i]);
	return out;
}

// ------------------------------------------------------------------ the page

// the page in the room the pane gives: the rail's density (cards while they are 150 px wide and the chosen section
// fits under them, else lines, below 130 px names alone), the chosen section, and the neighbours that fit after it
function arrange(d, room) {
	const W = room.w, sel = d.blocks.find((b) => b.id === d.selected) || d.blocks[0];
	let R = rail(d, W, 'open');
	let S = sectionOf(d, sel, W, room.h - R.h - GAP);
	if (R.cw < CARD_MIN || R.h + GAP + (S.nat || S.h) > room.h) {
		R = rail(d, W, R.cw < BARE ? 'bare' : 'line');
		S = sectionOf(d, sel, W, room.h - R.h - GAP);
	}
	R.dens = R.cw < BARE ? 'bare' : R.ch > HEAD ? 'open' : 'line';
	// the neighbours: in rows of the pane's width, nearest first, until the first that does not fit
	const rows = [];
	let used = R.h + GAP + S.h, x = 0, rowH = 0;
	for (const b of nearest(d, sel.id)) {
		const w = b.picture ? W : naturalW(b, W);
		const N = sectionOf(d, b, w, b.picture && b.picture.env ? room.h - R.h - GAP : 0);
		let nx = x ? x + GAP + w : w, nRow = Math.max(rowH, N.h), nUsed = used;
		if (!x || nx > W) {
			nUsed = used + (x ? rowH : 0) + GAP;
			nx = w;
			nRow = N.h;
			rows.push([]);
		}
		if (nUsed + nRow > room.h) {
			if (!rows[rows.length - 1].length)
				rows.pop();
			break;
		}
		rows[rows.length - 1].push(N);
		x = nx;
		rowH = nRow;
		used = nUsed;
	}
	return { R, S, rows, sig: `${W} ${R.dens} ${S.body} ${S.side} ${rows.map((r) => r.map((N) => `${N.b.id}:${N.w}:${N.body}`).join(',')).join('/')}` };
}

// the fewest columns beside a picture that hold every block's placed lines (and the groups beside them), at most BLOCK
function fitCols(blocks) {
	const need = (b) => { const S = sideOf(b), sc = S ? Math.max(...S.map((c) => c.n)) : 0; return Math.max(0, ...linesOf(b).map((l) => l.reduce((a, x) => a + x.n, 0) + sc)); };
	return Math.min(BLOCK, Math.max(1, ...blocks.filter((b) => b.picture && !b.cols).map(need)));
}

// The page: the rail, which stands in the frame's head (it stays in view while the pane scrolls), and the sections in
// the pane.  The room is the pane's with the rail's height and the head's gap added back, as if the rail were in it.
const HEAD_GAP = 8;
export function tonePage(d) {
	if (d.cols === 'fit')
		d = { ...d, cols: fitCols(d.blocks) };
	chosenAnew(d.key, d.selected);
	const room = roomOf(d.key), A = arrange(d, room);
	const redo = redrawer(d, A.sig, (r) => arrange(d, r).sig);
	const sel = A.S.b.id;
	const track = trackRoom(d.key, redo);
	const railNode = h('div', { class: 'trail pinned', style: { width: `${room.w}px`, height: `${A.R.h}px` } }, wires(A.R),
		d.blocks.map((b) => card(b, A.R.dens, A.R.pos.get(b.id), sel, d.choose, d.carry)));
	return [railNode, h('div', { class: 'troot', onbox: (b) => track({ ...b, height: b.height && b.height + A.R.h + HEAD_GAP }) },
		h('div', { class: 'tpage' }, section(d, A.S, sel, redo), A.rows.map((r) => h('div', { class: 'trow' }, r.map((N) => section(d, N, sel, redo))))))];
}

// ------------------------------------------------------------------ the item's own page

// The item's own values: no pipeline, its groups as sections in the rows the description
// gives.  ownPage(d) -> node.  d:
//   key        the page's name, under which the pane's size, the groups' heights and the tabs shown are kept
//   shown      what it shows (the item: another starts the page's count of drawings again anew)
//   top        it stands over other things in the pane (a set's parts), as high as its sections and no higher: its
//              sections stay side by side while the width holds them, however much lower one is than another
//   rows       [[section...]...]: the sections side by side as a wide pane has them
//   narrow     [[section...]...]: the same in the order a narrower pane stacks them (none: rows'), a row whose sections
//              do not fit side by side, or would leave more than SMALL empty under one, standing as a row a section
//   flush      a row of one section is as wide as the others (none: as wide as its groups)
// A section:
//   id, title, tag, tools (as a block's)
//   tabs       { names, at, show(i) }: tabs of its own in its bar (which of like items it shows), where no groups are
//              behind tabs; on rows of about the same length where one does not hold them, the bar as much taller
//   forms      the ways its groups may be placed, each { lines, side } as fillGroups takes them: in a row with others
//              those leaving least room empty (ownRow), alone the lowest; beside a picture the one as tall as the
//              picture's frame can be (grown)
//   picture    { title, w, h (its own size), least (the least width it is drawn at beside them in a row with other
//              sections: none, w), grow (at most this much larger), draw(w, h) -> node }: beside the groups
//              where the row has room, else under them; its frame takes what the row leaves, and is taller where the
//              pane leaves room under the page
// A group's rank (lower first; none, zero): where the page would not fit the pane, the groups of the highest ranks go
// behind tabs in their section's bar, a line of them a page, the first page what stays (ownArrange); one group alone,
// a button in the bar named by it, pressed showing it in place of the rest.
const SMALL = 24;
const ownHeights = new Map();
const rankOf = (g) => (g && g.rank) || 0;

// a form without the groups of rank cut and above; those groups, by rank
function cutForm(f, cut) {
	const keep = (g) => rankOf(g) < cut;
	const side = sidesOf(f).filter(keep);
	return { lines: (f.lines || []).map((l) => l.filter(keep)).filter((l) => l.length), side: side.length ? side : null };
}
function hiddenOf(s, cut) {
	const f = s.forms[0];
	return [...(f.lines || []).flat(), ...sidesOf(f)].filter((g) => g && rankOf(g) >= cut).sort((a, b) => rankOf(a) - rankOf(b));
}
// groups as pages on w pixels, a page a line of whole groups
function pagesOf(groups, w) {
	const pages = [];
	for (const g of groups) {
		const cur = pages[pages.length - 1];
		if (cur && lineW(placed([...cur, g])) + 2 <= w)
			cur.push(g);
		else
			pages.push([g]);
	}
	return pages.map((l) => ({ lines: [l] }));
}
// groups' height as reckoned before they are drawn: a box's title and padding over its tallest control, a knob's value
// under it, a switch lower than it reckons itself
const drawnH = (x) => (x.h === 84 ? 94 : x.h === 70 ? 60 : x.h);
const boxesH = (lines) => (lines.length ? 20 + lines.reduce((a, l) => a + 34 + Math.max(...l.map(drawnH)), 0) + 8 * (lines.length - 1) : 0);
const reckoned = (P, gw) => Math.max(boxesH(fillGroups(P, gw).lines), boxesH(sidesOf(P).map((g) => placed([g]))));
const lowest = (ws) => ws.reduce((a, x) => (x.h < a.h ? x : a));
// the width a section's bar takes: its title, its few words and its buttons, as the bar draws them
const barW = (s) => 24 + s.title.length * 8 + (typeof s.tag === 'string' ? 10 + s.tag.length * 6.5 : 0) + (s.tools || []).reduce((a, t) => a + t.label.length * 7 + 28, 0)
	+ (s.tabs ? 10 + Math.ceil(tabsWidth(s.tabs.names) / 2) + 24 : 0);
// a section's own tabs (s.tabs) on w pixels: their rows, each the names on it, and what they add to the bar's height
const TAB_ROW = 24;
function tabRowsOf(s, w) {
	if (!s.tabs)
		return { rows: [], extra: 0 };
	const names = s.tabs.names, room = w - 24 - s.title.length * 8 - 10 - (typeof s.tag === 'string' && s.tag ? 10 + s.tag.length * 6.5 : 0)
		- (s.tools || []).reduce((a, t) => a + t.label.length * 7 + 28, 0) - 10;
	const n = Math.max(1, Math.ceil(tabsWidth(names) / Math.max(1, room))), per = Math.ceil(names.length / n), rows = [];
	for (let i = 0; i < names.length; i += per)
		rows.push({ at: i, names: names.slice(i, i + per) });
	return { rows, extra: (rows.length - 1) * TAB_ROW };
}
export { barW };

// a section's ways at most W wide (beside others in a row: shared): each form, beside its picture or over it, as wide
// as it is placed (else packed on W), its pages (the first its form, then the hidden groups'), its height (the groups'
// as measured where they have been drawn, the tallest page's)
function ownWays(d, s, cut, W, shared = false) {
	const pic = s.picture, pw = pic ? ((shared && pic.least) || pic.w) + PIC_PAD + 2 : 0, ph = pic ? pic.h + PIC_CHROME : 0;
	const hid = hiddenOf(s, cut), hw = Math.max(0, ...hid.map((g) => lineW(placed([g])) + 2));
	const way = (f, i, w, side) => {
		const gw = side ? w - pw - 2 : w - 2, pages = [f, ...pagesOf(hid, gw + 2)];
		// (a page's height kept by the groups on it and how they are placed)
		const ks = pages.map((P) => `${d.key}|${s.id}|${i}|${i < 0 ? Math.round(w) : ''}|${(P.lines || []).map((l) => l.map((g) => g.title).join()).join('/')}|${sidesOf(P).map((g) => g.title).join()}`);
		const ghs = pages.map((P, n) => (ownHeights.has(ks[n]) ? ownHeights.get(ks[n]) : reckoned(P, gw))), gh = Math.max(...ghs);
		const body = side ? Math.max(gh, ph) : gh + (pic ? ph + 1 : 0);
		const tb = pages.length > 1 ? 0 : tabRowsOf(s, w).extra;
		return { s, f, i, w, gw, side, pages, ghs, gh, ks, tb, ph: pic ? pic.h : 0, h: BAR + tb + body + 2 };
	};
	const out = [];
	s.forms.forEach((f0, i) => {
		const f = cutForm(f0, cut);
		if (!f.lines.length && !sidesOf(f).length)
			return;
		const gw = Math.max(groupsW(f, 0), hw, barW(s));
		for (const side of pic ? [true, false] : [false]) {
			const w = side ? gw + pw : Math.max(gw, pw + 2);
			if (w <= W)
				out.push(way(f, i, w, side));
		}
	});
	if (!out.length) {
		const f = cutForm(s.forms[0], cut);
		out.push(way({ groups: [...f.lines.flat(), ...sidesOf(f)] }, -1, W, false));
	}
	return out;
}

// A row's sections side by side, a picture beside its groups, in the ways that leave least room empty under their
// boxes (beside a picture, under its groups), then the lowest; null where none fits W with less than SMALL empty under
// any.  A section alone: beside its picture where it can be, else its lowest way.
function ownRow(d, secs, cut, W) {
	const ways = secs.map((s) => ownWays(d, s, cut, W, secs.length > 1).filter((x) => secs.length === 1 || !s.picture || x.side));
	if (secs.length === 1) {
		const alts = secs[0].picture ? ways[0].filter((x) => x.side) : [];
		return { xs: [alts[0] || lowest(ways[0])], alts };
	}
	if (ways.some((x) => !x.length))
		return null;
	const content = (x) => (x.side ? BAR + x.gh + 2 : x.h);
	let best = null;
	const pick = (k, xs) => {
		if (k === ways.length) {
			if (xs.reduce((a, x) => a + x.w, 0) + GAP * (xs.length - 1) > W)
				return;
			const rh = Math.max(...xs.map((x) => x.h)), empty = rh - Math.min(...xs.map(content));
			if ((d.top || empty <= SMALL) && (!best || empty + rh < best.empty + best.rh))
				best = { xs: [...xs], rh, empty };
			return;
		}
		for (const x of ways[k])
			pick(k + 1, [...xs, x]);
	};
	pick(0, []);
	return best ? { xs: best.xs } : null;
}

// The rows at a cut, each ending flush (what a row leaves goes to its picture, else to its sections by their widths);
// wide: null where a row's sections do not fit side by side, else such a row stands as a row a section.  A wide row
// of one section with no picture is as wide as its groups (and a column a box more, which the grid may give them).
function ownLayout(d, W, cut, wide) {
	const out = [];
	for (const r of wide ? d.rows : d.narrow || d.rows) {
		const R = ownRow(d, r, cut, W);
		if (R)
			out.push(Object.assign(R, { alone: wide && r.length === 1 && !r[0].picture && !d.flush }));
		else if (wide)
			return null;
		else
			r.forEach((s) => out.push(ownRow(d, [s], cut, W)));
	}
	for (const R of out) {
		const sum = R.xs.reduce((a, x) => a + x.w, 0), extra = R.alone ? 0 : W - sum - GAP * (R.xs.length - 1), pic = R.xs.find((x) => x.s.picture);
		R.widths = R.alone ? [Math.min(W, Math.max(R.xs[0].w, groupsW(R.xs[0].f)))]
			: R.xs.map((x) => Math.floor(x.w + (pic ? (x === pic ? extra : 0) : extra * x.w / sum)));
		R.h = Math.max(...R.xs.map((x) => x.h));
		R.ph = pic ? pic.ph : 0;
	}
	return { rows: out, cut, wide, total: out.reduce((a, R) => a + R.h, 0) + GAP * (out.length - 1) };
}

// A picture's frame taller by what the pane leaves under the page, where its width lets the drawing grow.  Beside its
// groups the frame is as tall as they are: the section takes, of its ways whose groups are within SMALL of a height
// the pane leaves it, the one that draws the picture largest (the lowest of those).
function grown(L, room) {
	let spare = room.h - L.total;
	for (const R of L.rows) {
		const k = R.xs.findIndex((x) => x.s.picture);
		if (k < 0)
			continue;
		// (the drawing's height at the width its frame has, at most p.grow times its own)
		const p = R.xs[k].s.picture, want = (x, w) => Math.floor(p.h * Math.max(1, Math.min(p.grow || 1, (w - (x.side ? x.gw + 2 : 2) - PIC_PAD) / p.w)));
		if (R.xs[k].side && R.alts && R.alts.length) {
			const others = R.xs.reduce((a, x, i) => a + (i === k ? 0 : x.w + GAP), 0), fw = room.w - others;
			const fits = (x) => {
				const body = Math.max(p.h + PIC_CHROME, Math.min(x.gh, R.h - BAR - 2 + spare));
				return { x, body, off: Math.abs(body - x.gh), k: Math.round(20 * Math.min(want(x, fw), body - PIC_CHROME) / p.h) };
			};
			const F = R.alts.map(fits), near = F.filter((y) => y.off <= SMALL);
			const best = near.length ? near.reduce((a, y) => (y.k > a.k || (y.k === a.k && y.body < a.body) ? y : a)) : F.reduce((a, y) => (y.off < a.off ? y : a));
			const h0 = R.h, x = best.x;
			R.xs[k] = x;
			R.widths[k] = fw;
			R.h = Math.max(BAR + Math.max(best.body, x.gh) + 2, ...R.xs.filter((y, i) => i !== k).map((y) => y.h));
			R.ph = R.h - BAR - 2 - PIC_CHROME;
			spare -= R.h - h0;
			continue;
		}
		const x = R.xs[k];
		if (x.side)
			continue;
		const add = Math.max(0, Math.min(spare, want(x, R.widths[k]) - x.ph));
		R.ph = x.ph + add;
		R.h += add;
		spare -= add;
	}
	return { ...L, total: L.rows.reduce((a, R) => a + R.h, 0) + GAP * (L.rows.length - 1) };
}

// The page in the room the pane gives: the wide rows where they fit the width, the highest ranks behind tabs until
// they do, and further until the page fits the pane's height where that makes it lower; else the narrow rows, the
// highest ranks behind tabs until the page fits the pane; where nothing fits, the lowest (the fewest tabs of those)
function ownArrange(d, room) {
	const groups = d.rows.flat().flatMap((s) => [...(s.forms[0].lines || []).flat(), ...sidesOf(s.forms[0])]);
	const cuts = [Infinity, ...[...new Set(groups.map(rankOf).filter((r) => r > 0))].sort((a, b) => b - a)];
	const choose = (tries) => tries.find((L) => L.total <= room.h) || tries.reduce((a, L) => (L.total < a.total ? L : a));
	const wide = cuts.map((cut) => ownLayout(d, room.w, cut, true)).filter(Boolean);
	const A = grown(choose(wide.length ? wide : cuts.map((cut) => ownLayout(d, room.w, cut, false))), room);
	return { ...A, sig: `${room.w} ${A.cut} ${A.wide} ${A.rows.map((R) => `${R.h}:${R.ph}:${R.xs.map((x, i) => `${x.s.id}:${x.i}:${x.side ? 's' : 'u'}:${R.widths[i]}`).join(',')}`).join('/')}` };
}

function ownSection(d, x, w, R, redo, offer) {
	const s = x.s, p = s.picture, gw = x.side ? x.gw : w - 2;
	const n = x.pages.length, tk = `${d.key}|${s.id}`, at = n > 1 ? tabShown(tk, n) : 0;
	const F = fillGroups(x.pages[at], gw);
	// (the groups hidden behind tabs; one group alone, a button that shows it in place of the rest)
	let tabs = null, one = null;
	if (n <= 1 && s.tabs) {
		const T = tabRowsOf(s, w), row = (r) => tabRow(r.names, r.names, s.tabs.at - r.at, (i) => s.tabs.show(r.at + i));
		tabs = T.rows.length > 1 ? h('div', { class: 'tabrows' }, T.rows.map(row)) : row(T.rows[0]);
	}
	if (n > 1) {
		const names = pageNames(x.pages.map((P) => [...(P.lines || []), ...sidesOf(P).map((g) => [g])]));
		const show = (i) => { showTab(tk, i); d.again(); };
		offer({ names, shown: at, show });
		if (n === 2 && x.pages[1].lines.flat().length === 1)
			one = h('button', { class: at ? 'on' : null, title: at ? 'Back to the rest' : `${names[1]} in place of the rest`, onclick: () => show(at ? 0 : 1) }, names[1].toUpperCase());
		else {
			const room = w - 24 - s.title.length * 8 - 10 - (s.tools || []).reduce((a, t) => a + t.label.length * 7 + 22, 0);
			tabs = tabRow(names, namesIn(names, room), at, show);
		}
	}
	const tools = (s.tools || []).map((t) => h('button', { title: t.title || null, disabled: t.can === false,
		onclick: (e) => { if (e && e.stopPropagation) e.stopPropagation(); t.run(); } }, t.label));
	const bar = h('div', { class: 'tbar', style: x.tb ? { height: `${28 + x.tb}px` } : null }, h('b', {}, s.title), tagOf(s, 'ty'), tabs,
		one || tools.length ? h('div', { class: 'tools' }, one, tools) : null);
	const measure = (box) => {
		const hh = Math.round(box.height);
		if (!hh || Math.abs(hh - x.ghs[at]) < 4)
			return;
		ownHeights.set(x.ks[at], hh);
		redo();
	};
	const groups = h('div', { class: 'tgroups', style: { width: `${gw}px` } }, F.node(measure));
	const pw = x.side ? w - gw - 2 : w - 2, ph = x.side ? R.h - BAR - (x.tb || 0) - 2 - PIC_CHROME : R.ph;
	const pic = p ? h('div', { class: 'tpic', style: { width: `${pw}px` } },
		h('div', { class: 't' }, h('span', {}, p.title || ''), p.tools ? h('div', { class: 'tl' }, p.tools) : null),
		h('div', { class: 'pbox', style: { height: `${ph}px` } }, p.draw(pw - PIC_PAD, ph - 2))) : null;
	return h('div', { class: 'tsec own', key: `s${s.id}`, style: { width: `${w}px`, height: `${R.h}px` } },
		bar, h('div', { class: `tbody${x.side ? ' side' : p ? '' : ' plain'}` }, groups, pic));
}

export function ownPage(d) {
	// (its count of drawings again starts anew for another item, or another tab shown)
	chosenAnew(d.key, [d.shown || '', ...d.rows.flat().map((s) => tabShown(`${d.key}|${s.id}`, Infinity))].join('|'));
	offerTabs(null);
	const room = roomOf(d.key), A = ownArrange(d, room);
	const redo = redrawer(d, A.sig, (r) => ownArrange(d, r).sig);
	// (the first section with tabs offers them to the tours)
	let offered = false;
	const offer = (t) => { if (!offered) { offered = true; offerTabs(t); } };
	return h('div', { class: `troot${d.top ? ' top' : ''}`, onbox: trackRoom(d.key, redo) },
		h('div', { class: 'tpage' }, A.rows.map((R) => h('div', { class: 'trow' }, R.xs.map((x, i) => ownSection(d, x, R.widths[i], R, redo, offer))))));
}

// ------------------------------------------------------------------ carrying

// What the tone page's things carry to each other (carry.js): row 2's chips, the pipeline's cards, a key strip's keys,
// each by a key ('own', 'chip:2', 'card:TVF', 'key:60').  C:
//   set        whose they are (a token: the same for row 2 and the pipeline)
//   lifts(k)   what pressing it lifts, { label, what }, or null: it does not move
//   takes(what, k)  what letting it go there does, a few words ("TONE 2’s TVF → TONE 1"), or null: it refuses (dimmed)
//   drop(what, k)   it let go there (a copy confirmed: confirmCopy)
// While a thing is carried, each that takes it is dashed in orange, the one under the pointer reading what it does,
// and each that refuses it dimmed.
export function lifts(C, k) {
	const L = C.lifts(k);
	return L ? lift(C.set, k, L.label, L.what) : {};
}
export const takes = (C, k) => take(C.set, k, (what, key) => { if (C.takes(what, key)) C.drop(what, key); });
export function carryLook(C, k) {
	return live(watchSignal(carryChanged), () => {
		const c = carried(C.set);
		if (!c)
			return h('i', { class: 'carryov off' });
		if (c.key === k)
			return h('i', { class: 'carryov from' });
		const t = C.takes(c.what, k);
		return h('div', { class: `carryov ${!t ? 'no' : c.over === k ? 'over' : 'may'}` }, t && c.over === k ? h('span', {}, t) : null);
	});
}

// A key strip's keys as takers (strips.js keyStrip's picAttrs and over; at its `at`): the key under the pointer taking
// what is let go, the strip dashed while C.takes(what, 'keys') says its keys may take it, the key under the pointer
// outlined with what a drop does
export function keyTakers(C, at) {
	const keyAt = (e) => {
		const b = e.box;
		return b && at.cw ? `key:${at.from + Math.floor((e.clientX - b.left) / at.cw)}` : null;
	};
	return { picAttrs: take(C.set, keyAt, (what, key) => { if (C.takes(what, key)) C.drop(what, key); }), over: live(watchSignal(carryChanged), () => {
		const c = carried(C.set);
		if (!c)
			return h('i', { class: 'carryov off' });
		if (!C.takes(c.what, 'keys'))
			return h('div', { class: 'carryov keys no' });
		const n = /^key:(\d+)$/.test(c.over || '') ? Number(c.over.slice(4)) : null, t = n != null ? C.takes(c.what, c.over) : null;
		const x = n != null ? (n - at.from) * at.cw : 0;
		return h('div', { class: 'carryov keys may' }, t ? [h('i', { class: 'kat', style: { left: `${x}px`, width: `${at.cw}px` } }),
			h('span', { class: 'lab', style: { left: `${Math.max(0, x - 40)}px` } }, t)] : null);
	}) };
}

// ------------------------------------------------------------------ row 2: what is edited

// The item's own chip (PATCH, KEY), set apart, then a chip an item (a patch's tones, a key's waves): its switch, its
// name, a few words (its wave), its range small; the chosen one outlined.  own { label, name (text or a node), sel,
// go }, or several, the first the item's (a patch's CONTROLLER after PATCH); items [{ label, sw (a node), on, text
// (a node or text), range (a node), sel, go }]; C what they carry and take (the item's own chip's key 'own', an
// item's `chip:<i>`; the other own chips carry nothing)
// A chip too narrow for its switch, name, a few words and its range (the window's width shared among them) drops the
// range, and narrower still its words.
const CHIP_FULL = 200, CHIP_WORDS = 140;
export function itemChips(own, items, C = null) {
	const owns = own ? [own].flat() : [];
	const W = (globalThis.window ? window.innerWidth : 1600) - 32, chipW = (W - 238 * owns.length - 8 * items.length) / Math.max(1, items.length);
	const roomy = chipW >= CHIP_FULL;
	const carry = (k) => (C ? { ...lifts(C, k), ...takes(C, k) } : {});
	return h('div', { class: 'tstrip' },
		owns.map((o, i) => h('div', { class: `tchip own${o.sel ? ' sel' : ''}`, onclick: o.go, ...(i ? {} : carry('own')) }, h('b', {}, o.label), h('span', { class: 'wv' }, o.name || '—'),
			C && !i ? carryLook(C, 'own') : null)),
		items.map((it, i) => h('div', { class: `tchip${it.sel ? ' sel' : ''}${it.on ? '' : ' off'}`, onclick: it.go, ...carry(`chip:${i}`) },
			it.sw ? h('div', { class: 'sw', onclick: (e) => { if (e && e.stopPropagation) e.stopPropagation(); } }, it.sw) : null,
			h('b', {}, it.label), chipW >= CHIP_WORDS ? h('span', { class: 'wv' }, it.text || '') : null, roomy ? it.range || null : null,
			C ? carryLook(C, `chip:${i}`) : null)));
}
