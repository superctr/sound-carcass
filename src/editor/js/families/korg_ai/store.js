// A Korg's records over its exclusive messages (the M1R's and the 01R/W's): the map's records read and written whole,
// the edit buffers' parameters one at a time.
//
// A record is one of the map's top entries (records in maps/<model>.json): its dump's function, the request that asks
// for it, its size, whether a bank byte goes before its data.  A record is read by its request and the dump that
// answers; written whole by its dump; a parameter of an edit buffer (the program's and the combination's) by the
// parameter change (41), at the page and position the map gives it, which on an M1R depend on the program's
// oscillator mode or the combination's type (the record's variant).  A parameter with no page there, the name among
// them, goes with the record's dump.  A parameter the unit changes more with (loads: an effect's type sets the type's
// parameters, a timbre's program its switch, a window's end the other end) has its record read again after it.  The
// drum kits and the global data have no parameter change: their record goes whole once an edit ends (a drag's
// release, else a moment after the last change), the M1R's global settings as they were read with them.
//
// A 03R/W's parameter change numbers a parameter once (the map's change 'number': 41, the number in two bytes, the
// value in two), with no page or position.  Its MULTI mode's tracks are a record with no dump (the map's Multi Tracks):
// their parameter changes alone, taken in that mode (the record's mode), read from the emulated unit's memory (memory)
// and from nowhere over MIDI.  A track's switch goes as its program's change (change_on): off as 0, on as the program.
//
// The unit answers every message of these on its global channel, one at a time (23 taken, 24 not, 21 and 22 a
// write's), and takes the next only after: so one message is out at a time, the next sent at the answer, and a run
// of one parameter's values (a drag) sends only the latest.  It takes a parameter change in its edit modes alone, so
// one sent in COMBI or PROG mode goes after a mode change to the edit mode.  It sends a mode change (4E) when its
// panel changes the mode, a program's or combination's dump (40, 49) when it chooses another, and a parameter change
// for the parameter under its cursor (entering an edit mode too); with EXCL at DIS in GLOBAL it sends and takes none
// of these, which no answer to the mode request tells.
//
// A 03R/W's dump can stop after its first five bytes: its program queues the rest without starting the transmitter
// again, which has run dry where one of its own long interrupts came between, and sends it only with its next message.
// So a request not answered in its dump's time and a margin is followed by the mode request, ahead of whose answer
// the rest of the dump goes out (that answer then unasked).

import { Store } from '../../store.js';
import { platform } from '../../platform.js';
import { sendingNow } from '../../dumps.js';

// the unit's modes, by the number its mode data gives (a map's own `modes` where it has them: the 03R/W's)
export const MODE_NAMES = { 0: 'COMBI', 1: 'EDIT COMBI', 2: 'PROG', 3: 'EDIT PROG', 4: 'GLOBAL', 6: 'SEQ', 8: 'DISK' };
const modesOf = (map) => (map.json.modes ? Object.fromEntries(Object.entries(map.json.modes).map(([k, v]) => [Number(k), v])) : MODE_NAMES);
const REQUEST = 0x12, MODE = 0x42, CHANGE = 0x4e, PARAM = 0x41, WRITE_PROGRAM = 0x11, WRITE_COMBINATION = 0x1a;
const ALL_PROGRAMS = 0x1c, PROGRAMS = 0x4c, ALL_COMBINATIONS = 0x1d, COMBINATIONS = 0x4d, ALL_DATA = 0x50;
// the dumps that replace stored programs or combinations
const STORED = new Set([PROGRAMS, COMBINATIONS, ALL_DATA]);
const TAKEN = new Set([0x21, 0x23]), REFUSED = new Set([0x22, 0x24, 0x26]);
// how long after a job's end an answer may still be its own, late
const LATE_MS = 1000;
// a record's dump on the cable (ten bits a byte at 31250 baud: its head, bank, bytes in sevens, F7), and the margin
// after it before the mode request follows a request
const dumpMs = (r) => (6 + (r.bank ? 1 : 0) + Math.ceil(r.size * 8 / 7)) * 0.32;
const NUDGE_MS = 100;
// the most writes of a group that go as parameter changes, not as the record's dump
const FEW = 4;

