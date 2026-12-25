// The panel's keys, whoever presses them: the pointer on the panel (panel.js draws it and hands over its gestures), the
// computer's keys (keys.js), the right button's latches, a knob's push, and the manual's combinations played out on
// the machine's clock.  A key goes down when the first of them takes it and comes up when the last lets it go, never
// sooner than HOLD after it went down, so that the unit's scan sees it.
//
// One pointer cannot hold two keys, so the right button latches them: a right-click queues a key for the next one
// pressed, a double right-click holds it down from now, and a right-click on a latched key lets it go; what is
// latched comes up with the next key let go.  The right button while the left holds one half of a pair (DEC and INC,
// ◀ ▶, ▲ ▼) presses the other half.  The middle button, or Ctrl with the right, asks for the combinations a key
// takes part in.  Shift is the unit's SHIFT on every machine (keys.js).

import { platform } from './platform.js';
import { dropKeys } from './ui.js';
import { makeKeys, keysChanged } from './keys.js';

export const HOLD = 60;                 // ms a key stays down at the least
const DOUBLE = 400;                     // ms within which a second right-click on a key is a double one
const MACRO_HOLD = 300, MACRO_PRESS = 150, MACRO_STANDBY = 400, MACRO_WAKE = 1500;
const STANDBY_LED = 13;
const PAIRS = { inc: 'dec', dec: 'inc', left: 'right', right: 'left', up: 'down', down: 'up' };                 // the Sound Canvases' STANDBY lamp, as a bit of the lamps

