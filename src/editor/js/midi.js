// MIDI through the platform's ports, and Roland's exclusive messages: Data Set 1 (DT1) out, Data Request 1
// (RQ1) out and the DT1 the unit answers with, and the identity request.  One RQ1 is outstanding at a time; one
// queued behind it whose asker no longer wants it (alive() false) is dropped unsent, answered null.  A request the
// unit answers with several data sets (a list of its sounds, a bulk dump) is outstanding until its last.  A
// second model ID the unit answers to (the XV's GS map, three-byte addresses) is a view of the same ports:
// view(modelId, addressBytes).
//
// A Sound Canvas's port groups (groups, otherGroup): the address of a group's parameter carries its port above the
// address's bytes, so the store keeps each group's apart.  Group A is reached on port A; group B on port A at the
// other group's address (50 for 40), where the unit takes it and answers it; groups C and D on their own ports, which
// answer on their own outputs.  A data set heard on port B at 40 is group B's, at 50 group A's.  The ports the
// platform reaches (platform.midi.reach, one on the web) bound which groups the editor can talk to.  A group past A
// that leaves a request unanswered is not asked again in that read (newRead): its other requests are answered null
// unsent, so that a group the unit does not answer for costs one request's wait, not one each.

import { fromAddr, toAddr } from './map.js';
import { platform } from './platform.js';

// A message that puts a unit back at its defaults: GM System On or Off, GM2 System On, and a GS map's GS Reset
// (40 00 7F, a port group's 50 00 7F) or a Sound Canvas's System Mode Set (00 00 7F)
export function isReset(d) {
	if (d[0] !== 0xf0)
		return false;
	if (d[1] === 0x7e && d[3] === 0x09 && d[4] >= 1 && d[4] <= 3)
		return true;
	return d[1] === 0x41 && d[3] === 0x42 && d[4] === 0x12 && [0x00, 0x40, 0x50].includes(d[5]) && d[6] === 0x00 && d[7] === 0x7f;
}

// a message that switches a unit's sound mode, as which: GM System On ('gm1'), GM2 System On ('gm2'), GM System Off
// ('gmoff'), a GS Reset (a Sound Canvas's Mode Set too: 'gs'), XG System On ('xg'), a Studio Canvas's SD Native On
// ('native'); else null
export function modeSwitch(d) {
	if (d[0] !== 0xf0)
		return null;
	if (d[1] === 0x7e && d[3] === 0x09)
		return { 1: 'gm1', 2: 'gmoff', 3: 'gm2' }[d[4]] || null;
	if (d[1] === 0x41 && d[3] === 0x42 && d[4] === 0x12 && [0x00, 0x40, 0x50].includes(d[5]) && d[6] === 0x00 && d[7] === 0x7f)
		return 'gs';
	if (d[1] === 0x43 && (d[2] & 0xf0) === 0x10 && d[3] === 0x4c && d[4] === 0 && d[5] === 0 && d[6] === 0x7e && d[7] === 0)
		return 'xg';
	if (d[1] === 0x41 && d[3] === 0x00 && d[4] === 0x48 && d[5] === 0x12 && d[6] === 0 && d[7] === 0 && d[8] === 0 && d[9] === 0)
		return 'native';
	return null;
}

// what a request held back answers (reach.js), where one the unit left unanswered gives null: falsy as that is, so a
// caller that does not ask takes it as no answer
export const HELD = undefined;
export const isHeld = (got) => got === HELD;

const checksum = (bytes) => (128 - (bytes.reduce((a, b) => a + b, 0) % 128)) % 128;