// A 01R/W oscillator's multisound and its bank (16 the card's) go as one parameter change, the Multisound's: a card's
// as the number of the unit's own multisounds (the map's run of names) more.  { ms, bank, own } of the oscillator
// whose Multisound or Multisound Bank p is, or null (an M1R's card multisounds are the same byte's 100 on)
const CARD_BANK = 16;
function multisoundPair(map, at, p) {
	const m = map.json.bank_select && /^(OSC\d Multisound)( Bank)?$/.exec(p.name);
	if (!m || !map.has(at.id, `${m[1]} Bank`))
		return null;
	const run = ((map.json.name_values || {}).multisounds || [])[0];
	return { ms: map.param(at.id, m[1]), bank: map.param(at.id, `${m[1]} Bank`), own: run ? run[1] : 0 };
}

// seven bytes in eight: first their top bits, the first byte's lowest
export function pack(bytes) {
	const out = [];
	for (let i = 0; i < bytes.length; i += 7) {
		const run = bytes.slice(i, i + 7);
		out.push(run.reduce((a, b, k) => a | (((b >> 7) & 1) << k), 0), ...run.map((b) => b & 127));
	}
	return out;
}
export function unpack(data) {
	const out = [];
	for (let i = 0; i < data.length; i += 8)
		for (let k = 1; k < 8 && i + k < data.length; k++)
			out.push(data[i + k] | (((data[i] >> (k - 1)) & 1) << 7));
	return out;
}

// The store over a Korg's map: a value is a byte's bits (field), two's complement where signed, and a switch with its
// polarity (pol, the polarity's bit) reads -1, 0 or +1; a value of several switches in one field reads as its place in
// codes (the field's value each value has), a value read shift above the byte's, and one that is fixed (min, its max
// the same) as min; a value of two bytes (an effect's delay time) the low byte first; a byte written to more places
// (mirror: an effect's balance on both its channels) written there too.  A write goes to the unit as its parameter
// change or its record's dump (KorgUnit)
export class KorgStore extends Store {
	constructor(map, unit) {
		super(map, unit);
		this.unit = unit;
		unit.store = this;
		// the records by name, each with its place and leaves
		this.records = Object.entries(map.json.records).map(([name, r]) => ({ name, ...r, at: map.top(name) }));
		this.dirty = new Set();
		this.held = false;
		this.timer = null;
		// the bytes of a record with no parameter change (the global data, the drum kits) as the unit last held them: read
		// or sent
		this.last = new Map();
	}

	// the record an address lies in
	recordOf(addr) {
		return this.records.find((r) => addr >= r.at.base && addr < r.at.base + r.size) || null;
	}

	encode(bytes, p, v) {
		if (p.bits !== 8)
			return super.encode(bytes, p, v);
		if (p.size === 2) {
			bytes[p.offset] = v & 255;
			bytes[p.offset + 1] = (v >> 8) & 255;
			return;
		}
		this.encodeByte(bytes, p, v);
		for (const o of p.mirror || [])
			bytes[o] = bytes[p.offset];
	}
	encodeByte(bytes, p, v) {
		const [lo, w] = p.field || [0, 8];
		let b = bytes[p.offset];
		if (p.min === p.max)
			return;
		if (p.codes)
			v = p.codes[v - p.min];
		if (p.shift)
			v -= p.shift;
		if (p.pol != null) {
			b = (b & ~((1 << lo) | (1 << p.pol))) | (v ? 1 << lo : 0) | (v < 0 ? 1 << p.pol : 0);
			bytes[p.offset] = b;
			return;
		}
		const mask = ((1 << w) - 1) << lo;
		bytes[p.offset] = (b & ~mask) | (((v < 0 ? v + (1 << w) : v) << lo) & mask);
	}

	decode(bytes, p) {
		if (p.bits !== 8)
			return super.decode(bytes, p);
		if (p.size === 2)
			return bytes[p.offset] | (bytes[p.offset + 1] << 8);
		const b = bytes[p.offset];
		const [lo, w] = p.field || [0, 8];
		if (p.min === p.max)
			return p.min;
		if (p.pol != null)
			return (b >> lo) & 1 ? ((b >> p.pol) & 1 ? -1 : 1) : 0;
		const v = (b >> lo) & ((1 << w) - 1);
		if (p.codes)
			return p.min + Math.max(0, p.codes.indexOf(v));
		return (p.signed && v >= 1 << (w - 1) ? v - (1 << w) : v) + (p.shift || 0);
	}

