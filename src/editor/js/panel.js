// The unit's panel above the editor, in one of four views:
//   full     the rack drawing (panel/<model>.png, baked by tools/panel_bake_rack.py with its map of the keys, lamps,
//            knob, dial and glass in mm, panel/<model>.json) scaled to the window, with the glass, the lamps and the
//            volume knob's pointer drawn over it;
//   compact  a strip of the keys a player needs beside the glass, more of them as the window is wider (the machine's
//            description's `strip`, drawn by stripkit.js from this module's keys, knob, dial and glass); on a
//            sampler with a CRT (`crt`), the CRT beside the RC-100 instead, the host's pointer over the picture the
//            firmware's own;
//   sb55     a half-rack Sound Canvas's full panel with the Sound Brush docked above it (brush.js), which runs the
//            playlist while it is shown;
//   none     nothing.
// The keys, the dial and the knob play the emulated unit's own (platform.panel) where the host has one; elsewhere
// (the web) the full panel is a picture and the compact strip the glass and a MIDI lamp.

import { h, live, picture, signal, watchSignal, wheelStep } from './ui.js';
import { platform } from './platform.js';
import { makeControls, HOLD } from './controls.js';
import { makeBrush } from './brush.js';
import { describe } from './machine_kit.js';
import { view } from './view.js';


