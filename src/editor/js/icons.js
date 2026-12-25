// Small drawn glyphs for a tool's button where a picture reads at once: vector, in the theme's text colour, on an odd
// square so that a line through the middle falls on a pixel, each glyph's extent even about its middle.  A button
// with one keeps a name (aria-label) that scripts find it by, and a title saying what it does; a disabled button dims
// it as it dims its text.
//
// icon(name) -> the glyph; iconButton(name, label, attrs) -> a button holding it, named label

import { h, picture } from './ui.js';

const S = 15, M = S / 2;
// (curves a little heavier; straight lines one pixel wide, on a pixel's middle)
const line = { fill: 'none', stroke: 'text', width: 1.3, cap: 'round', join: 'round' };
const thin = { ...line, width: 1, cap: 'butt', join: 'miter' };
const solid = { fill: 'text', stroke: 'none' };

// each glyph drawn on S x S, its middle at (M, M)
const GLYPHS = {
	// the play button: a triangle, its extent even about the middle
	play: (g) => g.path(`M${M - 3.5},${M - 4.5} L${M + 3.5},${M} L${M - 3.5},${M + 4.5} Z`, solid),
	// scissors: two rings, the blades crossing above them
	cut: (g) => {
		g.circle(M - 3.5, M + 4, 2.2, line);
		g.circle(M + 3.5, M + 4, 2.2, line);
		g.path(`M${M - 2.2},${M + 2.2} L${M + 3.5},${M - 6}`, line);
		g.path(`M${M + 2.2},${M + 2.2} L${M - 3.5},${M - 6}`, line);
	},
	// crop marks: two corners, one turned about the middle
	trim: (g) => {
		g.path(`M${M - 3},${M - 6.5} L${M - 3},${M + 3} L${M + 6.5},${M + 3}`, thin);
		g.path(`M${M - 6.5},${M - 3} L${M + 3},${M - 3} L${M + 3},${M + 6.5}`, thin);
	},
	// a lens, a minus or a plus in it, its handle down to the right
	'zoom-out': (g) => lens(g, false),
	'zoom-in': (g) => lens(g, true),
	// the whole: an arrow both ways between two bars
	fit: (g) => {
		g.path(`M${M - 6},${M - 5.5} L${M - 6},${M + 5.5} M${M + 6},${M - 5.5} L${M + 6},${M + 5.5}`, thin);
		g.path(`M${M - 3.5},${M} L${M + 3.5},${M}`, thin);
		g.path(`M${M - 1.5},${M - 2.5} L${M - 4},${M} L${M - 1.5},${M + 2.5} M${M + 1.5},${M - 2.5} L${M + 4},${M} L${M + 1.5},${M + 2.5}`, line);
	},
	// back one step: an arrow turned back on itself
	undo: (g) => {
		g.path(`M${M - 4.5},${M - 2} L${M + 1.5},${M - 2} A3.5,3.5 0 0 1 ${M + 1.5},${M + 5} L${M - 2},${M + 5}`, line);
		g.path(`M${M - 2},${M - 5} L${M - 5},${M - 2} L${M - 2},${M + 1}`, line);
	},
	// an event: its tab and its line, a plus or a cross beside it
	'event-add': (g) => {
		event(g);
		g.path(`M${M + 3},${M - 0.5} L${M + 3},${M + 4.5} M${M + 0.5},${M + 2} L${M + 5.5},${M + 2}`, thin);
	},
	'event-delete': (g) => {
		event(g);
		g.path(`M${M + 0.5},${M - 0.5} L${M + 5.5},${M + 4.5} M${M + 5.5},${M - 0.5} L${M + 0.5},${M + 4.5}`, { ...thin, width: 1.2 });
	},
	// snapped to zero crossings: a wave through its axis, a dot where it crosses
	'snap-zero': (g) => {
		g.path(`M${M - 6.5},${M} L${M + 6.5},${M}`, { ...thin, stroke: 'dim' });
		g.path(`M${M - 6},${M} Q${M - 3},${M - 7} ${M},${M} Q${M + 3},${M + 7} ${M + 6},${M}`, line);
		g.circle(M, M, 1.8, solid);
	},
	// snapped to events: an event's tab and line, an arrow to it from each side
	'snap-event': (g) => {
		g.rect(M - 2, M - 6.5, 4, 3.5, { ...solid, rx: 1 });
		g.path(`M${M},${M - 3} L${M},${M + 6.5}`, thin);
		g.path(`M${M - 6.5},${M + 2} L${M - 2},${M + 2} M${M - 4},${M} L${M - 2},${M + 2} L${M - 4},${M + 4}`, line);
		g.path(`M${M + 6.5},${M + 2} L${M + 2},${M + 2} M${M + 4},${M} L${M + 2},${M + 2} L${M + 4},${M + 4}`, line);
	},
};
function lens(g, plus) {
	g.circle(M - 1, M - 1, 4.5, line);
	g.path(`M${M + 2.25},${M + 2.25} L${M + 5.75},${M + 5.75}`, { ...line, width: 1.8 });
	g.path(`M${M - 3.5},${M - 1} L${M + 1.5},${M - 1}`, thin);
	if (plus)
		g.path(`M${M - 1},${M - 3.5} L${M - 1},${M + 1.5}`, thin);
}
function event(g) {
	g.rect(M - 5.5, M - 5.5, 5, 4, { ...solid, rx: 1 });
	g.path(`M${M - 3},${M - 2} L${M - 3},${M + 5.5}`, thin);
}

export const icon = (name) => picture({ w: S, h: S, cls: 'ico', snap: true, draw: (g) => GLYPHS[name](g) });

export function iconButton(name, label, attrs = {}) {
	return h('button', { ...attrs, class: `ico${attrs.class ? ` ${attrs.class}` : ''}`, 'aria-label': label }, icon(name));
}