	// an edit (history) apart from an undo or redo: what it brings with it that the unit sets itself (local: an effect's
	// initial values with its type) is kept and not sent; its undo sends it
	set(at, name, v, history = true, force = false) {
		// (an edit while another sound is being chosen (unit.choosing) waits for it, and is then the new sound's)
		const choosing = history && !this.batched && this.unit.choosing;
		if (choosing) {
			choosing.then(() => this.set(at, name, v, history, force));
			return undefined;
		}
		// (a drag held: a set of another parameter outside a group is no part of it, its end lost)
		if (this.held && history && !this.batched) {
			const key = `${at.base}:${typeof name === 'string' ? name : name.name}`;
			if (this.heldKey == null)
				this.heldKey = key;
			else if (key !== this.heldKey)
				this.loose();
		}
		const was = this.editing;
		this.editing = history;
		try {
			return super.set(at, name, v, history, force);
		} finally {
			this.editing = was;
		}
	}

	// Many values at once (a group: an INIT, a copy, a swap; an undo or redo of one): each record's writes held until
	// they are all set, then sent as their parameter changes where they are few and each has one, else as the record's
	// dump
	group(fn) {
		return this.batch(() => super.group(fn));
	}
	// (an undo sets a step's values back in the order opposite to theirs, so that of two that share bits the earlier's
	// is left)
	undo(keys = this.frontKeys()) {
		return this.inItsMode('undoStack', keys, () => {
			const top = this.topOf(keys), step = top && top.step;
			if (step)
				step.reverse();
			try {
				return this.batch(() => super.undo(keys));
			} finally {
				if (step)
					step.reverse();
			}
		});
	}
	redo(keys = this.frontKeys()) {
		return this.inItsMode('redoStack', keys, () => this.batch(() => super.redo(keys)));
	}
	// A step on an edit buffer undone or redone in the mode of that buffer: the unit takes a parameter change or a dump
	// into the buffer of the mode it is in, so from the other mode it is first put in the step's (toMode, the family's:
	// a promise of whether it went there, or null where it is there already), one step at a time
	inItsMode(stack, keys, fn) {
		if (this.modeWait)
			return undefined;
		const e = this.topOf(keys, stack);
		const r = e && e.step && this.records.find((x) => x.change && x.dump != null && this.stepsOn(x)(e));
		const going = r && this.toMode ? this.toMode(r) : null;
		if (!going)
			return fn();
		this.modeWait = true;
		return going.then((ok) => (ok && this.topOf(keys, stack) === e ? fn() : undefined)).finally(() => { this.modeWait = false; });
	}
	batch(fn) {
		const outer = !!this.batched;
		if (!outer)
			this.batched = new Map();
		try {
			return fn();
		} finally {
			if (!outer) {
				const all = this.batched;
				this.batched = null;
				for (const [r, ws] of all)
					if (r.dump != null && (ws.length > FEW || this.unit.reading || ws.some((w) => !w.p || !this.unit.changeOf(r, w.p)))) {
						this.dirty.add(r);
						this.soon(0);
					} else
						ws.forEach((w) => this.queue(w.addr, w.bytes, w.p, w.editing));
			}
		}
	}

	// a write: an edit buffer's parameter as its parameter change where it has one now, else the record whole
	queue(addr, bytes, p = null, editing = this.editing) {
		const r = this.recordOf(addr);
		if (!r || (p && p.local && editing))
			return;
		if (this.batched) {
			if (!this.batched.has(r))
				this.batched.set(r, []);
			this.batched.get(r).push({ addr, bytes, p, editing });
			return;
		}
		// (an oscillator's multisound or its bank: the two as the Multisound's change, the unit's answer read back)
		const pair = p && multisoundPair(this.map, r.at, p);
		if (pair && !this.unit.reading) {
			const ms = this.get(r.at, pair.ms), ch = this.unit.changeOf(r, pair.ms);
			if (ch) {
				this.unit.change(ch, this.get(r.at, pair.bank) === CARD_BANK ? pair.own + ms : ms);
				this.reload(r);
				return;
			}
		}
		// (while a card is read slot by slot the edit buffer is the slots': the record goes whole after it)
		const ch = p && (!this.unit.reading || r.dump == null) && this.unit.changeOf(r, p);
		if (ch) {
			// (a view's shift taken off: the change carries the byte's value; a switch sent as the parameter it turns on)
			const at = this.leafAt(addr), on = p.change_on && this.map.param(at.id, p.change_on);
			// (a program whose switch is off: kept until the switch turns it on, its change turning it on now)
			const sw = this.map.block(at.id).params.find((q) => q.change_on === p.name);
			if (sw && !this.get(at, sw))
				return;
			this.unit.change(ch, on ? (this.get(at, p) ? this.get(at, on) : -ch.bias) : this.get(at, p) - (p.shift || 0));
			// (a parameter the unit changes more with: an effect's type its parameters, a timbre's program its switch)
			if (p.loads)
				this.reload(r);
			return;
		}
		if (r.dump == null)
			return;
		this.dirty.add(r);
		this.soon();
	}
	flush() {}
	// a record read again a moment after a change the unit takes further; after what the editor still has to send of
	// it (an effect's type undone with its parameters), which the unit then holds
	reload(r) {
		platform.cancel(this.reloading);
		this.reloading = platform.timer(() => {
			if (this.dirty.has(r) || this.held)
				return this.reload(r);
			this.reloading = null;
			this.read(r.at);
		}, 300);
	}

