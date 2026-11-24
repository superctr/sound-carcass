// The JV-880's compact strip, its keys one group as the full panel sets them out: the DATA dial over the cursor pair
// (− and + with PARAM SHIFT); PATCH/PERFORM (lit in Patch mode) over TONE SELECT; EDIT, SYSTEM, RHYTHM and UTILITY
// over the tone switches, TONE SWITCH between the two rows and the keys' second names under them.  The glass beside
// them, the MIDI MESSAGE lamp at the right.  It takes the same room at every width.

import { h } from '../ui.js';

function build(kit, { gw, gh, brand, volume, preview }) {
	const { cap, glass } = kit;
	// the group's rows, the same heights in every column so that they line up: 1 the mode keys' names, 2 their caps,
	// 3 TONE SWITCH, 4 the tone switches' numbers, 5 their caps, 6 and 7 the keys' second names
	const band = (rows, ...children) => h('div', { class: `b b${rows}` }, ...children);
	const row = (rows, ...children) => h('div', { class: `b b${rows} r` }, ...children);
	const name = (text, tone = '') => h('span', { class: `pn ${tone}` }, text);
	const cell = (...children) => h('div', { class: 'c' }, ...children);
	const KEYS = [['edit', 'EDIT'], ['system', 'SYSTEM'], ['rhythm', 'RHYTHM'], ['utility', 'UTILITY']];
	const cursor = h('div', { class: 'pc-col jv' },
		band('123', h('div', { class: 'pkw' }, name('DATA'), kit.dialPicture(38))),
		band(4, name('◀ CURSOR ▶')),
		row(5, cap('left', 'Cursor left / −'), cap('right', 'Cursor right / +')),
		row(6, cell(name('−')), cell(name('+'))),
		band(7, h('div', { class: 'shift-rule' }, h('i'))));
	const mode = h('div', { class: 'pc-col jv' },
		band(1, h('span', { class: 'pn' }, name('PATCH', 'orange'), '\n', name('PERFORM', 'blue'))),
		band(2, cap('perform', 'PATCH/PERFORM')),
		band(34, name('TONE\nSELECT', 'orange')),
		band(5, cap('tone-select', 'TONE SELECT')),
		band(6),
		band(7, name('PARAM SHIFT')));
	const tones = h('div', { class: 'pc-col jv' },
		row(1, ...KEYS.map(([, t]) => cell(name(t)))),
		row(2, ...KEYS.map(([k, t]) => cap(k, t))),
		band(3, h('div', { class: 'tsw' }, h('i'), h('span', { class: 'pgt orange' }, 'TONE SWITCH'), h('i'))),
		row(4, ...[1, 2, 3, 4].map((n) => cell(name(String(n), 'orange')))),
		row(5, ...['a', 'b', 'c', 'd'].map((x, i) => cap(`part-${x}`, `Tone switch ${i + 1}`))),
		row(6, cell(name('MUTE', 'blue')), cell(name('MONITOR', 'blue')), cell(name('INFO', 'blue')), cell()),
		row(7, cell(), cell(), cell(name('COMPARE')), cell(name('ENTER'))));
	const group = h('div', { class: 'pc-row jv880' }, cursor, mode, tones);
	return h('div', { id: 'panel-compact', class: `keys m-${kit.model}` },
		h('div', { class: 'pc-col left' }, brand, volume, preview),
		h('div', { class: 'pc-gap' }),
		h('div', { class: 'pc-col mid' }, h('div', { class: 'glass-live big' }, glass(gw, gh, 'glass-fit'))),
		group,
		h('div', { class: 'pc-gap' }),
		h('div', { class: 'pc-col right' }, h('div', { class: 'pkw' }, name('MIDI MESSAGE'), kit.lampBar('midi'))));
}

export const jv880 = { glassH: 40, fits: () => ({ wide: false, narrow: false }), build };
