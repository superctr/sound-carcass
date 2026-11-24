// The computer's keys that press the unit's panel keys, while no text box has the keys and no dialog is open.
// The defaults are below, in the form of keys.conf (beside settings.conf), whose lines stand in for them one by one:
//
//   [all]                  the section the lines below it are for: all, or a model (panel/<model>.json's name),
//   ctrl+e = patch         whose lines win over all's
//   shift+a = part-a       a key, with ctrl, alt and shift before it, = the panel key it presses while held
//   ctrl+g = shift+perform keys held together, in that order
//   plus = dial+           the VALUE dial a detent clockwise (dial- back), again as the key repeats
//   ctrl+d = none          nothing
//
// Keys go by their names on an unshifted keyboard: a to z, 0 to 9, f1 to f12, up, down, left, right, enter, escape,
// backspace, tab, space, plus, minus, equals, comma, period, slash, shift, ctrl.  The panel key bound to a bare Shift
// or Ctrl goes down with it and up with it, as the unit's own is held (the unit shows what it does while held): a key
// with no line of its own with that modifier plays under it (Shift and F1 is the panel's SHIFT and F1; on the Fantom
// Ctrl and F1 JUMP and FAVORITE 1), and so does a panel key clicked.  A key with a line of its own with the modifier
// (Shift+1) presses that alone, the modifier's panel key let go first.  The editor's own Ctrl keys (undo, write, the
// playlist) stay the editor's.

import { platform } from './platform.js';

const DEFAULTS = `
[all]
ctrl+e = patch
ctrl+r = rhythm
ctrl+p = perform
ctrl+g = gm
space = preview
shift = shift
up = up
down = down
left = left
right = right
plus = inc
equals = inc
minus = dec

[jv880]
ctrl+e = none
ctrl+g = none
plus = dial+
equals = dial+
minus = dial-
left = left
right = right
shift = tone-select
shift+1 = edit
escape = system
ctrl+u = utility
f1 = part-a
f2 = part-b
f3 = part-c
f4 = part-d
enter = part-d

[jv1080]
ctrl+g = shift+perform
f1 = f1
f2 = f2
f3 = f3
f4 = f4
f5 = f5
f6 = f6
f7 = f7
f8 = f8
backspace = exit
enter = enter
ctrl+f = effects
escape = system
ctrl+u = utility
ctrl+d = part-range
shift+1 = palette
shift+2 = parameter
shift+a = sound-a
shift+b = sound-b
shift+c = sound-c
shift+d = sound-d
shift+u = user-card
shift+k = user-card
shift+p = preset
shift+x = exp

[xv3080]
f1 = f1
f2 = f2
f3 = f3
f4 = f4
f5 = f5
f6 = f6
f7 = f7
f8 = f8
backspace = exit
enter = enter
shift+z = undo
ctrl+f = effects
escape = system
ctrl+u = utility
shift+u = user
shift+k = card
shift+p = preset
shift+x = exp
shift+1 = palette
shift+a = part-a
shift+b = part-b
shift+c = part-c
shift+d = part-d
shift+e = part-e
shift+f = part-f
shift+g = part-g
shift+h = part-h
shift+comma = value
shift+period = patch-finder
shift+r = midi-message
shift+s = part-select

[xv5080]
f1 = f1
f2 = f2
f3 = f3
f4 = f4
f5 = f5
f6 = f6
backspace = exit
shift+z = undo
ctrl+d = disk
ctrl+f = effects
escape = system
shift+u = user
shift+k = card
shift+p = preset
shift+x = exp
shift+1 = part-9
shift+2 = part-10
shift+3 = part-11
shift+4 = part-12
shift+5 = part-13
shift+6 = part-14
shift+7 = part-15
shift+8 = part-16
shift+a = part-a
shift+b = part-b
shift+c = part-c
shift+d = part-d
shift+e = part-e
shift+f = part-f
shift+g = part-g
shift+h = part-h
shift+comma = value
shift+period = patch-finder
shift+r = midi-message
shift+s = part-select

[sd80]
plus = dial+
equals = dial+
minus = dial-

[sc880]
plus = dial+
equals = dial+
minus = dial-

[fantom]
ctrl+e = none
ctrl+p = none
ctrl+g = none
space = stop-play
f1 = favorite-1
f2 = favorite-2
f3 = favorite-3
f4 = favorite-4
f5 = favorite-5
f6 = favorite-6
f7 = favorite-7
f8 = favorite-8
backspace = exit
escape = mode
enter = favorite-8
tab = menu
ctrl = jump
shift+m = mode
shift+l = list
shift+j = jump
shift+a = arpeggio
shift+r = rhythm
shift+d = dbeam
shift+1 = rtc-1
shift+2 = rtc-2
shift+3 = rtc-3
shift+4 = rtc-4

[s750]
space = sound-play

[s770]
space = sound-play
`;