	// the leaf a parameter's byte lies in
	leafAt(addr) {
		for (const l of this.leaves.values())
			if (addr >= l.base && addr < l.base + l.bytes.length)
				return { base: l.base, id: l.id };
		return null;
	}

	// a drag under way holds its record's dump until it ends, as one step to undo
	// (one begun with another still held, or a set of another parameter, ends the one before: its release was lost)
	gesture(on) {
		if (on) {
			if (this.held)
				this.loose();
			this.held = true;
			this.heldKey = null;
			this.begin();
			return;
		}
		if (!this.held)
			return;
		this.held = false;
		this.end();
		this.soon(0);
	}
	loose() {
		this.held = false;
		this.heldKey = null;
		this.end();
		this.sendDirty();
	}
	soon(ms = 300) {
		platform.cancel(this.timer);
		if (!this.held && !this.unit.reading)
			this.timer = platform.timer(() => this.sendDirty(), ms);
	}
	sendDirty() {
		platform.cancel(this.timer);
		this.timer = null;
		for (const r of [...this.dirty]) {
			this.dirty.delete(r);
			if (r.change)
				this.unit.dump(r, this.bytesOf(r));
			else
				this.sendWhole(r);
		}
	}
	// A record with no parameter change (the global data, the drum kits) asked for again just before it goes, the
	// editor's own changes laid over what the unit holds now, so that what its panel changed since is kept
	async sendWhole(r) {
		const was = this.last.get(r.name), now = was && await this.unit.request(r);
		let bytes = this.bytesOf(r);
		if (now) {
			bytes = now.map((b, i) => (bytes[i] !== was[i] ? bytes[i] : b));
			this.apply(r.at.base, bytes, false);
		}
		if (await this.unit.dump(r, bytes))
			this.last.set(r.name, bytes);
	}
	// a dump sent to the edit buffer elsewhere (LIBRARY's SEND…): its bytes the store's, the record's history dropped
	sentToBuffer(msgs, mode = null) {
		if (mode != null)
			this.unit.mode = mode;
		for (const d of msgs) {
			const r = this.unit.own(d) && this.records.find((x) => x.dump === d[4] && !x.bank);
			const bytes = r && unpack(d.slice(5, -1)).slice(0, r.size);
			if (!r || bytes.length !== r.size)
				continue;
			for (const x of this.map.leaves(r.at))
				this.leaf(x);
			this.apply(r.at.base, bytes, false);
			this.forget(r);
			this.unit.onSound(r);
		}
	}
	// whole banks sent into the unit's memory elsewhere (LIBRARY's SEND…): the stored ones read again
	sentToMemory(msgs) {
		if (msgs.some((d) => this.unit.own(d) && STORED.has(d[4])))
			this.unit.onStored();
	}
	// the history's steps on a record dropped (another sound in it)
	stepsOn(r) {
		return (e) => !!e.step && e.step.some((s) => s.at.base >= r.at.base && s.at.base < r.at.base + r.size);
	}
	forget(r) {
		this.dropSteps(this.stepsOn(r));
		this.marks.delete(r.name);
		this.onHistory();
	}
	// (where the unit hears edits: through the unit's link)
	reached() { return !this.unit.midi.held; }

	// a record's bytes as the editor holds them, from its leaves
	bytesOf(r) {
		const out = new Uint8Array(r.size);
		for (const l of this.leaves.values())
			if (l.base >= r.at.base && l.base < r.at.base + r.size)
				out.set(l.bytes, l.base - r.at.base);
		return [...out];
	}
	// whether every leaf of a record has been read from the unit
	known(r) {
		const ls = this.map.leaves(r.at);
		return ls.every((x) => { const l = this.leaves.get(`${x.base}:${x.id}`); return l && l.known; });
	}

