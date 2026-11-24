// The drawing interface: a picture is drawn by draw(g, width, height) into a list of items, which each renderer
// draws its own way (SVG in the browser, GL in scemu).  An item is a path, a line, a rectangle, a circle, a text or
// an image, with a style; any item may take the pointer (item.on), and so may the picture as a whole.
//
//   g.path(d, style)              d in SVG's path syntax, M L H V A Z (absolute) and m l h v (relative) only
//   g.line(x1, y1, x2, y2, style)
//   g.rect(x, y, w, h, style)     style.rx rounds its corners
//   g.circle(cx, cy, r, style)
//   g.text(x, y, text, style)     at its baseline; style.size, .weight, .anchor (start, middle, end), .font,
//                                 .rotate (degrees about its point)
//   g.image(x, y, w, h, img)      img { width, height, bgra } or { width, height, rgba }: raw pixels, four bytes
//                                 each, blue or red first (rgba as the canvas keeps them, copied whole); a raster
//                                 picture's (ui.js) only
//
// A style holds fill, stroke, width (the stroke's), dash ("3,3"), cap, join, opacity, rx, the text's size, weight,
// anchor and font ('sans' or 'mono'), cursor, and role: a name the theme gives a look to (theme.js).  Colours are
// the theme's names (accent, dim, line2, ...) or plain #rrggbb[aa].
//
// Every add returns the item; item.on = { down, move, up, click, dblclick } takes the pointer, each called with
// { x, y, dx, dy, button, buttons, shiftKey, ctrlKey, metaKey, altKey }: x and y in the picture, dx and dy since the press.
// The item that took the press takes the moves and the release.

export function record(draw, w, h) {
	const items = [];
	const add = (type, geometry, style) => {
		const it = { type, ...geometry, style: style || {} };
		items.push(it);
		return it;
	};
	const g = {
		path: (d, s) => add('path', { d }, s),
		line: (x1, y1, x2, y2, s) => add('line', { x1, y1, x2, y2 }, s),
		rect: (x, y, w_, h_, s) => add('rect', { x, y, w: w_, h: h_ }, s),
		circle: (cx, cy, r, s) => add('circle', { cx, cy, r }, s),
		text: (x, y, text, s) => add('text', { x, y, text: String(text) }, s),
		image: (x, y, w_, h_, img) => add('image', { x, y, w: w_, h: h_, img }, {}),
	};
	draw(g, w, h);
	return items;
}