// `P` the host's panel (platform.panel), `map` the panel's (panel/<model>.json), `changed` the panel's signals (pressed
// and lamps emitted here), `dial` the VALUE dial turned, `menu(name, at)` the combinations of a key asked for at a
// point of the window, `switchingOn()` called as the power switch goes on (the MACHINE page's edits written), the
// tab the editor starts on again should the machine be made anew, `switchedOn()` once the same machine has booted
// again (the unit found and read anew)
export function makeControls({ model, map, P, changed, dial, menu, switchingOn = () => '', switchedOn = () => {}, switchingOff = () => '', powered = () => {} }) {
	const keys = map ? Object.fromEntries(map.keys.map((k) => [k.name, k])) : {};

	// ---------------------------------------------------------------- who holds each key
	const holders = new Map();          // key -> Map(holder -> how many times it holds it)
	const downAt = new Map();           // key -> when it went down
	const holds = (name, who) => !!holders.get(name) && holders.get(name).has(who);
	function take(name, who) {
		if (!P)
			return;
		let h = holders.get(name);
		if (!h) {
			// the panel used last: the arrow keys are its again, not the control last touched
			dropKeys();
			holders.set(name, (h = new Map()));
			downAt.set(name, platform.now());
			P.key(name, true);
		}
		h.set(who, (h.get(who) || 0) + 1);
		changed.pressed.emit();
	}
	// a holder lets go of a key: the ms until it comes up (0 while another still holds it)
	function give(name, who, all = false) {
		const h = holders.get(name);
		if (!h || !h.has(who))
			return 0;
		const n = all ? 0 : h.get(who) - 1;
		if (n)
			h.set(who, n);
		else
			h.delete(who);
		if (h.size)
			return 0;
		holders.delete(name);
		const wait = Math.max(0, HOLD - (platform.now() - downAt.get(name)));
		downAt.delete(name);
		if (wait)
			platform.timer(() => { if (!holders.has(name)) P.key(name, false); }, wait);
		else
			P.key(name, false);
		changed.pressed.emit();
		return wait;
	}
	const tap = (name, who = 'tap') => { take(name, who); give(name, who); };

	// ---------------------------------------------------------------- the right button's latches
	const queued = new Set();
	let lastRight = { name: null, at: 0 };
	function rightClick(name) {
		const now = platform.now(), double = lastRight.name === name && now - lastRight.at < DOUBLE;
		lastRight = { name, at: now };
		if (holds(name, 'latch')) {
			give(name, 'latch', true);
			lastRight.name = null;
		} else if (queued.has(name)) {
			queued.delete(name);
			if (double)
				take(name, 'latch');
		} else
			queued.add(name);
		changed.pressed.emit();
	}
	const latched = () => [...holders.keys()].filter((n) => holds(n, 'latch'));
	function pressQueued() {
		for (const n of queued)
			take(n, 'latch');
		queued.clear();
	}
	function letGoLatched() {
		for (const n of latched())
			give(n, 'latch', true);
		queued.clear();
		changed.pressed.emit();
	}

	// ---------------------------------------------------------------- the computer's keys
	// the bindings shared by every model ([all]) press only the keys this panel has, its knob's and dial's pushes with them
	const has = new Set([...Object.keys(keys), map && map.knob && map.knob.push, map && map.dial && map.dial.push].filter(Boolean));
	const own = (n) => !map || has.has(n);
	// read again when the page that edits them writes keys.conf
	const bindings = () => {
		let file = null;
		try { file = JSON.parse(platform.machine('keys') || 'null'); } catch { file = null; }
		return makeKeys(model, file, { press: (n) => own(n) && take(n, 'keys'), release: (n) => own(n) && give(n, 'keys'), dial, hold: HOLD });
	};
	let keyboard = P && platform.machine ? bindings() : null;
	if (keyboard)
		keysChanged.on(() => {
			keyboard.blur();
			keyboard = bindings();
		});

	// ---------------------------------------------------------------- the pointer on a key
	let leftKey = null, other = null, pending = null;
	const otherHalf = (name) => {
		const m = /^(.*?)(inc|dec|left|right|up|down)$/.exec(name);
		const o = m && (!m[1] || m[1].endsWith('-')) ? m[1] + PAIRS[m[2]] : null;
		return o && keys[o] ? o : null;
	};
	// a press: false where the pointer is not to follow (a latch, the menu)
	function pointerDown(name, e = {}) {
		if (e.button === 1 || (e.button === 2 && e.ctrlKey)) {
			menu(name, { x: e.clientX, y: e.clientY });
			return false;
		}
		if (e.button === 2) {
			rightClick(name);
			return false;
		}
		if (e.button)
			return false;
		pressQueued();
		leftKey = name;
		// under the panel key the computer's Shift holds, while it is held, once that is down
		const wait = keyboard ? keyboard.pointer(name) : 0;
		if (!wait)
			return take(name, 'pointer');
		const p = pending = { name, at: platform.now() + wait, done: false };
		platform.timer(() => { p.done = true; take(name, 'pointer'); }, wait);
	}
	// the right button pressed and let go while the left one holds a key arrive as moves
	function pointerMove(e) {
		const right = ((e.buttons || 0) & 2) !== 0;
		if (right && !other && leftKey && otherHalf(leftKey)) {
			other = otherHalf(leftKey);
			take(other, 'other');
		} else if (!right && other) {
			give(other, 'other');
			other = null;
		}
	}
	function pointerUp(name) {
		if (other) {
			give(other, 'other');
			other = null;
		}
		if (leftKey !== name)
			return;
		leftKey = null;
		let wait;
		if (pending && pending.name === name && !pending.done) {
			wait = pending.at - platform.now() + 1;
			platform.timer(() => give(name, 'pointer'), wait);
			wait += HOLD;
		} else
			wait = give(name, 'pointer');
		pending = null;
		// what the right button latched comes up after the key it went with
		if (latched().length || queued.size)
			platform.timer(letGoLatched, wait + 1);
	}

	// ---------------------------------------------------------------- the power switch
	// A soft power key is the firmware's standby key, pressed like any other; a hard one switches the emulated unit,
	// and on again makes it anew where its profile has changed.  A mains switch for a unit with a soft key would be a
	// hard one of its own beside it.
	let lamps = 0, power = 'on', told = 'on', afterBoot = null;
	const hardPower = !!(map && map.power && !map.power.soft);
	// the power's state told once each time it changes (on, off, booting), the switch's own change at once
	const tell = () => {
		if (power !== told)
			powered((told = power), hardPower);
	};
	// the machine's lamps and power as the panel polled them
	function status(v) {
		const was = power;
		lamps = v.lamps;
		power = v.power;
		tell();
		if (power === 'on' && was !== 'on' && afterBoot) {
			afterBoot();
			afterBoot = null;
		}
		if (power === 'on' && was !== 'on' && hardPower)
			switchedOn();
	}
	// off (asked first where switching off loses something: switchingOff's sentence), and on again with the keys
	// latched held through the boot, which come up as it ends
	let asking = false;
	async function switchPower() {
		if (!hardPower || power === 'booting' || asking)
			return;
		if (power !== 'off') {
			const loss = switchingOff();
			if (loss) {
				asking = true;
				try {
					if (!(await platform.confirm(`Switch the unit off?${loss}`)) || power === 'off')
						return;
				} finally {
					asking = false;
				}
			}
			P.power(false);
			power = 'off';
			tell();
		} else {
			const hold = [...new Set([...latched(), ...queued])];
			for (const n of latched())
				holders.delete(n);
			queued.clear();
			P.power(true, hold, hold.map((n) => [0, n, 0]), switchingOn());
			power = 'booting';
			tell();
		}
		changed.lamps.emit();
		changed.pressed.emit();
	}

	// ---------------------------------------------------------------- the manual's combinations
	let combos = null;
	const playing = new Set(), lit = new Set();
	const combosOf = (name) => (combos || (combos = P ? P.combos() : [])).filter((c) => c.hold.includes(name) || c.press === name);
	const standby = () => !!map && (map.lamps || []).some((l) => l.led === STANDBY_LED) && ((lamps >>> STANDBY_LED) & 1) === 1;
	// a combination's keys on the machine's clock: the held keys go down in order, the pressed one follows (at once
	// when the manual says "simultaneously", after a moment when it says "while holding"), and everything comes up in
	// reverse; a pair pressed twice goes down again as soon as it has come up.  Held while switching on: a machine whose
	// power key is its own is put into standby and woken with the keys held; another is switched off and on with them.
	function timeline(c) {
		const ev = [], at = (n, d, t) => ev.push([t, n, d]);
		const up = (t) => {
			if (c.press)
				at(c.press, 0, t);
			for (const n of [...c.hold].reverse())
				at(n, 0, t);
		};
		const downs = (from, t) => {
			for (const n of c.hold.slice(from))
				at(n, 1, t);
			if (c.press)
				at(c.press, 1, t);
		};
		if (c.power_on && map.power && map.power.soft) {
			let t = 0;
			if (!standby()) {
				at('power', 1, 0);
				at('power', 0, MACRO_PRESS);
				t = MACRO_STANDBY;
			}
			downs(0, t);
			t += MACRO_HOLD;
			at('power', 1, t);
			at('power', 0, t + MACRO_PRESS);
			t += MACRO_WAKE;
			up(t);
			return { hold: [], ev, ms: t + 50 };
		}
		const first = c.timing === 'pair' && !c.power_on ? c.hold.length - 1 : c.hold.length;
		const together = c.timing === 'together' || c.timing === 'twice';
		const hold = c.hold.slice(0, first);
		if (!c.power_on)
			for (const n of hold)
				at(n, 1, 0);
		let t = !together || c.power_on ? MACRO_HOLD : 0;
		downs(first, t);
		t += MACRO_PRESS;
		up(t);
		if (c.timing === 'twice' && !c.power_on) {
			t += MACRO_PRESS;
			downs(0, t);
			t += MACRO_PRESS;
			up(t);
		}
		return { hold: c.power_on ? hold : [], ev, ms: t + 50 };
	}
	// one plays out at a time, its keys shown pressed meanwhile
	function play(c) {
		if (playing.size || power === 'booting')
			return;
		const { hold, ev, ms } = timeline(c);
		for (const [, n, d] of ev)
			if (d)
				playing.add(n);
		for (const n of hold)
			playing.add(n);
		const done = () => platform.timer(() => { playing.clear(); changed.pressed.emit(); }, ms);
		if (c.power_on && hardPower) {
			if (power !== 'off')
				P.power(false);
			P.power(true, hold, ev, switchingOn());
			power = 'booting';
			afterBoot = done;
			changed.lamps.emit();
		} else {
			P.keys(ev);
			done();
		}
		changed.pressed.emit();
	}
	// a combination's keys shown pressed (null: none), while the pointer is over it in the menu
	function highlight(c) {
		lit.clear();
		for (const n of c ? [...c.hold, c.press].filter(Boolean) : [])
			lit.add(n);
		changed.pressed.emit();
	}

	return {
		take, give, tap, holds,
		// whether a key is shown pressed: held by anyone, queued, played or highlighted
		shown: (name) => holders.has(name) || queued.has(name) || playing.has(name) || lit.has(name),
		pointerDown, pointerMove, pointerUp,
		hardPower, switchPower, status,
		combosOf, play, highlight,
		// a computer key down or up: whether it was the panel's
		keyDown: (e) => !!keyboard && keyboard.down(e),
		keyUp: (e) => !!keyboard && keyboard.up(e),
		// the window lost the keys: every key the computer's or the pointer held, let go
		blur() {
			if (keyboard)
				keyboard.blur();
			for (const n of [...holders.keys()])
				for (const who of ['pointer', 'other'])
					give(n, who, true);
			leftKey = other = pending = null;
		},
	};
}
