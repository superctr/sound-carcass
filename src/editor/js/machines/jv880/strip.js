// The JV-880's compact strip, its keys one group as the full panel sets them out: the DATA dial over the cursor pair
// (− and + with PARAM SHIFT); PATCH/PERFORM (lit in Patch mode) over TONE SELECT; EDIT, SYSTEM, RHYTHM and UTILITY
// over the tone switches, TONE SWITCH between the two rows and the keys' second names under them.  The glass beside
// them, the MIDI MESSAGE lamp at the right.  It takes the same room at every width.

import { stripOf } from '../../stripkit.js';

// the group's rows, the same heights in every column so that they line up (editor.css tiers): 1 the mode keys' names,
// 2 their caps, 3 TONE SWITCH, 4 the tone switches' numbers, 5 their caps, 6 and 7 the keys' second names
const band = (rows, ...kids) => ({ div: `b b${rows}`, kids });
const row = (rows, ...kids) => ({ div: `b b${rows} r`, kids });
const name = (text, tone = '') => ({ span: `pn ${tone}`, kids: text });
const cell = (...kids) => ({ div: 'c', kids });
const KEYS = [['edit', 'EDIT'], ['system', 'SYSTEM'], ['rhythm', 'RHYTHM'], ['utility', 'UTILITY']];

const cursor = { col: 'packed', kids: [
	band('123', { div: 'pkw', kids: [name('DATA'), { knob: 38 }] }),
	band(4, name('◀ CURSOR ▶')),
	row(5, { cap: ['left', 'Cursor left / −'] }, { cap: ['right', 'Cursor right / +'] }),
	row(6, cell(name('−')), cell(name('+'))),
	band(7, { div: 'shift-rule', kids: { i: null } })] };
const mode = { col: 'packed', kids: [
	band(1, { span: 'pn', kids: [name('PATCH', 'orange'), '\n', name('PERFORM', 'blue')] }),
	band(2, { cap: ['perform', 'PATCH/PERFORM'] }),
	band(34, name('TONE\nSELECT', 'orange')),
	band(5, { cap: ['tone-select', 'TONE SELECT'] }),
	band(6),
	band(7, name('PARAM SHIFT'))] };
const tones = { col: 'packed', kids: [
	row(1, ...KEYS.map(([, t]) => cell(name(t)))),
	row(2, ...KEYS.map(([k, t]) => ({ cap: [k, t] }))),
	band(3, { div: 'tsw', kids: [{ i: null }, { span: 'pgt orange', kids: 'TONE SWITCH' }, { i: null }] }),
	row(4, ...[1, 2, 3, 4].map((n) => cell(name(String(n), 'orange')))),
	row(5, ...['a', 'b', 'c', 'd'].map((x, i) => ({ cap: [`part-${x}`, `Tone switch ${i + 1}`] }))),
	row(6, cell(name('MUTE', 'blue')), cell(name('MONITOR', 'blue')), cell(name('INFO', 'blue')), cell()),
	row(7, cell(), cell(), cell(name('COMPARE')), cell(name('ENTER')))] };

export const jv880 = stripOf({
	face: 'black', glassH: 40,
	nodes: [
		{ col: 'left', kids: ['brand', 'volume', 'preview'] },
		'gap',
		{ col: 'mid', kids: 'glass' },
		{ row: 'tiers', kids: [cursor, mode, tones] },
		'gap',
		{ col: 'right', kids: { div: 'pkw', kids: [name('MIDI MESSAGE'), { lamp: 'midi' }] } },
	],
});