export class Midi {
	constructor(modelId, alen = 4) {
		this.modelId = modelId;
		this.alen = alen;             // the address's bytes: four, a GS map's three
		this.groups = 1;              // the unit's port groups (a Sound Canvas's), and the first address byte's
		this.otherGroup = 0;          //   step to the other group's parts from the same port (10H), or 0
		this.device = 0x10;
		this.universalAll = false;
		this.gap = 120;               // ms a long answer may pause between its messages before it counts as ended
		this.between = 0;             // ms between data sets, for a unit that loses those that come one upon another
		this.dts = [];                // the data sets waiting for it
		this.dtAt = 0;                // when the next may go
		this.retry = false;           // a request left unanswered asked once more before it is given up (pace.retry)
		this.ring = null;             // a unit that builds what it sends in a ring of its own, { size, cuts, pad } (pace.ring),
		this.ringAt = 0;              //   and where in it the next answer starts, as the answers since the start tell
		this.after = 0;               // ms after an answer in which the unit holds a data set it is sent, and the most it holds
		                              //   one (pace.after)
		this.answeredAt = -Infinity;  // when the unit last sent an answer's message
		this.takenAt = 0;             // by when the unit has taken the data sets it holds: a request behind them waits so much longer
		this.input = null;
		this.output = null;
		this.thru = null;
		this.onData = () => {};       // (address, bytes, asOf, own): every DT1 that arrives; asOf for an answer (below),
		                              //   own for one the unit sent unasked (a panel edit)
		this.writes = 0;              // the DT1s sent: an answer reflects those sent before its request, not after
		this.onActivity = () => {};
		this.onSelect = () => {};     // (message): a program or bank change the unit's inputs heard (heard)
		this.onReset = () => {};      // (message): a reset the unit's inputs heard (GS Reset, GM System On: isReset)
		this.onModeSwitch = () => {}; // (kind): a sound mode switch they heard (modeSwitch)
		this.onChannel = () => {};    // (message, port): any channel message they heard
		this.onPorts = () => {};
		this.onLink = () => {};       // the ports opened or closed (setPorts)
		this.onUnanswered = () => {}; // a request the unit left unanswered (reach.js)
		this.onDropped = () => {};    // a data set or exclusive message held back, not sent (the shell says so)
		this.held = false;            // the unit out of reach (reach.js): the editor's requests and data sets held back
		this.answers = 0;             // the requests the unit has answered
		this.silent = new Set();      // the ports past A that left a request unanswered in this read (newRead): not
		                              //   asked again in it, their requests answered null at once
		this.takenAsOf = 0;           // the DT1s sent before the last request the unit answered: those it has taken
		this.queue = [];
		this.busy = null;
		this.views = [];
		this.identified = null;       // the identity request's answer awaited (askIdentity)
		this.answered = null;         // (message): a Korg's answers, while one is awaited (dumps.js)
		this.foreign = null;          // (message): another maker's exclusive messages, where the editor speaks them (families/korg_ai/store.js)
		this.listeners = new Set();   // those told of the traffic beside the hooks above (listen)
	}

	// L told of the traffic, beside the editor's own hooks, until the function given back is called; each member is
	// optional: sent(bytes, port) a message the editor sent, wrote(addr, data, view) a data set it sent, data(addr,
	// bytes, asOf, own, view) a data set that arrived, heard(message, port) a message the unit's inputs heard from
	// elsewhere
	listen(L) {
		this.listeners.add(L);
		return () => this.listeners.delete(L);
	}
	tell(what, ...a) {
		for (const L of this.listeners)
			if (L[what])
				L[what](...a);
	}

	// the same ports under another model ID: dt1, rq1 and onData as the Midi's own; a view of port groups (a Studio
	// Canvas's GS map, a group a port) keeps a group's port above its address as the Midi's own does
	view(modelId, alen, groups = 1) {
		const self = this;
		const v = {
			modelId, alen, groups, onData: () => {},
			dt1: (a, d) => self.dt1(a, d, v), rq1: (a, n, _, alive) => self.rq1(a, n, v, alive),
			connected: () => self.connected(), get device() { return self.device; }, get writes() { return self.writes; },
		};
		this.views.push(v);
		return v;
	}

	async init() {
		await platform.midi.init();
		if (platform.midi.listen)
			platform.midi.listen((d, port) => this.heard(d, port || 0));
		platform.midi.onChange = () => this.onPorts();
	}

	ports() { return platform.midi.ports(); }

