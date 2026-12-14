// The MIDI channels' own state, which no parameter of the unit's keeps but the mixers show beside the parts: each
// channel's volume, expression, pan, reverb and chorus sends, pitch bend, bank and program, as the last channel
// message set them.  A store of the controls' kind (store.js's param, get, set, text, bind), its leaves the channels
// of the unit's MIDI IN A to D: a value set from a control goes to the unit as its channel message (on the editor's
// port, MIDI IN A, and the later ones where the platform reaches them: a Sound Canvas's port groups), and one heard
// (hear) is only kept.  onSet(at, name, v) follows every change.  Each
// channel's activity too: a level from 0 to 1, a note's velocity through the channel's volume and expression as it
// starts, falling after, as a mixer's meter shows it (level, levelChanged).

import { platform } from './platform.js';
import { signal } from './ui.js';

const FALL = 0.85, FALL_MS = 40;   // the level kept a tick, and the tick

const pan = (v) => (v === 64 ? '0' : v < 64 ? `L${64 - v}` : `${v - 64}R`);
const PARAMS = {
	Volume: { cc: 7, max: 127, rest: 100 },
	Expression: { cc: 11, max: 127, rest: 127 },
	Pan: { cc: 10, max: 127, rest: 64, center: 64, text: pan },
	Reverb: { cc: 91, max: 127, rest: 40 },
	Chorus: { cc: 93, max: 127, rest: 0 },
	'Bank MSB': { cc: 0, max: 127, rest: 0 },
	'Bank LSB': { cc: 32, max: 127, rest: 0 },
	Program: { max: 127, rest: 0, text: (v) => `${v + 1}` },
	Bend: { max: 16383, rest: 8192, center: 8192, text: (v) => `${v - 8192}` },
};
for (const [name, q] of Object.entries(PARAMS))
	Object.assign(q, { name, min: 0, offset: 0, size: 1, fmt: { text: q.text || ((v) => `${v}`), center: q.center } });

export class Channels {
	constructor(midi) {
		this.midi = midi;
		this.state = new Map();      // base -> { name: value }
		this.binds = new Map();      // base -> Set of fn(param)
		this.onSet = () => {};
		// (at, program, lsb): a program change the unit took on a channel, the same program again too, with the bank
		// select LSB it takes it by: the last the channel was sent or heard since the reset, else null
		this.onProgram = () => {};
		this.lsbs = new Map();
		this.levels = new Map();     // base -> its activity, 0-1
		this.levelChanged = signal();
		this.falling = null;
	}

	// a channel's activity now
	level(at) { return this.levels.get(at.base) || 0; }
	// a watch (ui.js picture's) told only when this channel's activity changes, not another's
	watchLevel(at) {
		let was = this.level(at);
		return (cb) => this.levelChanged.on(() => {
			const v = this.level(at);
			if (v !== was) {
				was = v;
				cb();
			}
		});
	}

	// a note started on a channel (port 0 A to 3 D), heard or played: the level up to it, and falling from there
	played(port, ch, velocity) {
		const at = this.at(port, ch), s = this.values(at);
		const v = (velocity / 127) * (s.Volume / 127) * (s.Expression / 127);
		if (v <= this.level(at))
			return;
		this.levels.set(at.base, v);
		this.levelChanged.emit();
		if (!this.falling)
			this.falling = platform.timer(() => this.fall(), FALL_MS);
	}

	fall() {
		this.falling = null;
		for (const [k, v] of this.levels)
			if (v < 0.004)
				this.levels.delete(k);
			else
				this.levels.set(k, v * FALL);
		this.levelChanged.emit();
		if (this.levels.size)
			this.falling = platform.timer(() => this.fall(), FALL_MS);
	}

	// a channel (0-15) of MIDI IN A (port 0) to D (3)
	at(port, ch) { return { id: 'channel', base: `${port}:${ch}`, port, ch }; }

	param(at, name) { return typeof name === 'object' ? name : PARAMS[name]; }

	values(at) {
		let v = this.state.get(at.base);
		if (!v) {
			v = Object.fromEntries(Object.entries(PARAMS).map(([n, q]) => [n, q.rest]));
			this.state.set(at.base, v);
		}
		return v;
	}

