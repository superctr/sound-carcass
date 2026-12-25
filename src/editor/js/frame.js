// The frame of an edit page: a head that never scrolls over a pane that does.  The head's
// rows: the breadcrumbs with, at the right, the switches that hold for the whole page and the pages that open over
// any other; what is edited, on a key strip or a part strip; the item's tabs; the page's own pinned rows (class
// pinned: the tone page's pipeline).  A row with nothing to show is left out.
// Beside it the sidebar, the sounds as a tree, top to bottom as the crumbs run left to right.
//
// A page with a frame gives, besides its build and reads:
//   over(ctx)        -> [[sub, label]...]  its sub-pages that open over the others (MIXER, EFFECTS)
//   frame(ctx, sub)  -> what stands around the sub-page `sub` (never one of over's):
//     crumbs   [{ pos, name, sub (the place a click goes to), list() -> [{ pos, name, sel, go() }] (its neighbours) }],
//              the last the item shown
//     strip    row 2's node, or null
//     tabs     [[sub, label]...] the item's tabs, or null where one page holds it; tabsFirst: over row 2, not under
//              it (a set of parts, whose first tab has no strip: the tabs keep their place)
//     tree()   the sidebar's rows [{ d (depth), pos, name, sel, open (true, false: a caret), empty, go() }], or
//              tree null for a page with no sidebar; all: whether it has unassigned rows to show; side false: the
//              sidebar left out while this sub-page is shown (it needs the width)
//     heard(note, channel, port, velocity)  a played key, while the page follows the keys (its switch shown when given)
//     switches [{ label, on, title, run }]: buttons beside the pages that open over others, the page's own switches
//              (PALETTE)

import { h, hasClass } from './ui.js';
import { view } from './view.js';
import { tabBar } from './strips.js';
import { area, ghost } from './carry.js';

const crow = (r, close) => h('div', { class: `crow${r.sel ? ' sel' : ''}${r.sep ? ' sep' : ''}`, reveal: !!r.sel,
	onclick: () => { close(); r.go(); } }, h('span', { class: 'pos' }, r.pos || ''), h('span', { class: 'name' }, r.name));

// the page's nodes in their frame: o.mode, o.sub (the sub-page shown), o.base (the place it stands at: sub, or the
// one under a page open over it), o.over (that page's [sub, label], or null), o.overs, o.goto, o.side, o.toggleSide,
// o.again (the page drawn again)
export function framePage(ctx, F, o, body) {
	const st = ctx.state;
	const drop = (c) => (e) => {
		e.stopPropagation();
		let d = null;
		d = view.drop(e.box, () => c.list().map((r) => crow(r, () => d.close())), { width: 220 });
	};
	const crumbs = h('div', { class: 'crumbs' },
		F.tree && F.side !== false ? h('button', { class: `side${o.side ? ' on' : ''}`, title: 'Show or hide the sounds (the sidebar)', onclick: o.toggleSide }, '☰') : null,
		F.crumbs.map((c, i) => [i ? h('span', { class: 'sep' }, '›') : null,
			// (a crumb with a picker opens it: what the page edits chosen)
			h('div', { class: `crumb${i === F.crumbs.length - 1 ? ' here' : ''}${o.over ? ' left' : ''}`, onclick: () => (c.pick ? c.pick() : o.goto(o.mode, c.sub)), title: c.pick ? c.pickTitle || null : null },
				c.pos ? h('span', { class: 'pos' }, c.pos) : null, h('span', {}, c.name || '—'),
				c.list ? h('span', { class: 'dd', title: 'Its neighbours', onclick: drop(c) }, '▾') : null)]),
		o.over ? [h('span', { class: 'sep' }, '›'), h('div', { class: 'crumb over', title: 'Back to the page under it', onclick: () => o.goto(o.mode, o.base) },
			o.over[1], h('span', { class: 'x' }, '✕'))] : null,
		h('div', { class: 'right' },
			F.heard && !o.over ? h('div', { class: `toggle${st.follow !== false ? ' on' : ''}`, title: 'A key played chooses what is edited',
				onclick: () => { st.follow = st.follow === false; o.again(); } }, h('div', { class: 'sw' }), h('span', {}, 'Follow played key')) : null,
			F.switches && !o.over ? [F.switches.map((x) => h('button', { class: x.on ? 'on' : null, title: x.title || null, onclick: x.run }, x.label)), h('span', { class: 'gap' })] : null,
			o.overs.map(([sub, label]) => h('button', { class: o.over && o.over[0] === sub ? 'on' : null, title: `${label}: opens over any page, and closes back to it`,
				onclick: () => o.goto(o.mode, o.over && o.over[0] === sub ? o.base : sub) }, label))));
	// (a body's pinned rows go under the head's, out of the pane's scrolling)
	const pinned = body.filter((n) => hasClass(n, 'pinned'));
	// (what row 2 and the pinned rows carry to each other is carried within the head)
	const strip = o.over ? null : F.strip || null;
	const tabs = !o.over && F.tabs && F.tabs.length > 1 ? tabBar(F.tabs, o.sub, (sub) => o.goto(o.mode, sub)) : null;
	return [h('div', { class: 'head', ...area(null) }, crumbs, F.tabsFirst ? [tabs, strip] : [strip, tabs], pinned),
	h('div', { class: 'tpane' }, body.filter((n) => !pinned.includes(n))),
	// (its label last, drawn over the pane)
	ghost(null)];
}

// the sidebar: the rows in the same columns at every depth (caret, position, name)
export function sidebar(ctx, F, again, rows = F.tree()) {
	const st = ctx.state;
	return h('aside', { id: 'nav', class: 'tree' },
		h('div', { class: 'ctree' }, rows.map((r) => h('div', { class: `crow${r.d ? '' : ' root'}${r.sel ? ' sel' : ''}${r.empty ? ' empty' : ''}`, reveal: !!r.sel,
			style: { paddingLeft: `${4 + 14 * r.d}px` }, onclick: r.go || null },
		h('span', { class: 'caret' }, r.open === true ? '▾' : r.open === false ? '▸' : ''), h('span', { class: 'pos' }, r.pos || ''), h('span', { class: 'name' }, r.name || '—')))),
		F.all ? h('div', { class: 'foot' }, h('div', { class: `toggle${st.showAll ? ' on' : ''}`, onclick: () => { st.showAll = !st.showAll; again(); } },
			h('div', { class: 'sw' }), h('span', {}, 'Show unassigned'))) : null);
}