const MODELS = ['jv880', 'jv1080', 'xv3080', 'xv5080', 'fantom', 'sc880', 'sd80', 'sd90', 'sc55', 'sc55mk2', 'sc88',
	'sc88vl', 'sc88pro', 'sc8820', 'sc8850', 's750', 's760', 's770', 'sp700', 'sb55', 'rc100'];
const MODS = ['ctrl', 'alt', 'shift'];
// a key's name as the editor's events have it -> as the file has it
const EVENT_NAMES = {
	' ': 'space', '+': 'plus', '-': 'minus', '=': 'equals', ',': 'comma', '.': 'period', '/': 'slash',
	ArrowUp: 'up', ArrowDown: 'down', ArrowLeft: 'left', ArrowRight: 'right', Control: 'ctrl',
};
const ALIASES = { esc: 'escape', return: 'enter', control: 'ctrl', arrowup: 'up', arrowdown: 'down', arrowleft: 'left', arrowright: 'right' };

const keyName = (k) => EVENT_NAMES[k] || k.toLowerCase();

// "ctrl+shift+a" in the one order the events' chords are made in; null when it is no key
function chordOf(text) {
	const parts = text.toLowerCase().split('+').map((p) => ALIASES[p.trim()] || p.trim());
	const key = parts.pop();
	if (!key || parts.some((m) => !MODS.includes(m)))
		return null;
	return MODS.filter((m) => parts.includes(m) && m !== key).concat(key).join('+');
}

const modHeld = (m, e) => (m === 'ctrl' ? e.ctrlKey : m === 'alt' ? e.altKey : e.shiftKey);

// an event's chord, leaving out the modifiers in `without`
function eventChord(e, without = []) {
	const key = keyName(e.key);
	const mods = MODS.filter((m) => m !== key && modHeld(m, e) && !without.includes(m));
	return mods.concat(key).join('+');
}

