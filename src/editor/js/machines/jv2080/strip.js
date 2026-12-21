// The JV-2080's compact strip: UTILITY, the six soft keys under the graphic glass and EXIT; the dial over the
// cursor keys with SHIFT and UNDO; its mode keys, the three effect switches and the sound keys, and where there is
// room the eight part keys A to H with 1-8/9-16 and RX; the MIDI MESSAGE lamp.

import { stripOf } from '../../stripkit.js';

const MODE = [['perform', 'PERFORM', 'blue'], ['patch', 'PATCH', 'orange'], ['rhythm', 'RHYTHM', 'orange'], ['system', 'SYSTEM', '']];
const EFFECTS = [['efx', 'EFX'], ['chorus', 'CHORUS'], ['reverb', 'REVERB']];
const SOUND = [['user', 'USER'], ['card', 'CARD'], ['preset', 'PRESET'], ['exp', 'EXP']];
const PADS = ['a', 'b', 'c', 'd', 'e', 'f', 'g', 'h'];
const SOFT = ['utility', 'f1', 'f2', 'f3', 'f4', 'f5', 'f6', 'exit'];

const modeKeys = MODE.map(([k, l, t]) => ({ key: [k, l, 'col', t] })), soundKeys = SOUND.map(([k, l]) => ({ key: [k, l, 'col'] }));

export const jv2080 = stripOf({
	face: 'black', glassH: 120,
	// the mode, effect, sound and part keys all (wide), the mode and sound keys alone (narrow), or neither
	room: { left: 96, gaps: 6, wide: [8, 0, 1], narrow: [4, 0, 1] },
	nodes: [
		{ col: 'left', kids: ['brand', 'volume', 'preview'] },
		'gap',
		// UTILITY, the six soft keys each under its part of the glass, where the screen writes what it does, and EXIT
		{ col: '', kids: ['glass', { row: 'soft', style: { width: 'glass' }, kids: SOFT.map((f) => ({ key: [f, f.toUpperCase(), 'soft'] })) }] },
		{ col: 'exit', kids: ['list', 'dial'] },
		{ col: 'pad', kids: [
			{ row: 'top', kids: [{ key: ['category', 'CATEGORY', '', 'orange'] }, { combo: ['shift', 'perform', 'GM', 'GM mode (SHIFT + PERFORM)', ''] }] },
			{ row: '', kids: [{ key: ['dec', 'DEC'] }, { key: ['up', '▲'] }, { key: ['inc', 'INC'] }] },
			{ row: '', kids: [{ key: ['left', '◀'] }, { key: ['down', '▼'] }, { key: ['right', '▶'] }] },
			'fill',
			{ row: 'small', kids: [{ key: ['shift', 'SHIFT'] }, { key: ['undo', 'UNDO'] }, EFFECTS.map(([k, l]) => ({ key: [k, l, 'col'] }))] }] },
		'gap',
		{ wide: { col: 'groups', kids: [
			{ row: '', kids: [{ span: 'pgt half', kids: 'MODE' }, { span: 'pgt half', kids: 'SOUND' }] },
			{ row: '', kids: [modeKeys, soundKeys] },
			{ row: 'legend', kids: PADS.map((p) => ({ span: null, kids: p.toUpperCase() })) },
			{ row: 'legend blue', kids: PADS.map((p, i) => ({ span: null, kids: `${i + 1}/${i + 9}` })) },
			{ row: 'pads', kids: PADS.map((p, i) => ({ cap: [`part-${p}`, `${p.toUpperCase()}: part ${i + 1}/${i + 9}`] })) }] } },
		{ narrow: { col: 'groups', kids: [
			{ span: 'pgt', kids: 'MODE' }, { row: '', kids: modeKeys },
			{ span: 'pgt', kids: 'SOUND' }, { row: '', kids: soundKeys }] } },
		{ col: 'right', kids: [
			{ div: 'pkw', kids: [{ span: 'pn', kids: 'MIDI\nMESSAGE' }, { lamp: 'midi' }] },
			{ key: ['part-range', '1-8 / 9-16', '', 'blue'] }, { key: ['rx', 'RX'] }] },
	],
});