	// the ports a message can go out on: the unit's groups the platform reaches
	get reach() { return Math.min(Math.max(this.groups, ...this.views.map((v) => v.groups)), platform.midi.reach || 1); }
	// a group's address as the editor keeps it: its port above the address's bytes
	get stride() { return 128 ** this.alen; }
	// a data set's address from the unit's or another's on a port, as the editor keeps it
	placed(addr, port) {
		if (!port || port >= this.groups)
			return addr;
		const hi = Math.floor(addr / 128 ** (this.alen - 1));
		if (port === 1 && this.otherGroup && hi >= 0x40 && hi < 0x60)
			return addr + (hi < 0x50 ? 1 : -1) * this.otherGroup * 128 ** (this.alen - 1);
		return addr + port * this.stride;
	}

	// the port an address goes out on: its group's, kept above its bytes (port A's for a view of one group)
	portOf(addr, v = null) { return v ? (v.groups > 1 ? Math.floor(addr / 128 ** v.alen) : 0) : Math.floor(addr / this.stride); }

	connected() { return !!(this.input && this.output); }
	// the ports open and the unit within reach: what the editor's requests and data sets need
	reaches() { return this.connected() && !this.held; }
	// held (reach.js): the requests waiting answered HELD (undefined, where no answer is null), none sent until it is
	// let go
	hold(on) {
		this.held = on;
		while (on && this.queue.length) {
			const q = this.queue.shift();
			q.resolve(q.past ? null : HELD);
		}
	}

	// the ports are open, and what is sent reaches the unit, when the promise is
	async setPorts(inId, outId, thruId) {
		for (const p of [this.input, this.thru])
			if (p)
				p.close();
		this.input = this.output = this.thru = null;
		const [input, output, thru] = await Promise.all([
			inId ? platform.midi.input(inId, (d, port) => this.receive(d, port || 0)) : null,
			outId ? platform.midi.output(outId) : null,
			thruId ? platform.midi.input(thruId, (d) => {
				if (d[0] !== 0xf0 && d[0] < 0xf8) {
					this.send([...d]);
					this.heard(d, 0);
				}
			}) : null,
		]);
		Object.assign(this, { input, output, thru });
		this.onLink();
	}

	// a message out on a port (0 MIDI IN A), where the platform reaches it
	// false where the host did not take it, or where it is an exclusive message and the unit is held (told: onDropped)
	send(bytes, port = 0) {
		if (this.held && bytes[0] === 0xf0) {
			this.onDropped();
			return false;
		}
		const r = this.out(bytes, port);
		this.tell('sent', bytes, port);
		return r;
	}
	out(bytes, port = 0) {
		return !!this.output && port < Math.max(1, this.reach) && this.output.send(bytes, port) !== false;
	}
	// a message to a port of the unit's own beside its parts' (the Fantom's KEYBOARD), where the platform reaches it
	sendKeys(bytes, port) {
		if (this.output && port < (platform.midi.reach || 1))
			this.output.send(bytes, port);
	}

	header(cmd, v) { return [0xf0, 0x41, this.device, ...(v ? v.modelId : this.modelId), cmd]; }

	// a data set out: whether it went (false where the unit is held: told, onDropped)
	dt1(addr, data, v = null) {
		if (this.held) {
			this.onDropped();
			return false;
		}
		this.tell('wrote', addr, data, v);
		const body = [...fromAddr(addr, v ? v.alen : this.alen), ...data];
		this.writes++;
		const bytes = [...this.header(0x12, v), ...body, checksum(body), 0xf7], port = this.portOf(addr, v);
		if (!this.between) {
			this.setSent();
			return this.out(bytes, port);
		}
		// (one still waiting for the same place gives way to it: a drag sends the last value, not every one)
		const same = this.dts.find((d) => d[2] === addr && d[1] === port && d[0].length === bytes.length);
		if (same)
			same[0] = bytes;
		else
			this.dts.push([bytes, port, addr]);
		this.tick();
		return true;
	}
	// the data sets waiting, one every `between` ms; a request goes once they have gone and the unit had as long.
	// Those still waiting when the unit is held are not sent (told, onDropped)
	tick() {
		if (this.ticking)
			return;
		if (this.held && this.dts.length) {
			this.dts.length = 0;
			this.onDropped();
		}
		const wait = this.dtAt - platform.now();
		if (wait > 0) {
			this.ticking = platform.timer(() => { this.ticking = null; this.tick(); }, wait);
			return;
		}
		if (this.dts.length) {
			const [bytes, port] = this.dts.shift();
			this.setSent();
			this.out(bytes, port);
			this.dtAt = platform.now() + this.between;
			this.tick();
			return;
		}
		this.pump();
	}