// a file's lines one by one: line(section, chord, value) for each that reads, the rest warned of
function parse(text, where, warn, line) {
	let section = null;
	text.split(/\r?\n/).forEach((raw, i) => {
		const ln = raw.replace(/#.*/, '').trim();
		if (!ln)
			return;
		const at = `${where}:${i + 1}`;
		const s = /^\[\s*([\w-]+)\s*\]$/.exec(ln);
		if (s) {
			section = s[1].toLowerCase();
			if (section !== 'all' && !MODELS.includes(section))
				warn(`${at}: no model ${s[1]}`);
			return;
		}
		const kv = /^([^=]+)=(.*)$/.exec(ln);
		if (!kv)
			return warn(`${at}: not key = panel key`);
		if (section == null)
			return warn(`${at}: before any [section]`);
		const chord = chordOf(kv[1]), value = kv[2].trim().toLowerCase();
		if (!chord)
			return warn(`${at}: ${kv[1].trim()}: no such key`);
		if (!VALUE.test(value))
			return warn(`${at}: ${value}: not a panel key`);
		line(section, chord, value);
	});
}
const VALUE = /^(none|dial[+-]|[a-z0-9-]+(\+[a-z0-9-]+)*)$/;

// a file's lines for a model, over what is there already: chord -> { keys: [panel key], dial: steps } or null
function read(text, model, into, where, warn) {
	parse(text, where, warn, (section, chord, value) => {
		if (section !== 'all' && section !== model)
			return;
		into[section === 'all' ? 0 : 1].set(chord, value === 'none' ? null
			: /^dial/.test(value) ? { dial: value.endsWith('+') ? 1 : -1 } : { keys: value.split('+') });
	});
}

// What a model's keys do, for the page that edits them, as makeKeys layers them: each chord's value (none, dial+, a
// panel key or keys held together), from the defaults or the file, the section that gave it, and what the defaults
// alone give it (null: nothing)
export function bindingsOf(model, fileText) {
	const quiet = () => {};
	const layer = (texts) => {
		const all = new Map(), own = new Map();
		texts.forEach(([text, from]) => parse(text, from, quiet, (section, chord, value) => {
			if (section === 'all' || section === model)
				(section === 'all' ? all : own).set(chord, { chord, value, from, section });
		}));
		return new Map([...all, ...own]);
	};
	const defaults = layer([[DEFAULTS, 'default']]);
	const now = layer([[DEFAULTS, 'default'], [fileText || '', 'file']]);
	return [...now.values()].map((b) => ({ ...b, default: defaults.has(b.chord) ? defaults.get(b.chord).value : null }));
}

// The file's text with one chord's line in a section set to value, or taken out (value null); other lines, their
// comments and the other sections as they were
export function setLine(text, section, chord, value) {
	const lines = (text || '').split(/\r?\n/);
	while (lines.length && !lines[lines.length - 1].trim())
		lines.pop();
	let current = null, last = -1, found = -1, header = -1;
	lines.forEach((raw, i) => {
		const ln = raw.replace(/#.*/, '').trim();
		const s = /^\[\s*([\w-]+)\s*\]$/.exec(ln);
		if (s) {
			current = s[1].toLowerCase();
			if (current === section && header < 0)
				header = last = i;
			return;
		}
		if (current !== section || !ln)
			return;
		last = i;
		const kv = /^([^=]+)=/.exec(ln);
		if (kv && chordOf(kv[1]) === chord)
			found = i;
	});
	const line = value == null ? null : `${chord} = ${value}`;
	if (found >= 0) {
		if (line)
			lines[found] = line;
		else
			lines.splice(found, 1);
	} else if (line && header >= 0)
		lines.splice(last + 1, 0, line);
	else if (line)
		lines.push(...(lines.length ? [''] : []), `[${section}]`, line);
	return `${lines.join('\n')}\n`;
}

// a key event's chord as the file writes it, or null for a bare Alt or a key with no name
export function captureChord(e) {
	const key = keyName(e.key || '');
	if (!key || key === 'alt' || key === 'meta' || key === 'dead' || key === 'unidentified')
		return null;
	return eventChord(e);
}

// emitted when keys.conf was written: the panels read it again
const listeners = new Set();
export const keysChanged = { on: (fn) => { listeners.add(fn); return () => listeners.delete(fn); }, emit: () => listeners.forEach((fn) => fn()) };
// every key down and up goes here instead, take(e, down), while it is set (the page's "press a key")
export const keyCapture = { take: null };

// a chord as the page shows it: Shift+A, Ctrl++
const KEY_LABELS = { plus: '+', minus: '-', equals: '=', comma: ',', period: '.', slash: '/', up: '↑', down: '↓', left: '←', right: '→' };
export const chordLabel = (chord) => chord.split('+').map((k) => KEY_LABELS[k] || (k.length === 1 ? k.toUpperCase() : k[0].toUpperCase() + k.slice(1))).join('+');

// The bindings for a model: the defaults, then the file's ({ path, text } as scgui hands it over, or null).  The panel
// hands over its press(name) and release(name), dial(steps), and how long a key stays down at the least.
export function makeKeys(model, file, { press, release, dial, hold }) {
	const warn = (s) => console.warn(`keys: ${s}`);
	const layers = [new Map(), new Map()];
	read(DEFAULTS, model, layers, 'defaults', warn);
	if (file && file.text != null)
		read(file.text, model, layers, file.path, warn);
	const bound = new Map(layers[0]);
	for (const [k, v] of layers[1])
		bound.set(k, v);
	for (const [k, v] of [...bound])
		if (!v)
			bound.delete(k);

	// panel keys held in order, each a moment after the one before so that the unit's scan sees them so; let go
	// in reverse, the first last, and never before they all went down, so that a tap is a press too
	const STEP = 30;
	function chain(keys, after) {
		const last = platform.now() + after + (keys.length - 1) * STEP;
		keys.forEach((k, i) => (after || i ? platform.timer(() => press(k), after + i * STEP) : press(k)));
		return () => platform.timer(() => keys.slice().reverse()
			.forEach((k, i) => (i ? platform.timer(() => release(k), hold + 40) : release(k))), Math.max(0, last - platform.now()) + 1);
	}

	const active = new Map();   // a computer key's name -> what lets its panel keys go
	// the bare modifiers' panel keys (Shift's, Ctrl's): while one is held, { up } what lets its keys go, null once a key
	// with a line of its own took them away
	const bare = new Map();
	for (const m of ['ctrl', 'shift']) {
		const b = bound.get(m);
		if (b && b.keys)
			bare.set(m, { keys: b.keys, held: null });
	}
	// a bare modifier's panel keys down again if a key of its own let them go: how long until a key pressed under them
	// is seen so
	function engage(m) {
		const s = bare.get(m);
		if (!s || !s.held || s.held.up)
			return 0;
		s.held.up = chain(s.keys, 0);
		return s.keys.length * STEP;
	}
	// a bare modifier's panel keys let go for a key of its own: how long until that key may go down
	function disengage(m) {
		const s = bare.get(m);
		if (!s || !s.held || !s.held.up)
			return 0;
		s.held.up();
		s.held.up = null;
		return STEP + hold;
	}
	const heldBare = (e) => [...bare.keys()].filter((m) => bare.get(m).held && (!e || modHeld(m, e)));

	return {
		// a key down: whether it was the panel's
		down(e) {
			const name = keyName(e.key);
			if (bare.has(name)) {
				const s = bare.get(name);
				if (!s.held)
					s.held = { up: chain(s.keys, 0) };
				return true;
			}
			const chord = eventChord(e), held = heldBare(e);
			let b = bound.get(chord), after = 0;
			if (b)
				after = Math.max(0, ...held.filter((m) => chord.split('+').includes(m)).map(disengage));
			else {
				// the key's own line without a held bare modifier, that modifier's panel keys under it: one left out, then both
				const tries = held.map((m) => [m]).concat(held.length > 1 ? [held] : []);
				for (const without of tries) {
					b = bound.get(eventChord(e, without));
					if (b) {
						after = Math.max(0, ...without.map(engage));
						break;
					}
				}
			}
			if (!b)
				return false;
			if (b.dial) {
				if (after)
					platform.timer(() => dial(b.dial), after);
				else
					dial(b.dial);
				return true;
			}
			if (!e.repeat && !active.has(name))
				active.set(name, chain(b.keys, after));
			return true;
		},
		up(e) {
			const name = keyName(e.key);
			const s = bare.get(name);
			if (s && s.held) {
				const h = s.held;
				s.held = null;
				if (h.up)
					h.up();
				return true;
			}
			const up = active.get(name);
			active.delete(name);
			if (up)
				up();
			return !!up;
		},
		// a panel key clicked: how long to wait before pressing it, the held bare modifiers' keys going down first
		pointer: (name) => Math.max(0, ...heldBare(null).filter((m) => !bare.get(m).keys.includes(name)).map(engage)),
		// every panel key the computer's held, let go
		blur() {
			for (const up of active.values())
				up();
			active.clear();
			for (const s of bare.values()) {
				if (s.held && s.held.up)
					s.held.up();
				s.held = null;
			}
		},
	};
}