	// a leaf read: its record asked for whole, or one with no dump read from the emulated unit's memory (memory(r): its
	// bytes, or null)
	async read(at) {
		const r = this.recordOf(at.base);
		if (!r)
			return false;
		const got = r.request == null ? this.memory && await this.memory(r) : await this.unit.request(r);
		if (!got)
			return false;
		for (const x of this.map.leaves(r.at))
			this.leaf(x);
		this.apply(r.at.base, got, false);
		if (!r.change)
			this.last.set(r.name, [...got]);
		return true;
	}
	readRange(addr) { return this.read({ base: addr }); }
	// bytes at an address, asked of the unit now: its record's, or null
	async readBytes(addr, size) {
		const r = this.recordOf(addr);
		const got = r && await this.unit.request(r);
		return got ? Uint8Array.from(got.slice(addr - r.at.base, addr - r.at.base + size)) : null;
	}
	// what is still on its way to the unit, or ''
	busy() {
		const u = this.unit;
		return this.unit.choosing ? 'a sound is being chosen' : this.modeWait ? 'an undo waits for the unit\'s mode' : u.reading ? 'a card is read slot by slot' : u.busy || u.jobs.length ? 'a message to the unit awaits its answer' : this.dirty.size || this.held || this.timer ? 'a record waits to be sent'
			: this.reloading ? 'a record waits to be read again' : '';
	}

	// a parameter's value from the unit, in its leaf: told as the unit's own edit
	fromUnit(at, p, v) {
		const l = this.leaf(at);
		const bytes = [...l.bytes];
		this.encode(bytes, p, v);
		this.apply(l.base + p.offset, [bytes[p.offset]], false, null, true);
	}
}

// The unit: its global channel and mode, its requests and answers, its parameter changes paced, what its panel sends
export class KorgUnit {
	constructor(midi, map) {
		this.midi = midi;
		this.map = map;
		this.id = map.modelId[0];
		this.channel = null;          // its global channel, once it has answered
		this.mode = null;             // its mode, as it last told
		this.modes = modesOf(map);    // its modes' names, by number
		this.alloc = 0;               // an M1R's memory allocation (1: 50 programs and 50 combinations)
		this.silent = false;          // it answered no mode request: EXCL at DIS, or not there
		this.cardByte = 0;            // its mode data's card byte: the kind of card in the slot and what it holds
		this.store = null;
		this.onData = () => {};       // (the store's)
		this.writes = 0;
		this.jobs = [];               // messages to send, each when the one before is answered
		this.busy = null;
		this.reading = false;         // a card being read slot by slot (copy.js): edits held, WRITE refused
		this.choosing = null;         // a sound being chosen and read (pages.js): a promise edits wait for
		this.changes = new Map();     // a parameter's latest value to send, by its page and position (or number)
		this.onMode = () => {};       // (mode): the unit's panel changed its mode
		this.onSound = () => {};      // (record): it chose another program or combination
		this.onRefused = () => {};    // (what): it refused a message
		this.onStored = () => {};     // (): it took a dump or a write another sender sent, which may have replaced what it stores
		this.ended = 0;               // when the last job ended
		midi.foreign = (d) => this.receive(d);
	}

	connected() { return this.midi.connected(); }
	get device() { return this.midi.device; }
	head(fn, ch = this.channel ?? 0) { return [0xf0, 0x42, 0x30 | ch, this.id, fn]; }
	own(d) { return d[0] === 0xf0 && d[1] === 0x42 && (d[2] & 0xf0) === 0x30 && d[3] === this.id; }

	// the mode request on every channel: the unit answers on its global one alone.  True where it answered
	async ask() {
		if (!this.midi.connected())
			return false;
		const got = await this.send(null, (d) => d[4] === MODE, 1500,
			Array.from({ length: 16 }, (_, ch) => [0xf0, 0x42, 0x30 | ch, this.id, REQUEST, 0xf7]));
		this.silent = !got;
		if (got) {
			this.channel = got[2] & 15;
			this.mode = got[5] & 15;
			this.alloc = got[6] & 1;
			this.cardByte = got[7] ?? 0;
		}
		return !!got;
	}

