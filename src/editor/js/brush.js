// The Sound Brush (SB-55) docked above a Sound Canvas's full panel, where the host plays it (scgui's): the drawing
// (panel/sb55.png, baked by tools/panel_bake.py --editor with its map, panel/sb55.json), its three digits and its
// lamps as the emulator's Brush shows them (src/scgui/brush.c, in front of the playlist while it is shown), its keys
// through controls.js as the unit's are, and its power switch its standby.  The disk in the slot is the playlist: a
// click on the slot adds files to it.  A recording made with REC is kept where the desktop's dialog says, and put on
// the list.  It stands on the unit on its rubber feet, drawn in the gap they make under its face.

import { h, live, picture, signal, watchSignal } from './ui.js';
import { platform } from './platform.js';
import { makeControls } from './controls.js';
import { SONG_FILES } from './songs.js';

const ask = (request) => {
	try { return JSON.parse(platform.machine(request) || 'null'); } catch { return null; }
};
// the gap under the Brush's face and the feet that make it, in mm of the face
const FEET = 5.0, FOOT_W = 18.0, FOOT_IN = 16.0;

const stamp = () => {
	const d = new Date(), p = (n) => String(n).padStart(2, '0');
	return `${d.getFullYear()}-${p(d.getMonth() + 1)}-${p(d.getDate())} ${p(d.getHours())}.${p(d.getMinutes())}`;
};

export async function makeBrush() {
	if (!platform.machine || !ask('brush'))
		return null;
	const map = await platform.load('panel/sb55.json', 'json');
	if (!map || !map.brush)
		return null;
	const changed = { lamps: signal(), pressed: signal() };
	let st = ask('brush'), saving = false;

	// its keys as the unit's: queued and held with the right button, a pair's other half with it; its power switch a
	// key of the Brush's own, which puts it in standby and wakes it
	const tap = (name) => { ask(`brush-key ${name} 1`); ask(`brush-key ${name} 0`); };
	const P = {
		key: (name, down) => ask(`brush-key ${name} ${down ? 1 : 0}`),
		power: () => tap('power'),
		keys: () => {},
		combos: () => [],
	};
	const controls = makeControls({ model: 'sb55', map, P, changed, dial: () => {}, menu: () => {} });

	// a take left by REC: kept where the dialog says, or dropped
	async function keep() {
		saving = true;
		const path = platform.browse ? await platform.browse({ kind: 'save', title: 'Save the Recording',
			name: `Recording ${stamp()}.mid`, filters: [['Standard MIDI Files', 'mid']] }) : null;
		const got = ask(path ? `brush save ${path}` : 'brush discard');
		if (got && got.error)
			console.warn(got.error);
		saving = false;
	}
	const poll = () => {
		const got = ask('brush');
		if (got && !got.error) {
			const was = st;
			st = got;
			if (!was || was.lamps !== st.lamps || was.digits.join() !== st.digits.join() || was.disk !== st.disk)
				changed.lamps.emit();
			controls.status({ lamps: 0, power: st.standby ? 'off' : 'on' });
			if (st.take && !saving)
				keep();
		}
		platform.timer(poll, 50);
	};
	poll();

	async function addFiles() {
		const paths = platform.browse ? await platform.browse({ kind: 'open-many', title: 'Add Songs',
			filters: SONG_FILES }) : null;
		if (paths)
			ask(`playlist add\n${paths}`);
	}

	function sprite(t, k, pressed = false) {
		const [ax, ay, w, hh, x, y] = t, [AW, AH] = map.atlas;
		return h('div', { style: { position: 'absolute', left: `${x * k}px`, top: `${y * k}px`, width: `${w * k}px`, height: `${hh * k}px`,
			overflow: 'hidden', pointerEvents: 'none' } },
		h('img', { src: `panel/sb55_${pressed ? 'pressed' : 'atlas'}.png`, alt: '',
			style: { position: 'absolute', left: `${-ax * k}px`, top: `${-ay * k}px`, width: `${AW * k}px`, height: `${AH * k}px`, maxWidth: 'none' } }));
	}
	// the digits' segments and the lamps lit, the disk in the slot, the keys held
	const lit = (k) => live([watchSignal(changed.lamps), watchSignal(changed.pressed)], () => {
		const out = [], b = map.brush;
		st.digits.forEach((mask, d) => b.digits[d].forEach((seg, n) => {
			if (seg && (mask >> n) & 1)
				out.push(sprite(seg, k));
		}));
		b.lamps.forEach((l, n) => {
			if (l && (st.lamps >> n) & 1)
				out.push(sprite(l, k));
		});
		if (st.disk && b.disk)
			out.push(sprite(b.disk, k));
		for (const key of map.keys)
			if (key.sprite && controls.shown(key.name))
				out.push(sprite(key.sprite, k, true));
		return h('div', { style: { position: 'absolute', left: '0px', top: '0px' } }, out);
	});

	return {
		// its height, its feet's with it, to its width
		aspect: (map.size[1] + FEET) / map.size[0],
		view(W) {
			const [mw, mh] = map.size, H = Math.round(W * mh / mw), mm = W / mw;
			const px = (v) => `${Math.round(v * mm)}px`;
			const foot = (left) => h('div', { class: 'brush-foot', style: { left: px(left), width: px(FOOT_W), height: px(FEET),
				borderBottomLeftRadius: px(0.8), borderBottomRightRadius: px(0.8) } }, h('div', { class: 'brush-foot-shade' }));
			const over = picture({ w: W, h: H, view: [mw, mh], cls: 'panel-over', watch: [watchSignal(changed.pressed)],
				draw: (g) => {
					// the slot first: the keys over it (EJECT) take the pointer where they lie on it
					const [sx, sy, sw, sh] = map.brush.slot;
					const slot = g.rect(sx, sy, sw, sh, { fill: '#00000000', rx: 0.5, cursor: 'pointer' });
					slot.on = { down: (e) => (e.button === 0 ? addFiles() : false) };
					for (const k of map.keys) {
						const [x, y, w, hh] = k.box;
						g.rect(x, y, w, hh, { fill: '#00000000', rx: 0.5, cursor: 'pointer' }).on = {
							down: (e) => controls.pointerDown(k.name, e), move: controls.pointerMove, up: () => controls.pointerUp(k.name) };
					}
					if (controls.hardPower) {
						const [px, py, pw, ph] = map.power.box;
						g.rect(px, py, pw, ph, { fill: '#00000000', rx: 0.5, cursor: 'pointer' }).on = { down: (e) => (e.button === 0 ? controls.switchPower() : false) };
					}
				} });
			return h('div', { id: 'panel-brush', style: { width: `${W}px`, height: `${H + Math.round(FEET * mm)}px` } },
				h('img', { src: 'panel/sb55.png', alt: 'Sound Brush', style: { position: 'absolute', left: '0px', top: '0px', width: `${W}px`, height: `${H}px` } }),
				lit(W / map.image[0]),
				h('div', { style: { position: 'absolute', left: '0px', top: '0px' } }, over),
				h('div', { class: 'brush-gap', style: { top: `${H}px`, width: `${W}px`, height: px(FEET) } },
					foot(FOOT_IN), foot(mw - FOOT_IN - FOOT_W)));
		},
		blur: controls.blur,
	};
}
