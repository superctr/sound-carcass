// The JV-2080's compact strip: UTILITY, the six soft keys under the graphic glass and EXIT; the dial over the
// cursor keys with SHIFT and UNDO; its mode keys, the three effect switches and the sound keys, and where there is
// room the eight part keys A to H with 1-8/9-16 and RX; the MIDI MESSAGE lamp.

import { h } from '../ui.js';

const LEFT = 96, GLASS_H = 120;
const MODE = [['perform', 'PERFORM', 'blue'], ['patch', 'PATCH', 'orange'], ['rhythm', 'RHYTHM', 'orange'], ['system', 'SYSTEM', '']];
const EFFECTS = [['efx', 'EFX'], ['chorus', 'CHORUS'], ['reverb', 'REVERB']];
const SOUND = [['user', 'USER'], ['card', 'CARD'], ['preset', 'PRESET'], ['exp', 'EXP']];
const PADS = ['a', 'b', 'c', 'd', 'e', 'f', 'g', 'h'];

// how much the window's width has room for: the mode, effect, sound and part keys all (wide), the mode and sound
// keys alone (narrow), or neither
const fits = (kit) => {
	const room = kit.room(LEFT, GLASS_H, 6);
	const wide = room >= 8 * kit.COLUMN + kit.GAP;
	return { wide, narrow: !wide && room >= 4 * kit.COLUMN + kit.GAP };
};

function build(kit, { gw, gh, brand, volume, preview, valueDial, list }) {
	const { key, cap, combo, glass } = kit;
	const { wide, narrow } = fits(kit);
	const modeKeys = MODE.map(([k, l, t]) => key(k, l, 'col', t)), soundKeys = SOUND.map(([k, l]) => key(k, l, 'col'));
	const effectKeys = EFFECTS.map(([k, l]) => key(k, l, 'col'));
	const fkeys = ['utility', 'f1', 'f2', 'f3', 'f4', 'f5', 'f6', 'exit'];
	const flabel = (f) => (f[0] === 'f' ? f.toUpperCase() : f.toUpperCase());
	const pads = h('div', { class: 'pc-row pads' }, PADS.map((p, i) => cap(`part-${p}`, `${p.toUpperCase()}: part ${i + 1}/${i + 9}`)));
	return h('div', { id: 'panel-compact', class: `keys m-${kit.model}` },
		h('div', { class: 'pc-col left' }, brand, volume, preview),
		h('div', { class: 'pc-gap' }),
		h('div', { class: 'pc-col' },
			h('div', { class: 'glass-live big' }, glass(gw, gh, 'glass-fit')),
			// UTILITY, the six soft keys each under its part of the glass, where the screen writes what it does, and EXIT
			h('div', { class: 'pc-row soft', style: { width: `${gw + 8}px` } }, fkeys.map((f) => key(f, flabel(f), 'soft')))),
		h('div', { class: 'pc-col exit' }, list, valueDial),
		h('div', { class: 'pc-col pad' },
			h('div', { class: 'pc-row top' }, key('category', 'CATEGORY', '', 'orange'), combo('shift', 'perform', 'GM', 'GM mode (SHIFT + PERFORM)', '')),
			h('div', { class: 'pc-row' }, key('dec', 'DEC'), key('up', '▲'), key('inc', 'INC')),
			h('div', { class: 'pc-row' }, key('left', '◀'), key('down', '▼'), key('right', '▶')),
			h('div', { class: 'pc-fill' }),
			h('div', { class: 'pc-row small' }, key('shift', 'SHIFT'), key('undo', 'UNDO'), effectKeys)),
		h('div', { class: 'pc-gap' }),
		wide ? h('div', { class: 'pc-col groups' },
			h('div', { class: 'pc-row' }, h('span', { class: 'pgt half' }, 'MODE'), h('span', { class: 'pgt half' }, 'SOUND')),
			h('div', { class: 'pc-row' }, modeKeys, soundKeys),
			h('div', { class: 'pc-row legend' }, PADS.map((p) => h('span', {}, p.toUpperCase()))),
			h('div', { class: 'pc-row legend blue' }, PADS.map((p, i) => h('span', {}, `${i + 1}/${i + 9}`))),
			pads) : null,
		narrow ? h('div', { class: 'pc-col groups' },
			h('span', { class: 'pgt' }, 'MODE'), h('div', { class: 'pc-row' }, modeKeys),
			h('span', { class: 'pgt' }, 'SOUND'), h('div', { class: 'pc-row' }, soundKeys)) : null,
		h('div', { class: 'pc-col right' },
			h('div', { class: 'pkw' }, h('span', { class: 'pn' }, 'MIDI\nMESSAGE'), kit.lampBar('midi')),
			key('part-range', '1-8 / 9-16', '', 'blue'), key('rx', 'RX')));
}

export const jv2080 = { glassH: GLASS_H, fits, build };