	// messages out, in turn behind those before, and the answer wanted (or null at the time given): `msgs` a message
	// or several, `wanted(d)` the answer's test, `nudge` (where a dump answers) when the mode request follows
	send(msgs, wanted, ms, many = null, told = false, nudge = 0) {
		if (!this.midi.reaches()) {
			// (held back: told, as a data set held back is)
			if (this.midi.held)
				this.midi.onDropped();
			return Promise.resolve(null);
		}
		return new Promise((done) => {
			this.jobs.push({ msgs: many || (typeof msgs === 'function' ? msgs : Array.isArray(msgs[0]) ? msgs : [msgs]), wanted, ms, done, told, nudge });
			this.pump();
		});
	}
	// (behind a LIBRARY send under way: the unit's answers do not say which message they are to)
	pump() {
		if (this.busy || !this.jobs.length || this.waiting)
			return;
		if (sendingNow()) {
			this.waiting = platform.timer(() => { this.waiting = null; this.pump(); }, 100);
			return;
		}
		const j = this.busy = this.jobs.shift();
		const end = (d) => {
			platform.cancel(j.timer);
			platform.cancel(j.nudger);
			this.busy = null;
			this.ended = platform.now();
			j.done(d);
			this.pump();
		};
		j.end = end;
		j.timer = platform.timer(() => end(null), j.ms);
		if (j.nudge)
			j.nudger = platform.timer(() => this.midi.send([...this.head(REQUEST), 0xf7]), j.nudge);
		this.writes++;
		for (const m of typeof j.msgs === 'function' ? j.msgs() : j.msgs)
			this.midi.send(m);
	}

	receive(d) {
		if (!this.own(d))
			return;
		const fn = d[4], j = this.busy;
		// (an answer that is also what the panel sends, a job's `told`: taken as both)
		if (j && j.wanted(d)) {
			j.end(d);
			if (!j.told)
				return;
		} else if (TAKEN.has(fn) && !sendingNow() && platform.now() - this.ended > LATE_MS) {
			// (taken, and no message of the editor's asked: another sender's dump or write, LIBRARY's told by the store)
			this.onStored();
			return;
		}
		// what the panel sends: a mode, a program or combination chosen, the parameter under the cursor
		if (fn === CHANGE) {
			this.mode = d[5] & 15;
			this.onMode(this.mode);
			return;
		}
		const r = this.store && this.store.records.find((x) => x.dump === fn && !x.bank);
		if (r) {
			const bytes = unpack(d.slice(5, -1)).slice(0, r.size);
			if (bytes.length === r.size) {
				for (const x of this.map.leaves(r.at))
					this.store.leaf(x);
				this.store.apply(r.at.base, bytes, false);
				this.onSound(r);
			}
			return;
		}
		if (fn === PARAM)
			this.heardChange(d);
	}

	// a record asked for and its dump taken: its bytes, or null
	async request(r) {
		if (this.silent || r.request == null)
			return null;
		const msg = [...this.head(r.request), ...(r.bank ? [0] : []), 0xf7];
		const d = await this.send(msg, (x) => x[4] === r.dump || REFUSED.has(x[4]), 4000, null, false, NUDGE_MS + dumpMs(r));
		if (!d || d[4] !== r.dump)
			return null;
		const bytes = unpack(d.slice(5 + (r.bank ? 1 : 0), -1)).slice(0, r.size);
		return bytes.length === r.size ? bytes : null;
	}

	// a record sent whole: true where taken
	async dump(r, bytes) {
		if (this.silent || r.dump == null)
			return false;
		const msg = [...this.head(r.dump), ...(r.bank ? [0] : []), ...pack(bytes), 0xf7];
		const d = await this.send(msg, (x) => TAKEN.has(x[4]) || REFUSED.has(x[4]), 4000);
		if (d && REFUSED.has(d[4]))
			this.onRefused(r.name);
		// (a 01R/W in its edit modes takes a dump but one value: in EDIT PROG the program's oscillator mode is kept, in
		// EDIT COMBI timbre 1's mode is left wrong; that value then goes as its parameter change)
		const fix = r.change === 'page,stage,position' && { 3: { Program: 'Oscillator Mode' }, 1: { Combination: 'Timbre 1 Mode' } }[this.mode];
		const p = fix && fix[r.name] ? this.map.param(r.at.id, fix[r.name]) : null;
		if (p && d && TAKEN.has(d[4]))
			this.change(this.changeOf(r, p), this.store.decode(bytes, p));
		return !!d && TAKEN.has(d[4]);
	}