export async function makePanel({ model, name, strip, compact, crt = false, lcd, textGlass, midiLamp, editor, controllers = null, media = null, monitor = () => false, switchingOn, switchedOn, switchingOff, powered }) {
	const P = platform.panel || null;
	const map = await platform.load(`panel/${model}.json`, 'json');
	const keys = map ? Object.fromEntries(map.keys.map((k) => [k.name, k])) : {};
	const changed = { lamps: signal(), pressed: signal(), volume: signal(), dial: signal(), size: signal(), frame: signal(), shape: signal(), window: signal(),
		remote: signal(), remotePressed: signal(), remoteDial: signal(), video: signal(), capture: signal() };
	// a machine the Sound Brush sits on (machine.underBrush)
	const brush = P && map && describe(model).underBrush ? await makeBrush() : null;

	// ---------------------------------------------------------------- the glass, at any size
	// The host draws the glass at a whole number of pixels a dot pitch, with the gaps between the dots, at least as
	// many as the glass has on the screen, and the canvas filters that down to its size; a frame of a pixel a dot
	// (the web's) has each dot made a square of whole pixels here instead.  Over the full panel the frame is the
	// dots alone, for the drawing's own glass to show through.
	let raw = null;                 // the frame, { width, height, rgba }
	let want = 1;                   // the pitch the glass on the page asks for
	let wantClear = false;          // and whether it lies over the panel drawing's glass
	const scaled = new Map();       // dot -> a frame of a pixel a dot with each dot a square of that many pixels
	const pitchOf = (f) => Math.max(1, Math.round(f.width / lcd.width));
	function dots(dot) {
		let px = scaled.get(dot);
		if (px || !raw)
			return px;
		const w = raw.width, out = new Uint32Array(w * dot * raw.height * dot);
		const src = new Uint32Array(raw.rgba.buffer, raw.rgba.byteOffset, w * raw.height);
		for (let y = 0; y < raw.height; y++) {
			const row = y * dot * w * dot;
			for (let x = 0; x < w; x++)
				out.fill(src[y * w + x], row + x * dot, row + x * dot + dot);
			for (let k = 1; k < dot; k++)
				out.copyWithin(row + k * w * dot, row, row + w * dot);
		}
		px = new Uint8Array(out.buffer);
		scaled.set(dot, px);
		return px;
	}
	// the glass w x h on the page, drawn again at the frame's own size when that changes
	// the CRT's picture while the machine is off
	let crtBlack = null;
	const blackOf = (w, h) => {
		if (!crtBlack || crtBlack.length !== w * h * 4)
			crtBlack = new Uint8Array(w * h * 4).map((_, i) => (i % 4 === 3 ? 255 : 0));
		return crtBlack;
	};
	function glass(w, h, cls, clear = false) {
		if (!lcd)
			return textGlass;
		const pitch = Math.max(1, Math.ceil(h * (window.devicePixelRatio || 1) / lcd.height));
		if (pitch !== want || clear !== wantClear) {
			want = pitch;
			wantClear = clear;
			platform.timer(() => fetchFrame(), 0);
		}
		return live(watchSignal(changed.shape), () => {
			const blow = !raw || pitchOf(raw) > 1 ? 1 : Math.max(1, Math.ceil(h / lcd.height));
			const vw = raw ? raw.width * blow : lcd.width, vh = raw ? raw.height * blow : lcd.height;
			return picture({ w, h, view: [vw, vh], raster: true, cls, watch: watchSignal(changed.frame),
				draw: (g) => {
					const px = raw && (blow > 1 ? dots(blow) : raw.rgba);
					if (px)
						g.image(0, 0, vw, vh, { width: vw, height: vh, rgba: px });
				} });
		});
	}
	async function fetchFrame() {
		const f = await lcd.frame(want, wantClear);
		if (!f || f.rgba.length < f.width * f.height * 4)
			return;
		const shape = !raw || raw.width !== f.width || raw.height !== f.height;
		raw = f;
		scaled.clear();
		if (shape)
			changed.shape.emit();
		changed.frame.emit();
	}
	// the glass fetched again each frame the display shows, where it is drawn
	const drawn = !platform.drawn || platform.drawn();
	if (lcd && drawn) {
		const tick = async () => {
			await fetchFrame();
			requestAnimationFrame(tick);
		};
		tick();
	}

	// ---------------------------------------------------------------- the unit's keys, lamps, dial and knob
	// the keys, whoever presses them (controls.js), and the combinations of one asked for in a menu at the pointer
	const controls = makeControls({ model, map, P, changed, dial: (steps) => turn(steps), menu: (name, at) => comboMenu(name, at), switchingOn, switchedOn, switchingOff, powered });
	const shownDown = controls.shown;
	// the lamps, of the glass whether the display is on and the Sound Canvases' L and R marks are lit, whether
	// the machine is switched on (on, off or booting), and a glass's row of segment digits (the SC-880's: a byte a
	// digit, segments a to g in bits 0 to 6 and the point in bit 7)
	// and the RC-100's lamps, whether a disk is in the drive, a card in the card slot with its switch at PROTECT and a
	// PCM card in its slot, where the machine has them
	let lamps = 0, dim = 0, display = true, marks = false, power = 'on', segments = '', remote = 0, floppy = false;
	let card = false, protect = false, pcm = false;
	if (P) {
		const poll = () => {
			const v = P.lamps();
			const segs = v && v.segments ? v.segments.join(',') : '';
			const rv = v && v.power === 'off' ? 0 : v && v.remote;
			if (rv != null && rv !== remote) {
				remote = rv;
				changed.remote.emit();
			}
			// a disk stays in the drive while the machine is off
			const off = v && v.power !== 'on';
			const fl = off ? floppy : !!(v && v.floppy);
			// and the cards in their slots
			const cd = off ? card : !!(v && v.card), pr = off ? protect : !!(v && v.protect), pc = off ? pcm : !!(v && v.pcm);
			if (v != null && (v.lamps !== lamps || (v.dim || 0) !== dim || v.display !== display || v.marks !== marks || v.power !== power || segs !== segments || fl !== floppy
				|| cd !== card || pr !== protect || pc !== pcm)) {
				({ lamps, display, marks, power } = v);
				dim = v.dim || 0;
				floppy = fl;
				card = cd;
				protect = pr;
				pcm = pc;
				segments = segs;
				controls.status(v);
				changed.lamps.emit();
			}
			platform.timer(poll, 50);
		};
		poll();
	}
	// a lamp's bit lit
	const lampOn = (n) => n != null && n < 32 && ((lamps >>> n) & 1) === 1;
	// a lit lamp the firmware drives below full, drawn at half
	const lampAlpha = (n) => n != null && n < 32 && ((dim >>> n) & 1) === 1 ? 0.45 : 1;
	const lit = (name) => {
		const k = keys[name];
		return lampOn(k && k.lamp ? k.lamp.led : null);
	};

	// the combinations a key takes part in, a menu at the pointer to choose one from; each one's keys shown pressed
	// while the pointer is over it
	function comboMenu(name, at) {
		const list = controls.combosOf(name), k = keys[name];
		const title = (k && k.label) || name.replace(/-left$/, ' ◀').replace(/-right$/, ' ▶').toUpperCase().replace(/-/g, ' ');
		const hover = (c, on) => controls.highlight(on ? c : null);
		const d = view.dialog(() => [h('div', { class: 'menu-head' }, title),
			...(list.length ? list.map((c) => h('div', { class: 'combo', title: `${c.effect} (${c.page})`,
				onpointerenter: () => hover(c, true), onpointerleave: () => hover(c, false),
				onclick: () => { hover(c, false); d.close(); controls.play(c); } },
			h('div', {}, h('b', {}, c.name), c.mode ? h('span', { class: 'hint' }, ` · ${c.mode}`) : null),
			h('div', { class: 'combo-keys' }, c.text)))
				: [h('div', { class: 'hint combo' }, 'No combination with this key in the manuals.')])],
		{ cls: 'ctxmenu', at, onClose: () => hover(null, false) });
	}
	let volume = P ? P.volume(null) : 127;
	function setVolume(v) {
		v = Math.max(0, Math.min(127, Math.round(v)));
		if (v === volume)
			return;
		volume = P.volume(v);
		changed.volume.emit();
	}
	// the VALUE dial turned, and how far it has turned in all: a drawn dial's knurl turns with it
	let dialAt = 0;
	function turn(steps) {
		P.dial(steps);
		dialAt += steps;
		changed.dial.emit();
	}
	// the VALUE dial (or another, `by` turning it): dragged up (or the wheel) clockwise, a detent every 6 pixels; pressed
	// and let go in place, its push
	function dialOn(push, by = turn) {
		let sent = 0;
		return {
			down: () => { sent = 0; },
			move: (e) => {
				const steps = Math.trunc(-e.dy / 6);
				if (steps !== sent) {
					by(steps - sent);
					sent = steps;
				}
			},
			up: (e) => { if (Math.abs(e.dx) + Math.abs(e.dy) < 3 && push) controls.tap(push); },
			wheel: (e) => (wheelStep(e) ? by(wheelStep(e)) : false),
		};
	}
	// the encoders beside the glass (the SD-90's V1-V3): dragged up (or the wheel) clockwise, a detent every 6 pixels;
	// their pointers turn a 24th of a turn a detent
	const encoderAt = {};
	const encoders = (map && map.knobs || []).filter((k) => /^v\d$/.test(k.name));
	// a pointer the map gives whole (`from` and `to`, mm from the centre) with the notch in the cap over it
	function knobMarks(g, k, a) {
		const [cx, cy] = k.centre, pt = k.pointer, at = (r) => [cx + r * Math.cos(a), cy - r * Math.sin(a)];
		g.line(...at(pt.from), ...at(pt.to), { stroke: pt.colour || '#ececec', width: pt.width || 0.6, cap: 'butt' });
		if (pt.notch)
			g.line(...at(pt.notch[0]), ...at(pt.notch[1]), { stroke: pt.notchColour || '#101114', width: (pt.width || 0.6) * 1.1, cap: 'butt' });
	}
	function encoderTurn(name, steps) {
		if (!steps || !P || !P.knob)
			return;
		P.knob(Number(name.slice(1)) - 1, steps);
		encoderAt[name] = (encoderAt[name] || 0) + steps;
		changed.dial.emit();
	}
	function encoderOn(name) {
		let sent = 0;
		return {
			down: () => { sent = 0; },
			move: (e) => {
				const steps = Math.trunc(-e.dy / 6);
				if (steps !== sent) {
					encoderTurn(name, steps - sent);
					sent = steps;
				}
			},
			wheel: (e) => (wheelStep(e) ? encoderTurn(name, wheelStep(e)) : false),
		};
	}
	// the VOLUME knob's menu at the pointer, on a machine with a model of its analog circuits: "Analog simulation",
	// ticked while on, which turns it on or off; on a stage with several variants the item is a heading instead, with
	// Off and each variant under it, the one in use ticked (MACHINE's Hardware page has the same control)
	function knobMenu(at) {
		const a = P && P.analog ? P.analog() : null;
		if (!a)
			return;
		const tick = (on, text) => [h('span', { class: 'tick' }, on ? '✓' : ''), text];
		const item = (on, text, act) => h('div', { class: 'combo', title: 'The model of the unit’s analog circuits; without it the outputs are the converter’s words',
			onclick: () => { d.close(); act(); if (view.analogChanged) view.analogChanged(); } }, tick(on, text));
		const d = view.dialog(() => (a.forced_off ? [h('div', { class: 'hint combo' }, 'Analog simulation is left out for this run (--no-analog).')]
			: a.variants.length > 1 ? [
				h('div', { class: 'menu-head' }, 'ANALOG SIMULATION'),
				item(!a.on, 'Off', () => P.analog(false)),
				...a.variants.map((v) => item(a.on && v === a.variant, v[0].toUpperCase() + v.slice(1), () => { P.analogVariant(v); P.analog(true); })),
			] : [item(a.on, 'Analog simulation', () => P.analog(!a.on))]), { cls: 'ctxmenu', at });
	}
	// the VOLUME knob: dragged up and down; held, its push (PHRASE PREVIEW, which plays while it is held); a right
	// click opens its menu
	function knobOn(push) {
		let from = 0;
		return {
			down: (e) => {
				if (e && e.button === 2) {
					knobMenu({ x: e.clientX, y: e.clientY });
					return false;
				}
				from = volume;
				if (push)
					controls.take(push, 'knob');
				return true;
			},
			move: (e) => setVolume(from - e.dy / 1.5),
			up: () => { if (push) controls.give(push, 'knob'); },
			wheel: (e) => (wheelStep(e) ? setVolume(volume + 4 * wheelStep(e)) : false),
		};
	}
	const KNOB_FROM = 225, KNOB_TRAVEL = 270;    // degrees: the pointer at 0 and how far it turns to 127
	const knobAngle = () => ((KNOB_FROM - KNOB_TRAVEL * volume / 127) * Math.PI) / 180;
	// the knobs that send a keyboard port's controllers (the Fantom's REALTIME CONTROL 1-4, CC16-CC19), 0 to 127 and
	// at rest in the middle, as the unit's own rest: dragged up and down, or the wheel
	const realtime = controllers ? (map && map.knobs || []).filter((k) => /^rtc\d$/.test(k.name)) : [];
	const realtimeAt = Object.fromEntries(realtime.map((k) => [k.name, 64]));
	function realtimeSet(name, v) {
		v = Math.max(0, Math.min(127, Math.round(v)));
		if (v === realtimeAt[name])
			return;
		realtimeAt[name] = v;
		controllers([0xb0, 15 + Number(name.slice(3)), v]);
		changed.dial.emit();
	}
	function realtimeOn(name) {
		let from = 0;
		return {
			down: () => { from = realtimeAt[name]; },
			move: (e) => realtimeSet(name, from - e.dy / 1.5),
			wheel: (e) => (wheelStep(e) ? realtimeSet(name, realtimeAt[name] + 4 * wheelStep(e)) : false),
		};
	}
	// the input's knobs (a sampler's REC LEVEL, the S-770's L and R and SENS): dragged up and down or the wheel, where
	// the host keeps them; a ring round the volume knob (the S-760's REC LEVEL) takes the pointer outside that knob
	const levels = P && P.level ? (map && map.knobs || []).filter((k) => /^(rec-level(-[lr])?|sens)$/.test(k.name) && P.level(k.name) != null) : [];
	const levelAt = Object.fromEntries(levels.map((k) => [k.name, P.level(k.name)]));
	const ringOf = (k) => !!(map.knob && Math.hypot(k.centre[0] - map.knob.centre[0], k.centre[1] - map.knob.centre[1]) < 0.5 && k.r > map.knob.r);
	const innerOf = () => map.knob.r;
	function levelSet(name, v) {
		v = Math.max(0, Math.min(127, Math.round(v)));
		if (v === levelAt[name])
			return;
		levelAt[name] = P.level(name, v) ?? v;
		changed.dial.emit();
	}
	function levelOn(name) {
		let from = 0;
		return {
			down: () => { from = levelAt[name]; },
			move: (e) => levelSet(name, from - e.dy / 1.5),
			wheel: (e) => (wheelStep(e) ? levelSet(name, levelAt[name] + 4 * wheelStep(e)) : false),
		};
	}
	// a VOLUME slider (the Fantom's) is the volume, its cap drawn where it stands: at the top of its travel for 127,
	// the travel the slot less the cap's height about its middle
	const slider = map && (map.sliders || []).find((x) => x.name === 'volume');
	function sliderOn() {
		let from = 0;
		const travel = capTravel(slider)[1];
		return {
			down: () => { from = volume; },
			move: (e, s) => setVolume(from - e.dy / (s * travel) * 127),
			wheel: (e) => (wheelStep(e) ? setVolume(volume + 4 * wheelStep(e)) : false),
		};
	}

	// the controls that stand where they are put (the Korgs' VALUE, the map's `analog`): where each stands, 0-1023, as
	// the machine has it, asked once it answers; dragged up and down, a knob's whole travel in KNOB_DRAG pixels and a
	// slider's along its slot, or the wheel a step of the map's `steps` (127 across the travel where it gives none: a
	// 0-127 parameter's)
	const controlAt = {};
	const KNOB_DRAG = 300, CONTROL_STEPS = 127;
	function controlOf(n) {
		if (controlAt[n] == null && P && P.control) {
			const v = P.control(n);
			if (v != null)
				controlAt[n] = v;
		}
		return controlAt[n] != null ? controlAt[n] : 512;
	}
	function controlSet(n, v) {
		v = Math.max(0, Math.min(1023, Math.round(v)));
		if (v === controlOf(n))
			return;
		controlAt[n] = P.control(n, v) ?? v;
		changed.dial.emit();
	}
	function controlOn(k, travel) {
		const n = k.analog, step = 1023 / (k.steps || CONTROL_STEPS);
		let from = 0;
		return {
			down: () => { from = controlOf(n); },
			move: (e) => controlSet(n, from - e.dy * 1023 / travel),
			wheel: (e) => (wheelStep(e) ? controlSet(n, (Math.round(controlOf(n) / step) + wheelStep(e)) * step) : false),
		};
	}
	// a slider's cap: where it is drawn at the top of its travel and how far it travels (the map's `travel`, the cap's
	// top at either end; else the cap as drawn is at the top, as far from the slot's end as it can go at the bottom)
	const capTravel = (sl) => (sl.travel ? [sl.travel[0], sl.travel[1] - sl.travel[0]]
		: [sl.cap[1], sl.slot[3] - 2 * (sl.cap[1] + sl.cap[3] / 2 - sl.slot[1])]);

	// ---------------------------------------------------------------- a drawn panel's sprites
	// A Sound Canvas's panel is a picture with what changes on it as sprites of an atlas (tools/panel_bake.py
	// --editor): each [x, y, w, h] in the atlas and [x, y] on the panel, in the picture's pixels, which are k of the
	// page's; a key held, and the knob or the dial while its push is, from the darkened atlas
	function sprite(t, k, pressed = false, file = pressed ? 'pressed' : 'atlas', size = map.atlas, who = model, alpha = 1) {
		const [ax, ay, w, hh, x, y] = t, [AW, AH] = size;
		return h('div', { style: { position: 'absolute', left: `${x * k}px`, top: `${y * k}px`, width: `${w * k}px`, height: `${hh * k}px`,
			overflow: 'hidden', pointerEvents: 'none', opacity: alpha } },
		h('img', { src: `panel/${who}_${file}.png`, alt: '',
			style: { position: 'absolute', left: `${-ax * k}px`, top: `${-ay * k}px`, width: `${AW * k}px`, height: `${AH * k}px`, maxWidth: 'none' } }));
	}
	// the lamps to show: those lit, and a two-colour lamp's mix (`leds`: the SC-88Pro's USER INST, the Fantom's BEAT) in
	// place of its dies while all of them are lit
	const coveredBy = (m, on) => new Set((m.lamps || []).filter((l) => l.leds && l.leds.every(on)).flatMap((l) => l.leds));
	const shownLamps = (on, m = map) => {
		const covered = coveredBy(m, on);
		return (m.lamps || []).filter((l) => l.sprite && (l.leds ? l.leds.every(on) : on(l.led) && !covered.has(l.led)));
	};
	// the unlit glass while the display is off, else the glass's L and R marks; the lamps lit; the keys held; the knob's
	// pointer and the dial's knurl where they stand
	const sprites = (k) => live([watchSignal(changed.lamps), watchSignal(changed.pressed), watchSignal(changed.volume), watchSignal(changed.dial)], () => {
		const out = [], on = lampOn;
		if (!display && map.off)
			out.push(sprite(map.off, k));
		else if (marks && map.mark_l)
			out.push(sprite(map.mark_l, k), sprite(map.mark_r, k));
		for (const l of shownLamps(on))
			out.push(sprite(l.sprite, k, false, undefined, undefined, undefined, l.leds ? 1 : lampAlpha(l.led)));
		for (const key of map.keys)
			if (key.sprite && shownDown(key.name))
				out.push(sprite(key.sprite, k, true));
		const kf = map.knob && map.knob.frames, df = map.dial && map.dial.frames;
		if (kf)
			out.push(sprite(kf[Math.round(volume / 127 * (kf.length - 1))], k, shownDown('preview')));
		if (df)
			out.push(sprite(df[((dialAt % df.length) + df.length) % df.length], k, shownDown('value')));
		return h('div', { style: { position: 'absolute', left: '0px', top: '0px' } }, out);
	});

	// a rack's or a Studio Canvas's lamps lit, each its lens with its glow and shine from the lamps' atlas
	// (tools/panel_bake_rack.py)
	// (a key's lamp left out where both dies of its two-colour lens show as one), a disk in the drive, and the cards in
	// their slots, a RAM card's switch drawn over it where it is at PROTECT
	const drawnLamps = (k, m, on, who, own = who === model) => {
		const out = [], covered = coveredBy(m, on);
		for (const l of shownLamps(on, m))
			out.push(sprite(l.sprite, k, false, 'lamps', m.lamp_atlas, who, l.leds ? 1 : lampAlpha(l.led)));
		for (const key of m.keys)
			if (key.lamp && key.lamp.sprite && on(key.lamp.led) && !covered.has(key.lamp.led))
				out.push(sprite(key.lamp.sprite, k, false, 'lamps', m.lamp_atlas, who, lampAlpha(key.lamp.led)));
		if (own && m.disk && m.disk.sprite && floppy)
			out.push(sprite(m.disk.sprite, k, false, 'lamps', m.lamp_atlas, who));
		for (const c of (own && m.cards) || [])
			if (c.sprite && (c.name === 'pcm' ? pcm : card)) {
				out.push(sprite(c.sprite, k, false, 'lamps', m.lamp_atlas, who));
				if (c.protect && c.protect.sprite && protect)
					out.push(sprite(c.protect.sprite, k, false, 'lamps', m.lamp_atlas, who));
			}
		if (own && m.off && m.off.sprite && power === 'off')
			out.push(sprite(m.off.sprite, k, false, 'lamps', m.lamp_atlas, who));
		return h('div', { style: { position: 'absolute', left: '0px', top: '0px' } }, out);
	};
	const lampSprites = (k) => live([watchSignal(changed.lamps)], () => drawnLamps(k, map, lampOn, model, true));

	// ---------------------------------------------------------------- the floppy drive
	// a disk image chosen in the desktop's file dialog and put in the drive, the disk there taken out by the eject key;
	// the dialog starts where the last one was found
	let diskDir = null;
	const putDisk = (path) => {
		if (media)
			return media.insert('fd', path);
		const why = P.floppy(path);
		if (why)
			console.log(`floppy: ${why}`);
	};
	async function insertDisk() {
		if (!platform.browse)
			return;
		const path = await platform.browse({ kind: 'open', title: 'A floppy disk image', start: diskDir || undefined,
			filters: [['Floppy images', 'img,ima,out,dsk']] });
		if (!path)
			return;
		diskDir = path.replace(/[^/]*$/, '');
		putDisk(path);
	}
	function ejectDisk() {
		putDisk(null);
	}

	// ---------------------------------------------------------------- the card slots
	// the slot of the DATA or MEMORY card ('card') and the PCM card's ('pcm'), where the host changes the card while
	// the machine runs (scgui): a click takes the card out, or with none in asks the desktop's file dialog for one; the
	// dialog starts where the last card was found, else in the player's folder of them
	const slotOf = (c) => (c.name === 'pcm' ? 'pcm' : 'card');
	const SLOT_NAMES = { pcm: 'PCM CARD', data: 'DATA CARD', memory: 'MEMORY CARD' };
	const cardOf = (slot) => (map.cards || []).find((c) => slotOf(c) === slot);
	const cardDir = {};
	async function insertCard(slot) {
		if (!platform.browse)
			return;
		const path = await platform.browse({ kind: 'open', title: `A ${SLOT_NAMES[cardOf(slot).name].toLowerCase().replace(/^(pcm|data|pc)\b/, (m) => m.toUpperCase())} image`,
			start: cardDir[slot] || media.start(slot) });
		if (!path)
			return;
		cardDir[slot] = path.replace(/[^/]*$/, '');
		media.insert(slot, path);
	}
	function clickCard(slot) {
		const now = media && power === 'on' ? media.held(slot) : null;
		if (now == null)
			return;
		if (now)
			media.insert(slot, null);
		else
			insertCard(slot);
	}

	// a slot's menu at the pointer ('card', 'pcm' or 'fd'): what is in it and its way out, a file chosen, the card's PROTECT
	// switch, the images of its kind used last, and LIBRARY's page of them
	function slotMenu(slot, at) {
		if (!media || power !== 'on')
			return;
		const now = media.held(slot);
		if (now == null)
			return;
		const fd = slot === 'fd', page = fd ? 'Floppies' : slot === 'pcm' ? 'Expansions' : 'Memory cards';
		const nameOf = (path) => path.split(/[\\/]/).pop();
		const item = (label, run, title) => h('div', { class: 'combo', title, onclick: () => { d.close(); run(); } }, label);
		const recent = media.recent(slot).filter((r) => r.path !== now).slice(0, 8);
		const d = view.dialog(() => [
			h('div', { class: 'menu-head' }, fd ? 'FLOPPY DISK' : SLOT_NAMES[cardOf(slot).name]),
			now ? item(`${fd ? 'Eject' : 'Take out'} ${nameOf(now)}`, () => media.insert(slot, null), now) : null,
			platform.browse ? item(fd ? 'Insert a disk image…' : 'Insert a card image…', fd ? insertDisk : () => insertCard(slot)) : null,
			slot === 'card' && now && cardOf(slot).protect ? item(protect ? 'Set PROTECT off' : 'Set PROTECT on', () => media.protect(!protect), 'The card’s write protect switch') : null,
			recent.length ? h('div', { class: 'menu-head' }, 'RECENT') : null,
			...recent.map((r) => item(nameOf(r.path), () => media.insert(slot, r.path), r.path)),
			media.pages().includes(page) ? h('div', { class: 'menu-head' }, 'LIBRARY') : null,
			media.pages().includes(page) ? item(`${page}…`, () => media.library(page)) : null,
		], { cls: 'ctxmenu', at });
	}
	const slotOn = (slot, click) => ({ down: (e) => {
		if (e.button === 0)
			click();
		else if (e.button === 2)
			slotMenu(slot, { x: e.clientX, y: e.clientY });
		return false;
	} });

	// ---------------------------------------------------------------- the full panel
	// the window's width, as tall as that makes it beside the editor up to its share of the window's height (the
	// Brush's height with it, at the same width); with the editor away the window takes the panel's height, so
	// its width alone
	function fullWidth(docked = false) {
		const [mw, mh] = map.size;
		const tall = mh / mw + (docked ? brush.aspect : 0);
		let W = Math.max(320, window.innerWidth);
		if (editor.shown() && W * tall > window.innerHeight * share(docked))
			W = window.innerHeight * share(docked) / tall;
		return Math.floor(W);
	}
	function fullView(docked = false) {
		const [mw, mh] = map.size;
		const W = fullWidth(docked);
		const s = W / mw, H = Math.round(mh * s);
		// the dots square, as wide as the screen and centred on it, or as tall as the glass where that is less
		// (a drawn panel's window is the frame's own shape already)
		let [gx, gy, gw, gh] = map.screen || [0, 0, 0, 0];
		if (lcd && !map.atlas) {
			const cy = gy + gh / 2;
			gh = Math.min(gw * lcd.height / lcd.width, map.glass[3]);
			gx += (gw - gh * lcd.width / lcd.height) / 2;
			gw = gh * lcd.width / lcd.height;
			gy = cy - gh / 2;
		}
		const at = (x, y, w, h) => ({ position: 'absolute', left: `${Math.round(x * s)}px`, top: `${Math.round(y * s)}px`, width: `${Math.round(w * s)}px`, height: `${Math.round(h * s)}px` });
		const over = picture({ w: W, h: H, view: [mw, mh], cls: 'panel-over', watch: [watchSignal(changed.lamps), watchSignal(changed.pressed), watchSignal(changed.volume), watchSignal(changed.dial)],
			on: P ? { wheel: (e) => {
				const x = e.x * mw / e.w, y = e.y * mh / e.h;
				for (const k of levels) {
					const d = Math.hypot(x - k.centre[0], y - k.centre[1]);
					if (d <= k.r + 2 && (!ringOf(k) || d > innerOf(k)))
						return levelOn(k.name).wheel(e);
				}
				for (const [c, on] of [[map.dial, dialOn(null)], [map.knob, knobOn(null)], ...encoders.map((k) => [k, encoderOn(k.name)]),
					...realtime.map((k) => [k, realtimeOn(k.name)])])
					if (c && Math.hypot(x - c.centre[0], y - c.centre[1]) <= c.r + 2)
						return on.wheel(e);
				for (const sl of map.sliders || []) {
					const [sx, sy, sw, sh] = sl.slot, [, , cw] = sl.cap;
					if (Math.abs(x - (sx + sw / 2)) <= cw / 2 && y >= sy && y <= sy + sh)
						return sl.name === 'volume' ? sliderOn().wheel(e) : sl.analog != null && P.control ? controlOn(sl, 1).wheel(e) : false;
				}
				for (const k of (map.knobs || []).filter((x) => x.analog != null))
					if (P.control && Math.hypot(x - k.centre[0], y - k.centre[1]) <= k.r + 2)
						return controlOn(k, 1).wheel(e);
				// over the display the wheel is the VALUE dial: what is chosen there is what it turns
				const scr = map.screen || map.glass;
				if (map.dial && scr && x >= scr[0] && x <= scr[0] + scr[2] && y >= scr[1] && y <= scr[1] + scr[3])
					return dialOn(null).wheel(e);
				return false;
			} } : null,
			draw: (g) => {
				for (const k of map.keys) {
					const [x, y, w, hh] = k.box, round = k.shape === 'round';
					if (shownDown(k.name) && !k.sprite)
						round ? g.circle(x + w / 2, y + hh / 2, w / 2, { fill: '#00000055' }) : g.rect(x, y, w, hh, { fill: '#00000055', rx: 0.5 });
					if (k.lamp && !k.lamp.sprite && lit(k.name)) {
						const [lx, ly, lw, lh] = k.lamp.box;
						if (round) {
							g.circle(lx + lw / 2, ly + lh / 2, lw * 0.8, { fill: k.lamp.rgb, opacity: 0.25 });
							g.circle(lx + lw / 2, ly + lh / 2, lw / 2 - 0.15, { fill: k.lamp.rgb, opacity: 0.85 });
						} else {
							g.rect(lx - 1.2, ly - 1.2, lw + 2.4, lh + 2.4, { fill: k.lamp.rgb, opacity: 0.3, rx: 1.2 });
							g.rect(lx, ly, lw, lh, { fill: k.lamp.rgb, rx: 0.3 });
						}
					}
				}
				// the digits' segments lit, in the glass's ink
				const lit8 = segments ? segments.split(',').map(Number) : [];
				(map.digits || []).forEach((d, n) => {
					['a', 'b', 'c', 'd', 'e', 'f', 'g'].forEach((k, bit) => {
						if ((lit8[n] >> bit) & 1)
							g.path(`M${d[k].map(([x, y]) => `${x} ${y}`).join(' L')} Z`, { fill: map.ink || '#000' });
					});
					if ((lit8[n] >> 7) & 1)
						g.circle(d.dp[0], d.dp[1], d.dp[2], { fill: map.ink || '#000' });
				});
				for (const l of map.lamps || [])
					if (l.box && !l.sprite && lampOn(l.led)) {
						const [x, y, w, hh] = l.box;
						g.rect(x, y, w, hh, { fill: l.rgb, rx: 0.4 });
					}
				// a ring's hold under the knob's it surrounds, so that the knob keeps its own
				for (const k of levels.filter(ringOf))
					g.circle(k.centre[0], k.centre[1], k.r, { fill: '#00000000', cursor: 'ns-resize' }).on = levelOn(k.name);
				const kn = map.knob;
				if (kn) {
					const a = knobAngle(), [cx, cy] = kn.centre, top = kn.r * 0.82;
					// a drawn panel's pointer is a sprite
					if (!kn.frames && kn.pointer)
						knobMarks(g, kn, kn.sweep ? ((90 + kn.sweep / 2 - kn.sweep * volume / 127) * Math.PI) / 180 : a);
					else if (!kn.frames)
						g.line(cx + 0.45 * top * Math.cos(a), cy - 0.45 * top * Math.sin(a), cx + 0.9 * top * Math.cos(a), cy - 0.9 * top * Math.sin(a),
							{ stroke: '#ececec', width: 0.6, cap: 'round' });
					const it = g.circle(cx, cy, kn.r, { fill: '#00000000', cursor: P ? 'ns-resize' : null });
					if (P)
						it.on = knobOn(kn.push);
				}
				// the other knobs' pointers: an encoder's where it has been turned to, a realtime knob's where it stands,
				// the rest at the top; the map's pointer its own start (mm from the centre), colour and width
				for (const k of map.knobs || []) {
					const at = k.analog != null ? controlOf(k.analog) * 127 / 1023 : k.name in realtimeAt ? realtimeAt[k.name] : levelAt[k.name];
					// a knob's own sweep where its map gives one, centred on the top
					const from = k.sweep ? 90 + k.sweep / 2 : KNOB_FROM, travel = k.sweep || KNOB_TRAVEL;
					const a = at != null ? ((from - travel * at / 127) * Math.PI) / 180
						: Math.PI / 2 - (encoderAt[k.name] || 0) * Math.PI / 12, [cx, cy] = k.centre, top = k.r * 0.82;
					const pt = k.pointer || {}, ring = levels.includes(k) && ringOf(k);
					// a pointer the map draws whole: the mark on the brim and the notch in the cap
					if (pt.to != null && !ring) {
						knobMarks(g, k, a);
						continue;
					}
					// a ring's pointer on the ring, outside the knob it surrounds
					const r0 = ring ? innerOf(k) + 0.2 : pt.from != null ? pt.from : 0.45 * top, r1 = ring ? k.r - 0.3 : 0.9 * top;
					g.line(cx + r0 * Math.cos(a), cy - r0 * Math.sin(a), cx + r1 * Math.cos(a), cy - r1 * Math.sin(a),
						{ stroke: pt.colour || '#ececec', width: pt.width || 0.6, cap: 'round' });
				}
				if (P)
					for (const k of encoders)
						g.circle(k.centre[0], k.centre[1], k.r, { fill: '#00000000', cursor: 'ns-resize' }).on = encoderOn(k.name);
				for (const k of realtime)
					g.circle(k.centre[0], k.centre[1], k.r, { fill: '#00000000', cursor: 'ns-resize' }).on = realtimeOn(k.name);
				for (const k of levels.filter((x) => !ringOf(x)))
					g.circle(k.centre[0], k.centre[1], k.r, { fill: '#00000000', cursor: 'ns-resize' }).on = levelOn(k.name);
				if (P && P.control)
					for (const k of (map.knobs || []).filter((x) => x.analog != null))
						g.circle(k.centre[0], k.centre[1], k.r, { fill: '#00000000', cursor: 'ns-resize' }).on = controlOn(k, KNOB_DRAG);
				// the sliders' caps where they stand, VOLUME where the volume does: ribbed, a white line across the middle
				for (const sl of map.sliders || []) {
					const own = sl.name === 'volume';
					if (!own && (sl.analog == null || !P || !P.control))
						continue;
					const [, sy, , sh] = sl.slot, [cx, , cw, ch] = sl.cap, [cy0, travel] = capTravel(sl);
					const cy = cy0 + travel * (1 - (own ? volume / 127 : controlOf(sl.analog) / 1023));
					g.rect(cx + 0.5, cy + 0.8, cw, ch, { fill: '#00000066', rx: 0.9 });
					g.rect(cx, cy, cw, ch, { fill: '#33363b', stroke: '#5d6268', width: 0.25, rx: 0.9 });
					const ribs = sl.plain ? 0 : Math.min(9, Math.floor((ch - 2) / 1.1));
					for (let i = 0; i < ribs; i++)
						g.line(cx + 0.6, cy + (ch - (ribs - 1) * 1.1) / 2 + i * 1.1, cx + cw - 0.6, cy + (ch - (ribs - 1) * 1.1) / 2 + i * 1.1, { stroke: '#00000073', width: 0.24 });
					const mark = sl.plain ? 0.4 : 0.7;
					g.rect(cx + 0.5, cy + ch / 2 - mark / 2, cw - 1, mark, { fill: '#e4e5e2' });
					if (P && own) {
						const on = sliderOn();
						g.rect(cx, sy, cw, sh, { fill: '#00000000', cursor: 'ns-resize' }).on = { down: on.down, move: (e) => on.move(e, s) };
					} else if (P)
						g.rect(cx, sy, cw, sh, { fill: '#00000000', cursor: 'ns-resize' }).on = controlOn(sl, s * travel);
				}
				// the drive's slot: a disk chosen and put in
				if (P && P.floppy && map.disk) {
					const [x, y, w, hh] = map.disk.box;
					g.rect(x, y, w, hh, { fill: '#00000000', cursor: 'pointer' }).on = slotOn('fd', insertDisk);
				}
				// the card slots: the card taken out, or one chosen and put in
				for (const c of (media && map.cards) || []) {
					const [x, y, w, hh] = c.box;
					g.rect(x, y, w, hh, { fill: '#00000000', cursor: 'pointer' }).on = slotOn(slotOf(c), () => clickCard(slotOf(c)));
				}
				// the keys take the pointer over all that is drawn on them, the lamps lit and the keys held; the drive's
				// eject key takes the disk out
				if (P)
					for (const k of map.keys) {
						const [x, y, w, hh] = k.box;
						const it = k.shape === 'round' ? g.circle(x + w / 2, y + hh / 2, w / 2, { fill: '#00000000', cursor: 'pointer' })
							: g.rect(x, y, w, hh, { fill: '#00000000', rx: 0.5, cursor: 'pointer' });
						it.on = k.name === 'eject' && P.floppy ? { down: (e) => (e.button === 0 ? ejectDisk() : false) }
							: { down: (e) => controls.pointerDown(k.name, e), move: controls.pointerMove, up: () => controls.pointerUp(k.name) };
					}
				if (P && controls.hardPower) {
					const [x, y, w, hh] = map.power.box;
					g.rect(x, y, w, hh, { fill: '#00000000', rx: 0.5, cursor: 'pointer' }).on = { down: (e) => (e.button === 0 ? controls.switchPower() : false) };
				}
				const d = map.dial;
				// a dial's dimple where it has been turned to, 15 degrees a detent
				if (d && d.dimple) {
					const [ox, oy, r] = d.dimple, a = dialAt * Math.PI / 12;
					const x = d.centre[0] + ox * Math.cos(a) - oy * Math.sin(a), y = d.centre[1] + ox * Math.sin(a) + oy * Math.cos(a);
					g.circle(x, y + 0.12, r, { fill: '#3a3b40' });
					g.circle(x, y - 0.06, r - 0.1, { fill: '#141417' });
				}
				if (d && P)
					g.circle(d.centre[0], d.centre[1], d.r, { fill: '#00000000', cursor: 'ns-resize' }).on = dialOn(d.push);
			} });
		const unit = h('div', { id: 'panel-full', style: { width: `${W}px`, height: `${H}px` } },
			h('img', { src: `panel/${model}.png`, alt: 'front panel', style: { position: 'absolute', left: '0px', top: '0px', width: `${W}px`, height: `${H}px` } }),
			map.screen ? h('div', { class: 'panel-glass', style: at(gx, gy, gw, gh) }, glass(Math.round(gw * s), Math.round(gh * s), 'glass-fit', true)) : null,
			map.atlas ? sprites(W / map.image[0]) : null,
			map.lamp_atlas ? lampSprites(W / map.image[0]) : null,
			h('div', { style: { position: 'absolute', left: '0px', top: '0px' } }, over));
		return docked ? h('div', { id: 'panel-stack' }, brush.view(W), unit) : unit;
	}

	// ---------------------------------------------------------------- the compact strip
	// a key of the unit's: its name printed above its cap, as on the panel; the cap black with a lamp window at the top,
	// or a round grey dome lit from inside
	function cap(name, title, cls = '', text = null) {
		const k = keys[name], round = k && k.shape === 'round', lamp = k && k.lamp;
		return live([watchSignal(changed.pressed), watchSignal(changed.lamps)], () => h('button', {
			class: `pk${round ? ' round' : ''}${shownDown(name) ? ' down' : ''}${lamp && lit(name) ? ` lit ${lamp.colour}` : ''} ${cls}`, title,
			onpointerdown: (e) => controls.pointerDown(name, e), onpointermove: controls.pointerMove, onpointerup: () => controls.pointerUp(name),
			onpointerleave: () => controls.pointerUp(name), onpointercancel: () => controls.pointerUp(name), oncontextmenu: (e) => e.preventDefault() }, lamp && !round ? h('span', { class: 'pl' }) : null, text ? h('span', { class: 'pt' }, text) : null));
	}
	// label a text, or a list of texts and [text, tone] pairs where its parts are printed in different colours
	const key = (name, label, cls = '', tone = '') => {
		const parts = [label].flat(), text = parts.map((p) => (Array.isArray(p) ? p[0] : p)).join('');
		return h('div', { class: `pkw ${cls}` }, h('span', { class: `pn ${tone}` },
			parts.map((p) => (Array.isArray(p) ? h('span', { class: `pn ${p[1]}` }, p[0]) : p))), cap(name, text.replace('\n', ' ')));
	};
	function knobPicture() {
		const S = 42;
		return picture({ w: S, h: S, cls: 'pknob', title: 'Volume', watch: watchSignal(changed.volume), on: knobOn(null),
			draw: (g) => {
				const c = S / 2, a = knobAngle();
				for (let i = 0; i <= 10; i++) {
					const t = ((KNOB_FROM - 27 * i) * Math.PI) / 180, r0 = c - 4, r1 = c - (i % 5 ? 2.5 : 1);
					g.line(c + r0 * Math.cos(t), c - r0 * Math.sin(t), c + r1 * Math.cos(t), c - r1 * Math.sin(t), { stroke: '#e9e9e5', width: 1 });
				}
				g.circle(c + 0.8, c + 1.5, c - 6, { fill: '#00000066' });
				g.circle(c, c, c - 6, { fill: '#0e0e10', stroke: '#3a3a3f', width: 2.4, dash: '1.5,1.5' });
				g.circle(c, c, c - 9.5, { fill: '#26262b', stroke: '#45454b', width: 0.8 });
				g.line(c + 4 * Math.cos(a), c - 4 * Math.sin(a), c + 10 * Math.cos(a), c - 10 * Math.sin(a), { stroke: '#ececec', width: 2.4, cap: 'round' });
			} });
	}
	function dialPicture(S = 50) {
		return picture({ w: S, h: S, cls: 'pdial', title: 'Value', on: dialOn(null),
			draw: (g) => {
				const c = S / 2;
				g.circle(c + 1, c + 2, c - 1.5, { fill: '#00000066' });
				g.circle(c, c, c - 1.5, { fill: '#0c0c0e', stroke: '#2a2a2f', width: 3, dash: '1.6,1.6' });
				g.circle(c, c, c - 5, { fill: '#202024', stroke: '#3c3c42', width: 0.8 });
				g.circle(c - 4, c - 5, c - 14, { fill: '#ffffff0a' });
			} });
	}
	const COLUMN = 45;           // a column of the mode, library and part keys
	// a key with its name on the cap: the knobs' pushes, apart from the knobs so that turning one is not holding it
	const push = (name, label, title) => cap(name, title, 'named', label);
	// a key the panel reaches as two held together: the first held, the other pressed under it, and let go in turn
	function combo(first, target, label, title, cls = 'col') {
		let held = false;
		const on = () => {
			if (held)
				return;
			held = true;
			controls.take(first, 'strip');
			platform.timer(() => { if (held) controls.take(target, 'strip'); }, 30);
		};
		const off = () => {
			if (!held)
				return;
			held = false;
			controls.give(target, 'strip');
			platform.timer(() => controls.give(first, 'strip'), HOLD + 40);
		};
		return h('div', { class: `pkw ${cls}` }, h('span', { class: 'pn' }, label),
			h('button', { class: 'pk', title, onpointerdown: on, onpointerup: off, onpointerleave: off, onpointercancel: off }));
	}
	const shifted = (target, label, title) => combo('shift', target, label, title);
	// a lamp of the map's (MIDI MESSAGE's bar), lit as the unit drives it
	const lampBar = (name) => {
		const l = ((map && map.lamps) || []).find((x) => x.name === name);
		return live(watchSignal(changed.lamps), () => h('span', { class: `pbar${l && lampOn(l.led) ? ' lit' : ''}` }));
	};
	// what the window's width leaves beside a strip's glass and the parts every strip has: `left` the width of what
	// is left of the glass, `gaps` the gaps between its columns
	const room = (left, glassH, gaps) => window.innerWidth - (28 + left + (Math.round(glassH * lcd.width / lcd.height) + 8) + 160 + 84 + gaps * GAP);
	const GAP = 16;
	// what a strip (stripkit.js) is drawn with
	const kit = { COLUMN, GAP, key, cap, push, combo, shifted, glass, knobPicture, dialPicture, lampBar, room };
	const fits = () => (strip && lcd ? strip.fits(kit) : { wide: false, narrow: false });

	function compactView() {
		if (crt && P)
			return crtView();
		const big = lcd && lcd.height >= 32;
		if (!P || !strip || !lcd) {
			const gh = lcd ? (big ? Math.round(lcd.height * 1.5) : 56) : 56, gw = lcd ? Math.round(gh * lcd.width / lcd.height) : 420;
			return h('div', { id: 'panel-compact', class: big ? 'big' : null },
				h('div', { class: 'brand' }, h('b', {}, 'scemu'), h('i', { id: 'brand-model' }, name)),
				lcd ? h('div', { class: 'glass-live' + (big ? ' big' : '') }, glass(gw, gh, 'glass-fit')) : textGlass,
				live(watchSignal(midiLamp.signal), () => h('div', { class: 'lamps' }, h('span', { id: 'lamp-rx', class: 'lamp' + (midiLamp.lit() ? ' lit' : '') }), h('span', {}, 'MIDI'))));
		}
		const gh = strip.glassH, gw = Math.round(gh * lcd.width / lcd.height);
		return strip.build(kit, {
			gw, gh,
			brand: h('div', { class: 'brand' }, h('b', {}, 'scemu'), h('i', { id: 'brand-model' }, name)),
			volume: h('div', { class: 'pkw' }, h('span', { class: 'pn' }, 'VOLUME'), knobPicture()),
			preview: push('preview', 'PREVIEW', 'Phrase preview: plays while held'),
			valueDial: h('div', { class: 'pkw' }, h('span', { class: 'pn' }, 'VALUE'), dialPicture()),
			list: push('value', 'LIST', 'Sound list'),
		});
	}

	// ---------------------------------------------------------------- the CRT beside the RC-100
	// The video output's frame redrawn as its generation moves, at its own shape; the host's pointer over it places the
	// firmware's (scemu_pointer) and its buttons are the mouse's.  Where the firmware's pointer cannot be placed (its
	// system not running yet, or one whose pointer is not known) a press captures the pointer instead and its motion
	// goes to the mouse; the middle button or Escape lets it go, and that Escape reaches nothing else.  The RC-100 beside
	// it, its keys, dial and lamps the remote's on the EXT CTRL port.
	const rcMap = crt && P && P.remote ? await platform.load('panel/rc100.json', 'json') : null, rc = rcMap;
	const rcControls = rc ? makeControls({ model: 'rc100', map: rc, P: P.remote, changed: { lamps: changed.remote, pressed: changed.remotePressed },
		dial: (steps) => rcTurn(steps), menu: () => {} }) : null;
	let rcDialAt = 0;
	function rcTurn(steps) {
		P.remote.dial(steps);
		rcDialAt += steps;
		changed.remoteDial.emit();
	}
	let video = null, frame = null, generation = 0, shapeOf = '';
	const CRT_FALLBACK = [640, 200];
	function fetchVideo() {
		if (!(crtShown() || monitor()) || !crt || !P || power === 'off')
			return;
		if (!video || !video.outputs || !video.outputs.length) {
			const was = !!(video && video.outputs && video.outputs.length);
			video = P.video();
			if (!!(video && video.outputs && video.outputs.length) !== was)
				changed.size.emit();
		}
		const f = video && video.outputs && video.outputs.length ? P.frame(0, generation) : null;
		if (!f) {
			if (frame) {
				frame = null;
				generation = 0;
				video = null;
				changed.size.emit();
			}
			return;
		}
		generation = f.generation;
		if (f.rgba) {
			frame = f;
			const shape = `${f.width}x${f.height}`;
			if (shape !== shapeOf) {
				shapeOf = shape;
				changed.size.emit();
			}
			changed.video.emit();
		}
	}
	// (each frame where it is drawn, or where MONITOR's pointer works on it without a window)
	if (crt && P) {
		const tick = () => {
			if (drawn || monitor())
				fetchVideo();
			requestAnimationFrame(tick);
		};
		platform.timer(tick, 0);
	}
	let buttons = 0, captured = false, last = null;
	// the note on a capture, shown for a moment only: it lies over the picture's top, where the pages have their bars
	let captureNote = false, captureNoteTimer = null;
	const BUTTON = [1, 0, 2];
	// the mouse's buttons as the event says they are held (a second button while one is held comes as a move):
	// left 1, right 2
	function held(e) {
		if (e.buttons == null)
			return;
		const now = (e.buttons & 1 ? 1 : 0) | (e.buttons & 2 ? 2 : 0);
		if (now !== buttons) {
			buttons = now;
			P.mouse(0, 0, buttons);
		}
	}
	const dotsAt = (e) => {
		const b = e.box, f = frame || { width: CRT_FALLBACK[0], height: CRT_FALLBACK[1] };
		return b && b.width && b.height ? [(e.clientX - b.left) * f.width / b.width, (e.clientY - b.top) * f.height / b.height] : null;
	};
	function capture(on) {
		if (captured === on)
			return;
		captured = on;
		last = null;
		clearTimeout(captureNoteTimer);
		captureNote = on;
		if (on)
			captureNoteTimer = setTimeout(() => {
				captureNote = false;
				changed.capture.emit();
			}, 3000);
		changed.capture.emit();
	}
	function crtMove(e) {
		held(e);
		if (captured) {
			if (last)
				P.mouse(e.clientX - last[0], e.clientY - last[1], buttons);
			last = [e.clientX, e.clientY];
			return;
		}
		const d = dotsAt(e);
		if (d)
			P.pointer(0, d[0], d[1]);
	}
	function crtDown(e) {
		e.preventDefault();
		if (e.button === 1) {
			capture(false);
			return;
		}
		const d = dotsAt(e);
		// the press that captures the mouse only captures it: the machine's cursor may be on something it would choose
		if (!captured && d && !P.pointer(0, d[0], d[1])) {
			capture(true);
			last = [e.clientX, e.clientY];
			return;
		}
		buttons |= BUTTON[e.button] || 0;
		P.mouse(0, 0, buttons);
	}
	function crtUp(e) {
		const was = buttons;
		buttons &= ~(BUTTON[e.button] || 0);
		if (buttons !== was)
			P.mouse(0, 0, buttons);
		held(e);
	}
	const crtLeave = () => {
		last = null;
		if (buttons) {
			buttons = 0;
			P.mouse(0, 0, 0);
		}
	};
	const crtAspect = () => {
		const out = video && video.outputs && video.outputs[0];
		return out ? out.aspect[0] / out.aspect[1] : 4 / 3;
	};
	// the picture at cw by H pixels, or a note where there is none; the wheel over it the VALUE dial, turning what the
	// pointer has chosen
	function crtScreen(cw, H) {
		const out = video && video.outputs && video.outputs[0];
		const [fw, fh] = frame ? [frame.width, frame.height] : CRT_FALLBACK;
		return out
			? h('div', { class: 'crt', style: { position: 'relative', width: `${cw}px`, height: `${H}px`, background: '#000', cursor: 'crosshair', flex: 'none' },
				onpointermove: crtMove, onpointerdown: crtDown, onpointerup: crtUp, onpointerleave: crtLeave, oncontextmenu: (e) => e.preventDefault() },
			picture({ w: cw, h: H, view: [fw, fh], raster: true, watch: [watchSignal(changed.video), watchSignal(changed.lamps)],
				on: { wheel: (e) => dialOn(null).wheel(e) },
				draw: (g) => {
					if (power === 'off')
						g.image(0, 0, fw, fh, { width: fw, height: fh, rgba: blackOf(fw, fh) });
					else if (frame && frame.rgba)
						g.image(0, 0, fw, fh, { width: fw, height: fh, rgba: frame.rgba });
				} }),
			live(watchSignal(changed.capture), () => (captured && captureNote
				? h('div', { style: { position: 'absolute', left: '8px', top: '6px', color: '#ecebe6', background: '#000000a0', padding: '2px 6px', pointerEvents: 'none' } },
					'The mouse is captured: the middle button or Escape lets it go')
				: h('div'))))
			: h('div', { class: 'crt', style: { width: `${cw}px`, height: `${H}px`, background: '#0b0b0c', color: '#9a9a96', display: 'flex',
				alignItems: 'center', justifyContent: 'center', textAlign: 'center', padding: '0 24px', flex: 'none' } },
			describe(model).crtOption ? `No CRT: the ${describe(model).crtOption} is not fitted (MACHINE, Hardware).` : 'No picture yet.');
	}
	function crtView(remote = true) {
		const rc = remote ? rcMap : null;
		const [rw, rh] = rc ? rc.size : [300, 169];
		const PAD = 10, GAP = 14, ca = crtAspect(), ra = rc ? rw / rh : 0;
		let H = (Math.max(320, window.innerWidth) - 2 * PAD - (rc ? GAP : 0)) / (ca + ra);
		if (editor.shown())
			H = Math.min(H, window.innerHeight * share(false) - 2 * PAD);
		H = Math.max(100, Math.floor(H));
		const cw = Math.round(H * ca), rcw = Math.round(H * ra);
		const screen = crtScreen(cw, H);
		const remoteBox = rc ? remoteView(rcw, H, rw, rh, !video || /rc100/.test(video.port || '')) : null;
		return h('div', { id: 'panel-crt', style: { display: 'flex', gap: `${GAP}px`, padding: `${PAD}px`, background: '#151517', position: 'relative',
			justifyContent: 'center', height: `${H + 2 * PAD}px` } }, screen, remoteBox);
	}
	// the RC-100's drawing: its keys, its dial with the dimple turning with it, its lamps lit; dimmed while the port
	// holds no remote
	function remoteView(W, H, mw, mh, plugged) {
		const s = W / mw;
		const over = picture({ w: W, h: H, view: [mw, mh], cls: 'panel-over', watch: [watchSignal(changed.remotePressed), watchSignal(changed.remoteDial)],
			on: { wheel: (e) => {
				const d = rc.dial, x = e.x * mw / e.w, y = e.y * mh / e.h;
				return d && Math.hypot(x - d.centre[0], y - d.centre[1]) <= d.r + 2 ? dialOn(null, rcTurn).wheel(e) : false;
			} },
			draw: (g) => {
				for (const k of rc.keys) {
					const [x, y, w, hh] = k.box;
					if (rcControls.shown(k.name))
						g.rect(x, y, w, hh, { fill: '#00000066', rx: 0.5 });
				}
				const d = rc.dial;
				if (d && d.dimple) {
					const [ox, oy, r] = d.dimple, a = rcDialAt * Math.PI / 12;
					const x = d.centre[0] + ox * Math.cos(a) - oy * Math.sin(a), y = d.centre[1] + ox * Math.sin(a) + oy * Math.cos(a);
					g.circle(x, y + 0.12, r, { fill: '#3a3b40' });
					g.circle(x, y - 0.06, r - 0.1, { fill: '#141417' });
				}
				for (const k of rc.keys) {
					const [x, y, w, hh] = k.box;
					g.rect(x, y, w, hh, { fill: '#00000000', rx: 0.5, cursor: 'pointer' }).on = {
						down: (e) => rcControls.pointerDown(k.name, e), move: rcControls.pointerMove, up: () => rcControls.pointerUp(k.name) };
				}
				if (d)
					g.circle(d.centre[0], d.centre[1], d.r, { fill: '#00000000', cursor: 'ns-resize' }).on = dialOn(null, rcTurn);
			} });
		return h('div', { id: 'panel-remote', style: { position: 'relative', width: `${W}px`, height: `${H}px`, flex: 'none', opacity: plugged ? '1' : '0.45' },
			title: plugged ? '' : 'The RC-100 is not on the EXT CTRL port (MACHINE, Hardware)' },
		h('img', { src: 'panel/rc100.png', alt: 'RC-100', style: { position: 'absolute', left: '0px', top: '0px', width: `${W}px`, height: `${H}px` } }),
		live([watchSignal(changed.remote)], () => drawnLamps(W / rc.image[0], rc, (n) => n != null && ((remote >>> n) & 1) === 1, 'rc100')),
		h('div', { style: { position: 'absolute', left: '0px', top: '0px' } }, over));
	}

	// the full panel's share of the window's height beside the editor, dragged at its foot
	const shares = [null, null];
	const share = (docked) => shares[+docked] || (docked ? 0.6 : 0.45);
	// the grip: along the panel's foot (under the chevron) and a taller spot in its middle, its mark there; the drag measured
	// on the window, since the grip moves with the panel's foot
	const grip = (docked) => live([watchSignal(editor.signal), watchSignal(changed.window)], () => {
		if (!editor.shown())
			return h('div');
		// a second press within 400 ms is a double-click
		let from = 0, y0 = 0, last = 0;
		const set = (v) => { shares[+docked] = v; changed.size.emit(); };
		const on = {
			down: (e) => {
				const now = Date.now();
				if (now - last < 400)
					set(null);
				last = now;
				from = share(docked);
				y0 = e.clientY;
			},
			move: (e) => set(Math.min(0.85, Math.max(0.12, from + (e.clientY - y0) / window.innerHeight))),
		};
		const title = 'Drag to size the panel; double-click for its usual size';
		const spot = (x, w, hh, mark) => h('div', { class: 'pgrip', style: { left: `${Math.round(x)}px`, top: `${-hh}px` } },
			picture({ w, h: hh, title, on, draw: (g) => {
				g.rect(0, 0, w, hh, { fill: '#00000000', cursor: 'ns-resize' });
				// the mark, the chevron's colour
				if (mark)
					g.line(w / 2 - 16, hh - 4, w / 2 + 16, hh - 4, { stroke: '#ecebe6bf', width: 2, cap: 'round' });
			} }));
		const W = window.innerWidth;
		return h('div', { style: { position: 'relative', height: '0px' } }, spot(0, W, 6), spot((W - 160) / 2, 160, 20, true));
	});

	// the view drawn again on a resize only where it changes with the size: the full panel at every size, the compact
	// strip where what it has room for does
	let shown = 'none', drawnFor = '', brushIn = null;
	const full = () => shown === 'full' || shown === 'sb55';
	const crtShown = () => shown === 'compact' || shown === 'crt';
	const sized = () => full() || (crtShown() && crt && !!P);
	editor.signal.on(() => { if (sized()) changed.size.emit(); });
	const sizeKey = () => (sized() && (map || crt) ? `${window.innerWidth}x${editor.shown() ? window.innerHeight : ''}`
		: shown === 'compact' ? JSON.stringify(fits()) : '');
	// the chevron in the panel's corner that puts the editor away and brings it back: up while it shows
	const chevron = () => live(watchSignal(editor.signal), () => picture({ w: 18, h: 12, cls: 'pchev',
		title: editor.shown() ? 'Put the editor away' : 'Show the editor', on: { click: () => editor.toggle() },
		draw: (g) => {
			g.rect(0, 0, 18, 12, { fill: '#00000000', cursor: 'pointer' });
			g.path(editor.shown() ? 'M4 8 L9 3 L14 8' : 'M4 4 L9 9 L14 4', { stroke: '#ecebe6', width: 2, fill: 'none', cap: 'round', join: 'round' });
		} }));
	window.addEventListener('resize', () => {
		changed.window.emit();
		const k = sizeKey();
		if (k !== drawnFor)
			changed.size.emit();
	});
	return {
		// whether the panel's POWER switches the emulated unit off and on (not the firmware's standby key)
		powerSwitch: !!P && controls.hardPower,
		// the CRT for the editor's MONITOR page: its shape, the picture at a size, and the signals it is drawn again on
		crt: crt && P ? { aspect: crtAspect, screen: crtScreen, signals: [changed.size, changed.window],
			fullHeight: () => (map ? Math.round(map.size[1] * fullWidth() / map.size[0]) : 0) } : null,
		has: (view) => (view === 'full' ? !!map : view === 'sb55' ? !!brush : view === 'crt' ? crt && !!P : view !== 'compact' || (crt && !!P) || compact !== false),
		// a key down or up, as the editor's events have it: whether it was the panel's; Escape lets a captured pointer go
		// and goes nowhere else
		keyDown: (e) => {
			if (captured && e.key === 'Escape') {
				capture(false);
				return true;
			}
			return controls.keyDown(e);
		},
		keyUp: controls.keyUp,
		blur: () => { controls.blur(); if (rcControls) rcControls.blur(); if (brush) brush.blur(); crtLeave(); },
		// the header's contents in a view; drawn again when the window's size changes
		view: (v) => {
			const inner = live(watchSignal(changed.size), () => {
				// the Brush runs the playlist while it is shown, the list itself otherwise (another machine's view too)
				const docked = !!brush && v === 'sb55';
				if (docked !== brushIn && platform.machine)
					platform.machine(`playlist mode ${docked ? 'brush' : 'list'}`);
				brushIn = docked;
				shown = v;
				drawnFor = sizeKey();
				if (v === 'none')
					return h('div');
				const n = (v === 'full' || v === 'sb55') && map ? fullView(v === 'sb55' && !!brush) : v === 'crt' ? crtView(false) : compactView();
				n.kids.push(chevron());
				return n;
			});
			// the grip outside what a resize draws again, so that it keeps the pointer through its drag
			return ((v === 'full' || v === 'sb55') && map) || ((v === 'compact' || v === 'crt') && crt && P) ? h('div', {}, inner, grip(v === 'sb55' && !!brush)) : inner;
		},
	};
}
