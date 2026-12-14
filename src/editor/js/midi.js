// MIDI through the platform's ports, and Roland's exclusive messages: Data Set 1 (DT1) out, Data Request 1
// (RQ1) out and the DT1 the unit answers with, and the identity request.  One RQ1 is outstanding at a time; one
// queued behind it whose asker no longer wants it (alive() false) is dropped unsent, answered null.  A
// second model ID the unit answers to (the XV's GS map, three-byte addresses) is a view of the same ports:
// view(modelId, addressBytes).
//
// A Sound Canvas's port groups (groups, otherGroup): the address of a group's parameter carries its port above the
// address's bytes, so the store keeps each group's apart.  Group A is reached on port A; group B on port A at the
// other group's address (50 for 40), where the unit takes it and answers it; groups C and D on their own ports, which
// answer on their own outputs.  A data set heard on port B at 40 is group B's, at 50 group A's.  The ports the
// platform reaches (platform.midi.reach, one on the web) bound which groups the editor can talk to.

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
		this.queue = [];
		this.busy = null;
		this.views = [];
		this.identified = null;       // the identity request's answer awaited (askIdentity)
		this.collecting = null;       // a bulk dump being taken (collect)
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
	}

	// a message out on a port (0 MIDI IN A), where the platform reaches it
	send(bytes, port = 0) {
		if (this.output && port < Math.max(1, this.reach))
			this.output.send(bytes, port);
	}
	// a message to a port of the unit's own beside its parts' (the Fantom's KEYBOARD), where the platform reaches it
	sendKeys(bytes, port) {
		if (this.output && port < (platform.midi.reach || 1))
			this.output.send(bytes, port);
	}

	header(cmd, v) { return [0xf0, 0x41, this.device, ...(v ? v.modelId : this.modelId), cmd]; }

	dt1(addr, data, v = null) {
		const body = [...fromAddr(addr, v ? v.alen : this.alen), ...data];
		this.writes++;
		this.send([...this.header(0x12, v), ...body, checksum(body), 0xf7], this.portOf(addr, v));
	}

	// the bytes at [addr, addr + size), or null when the unit does not answer or the request was dropped (alive)
	rq1(addr, size, v = null, alive = null) {
		if (!this.connected())
			return Promise.resolve(null);
		return new Promise((resolve) => {
			this.queue.push({ addr, size, resolve, v, alive });
			this.pump();
		});
	}

	// a data set the unit answers with one of its own at the same address (a command and the status it ends with): the
	// answer's bytes, or null when none has come in `ms`; in turn with the requests
	command(addr, data, ms = 700) {
		if (!this.connected())
			return Promise.resolve(null);
		return new Promise((resolve) => {
			this.queue.push({ addr, size: 1, data, ms, resolve, v: null, alive: null });
			this.pump();
		});
	}

	pump() {
		while (!this.busy && this.queue.length && this.queue[0].alive && !this.queue[0].alive())
			this.queue.shift().resolve(null);
		if (this.busy || !this.queue.length)
			return;
		const q = this.busy = this.queue.shift();
		q.got = new Uint8Array(q.size);
		q.have = 0;
		const n = q.v ? q.v.alen : this.alen;
		const body = [...fromAddr(q.addr, n), ...fromAddr(q.size, n)];
		const done = (ok) => {
			platform.cancel(q.timer);
			this.busy = null;
			if (ok)
				q.got.asOf = q.asOf;
			q.resolve(ok ? q.got : null);
			this.pump();
		};
		q.done = done;
		q.timer = platform.timer(() => done(q.have > 0), q.ms || 700);
		q.asOf = this.writes;
		q.port = this.portOf(q.addr, q.v);
		if (q.data) {
			const set = [...fromAddr(q.addr, n), ...q.data];
			this.writes++;
			this.send([...this.header(0x12, q.v), ...set, checksum(set), 0xf7], q.port);
		} else
			this.send([...this.header(0x11, q.v), ...body, checksum(body), 0xf7], q.port);
	}

	// What the unit sends for a request whose size names what it wants rather than how much (a bulk dump, a list of
	// its sounds): every data set of the model's that comes, as it came, until none has come for `quiet` ms
	// (`first` for the first); null when no port is open.  The requests before it are answered first.
	async collect(addr, size, { first = 1500, quiet = 500, progress = () => {} } = {}) {
		if (!this.connected())
			return null;
		while (this.busy || this.queue.length)
			await platform.sleep(50);
		return new Promise((resolve) => {
			const got = [];
			const end = () => { this.collecting = null; resolve(got); };
			let t = platform.timer(end, first);
			this.collecting = (d) => {
				got.push(Uint8Array.from(d));
				platform.cancel(t);
				t = platform.timer(end, quiet);
				progress(got.length);
			};
			const body = [...fromAddr(addr, this.alen), ...fromAddr(size, this.alen)];
			this.send([...this.header(0x11), ...body, checksum(body), 0xf7], 0);
		});
	}

	// what the unit sent on its output `port` (0 its MIDI OUT; 1 to 3 a USB port group's, answering that group)
	receive(d, port = 0) {
		this.onActivity(d);
		// an identity reply, which names the unit's device ID
		if (d[0] === 0xf0 && d[1] === 0x7e && d[3] === 0x06 && d[4] === 0x02) {
			if (this.identified)
				this.identified(d[2]);
			return;
		}
		const set = this.dataSet(d, port);
		if (!set)
			return;
		if (this.collecting && !set.v)
			this.collecting(d);
		const { v, addr, data } = set;
		const q = this.busy;
		// an answer continues where the answer so far ends; a data set elsewhere is the unit's own (a panel edit sent
		// under Transmit Edit Data), even one inside the range asked for
		const answer = q && q.v === v && addr === q.addr + q.have && q.have < q.size;
		(v || this).onData(addr, data, answer ? q.asOf : null, !answer);
		if (answer) {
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
		const set = this.dataSet(d, port);
		if (set) {
			(set.v || this).onData(set.addr, set.data, null);
			return;
		}
		if (d[0] >= 0xf0)
			return;
		this.onChannel(d, port);
		if ((d[0] & 0xf0) === 0xc0 || ((d[0] & 0xf0) === 0xb0 && (d[1] === 0 || d[1] === 32)))
			this.onSelect(d, port);
	}

	identity() { this.send([0xf0, 0x7e, 0x7f, 0x06, 0x01, 0xf7]); }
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