	// a data set sent: where it comes while the unit holds what it is sent after an answer (after), or holds one sent
	// before, it may hold it as long again
	setSent() {
		const now = platform.now();
		if (now < this.answeredAt + this.after || now < this.takenAt)
			this.takenAt = Math.max(this.takenAt, now + this.after);
	}

	// the bytes at [addr, addr + size), or null when the unit does not answer or the request was dropped (alive); HELD
	// where it was held back, or was out when the hold began and got no answer.  With `list`, a request the unit answers
	// with several data sets, each at the address asked (`anywhere`: at any): no other request goes until its last has
	// come, the one `last(addr, data)` says ends it, else none for `quiet` ms (`first` for the first); its data sets as
	// they came ([{ addr, data, message }]), each told to `each` too
	rq1(addr, size, v = null, alive = null, list = null) {
		if (this.held)
			return Promise.resolve(HELD);
		if (!list)
			return this.ask(addr, size, v, alive, false);
		const L = { last: null, first: 1500, quiet: 500, anywhere: false, each: null, ...list };
		return this.ask(addr, size, v, alive, false, L.first, L);
	}
	// the same past the hold: the request that tells whether the unit listens again (reach.js)
	request(addr, size, v = null, alive = null) {
		return this.ask(addr, size, v, alive, true);
	}
	// `size` bytes at addr asked for and waited for up to `ms`: the unit answers once it has taken every message before
	// it (a run of data sets it takes a while over); whether it answered.  The size is one the unit answers there: a
	// block whole, where a unit leaves a part of one unanswered (the SD-90 a single byte of its blocks)
	async taken(addr, ms = 5000, size = 1) {
		return !!(await this.ask(addr, size, null, null, false, ms));
	}
	ask(addr, size, v, alive, past, ms = 0, list = null) {
		if (!this.connected() || (!past && this.silent.has(this.portOf(addr, v))))
			return Promise.resolve(null);
		return new Promise((resolve) => {
			this.queue.push({ addr, size, resolve, v, alive, past, ms, list });
			this.pump();
		});
	}

	// a data set the unit answers with one of its own at the same address (a command and the status it ends with): the
	// answer's bytes, or null when none has come in `ms`; in turn with the requests
	command(addr, data, ms = 700) {
		if (!this.reaches())
			return Promise.resolve(this.held && this.connected() ? HELD : null);
		return new Promise((resolve) => {
			this.queue.push({ addr, size: 1, data, ms, resolve, v: null, alive: null });
			this.pump();
		});
	}

	pump() {
		const dead = (q) => (q.alive && !q.alive()) || (!q.data && !q.past && this.silent.has(this.portOf(q.addr, q.v)));
		while (!this.busy && this.queue.length && dead(this.queue[0]))
			this.queue.shift().resolve(null);
		if (this.busy || !this.queue.length)
			return;
		if (this.between && (this.dts.length || platform.now() < this.dtAt)) {
			this.tick();
			return;
		}
		let q = this.queue.shift();
		const pad = this.padFor(q);
		if (pad) {
			this.queue.unshift(q);
			q = pad;
		}
		this.busy = q;
		q.got = q.list ? [] : new Uint8Array(q.size);
		q.have = 0;
		const n = q.v ? q.v.alen : this.alen;
		const body = [...fromAddr(q.addr, n), ...fromAddr(q.size, n)];
		const done = (ok) => {
			platform.cancel(q.timer);
			this.busy = null;
			// (a dump ends with the unit's ring sent and begun again)
			if (q.list && this.ring)
				this.ringAt = 0;
			if (!ok && this.retry && !q.data && !q.list && !q.again && !this.held) {
				q.again = true;
				this.queue.unshift(q);
				this.pump();
				return;
			}
			if (ok) {
				q.got.asOf = q.asOf;
				this.takenAsOf = Math.max(this.takenAsOf, q.asOf);
			}
			q.resolve(ok ? q.got : this.held && !q.past ? HELD : null);
			if (q.have)
				this.answers++;
			else if (!q.data) {
				if (q.port > 0 && !this.held)
					this.silent.add(q.port);
				this.onUnanswered();
			}
			this.pump();
		};
		q.done = done;
		q.timer = platform.timer(() => done(q.have > 0), (q.ms || 700) + Math.max(0, this.takenAt - platform.now()));
		q.asOf = this.writes;
		q.port = this.portOf(q.addr, q.v);
		if (q.data) {
			const set = [...fromAddr(q.addr, n), ...q.data];
			this.writes++;
			this.setSent();
			this.out([...this.header(0x12, q.v), ...set, checksum(set), 0xf7], q.port);
		} else
			this.out([...this.header(0x11, q.v), ...body, checksum(body), 0xf7], q.port);
	}