	// the record's variant now (an M1R program's oscillator mode, a combination's type), which its pages are by
	variant(r) {
		if (!r.variant)
			return null;
		const [name, values] = r.variant;
		return values[this.store.get(r.at, name)] ?? null;
	}
	// where the parameter change reaches a parameter now: { page, stage, pos, bias } (a 03R/W's number as the page, no
	// stage or position), or null
	changeOf(r, p) {
		let c = p.change;
		if (c == null)
			return null;
		if (typeof c === 'object' && !Array.isArray(c))
			c = c[this.variant(r)];
		if (c == null)
			return null;
		// (bias: what the message's value is above the parameter's, the parameter's own or its variant's)
		const bias = p.change_bias || 0;
		if (r.change === 'number')
			return { page: c, stage: null, pos: null, bias, mode: r.mode ?? null };
		return r.change === 'page,stage,position' ? { page: c[0], stage: c[1], pos: c[2], bias } : { page: c[0], stage: null, pos: c[1], bias: c[2] || bias };
	}
	// a parameter change on its way; a value waiting for its turn is replaced by a newer one.  The unit takes them in
	// its edit modes alone: from COMBI or PROG it goes to the edit mode first (a MULTI track's, to MULTI mode)
	// A value stays in `changes` until the unit has answered it, so that what the unit sends meanwhile of that
	// parameter (its own value, as it enters its edit mode) is not taken over it.
	change(c, v) {
		const key = `${c.page}:${c.stage}:${c.pos}`;
		const had = this.changes.get(key);
		this.changes.set(key, { c, v: v + c.bias, sent: false });
		if (had && !had.sent)
			return;
		if (this.silent) {
			this.changes.delete(key);
			return;
		}
		// (a record of one mode's, MULTI's tracks: the unit put in that mode first)
		if (c.mode != null) {
			if (this.mode !== c.mode)
				this.setMode(c.mode);
		} else if (this.mode === 0 || this.mode === 2)
			this.setMode(this.mode + 1);
		let x = null;
		this.send(() => {
			x = this.changes.get(key);
			x.sent = true;
			const w = x.v & 0xffff;
			if (x.c.pos == null)
				return [[...this.head(PARAM), x.c.page & 127, x.c.page >> 7, w & 127, (w >> 7) & 127, 0xf7]];
			return [[...this.head(PARAM), x.c.page, ...(x.c.stage != null ? [x.c.stage] : []), x.c.pos, w & 127, (w >> 7) & 127, 0xf7]];
		}, (m) => TAKEN.has(m[4]) || REFUSED.has(m[4]), 400).then((d) => {
			if (this.changes.get(key) === x)
				this.changes.delete(key);
			if (d && REFUSED.has(d[4]))
				this.onRefused('parameter');
		});
	}

	// a parameter change the unit sent (its cursor on a parameter, an edit on its panel): the value in the edit
	// buffer of the mode it is in
	heardChange(d) {
		const form = this.map.json.records.Program.change, stage = form === 'page,stage,position', number = form === 'number';
		const page = number ? d[5] | (d[6] << 7) : d[5], st = stage ? d[6] : null, pos = number ? null : d[stage ? 7 : 6];
		const lo = d[stage ? 8 : 7], hi = d[stage ? 9 : 8];
		let v = lo | (hi << 7);
		if (v & 0x2000)
			v -= 0x4000;
		const own = this.store.records.find((x) => x.mode === this.mode);
		const r = own || this.store.records.find((x) => x.name === ([0, 1].includes(this.mode) ? 'Combination' : 'Program'));
		// (a value of the editor's still on its way is newer: the unit sends its own as it enters its edit mode)
		if (!r || (!own && ![0, 1, 2, 3].includes(this.mode)) || this.changes.has(`${page}:${st}:${pos}`))
			return;
		for (const p of this.map.block(r.at.id).params) {
			const c = this.changeOf(r, p);
			if (c && c.page === page && c.pos === pos && c.stage === st) {
				const pair = multisoundPair(this.map, r.at, p), x = v - c.bias;
				// (a switch's change is its program's: 0 the switch off, else the program and the switch on)
				const sw = this.map.block(r.at.id).params.find((q) => q.change_on === p.name);
				if (sw) {
					if (x >= p.min)
						this.store.fromUnit(r.at, p, x);
					this.store.fromUnit(r.at, sw, x >= p.min ? 1 : 0);
				} else if (pair) {
					this.store.fromUnit(r.at, pair.bank, x >= pair.own ? CARD_BANK : 0);
					this.store.fromUnit(r.at, pair.ms, x >= pair.own ? x - pair.own : x);
				} else
					this.store.fromUnit(r.at, p, x);
				return;
			}
		}
	}