	get(at, name) { return this.values(at)[this.param(at, name).name]; }
	text(at, name) { const p = this.param(at, name); return p.fmt.text(this.get(at, p)); }

	// whether the editor sends on a channel's port: MIDI IN A, and the later ones the platform reaches
	reaches(at) { return at.port < Math.max(1, this.midi.reach || 1); }

	// a value set from a control: sent as the channel's message on its port (a program after its bank)
	set(at, name, v) {
		const p = this.param(at, name);
		v = Math.max(p.min, Math.min(p.max, Math.round(v)));
		if (!this.reaches(at) || !this.keep(at, p, v))
			return;
		const ch = at.ch, s = this.values(at), send = (m) => this.midi.send(m, at.port);
		if (p.cc != null)
			send([0xb0 | ch, p.cc, v]);
		else if (p.name === 'Program') {
			for (const m of [[0xb0 | ch, 0, s['Bank MSB']], [0xb0 | ch, 32, s['Bank LSB']], [0xc0 | ch, v]])
				send(m);
			this.programmed(at, v, s['Bank LSB']);
		}
		if (p.cc === 32)
			this.lsbs.set(at.base, v);
		else if (p.name === 'Bend')
			send([0xe0 | ch, v & 127, v >> 7]);
	}

	// a sound chosen: the bank and program kept and sent on the channel's port, whatever they were
	select(at, msb, lsb, pc) {
		if (!this.reaches(at))
			return;
		this.keep(at, 'Bank MSB', msb);
		this.keep(at, 'Bank LSB', lsb);
		this.keep(at, 'Program', pc);
		for (const m of [[0xb0 | at.ch, 0, msb], [0xb0 | at.ch, 32, lsb], [0xc0 | at.ch, pc]])
			this.midi.send(m, at.port);
		this.programmed(at, pc, lsb);
	}

	// a program change gone to the unit or heard by it, after the bank select LSB that goes with it
	programmed(at, pc, lsb) {
		if (lsb != null)
			this.lsbs.set(at.base, lsb);
		this.onProgram(at, pc, this.lsbs.has(at.base) ? this.lsbs.get(at.base) : null);
	}

	// a value kept, the controls told and onSet too (unless `tell` is false); false where it is the same
	keep(at, name, v, tell = true) {
		const p = this.param(at, name), s = this.values(at);
		if (s[p.name] === v)
			return false;
		s[p.name] = v;
		this.notify(at.base, p);
		if (tell)
			this.onSet(at, p.name, v);
		return true;
	}

	// a channel message the unit's MIDI IN heard from elsewhere (port 0 A, 1 B): the values it sets kept; the
	// parameters it set by name, { at, name, v } each
	hear(d, port) {
		const kind = d[0] & 0xf0, at = this.at(port, d[0] & 15), out = [];
		const put = (name, v) => { if (this.keep(at, PARAMS[name], v)) out.push({ at, name, v }); };
		if (kind === 0x90 && d[2])
			this.played(port, d[0] & 15, d[2]);
		else if (kind === 0xb0) {
			const q = Object.values(PARAMS).find((x) => x.cc === d[1]);
			if (q)
				put(q.name, d[2]);
			if (d[1] === 32)
				this.lsbs.set(at.base, d[2]);
			// Reset All Controllers: expression and bend to their rests
			if (d[1] === 121) {
				put('Expression', 127);
				put('Bend', 8192);
			}
		} else if (kind === 0xc0) {
			put('Program', d[1]);
			this.programmed(at, d[1], null);
		}
		else if (kind === 0xe0)
			put('Bend', d[1] | (d[2] << 7));
		return out;
	}

	bind(at, fn) {
		let s = this.binds.get(at.base);
		if (!s)
			this.binds.set(at.base, s = new Set());
		s.add(fn);
	}

	unbindAll() { this.binds.clear(); }

	// every channel back at its rest, as a reset of the unit (GS Reset, GM System On) leaves them: the controls told
	reset() {
		const was = [...this.state.keys()];
		this.state.clear();
		this.lsbs.clear();
		for (const base of was)
			this.notify(base, null);
	}

	notify(base, p) {
		const s = this.binds.get(base);
		if (s)
			for (const fn of s)
				fn(p);
	}
}