	// A unit whose answer runs on past the end of its ring where it starts `cuts` bytes before it (the VE-GS Pro): a
	// request whose answer would leave the next one starting there goes after a short one of its own (`pad`, one byte
	// or two), whose answer moves the place on
	padFor(q) {
		const R = this.ring;
		if (!R || q.data || q.pad || q.list || this.portOf(q.addr, q.v) !== 0)
			return null;
		const cut = (n) => R.cuts.includes(R.size - ((this.ringAt + 7 + (q.v ? q.v.alen : this.alen) + n) % R.size));
		if (!cut(q.size))
			return null;
		return { addr: R.pad, size: cut(1) ? 2 : 1, resolve: () => {}, v: null, alive: null, past: false, ms: 0, pad: true };
	}

	// A read of a page begins: each port group asked again, and the ports that left one unanswered in the read before
	// forgotten
	newRead() { this.silent.clear(); }
	// the groups (B, C, D) that left a request unanswered in this read: their letters, or ''
	silentGroups() { return [...this.silent].sort().map((p) => 'ABCD'[p] || '').join(''); }

	// What the unit sends for a request whose size names what it wants rather than how much (a bulk dump): every data
	// set of the model's that comes, as it came, until none has come for `quiet` ms (`first` for the first); null when
	// no port is open.  In turn with the requests, as a list (rq1)
	async collect(addr, size, { first = 1500, quiet = 500, progress = () => {} } = {}) {
		if (!this.reaches())
			return null;
		let n = 0;
		const got = await this.rq1(addr, size, null, null, { first, quiet, anywhere: true, each: () => progress(++n) });
		return got ? got.map((x) => x.message) : [];
	}

	// what the unit sent on its output `port` (0 its MIDI OUT; 1 to 3 a USB port group's, answering that group)
	receive(d, port = 0) {
		if (this.ring)
			this.ringAt = (this.ringAt + d.length) % this.ring.size;
		this.onActivity(d);
		// (a Korg's answers are seen by both who wait for them: LIBRARY's sends and the editor's requests)
		if (this.answered && d[0] === 0xf0 && d[1] === 0x42) {
			this.answered(d);
			if (!this.foreign)
				return;
		}
		if (this.foreign && d[0] === 0xf0 && d[1] !== 0x41 && d[1] < 0x7e) {
			this.foreign(d);
			return;
		}
		// an identity reply, which names the unit's device ID
		if (d[0] === 0xf0 && d[1] === 0x7e && d[3] === 0x06 && d[4] === 0x02) {
			if (this.identified)
				this.identified(d[2]);
			return;
		}
		const set = this.dataSet(d, port);
		if (!set)
			return;
		this.silent.delete(port);
		const { v, addr, data } = set;
		const q = this.busy;
		// an answer continues where the answer so far ends; a data set elsewhere is the unit's own (a panel edit sent
		// under Transmit Edit Data), even one inside the range asked for.  A list's are each at its address
		const listed = q && q.list && q.v === v && (q.list.anywhere || addr === q.addr);
		const answer = listed || (q && !q.list && q.v === v && addr === q.addr + q.have && q.have < q.size);
		this.tell('data', addr, data, answer ? q.asOf : null, !answer, v);
		(v || this).onData(addr, data, answer ? q.asOf : null, !answer);
		if (listed) {
			this.answeredAt = platform.now();
			q.got.push({ addr, data, message: Uint8Array.from(d) });
			q.have += data.length;
			if (q.list.each)
				q.list.each(addr, data);
			platform.cancel(q.timer);
			if (q.list.last && q.list.last(addr, data))
				q.done(true);
			else
				q.timer = platform.timer(() => q.done(true), q.list.quiet);
		} else if (answer) {
			this.answeredAt = platform.now();
			q.got.set(data.slice(0, q.addr + q.size - addr), addr - q.addr);
			q.have += data.length;
			if (q.have >= q.size)
				q.done(true);
			else {
				platform.cancel(q.timer);
				q.timer = platform.timer(() => q.done(true), this.gap);
			}
		}
	}

