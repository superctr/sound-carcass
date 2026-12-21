// The XVs' compact strip: its own left half (the glass, the function keys and what is beside them) and the right half
// the two share (the cursor keys, the mode, library and part keys, MIDI MESSAGE and PART SELECT).

import { stripOf } from '../../stripkit.js';

const MODE = [['perform', 'PERFORM', 'blue'], ['patch', 'PATCH', 'orange'], ['rhythm', 'RHYTHM', 'orange'], ['gm', 'GM', '']];
const LIBRARY = [['user', 'USER'], ['card', 'CARD'], ['preset', 'PRESET'], ['exp', 'EXP']];
const PADS = ['a', 'b', 'c', 'd', 'e', 'f', 'g', 'h'];
// the XV-3080's function keys' legends, a row for each mode as the panel prints them: the performance's, the
// patch's and the system's
const F_LEGENDS = [
	['blue', ['COMMON', 'EFFECTS', 'MIDI', 'PART', '—', '—', '—', 'INFO']],
	['orange', ['COMMON', 'EFFECTS', 'CONTROL', 'WAVE', 'LFO', 'PITCH', 'TVF', 'TVA']],
	['grey', ['SETUP', '—', 'CONTROL', 'MIDI', 'PREVIEW', 'TUNE', '—', 'INFO']],
];

// an XV's strip: face its finish, `keys` function keys (the XV-5080's six soft keys under its graphic glass, the
// XV-3080's eight in two fours), `parts` rows of part keys, `enter` the key beside SHIFT, `left` the width of what is
// left of the glass
function strip({ face, glassH, keys, parts, enter, left }) {
	const modeKeys = MODE.map(([k, l, t]) => ({ key: [k, l, 'col', t] })), libraryKeys = LIBRARY.map(([k, l]) => ({ key: [k, l, 'col'] }));
	const nums = (from, apart) => PADS.map((p, i) => ({ span: null, kids: `${from + i}/${from + i + apart}` }));
	const fkeys = Array.from({ length: keys }, (_, i) => `f${i + 1}`);
	// the part keys as the panel prints them: the letters above, the parts between the rows, the tone keys below
	const pads = (row) => ({ row: 'pads', kids: PADS.map((p, i) => ({ cap: [row ? `part-${i + 9}` : `part-${p}`, `Part ${PADS.length * (row || 0) + i + 1}`] })) });
	const toneLegend = (text) => ({ div: 'tone', kids: [
		{ div: 'tone-n', kids: [1, 2, 3, 4].map((n) => ({ span: null, kids: String(n) })) }, { span: 'pn orange', kids: text }] });
	const leftHalf = keys === 6 ? [
		{ col: 'left', kids: ['brand', 'volume', 'preview', { key: ['system', 'SYSTEM/UTILITY', 'wide'] }] },
		'gap',
		{ col: '', kids: [
			'glass',
			// the soft keys each under its sixth of the glass, where the screen writes what it does
			{ row: 'soft', style: { width: 'glass' }, kids: fkeys.map((f, i) => ({ key: [f, `F${i + 1}`, 'soft'] })) }] },
		{ col: 'exit', kids: ['list', 'dial', { key: ['exit', 'EXIT'] }] },
	] : [
		{ col: 'left', kids: ['brand', 'volume', 'preview'] },
		'gap',
		{ col: 'sysutil', kids: [{ key: ['palette', 'PALETTE'] }, { key: ['system', 'SYSTEM'] }, { key: ['utility', 'UTILITY'] }] },
		{ col: '', kids: [
			'glass',
			'fill',
			// the function keys in their two fours under the glass, each with what it does in each mode
			{ row: 'fkeys', style: { width: 'glass' }, kids: fkeys.map((f, i) => ({ div: `pkw soft${i === 4 ? ' second' : ''}`, kids: [
				F_LEGENDS.map(([tone, names]) => ({ span: `pn small ${tone}`, kids: names[i] })), { cap: [f, `F${i + 1}`] }] })) }] },
		{ col: 'exit', kids: ['list', 'dial', { key: ['exit', 'EXIT'] }] },
	];
	return stripOf({
		face, glassH,
		// the mode, library and part keys all (wide), the mode and library keys alone (narrow), or neither
		room: { left, gaps: keys === 8 ? 7 : 6, wide: [8, 0, 1], narrow: [4, 0, 1] },
		nodes: [
			leftHalf,
			{ col: 'pad', kids: [
				{ row: 'top', kids: [{ key: ['patch-finder', 'PATCH\nFINDER', '', 'orange'] }, { combo: ['exit', 'left', 'DEMO', 'Demo (EXIT + ◀)', ''] }] },
				{ row: '', kids: [{ key: ['dec', 'DEC'] }, { key: ['up', '▲'] }, { key: ['inc', 'INC'] }] },
				{ row: '', kids: [{ key: ['left', '◀'] }, { key: ['down', '▼'] }, { key: ['right', '▶'] }] },
				'fill',
				{ row: 'small', kids: [{ key: ['shift', 'SHIFT'] }, enter === 'enter' ? [{ key: ['enter', 'ENTER'] }, { key: ['undo', 'UNDO'] }]
					: [{ key: ['undo', 'UNDO'] }, { key: ['disk', 'DISK'] }], { key: ['effects', 'EFFECTS'] }] }] },
			'gap',
			{ wide: { col: 'groups', kids: [
				{ row: '', kids: [{ span: 'pgt half', kids: 'MODE' }, { span: 'pgt half', kids: 'SOUND LIBRARY' }] },
				{ row: '', kids: [modeKeys, libraryKeys] },
				{ row: 'legend', kids: PADS.map((p) => ({ span: null, kids: p.toUpperCase() })) },
				parts === 2 ? [pads(0), { row: 'legend blue', kids: nums(1, 16) }, { row: 'legend blue', kids: nums(9, 16) }, pads(1)]
					: [{ row: 'legend blue', kids: nums(1, 8) }, pads(0)],
				{ row: 'tones', kids: [toneLegend('TONE SWITCH'), toneLegend('TONE SELECT')] }] } },
			{ narrow: { col: 'groups', kids: [
				{ span: 'pgt', kids: 'MODE' }, { row: '', kids: modeKeys },
				{ span: 'pgt', kids: 'SOUND LIBRARY' }, { row: '', kids: libraryKeys }] } },
			{ col: 'right', kids: [
				{ div: 'pkw', kids: [{ span: 'pn', kids: 'MIDI\nMESSAGE' }, { div: 'prx', kids: [{ cap: ['midi-message', 'MIDI MESSAGE'] }, { span: 'rx', kids: 'RX' }] }] },
				{ key: ['part-select', parts === 2 ? 'PART\nSELECT' : 'PART SELECT\n1-8 / 9-16', '', 'blue'] }] },
		],
	});
}

export const xv5080 = strip({ face: 'taupe', glassH: 120, keys: 6, parts: 2, enter: 'disk', left: 96 + 56 });
export const xv3080 = strip({ face: 'graphite', glassH: 40, keys: 8, parts: 1, enter: 'enter', left: 96 + 52 + 60 });
