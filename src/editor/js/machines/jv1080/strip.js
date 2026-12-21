// The JV-1080's compact strip: its function keys under the glass with the part range, PALETTE and PARAMETER beside
// them; the dial over the cursor keys and SHIFT, EXIT and ENTER; its mode keys, with what SHIFT reaches (GM, INFO,
// ROM PLAY) as keys of their own, and its sound keys where there is room; the MIDI MESSAGE lamp.

import { stripOf } from '../../stripkit.js';

// the function keys' legends: above them the parts and the tones they switch and select, below them a row for each
// mode, the patch's, the performance's and the system's
const JV_PARTS = ['1/9', '2/10', '3/11', '4/12', '5/13', '6/14', '7/15', '8/16'];
const JV_BELOW = [
	['orange', ['COMMON', 'EFFECTS', 'CONTROL', 'WAVE', 'LFO', 'PITCH', 'TVF', 'TVA']],
	['blue', ['COMMON', 'EFFECTS', 'MIDI', 'PART', '—', 'PITCH', 'PAN', 'LEVEL']],
	['grey', ['SETUP', '—', 'MIDI', '—', '—', 'TUNE', '—', 'PREVIEW']],
];
// a row of the eight function keys' columns, in their two fours
const fcells = (cls, f) => ({ row: `fgrid ${cls}`, kids: Array.from({ length: 8 }, (_, i) => ({ div: `fc${i === 4 ? ' second' : ''}`, kids: f(i) })) });

// the sound block's diagram: PRESET and EXP joined to a bus over A to D, and D's GM patches
const soundLines = ({ COLUMN }) => {
	const W = 4 * COLUMN, H = 22, s = { stroke: '#ecebe6', width: 1 }, cx = (i) => COLUMN * i + 20;
	const px = (i) => COLUMN * i + 42;              // the keys above sit between A to D's
	const mid = (px(1) + px(2)) / 2;
	return { w: W + 44, h: H, cls: 'sdiag', ops: [
		['line', px(1), 0, px(1), 4, s], ['line', px(2), 0, px(2), 4, s], ['line', px(1), 4, px(2), 4, s],
		['line', mid, 4, mid, 9, s], ['line', cx(0), 9, cx(3), 9, s],
		...[0, 1, 2, 3].flatMap((i) => [['line', cx(i), 9, cx(i), 12, s],
			['text', cx(i), 21, 'ABCD'[i], { fill: '#ecebe6', size: 9, weight: 'bold', anchor: 'middle' }]]),
		['text', cx(3) + 10, 21, '(GM PATCH)', { fill: '#ecebe6', size: 7, weight: 'bold' }]] };
};

export const jv1080 = stripOf({
	face: 'black', glassH: 40,
	// the mode and sound keys (wide), the mode keys alone (narrow), or neither
	room: { left: 96 + 52, gaps: 6, wide: [7, 60, 2], narrow: [3, 0, 1] },
	nodes: [
		{ col: 'left', kids: ['brand', 'volume', 'preview'] },
		'gap',
		{ col: 'sysutil', kids: [{ key: ['part-range', '1-8 / 9-16'] }, { key: ['palette', 'PALETTE'] }, { key: ['parameter', 'PARAMETER'] }] },
		{ col: 'fcol', style: { width: 'glass' }, kids: [
			'glass',
			'fill',
			{ div: 'fcap blue', kids: { span: null, kids: 'PART SWITCH / SELECT' } },
			fcells('legend blue', (i) => JV_PARTS[i]),
			{ row: 'fgrid', kids: [{ div: 'fcap orange half', kids: { span: null, kids: 'TONE SWITCH' } }, { div: 'fcap orange half second', kids: { span: null, kids: 'TONE SELECT' } }] },
			fcells('legend blue', (i) => String((i % 4) + 1)),
			fcells('caps', (i) => ({ cap: [`f${i + 1}`, `F${i + 1}`] })),
			JV_BELOW.map(([tone, names]) => fcells(`legend small ${tone}`, (i) => names[i]))] },
		{ col: 'pad', kids: [
			{ row: 'top', kids: 'dial' },
			{ row: '', kids: [{ key: ['dec', 'DEC'] }, { key: ['up', '▲'] }, { key: ['inc', 'INC'] }] },
			{ row: '', kids: [{ key: ['left', '◀'] }, { key: ['down', '▼'] }, { key: ['right', '▶'] }] },
			'fill',
			{ row: '', kids: [{ key: ['shift', 'SHIFT'] }, { key: ['exit', 'EXIT'] }, { key: ['enter', 'ENTER'] }] }] },
		'gap',
		{ either: { col: 'groups packed', kids: [
			{ row: '', kids: [{ key: ['perform', 'PERFORM', 'col', 'blue'] }, { key: ['patch', 'PATCH', 'col', 'orange'] }, { key: ['rhythm', 'RHYTHM', 'col', 'orange'] }] },
			{ row: '', kids: [{ key: ['system', 'SYSTEM', 'col', 'grey'] }, { key: ['utility', 'UTILITY', 'col'] }, { key: ['effects', 'EFFECTS\nON/OFF', 'col'] }] },
			{ row: '', kids: [{ shifted: ['perform', 'GM', 'GM mode (SHIFT + PERFORM)'] }, { shifted: ['system', 'INFO', 'Info (SHIFT + SYSTEM)'] },
				{ shifted: ['enter', 'ROM PLAY', 'ROM play (SHIFT + ENTER)'] }] }] } },
		{ wide: { row: 'sounds', kids: [
			{ div: 'sbracket' },
			{ col: 'groups packed', kids: [
				{ row: 'upe', kids: [{ key: ['user-card', ['USER', ['/CARD', 'grey']], 'col'] }, { key: ['preset', 'PRESET', 'col'] }, { key: ['exp', 'EXP', 'col'] }] },
				{ picture: soundLines },
				{ row: 'abcd', kids: ['a', 'b', 'c', 'd'].map((x) => ({ div: 'pkw col', kids: { cap: [`sound-${x}`, `Sound ${x.toUpperCase()}`] } })) },
				{ row: 'legend abcd', kids: [{ span: null, kids: 'USER' }, { span: null, kids: '—' }, { span: 'grey', kids: 'DATA\nCARD' }, { span: 'grey', kids: 'PCM\nCARD' }] }] }] } },
		{ col: 'right', kids: { div: 'pkw', kids: [{ span: 'pn', kids: 'MIDI MESSAGE' }, { lamp: 'midi' }] } },
	],
});