	// a Roland DT1 of this model's (or a view's): its view (null for the Midi's own), address and data; else null
	dataSet(d, port = 0) {
		if (d[0] !== 0xf0 || d[1] !== 0x41)
			return null;
		const match = (id) => id.every((b, i) => d[3 + i] === b) && d[3 + id.length] === 0x12;
		const v = match(this.modelId) ? null : this.views.find((x) => match(x.modelId));
		if (v === undefined)
			return null;
		const id = v ? v.modelId : this.modelId, c = 3 + id.length, n = v ? v.alen : this.alen;
		const addr = toAddr([...d.slice(c + 1, c + 1 + n)]);
		const at = v ? (port && port < v.groups ? addr + port * 128 ** v.alen : addr) : this.placed(addr, port);
		return { v, addr: at, data: [...d.slice(c + 1 + n, d.length - 2)] };
	}

	// What the unit's MIDI IN A (port 0) or B (1) heard from elsewhere (a sequencer, a player; the thru port's on
	// the web), where the platform tells: its DT1s set the editor's values as the unit's own do, a channel message
	// goes to onChannel, and a program or bank change, which changes what the unit plays, to onSelect too.
	heard(d, port = 0) {
		this.onActivity(d);
		if (isReset(d))
			this.onReset(d);
		const mode = modeSwitch(d);
		if (mode)
			this.onModeSwitch(mode);
		this.tell('heard', d, port);
		const set = this.dataSet(d, port);
		if (set) {
			this.tell('data', set.addr, set.data, null, undefined, set.v);
			(set.v || this).onData(set.addr, set.data, null);
			return;
		}
		if (d[0] >= 0xf0)
			return;
		this.onChannel(d, port);
		if ((d[0] & 0xf0) === 0xc0 || ((d[0] & 0xf0) === 0xb0 && (d[1] === 0 || d[1] === 32)))
			this.onSelect(d, port);
	}

	identity() { this.out([0xf0, 0x7e, 0x7f, 0x06, 0x01, 0xf7]); }
	// the unit's device ID, as its answer to the identity request names it (it answers in every mode), or null
	askIdentity(ms = 700) {
		return new Promise((done) => {
			const t = platform.timer(() => { this.identified = null; done(null); }, ms);
			this.identified = (dev) => { platform.cancel(t); this.identified = null; done(dev); };
			this.identity();
		});
	}

	// the universal messages: GM1/GM2 on, the master volume, GM2's global reverb and chorus parameters; addressed to
	// the unit's own device ID, as its exclusive messages are, so that other units on the same chain ignore them, but
	// to every device where the unit takes them no other way (universalAll)
	get universalId() { return this.universalAll ? 0x7f : this.device; }
	gmOn(level) { this.send([0xf0, 0x7e, this.universalId, 0x09, level === 2 ? 0x03 : 0x01, 0xf7]); }
	gmOff() { this.send([0xf0, 0x7e, this.universalId, 0x09, 0x02, 0xf7]); }
	masterVolume(v) { this.send([0xf0, 0x7f, this.universalId, 0x04, 0x01, 0x00, v & 0x7f, 0xf7]); }
	gm2Global(slot, pp, vv) { this.send([0xf0, 0x7f, this.universalId, 0x04, 0x05, 0x01, 0x01, 0x01, 0x01, slot, pp, vv, 0xf7]); }

	// a note on a channel: 0-15 port A's, 16 and on the later ports' (a Sound Canvas's groups)
	note(ch, n, vel) { this.send([(vel ? 0x90 : 0x80) | (ch & 15), n, vel || 64], ch >> 4); }
}
