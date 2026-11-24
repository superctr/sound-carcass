// The XVs' compact strip: its own left half (the glass, the function keys and what is beside them) and the right half
// the two share (the cursor keys, the mode, library and part keys, MIDI MESSAGE and PART SELECT).

import { h } from '../ui.js';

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

// an XV's strip: `keys` function keys (the XV-5080's six soft keys under its graphic glass, the XV-3080's eight in
// two fours), `parts` rows of part keys, `enter` the key beside SHIFT, `left` the width of what is left of the glass
function strip({ glassH, keys, parts, enter, left }) {
	// how much the window's width has room for: the mode, library and part keys all (wide), the mode and library
	// keys alone (narrow), or neither
	const fits = (kit) => {
		const room = kit.room(left, glassH, keys === 8 ? 7 : 6);
		const wide = room >= 8 * kit.COLUMN + kit.GAP;
		return { wide, narrow: !wide && room >= 4 * kit.COLUMN + kit.GAP };
	};
	function build(kit, { gw, gh, brand, volume, preview, valueDial, list }) {
		const { key, cap, combo, glass } = kit;
		// what the window's width leaves for the mode, library and part keys: all of them in eight columns, the mode
		// keys above the parts 1-4 and the library's above 5-8; or the mode and library keys alone, one row over the
		// other; or neither.  What is left over still widens the two gaps (pc-gap) either side of the glass and keys.
		const { wide, narrow } = fits(kit);
		const modeKeys = MODE.map(([k, l, t]) => key(k, l, 'col', t)), libraryKeys = LIBRARY.map(([k, l]) => key(k, l, 'col'));
		const nums = (from, apart) => PADS.map((p, i) => h('span', {}, `${from + i}/${from + i + apart}`));
		const fkeys = Array.from({ length: keys }, (_, i) => `f${i + 1}`);
		// the part keys as the panel prints them: the letters above, the parts between the rows, the tone keys below
		const pads = (row) => h('div', { class: 'pc-row pads' }, PADS.map((p, i) => cap(row ? `part-${i + 9}` : `part-${p}`, `Part ${PADS.length * (row || 0) + i + 1}`)));
		const toneLegend = (text) => h('div', { class: 'tone' },
			h('div', { class: 'tone-n' }, [1, 2, 3, 4].map((n) => h('span', {}, String(n)))), h('span', { class: 'pn orange' }, text));
		const leftHalf = keys === 6 ? [
			h('div', { class: 'pc-col left' }, brand, volume, preview, key('system', 'SYSTEM/UTILITY', 'wide')),
			h('div', { class: 'pc-gap' }),
			h('div', { class: 'pc-col' },
				h('div', { class: 'glass-live big' }, glass(gw, gh, 'glass-fit')),
				// the soft keys each under its sixth of the glass, where the screen writes what it does
				h('div', { class: 'pc-row soft', style: { width: `${gw + 8}px` } }, fkeys.map((f, i) => key(f, `F${i + 1}`, 'soft')))),
			h('div', { class: 'pc-col exit' }, list, valueDial, key('exit', 'EXIT')),
		] : [
			h('div', { class: 'pc-col left' }, brand, volume, preview),
			h('div', { class: 'pc-gap' }),
			h('div', { class: 'pc-col sysutil' }, key('palette', 'PALETTE'), key('system', 'SYSTEM'), key('utility', 'UTILITY')),
			h('div', { class: 'pc-col' },
				h('div', { class: 'glass-live big' }, glass(gw, gh, 'glass-fit')),
				h('div', { class: 'pc-fill' }),
				// the function keys in their two fours under the glass, each with what it does in each mode
				h('div', { class: 'pc-row fkeys', style: { width: `${gw + 8}px` } }, fkeys.map((f, i) =>
					h('div', { class: `pkw soft${i === 4 ? ' second' : ''}` },
						F_LEGENDS.map(([tone, names]) => h('span', { class: `pn small ${tone}` }, names[i])), cap(f, `F${i + 1}`))))),
			h('div', { class: 'pc-col exit' }, list, valueDial, key('exit', 'EXIT')),
		];
		return h('div', { id: 'panel-compact', class: `keys m-${kit.model}` },
			leftHalf,
			h('div', { class: 'pc-col pad' },
				h('div', { class: 'pc-row top' }, key('patch-finder', 'PATCH\nFINDER', '', 'orange'), combo('exit', 'left', 'DEMO', 'Demo (EXIT + ◀)', '')),
				h('div', { class: 'pc-row' }, key('dec', 'DEC'), key('up', '▲'), key('inc', 'INC')),
				h('div', { class: 'pc-row' }, key('left', '◀'), key('down', '▼'), key('right', '▶')),
				h('div', { class: 'pc-fill' }),
				h('div', { class: 'pc-row small' }, key('shift', 'SHIFT'), enter === 'enter' ? [key('enter', 'ENTER'), key('undo', 'UNDO')]
					: [key('undo', 'UNDO'), key('disk', 'DISK')], key('effects', 'EFFECTS'))),
			h('div', { class: 'pc-gap' }),
			wide ? h('div', { class: 'pc-col groups' },
				h('div', { class: 'pc-row' }, h('span', { class: 'pgt half' }, 'MODE'), h('span', { class: 'pgt half' }, 'SOUND LIBRARY')),
				h('div', { class: 'pc-row' }, modeKeys, libraryKeys),
				h('div', { class: 'pc-row legend' }, PADS.map((p) => h('span', {}, p.toUpperCase()))),
				parts === 2 ? [pads(0), h('div', { class: 'pc-row legend blue' }, nums(1, 16)), h('div', { class: 'pc-row legend blue' }, nums(9, 16)), pads(1)]
					: [h('div', { class: 'pc-row legend blue' }, nums(1, 8)), pads(0)],
				h('div', { class: 'pc-row tones' }, toneLegend('TONE SWITCH'), toneLegend('TONE SELECT'))) : null,
			narrow ? h('div', { class: 'pc-col groups' },
				h('span', { class: 'pgt' }, 'MODE'), h('div', { class: 'pc-row' }, modeKeys),
				h('span', { class: 'pgt' }, 'SOUND LIBRARY'), h('div', { class: 'pc-row' }, libraryKeys)) : null,
			h('div', { class: 'pc-col right' },
				h('div', { class: 'pkw' }, h('span', { class: 'pn' }, 'MIDI\nMESSAGE'), h('div', { class: 'prx' }, cap('midi-message', 'MIDI MESSAGE'), h('span', { class: 'rx' }, 'RX'))),
				key('part-select', parts === 2 ? 'PART\nSELECT' : 'PART SELECT\n1-8 / 9-16', '', 'blue')));
	}
	return { glassH, fits, build };
}

export const xv5080 = strip({ glassH: 120, keys: 6, parts: 2, enter: 'disk', left: 96 + 56 });
export const xv3080 = strip({ glassH: 40, keys: 8, parts: 1, enter: 'enter', left: 96 + 52 + 60 });
