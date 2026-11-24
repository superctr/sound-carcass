// The JV-1080's compact strip: its function keys under the glass with the part range, PALETTE and PARAMETER beside
// them; the dial over the cursor keys and SHIFT, EXIT and ENTER; its mode keys, with what SHIFT reaches (GM, INFO,
// ROM PLAY) as keys of their own, and its sound keys where there is room; the MIDI MESSAGE lamp.

import { h, picture } from '../ui.js';

const LEFT = 96 + 52, GLASS_H = 40;
// the function keys' legends: above them the parts and the tones they switch and select, below them a row for each
// mode, the patch's, the performance's and the system's
const JV_PARTS = ['1/9', '2/10', '3/11', '4/12', '5/13', '6/14', '7/15', '8/16'];
const JV_BELOW = [
	['orange', ['COMMON', 'EFFECTS', 'CONTROL', 'WAVE', 'LFO', 'PITCH', 'TVF', 'TVA']],
	['blue', ['COMMON', 'EFFECTS', 'MIDI', 'PART', '—', 'PITCH', 'PAN', 'LEVEL']],
	['grey', ['SETUP', '—', 'MIDI', '—', '—', 'TUNE', '—', 'PREVIEW']],
];
// a row of the eight function keys' columns, in their two fours
const fcells = (cls, f) => h('div', { class: `pc-row fgrid ${cls}` }, Array.from({ length: 8 }, (_, i) => h('div', { class: `fc${i === 4 ? ' second' : ''}` }, f(i))));

// the sound block's diagram: PRESET and EXP joined to a bus over A to D, and D's GM patches
function soundLines(COLUMN) {
	const W = 4 * COLUMN, H = 22;
	return picture({ w: W + 44, h: H, cls: 'sdiag', draw: (g) => {
		const s = { stroke: '#ecebe6', width: 1 }, cx = (i) => COLUMN * i + 20;
		const px = (i) => COLUMN * i + 42;              // the keys above sit between A to D's
		g.line(px(1), 0, px(1), 4, s); g.line(px(2), 0, px(2), 4, s); g.line(px(1), 4, px(2), 4, s);
		const mid = (px(1) + px(2)) / 2;
		g.line(mid, 4, mid, 9, s); g.line(cx(0), 9, cx(3), 9, s);
		for (let i = 0; i < 4; i++) {
			g.line(cx(i), 9, cx(i), 12, s);
			g.text(cx(i), 21, 'ABCD'[i], { fill: '#ecebe6', size: 9, weight: 'bold', anchor: 'middle' });
		}
		g.text(cx(3) + 10, 21, '(GM PATCH)', { fill: '#ecebe6', size: 7, weight: 'bold' });
	} });
}

// how much the window's width has room for: the mode and sound keys (wide), the mode keys alone (narrow), or neither
function fits(kit) {
	const room = kit.room(LEFT, GLASS_H, 6);
	const wide = room >= 7 * kit.COLUMN + 60 + 2 * kit.GAP;
	return { wide, narrow: !wide && room >= 3 * kit.COLUMN + kit.GAP };
}

function build(kit, { gw, gh, brand, volume, preview, valueDial }) {
	const { key, cap, shifted, glass } = kit;
	const { wide, narrow } = fits(kit);
	const mode = h('div', { class: 'pc-col groups jv' },
		h('div', { class: 'pc-row' }, key('perform', 'PERFORM', 'col', 'blue'), key('patch', 'PATCH', 'col', 'orange'), key('rhythm', 'RHYTHM', 'col', 'orange')),
		h('div', { class: 'pc-row' }, key('system', 'SYSTEM', 'col', 'grey'), key('utility', 'UTILITY', 'col'), key('effects', 'EFFECTS\nON/OFF', 'col')),
		h('div', { class: 'pc-row' }, shifted('perform', 'GM', 'GM mode (SHIFT + PERFORM)'), shifted('system', 'INFO', 'Info (SHIFT + SYSTEM)'),
			shifted('enter', 'ROM PLAY', 'ROM play (SHIFT + ENTER)')));
	const sounds = h('div', { class: 'pc-row sounds' },
		h('div', { class: 'sbracket' }),
		h('div', { class: 'pc-col groups jv' },
			h('div', { class: 'pc-row upe' }, key('user-card', ['USER', ['/CARD', 'grey']], 'col'), key('preset', 'PRESET', 'col'), key('exp', 'EXP', 'col')),
			soundLines(kit.COLUMN),
			h('div', { class: 'pc-row abcd' }, ['a', 'b', 'c', 'd'].map((x) => h('div', { class: 'pkw col' }, cap(`sound-${x}`, `Sound ${x.toUpperCase()}`)))),
			h('div', { class: 'pc-row legend abcd' }, h('span', {}, 'USER'), h('span', {}, '—'), h('span', { class: 'grey' }, 'DATA\nCARD'), h('span', { class: 'grey' }, 'PCM\nCARD'))));
	return h('div', { id: 'panel-compact', class: `keys m-${kit.model}` },
		h('div', { class: 'pc-col left' }, brand, volume, preview),
		h('div', { class: 'pc-gap' }),
		h('div', { class: 'pc-col sysutil' }, key('part-range', '1-8 / 9-16'), key('palette', 'PALETTE'), key('parameter', 'PARAMETER')),
		h('div', { class: 'pc-col jvf', style: { width: `${gw + 8}px` } },
			h('div', { class: 'glass-live big' }, glass(gw, gh, 'glass-fit')),
			h('div', { class: 'pc-fill' }),
			h('div', { class: 'fcap blue' }, h('span', {}, 'PART SWITCH / SELECT')),
			fcells('legend blue', (i) => JV_PARTS[i]),
			h('div', { class: 'pc-row fgrid' }, h('div', { class: 'fcap orange half' }, h('span', {}, 'TONE SWITCH')), h('div', { class: 'fcap orange half second' }, h('span', {}, 'TONE SELECT'))),
			fcells('legend blue', (i) => String((i % 4) + 1)),
			fcells('caps', (i) => cap(`f${i + 1}`, `F${i + 1}`)),
			JV_BELOW.map(([tone, names]) => fcells(`legend small ${tone}`, (i) => names[i]))),
		h('div', { class: 'pc-col pad' },
			h('div', { class: 'pc-row top' }, valueDial),
			h('div', { class: 'pc-row' }, key('dec', 'DEC'), key('up', '▲'), key('inc', 'INC')),
			h('div', { class: 'pc-row' }, key('left', '◀'), key('down', '▼'), key('right', '▶')),
			h('div', { class: 'pc-fill' }),
			h('div', { class: 'pc-row' }, key('shift', 'SHIFT'), key('exit', 'EXIT'), key('enter', 'ENTER'))),
		h('div', { class: 'pc-gap' }),
		wide || narrow ? mode : null,
		wide ? sounds : null,
		h('div', { class: 'pc-col right' }, h('div', { class: 'pkw' }, h('span', { class: 'pn' }, 'MIDI MESSAGE'), kit.lampBar('midi'))));
}

export const jv1080 = { glassH: GLASS_H, fits, build };
