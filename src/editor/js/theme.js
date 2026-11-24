// The editor's look, one table both renderers read: the colours by name, the fonts, the grid's column, and the
// roles a picture's items take their style from.  The browser's stylesheet takes the colours, the fonts and the
// column as its variables, written by css() into the page before anything is drawn.

export const palette = {
	bg: '#17181b', pane: '#202226', pane2: '#26292e', well: '#121315', line: '#33363c', line2: '#454950',
	text: '#d9dbde', dim: '#8b9099', faint: '#5d626a',
	accent: '#3a9ee4', 'accent-dim': '#1d4f73', orange: '#f0a030', green: '#58c06a', 'green-dim': '#2b6136', red: '#e0524a', sel: '#2b5d86',
	lcd: '#c8d86a', 'lcd-ink': '#2a3410',
	white: '#ffffff', black: '#000000', ink: '#111111', warm: '#8a5a14', backdrop: '#00000088',
	// a fader's cap, the keyboard's keys, a rhythm key's mark
	cap: '#c9ccd1', 'cap-edge': '#6a6f77', key: '#e8e8e8', 'key-black': '#1b1c1e', 'key-edge': '#555555',
	'key-mark': '#e4e4e4', 'key-mark-edge': '#444444',
	// the compact panel: its plate, the brand, the MIDI lamp
	plate: '#4a4744', brand: '#f2f2f2', 'brand-model': '#3aa0f0', 'lamp-text': '#dddddd', lamp: '#555522', 'lamp-lit': '#f05030',
	// a structure's blocks, the routing graph's MFX and chorus/reverb nodes
	wg: '#2a6db8', tvf: '#b0402e', tva: '#2a9060', booster: '#8a6a14', ring: '#5a3a8a', 'mfx-node': '#28323c', 'fx-node': '#3a2d1d',
};

export const fonts = { sans: '"Noto Sans", "DejaVu Sans", system-ui, sans-serif', mono: '"DejaVu Sans Mono", monospace' };

// the grid a line's cells and controls stand on (dom.js align): a column's width
export const metrics = { column: 68 };

// a colour by its name, a name with two hex digits of alpha after it ('orange22'), or as written (#rrggbb[aa])
export function color(c) {
	if (c in palette)
		return palette[c];
	const m = /^(.+?)([0-9a-f]{2})$/.exec(c);
	return m && m[1] in palette ? palette[m[1]] + m[2] : c;
}

// the roles a picture's items take: the effects' signal flow, the routing graph's texts, the structures' blocks
export const roles = {
	'fx-wire': { stroke: 'dim', fill: 'none', width: 1.1 },
	'fx-feedback': { stroke: 'orange', fill: 'none', width: 1.1 },
	'fx-block': { fill: 'pane2', stroke: 'accent', width: 1 },
	'fx-block-text': { fill: 'text', size: 8.5, font: 'sans' },
	'fx-label': { fill: 'dim', size: 7, font: 'sans' },
	'fx-sum': { fill: 'pane', stroke: 'dim', width: 1 },
	'fx-knob': { fill: 'well', stroke: 'text', width: 0.9 },
	'fx-dot': { fill: 'dim' },
	'route-text': { fill: 'text', size: 11.5, font: 'sans' },
	'route-small': { fill: 'dim', size: 10, font: 'sans' },
};

// an item's style with its role's under it
export const styled = (s) => (s && s.role && roles[s.role] ? { ...roles[s.role], ...s } : s || {});

// the stylesheet's variables: --<colour>, --sans, --mono, --column
export function css() {
	const vars = [...Object.entries(palette).map(([k, v]) => `--${k}: ${v};`),
		...Object.entries(fonts).map(([k, v]) => `--${k}: ${v};`), `--column: ${metrics.column}px;`];
	return `:root {\n\t${vars.join('\n\t')}\n\tcolor-scheme: dark;\n}\n`;
}