	// the unit's mode changed (4E): `mode` its number, `bank` an M1R's bank to go to (0 internal, 1 the card); true
	// where it was taken
	async setMode(mode, bank = null) {
		const korg01 = this.map.json.records.Program.change !== 'page,position';
		// (an M1R takes the bank only in the mode it is in already: from another, the mode first)
		if (!korg01 && bank != null && this.mode !== mode) {
			const ok = await this.setMode(mode);
			if (!ok)
				return ok;
		}
		// (an M1R's second byte keeps its memory allocation and bank, or sets the bank with the allocation it has)
		const msg = [...this.head(CHANGE), mode, korg01 ? 0 : bank == null ? 0x10 : (this.alloc << 1) | bank, 0xf7];
		// (taken as done at once, for the messages queued behind it)
		const was = this.mode;
		this.mode = mode;
		const d = await this.send(msg, (x) => TAKEN.has(x[4]) || REFUSED.has(x[4]), 1200);
		if (d && !TAKEN.has(d[4]))
			this.mode = was;
		// (a mode it is in already gets no answer from a 01R/W)
		return !d ? null : TAKEN.has(d[4]);
	}

	// The memory card's banks of sounds, as the mode data's card byte tells them: [{ i, count, protect }].  An M1R's
	// (00ll 00mm): a ROM card (ll 1) or a RAM card (2, 3 protected) of 100 programs and combinations (mm 0) or 50 of each
	// and songs (1), bank C, 1 in a request; songs alone (2) none.  A 01R/W's (00cc 00vv): a ROM card (cc 1) or a RAM
	// card (2, 3 protected), banks C (2) and D (3) unless their bit of vv says songs.  cc or ll 0 is no card or one not
	// formatted
	cardBanks() {
		const b = this.cardByte, kind = (b >> 4) & 3, v = b & 3, protect = kind !== 2;
		if (!kind)
			return [];
		if (!this.map.json.bank_select)
			return v === 2 ? [] : [{ i: 1, count: v === 1 ? 50 : 100, protect }];
		return [2, 3].filter((i) => !(v & (1 << (i - 2)))).map((i) => ({ i, count: 100, protect }));
	}

	// every program's bytes, by the dump of all programs (an M1R's internal ones, a 01R/W's banks A and B; an M1R's
	// card's with `bank` 1), or null: the dump takes the cable some 5 s on an M1R, 12.6 s on a 01R/W
	async programs(bank = 0, started = null) {
		if (this.silent)
			return null;
		const msg = [...this.head(ALL_PROGRAMS), bank, 0xf7];
		const d = await this.send(() => { if (started) started(); return [msg]; }, (x) => x[4] === PROGRAMS || REFUSED.has(x[4]), 30000);
		return d && d[4] === PROGRAMS ? unpack(d.slice(6, -1)) : null;
	}

	// every combination's bytes, by the dump of all combinations (an M1R's internal ones, a 01R/W's banks A and B; an
	// M1R's card's with `bank` 1), or null: some 4.5 s on an M1R, 9.4 s on a 01R/W
	async combinations(bank = 0, started = null) {
		if (this.silent)
			return null;
		const msg = [...this.head(ALL_COMBINATIONS), bank, 0xf7];
		const d = await this.send(() => { if (started) started(); return [msg]; }, (x) => x[4] === COMBINATIONS || REFUSED.has(x[4]), 30000);
		return d && d[4] === COMBINATIONS ? unpack(d.slice(6, -1)) : null;
	}

	// a program change on the global channel, after the bank (01R/W, controller 32: A to D; a 03R/W's controller 0
	// too, 0 but for its ROM bank's last program, which the map's `last` chooses by the two controllers alone)
	selects(n, bank) {
		const ch = this.channel ?? 0, rom = this.map.json.rom_banks;
		if (bank == null)
			return [[0xc0 | ch, n]];
		const last = rom && rom[bank] && rom[bank].last && n === rom[bank].count - 1 ? rom[bank].last : null;
		const msb = rom ? [[0xb0 | ch, 0, last ? last[0] : 0]] : [];
		return [...msb, [0xb0 | ch, 32, last ? last[1] : bank], [0xc0 | ch, last ? 0 : n]];
	}
	choose(n, bank = null) {
		for (const m of this.selects(n, bank))
			this.midi.send(m);
	}
	// the same in turn with the messages to the unit, record r's sound chosen: done once the unit sends that record's
	// dump, as it does when it chooses another (or a moment after, where it was on it already), so that what is sent
	// next goes to the sound chosen
	chooseInTurn(r, n, bank = null) {
		return this.send(this.selects(n, bank), (d) => d[4] === r.dump, 1000, null, true);
	}

	// the edit buffer written into a slot (11 a program, 1A a combination): true where written
	async write(r, bank, n) {
		const fn = r.name === 'Program' ? WRITE_PROGRAM : WRITE_COMBINATION;
		const d = await this.send([...this.head(fn), bank, n, 0xf7], (x) => TAKEN.has(x[4]) || REFUSED.has(x[4]), 3000);
		return !d ? null : TAKEN.has(d[4]);
	}
}
