// The editor's image of the unit's memory: one byte array per leaf block it has touched, kept current from
// every DT1 the unit sends and every value the editor sets.  A control binds to (leaf, parameter) and is told
// when those bytes change.  Without a unit, the image is the whole truth and starts from each parameter's
// resting value.

import { platform } from './platform.js';
import { HELD, isHeld } from './midi.js';

export class Store {
	constructor(map, midi) {
		this.map = map;
		this.midi = midi;
		this.leaves = new Map();        // base -> { id, bytes, known, seen }
		this.binds = new Map();         // base -> Set of fn(param)
		this.pending = new Map();       // address -> bytes, flushed as DT1
		this.flushTimer = null;
		this.onEdit = () => {};
		this.linked = null;             // (at, param) -> more leaves an edit goes to as well, or [leaf, name]s
		this.follows = null;            // (at, param, value, old) -> [[param, value], ...] an edit's consequences in its leaf
		// the history: every step, each on the edit buffers it changed (keys); a buffer's history is its steps
		this.undoStack = [];
		this.redoStack = [];
		this.keysOf = null;             // (at) -> the edit buffer a leaf is in, '' where it is in none (the unit's own)
		this.front = null;              // () -> the buffers the page in front acts on, its own first; null: all of them
		this.marks = new Map();         // buffer -> { writtenAt, stale, replaced, from, since }
		this.seq = 0;
		this.grouping = null;
		this.onHistory = () => {};
		this.onReplay = () => {};       // (step) an undone or redone step
		this.onUnitEdit = () => {};     // ([{ at, p }]) the parameters a data set the unit sent unasked changed
		this.written = new Map();
		this.tick = 0;                  // a count of the leaves heard whole, each stamped with it (when; a name read alone: namedWhen)
		this.chosen = 0;                // the count when a sound or a mode was last chosen: what was heard before, not the unit's now
		this.foundAt = 0;               // the count when the unit was last switched on or found: what it holds that never changes too
		this.runs = null;               // a block read a stretch or a parameter at a time (runsOf), else whole       // an address -> the count of DT1s sent (midi.writes) when it was last written
		midi.onData = (addr, data, asOf, own) => this.apply(addr, data, false, asOf, own);
	}

	// a parameter by name, or the object itself (the effects' parameters by type are made up per type)
	param(at, name) {
		return typeof name === 'object' ? name : this.map.param(at.id, name);
	}

	leaf(at) {
		// by address and block: a drum map's name and its note 0 start at the same address
		const key = `${at.base}:${at.id}`;
		let l = this.leaves.get(key);
		if (!l) {
			const b = this.map.block(at.id);
			l = { id: at.id, base: at.base, bytes: new Uint8Array(b.size), known: false };
			for (const p of b.params)
				this.encode(l.bytes, p, rest(p));
			if (b.params[0] && b.params[0].fmt.ascii && b.params[0].size === 1)
				l.bytes.set([...'INIT'.padEnd(12)].map((c) => c.charCodeAt(0)));
			this.leaves.set(key, l);
		}
		return l;
	}

	// a value of several bytes is four bits a byte (nibbled), or seven (a GS map's Pitch Fine Tune)
	encode(bytes, p, v) {
		if (p.order || p.signed || p.field)
			return this.encodeWide(bytes, p, v);
		if (p.size === 1)
			bytes[p.offset] = v;
		else if (p.bits === 7)
			for (let i = 0; i < p.size; i++)
				bytes[p.offset + i] = (v >> (7 * (p.size - 1 - i))) & 127;
		else
			for (let i = 0; i < p.size; i++)
				bytes[p.offset + i] = (v >> (4 * (p.size - 1 - i))) & 15;
	}

	decode(bytes, p) {
		if (p.order || p.signed || p.field)
			return this.decodeWide(bytes, p);
		if (p.size === 1)
			return bytes[p.offset];
		let v = 0;
		for (let i = 0; i < p.size; i++)
			v = p.bits === 7 ? v * 128 + (bytes[p.offset + i] & 127) : (v << 4) | (bytes[p.offset + i] & 15);
		return v;
	}

	// a sampler's nibbled values: the nibbles of the bytes in turn, the low byte first where `order` is 'le' (a
	// point is 32 bits, so no 32-bit operators); `field` [lowest bit, width] a part of the value, `signed` two's
	// complement over the value's or the field's width
	nibbleAt(p, i) {
		return p.order === 'le' && p.size > 1 ? p.offset + p.size - 2 - (i & ~1) + (i & 1) : p.offset + i;
	}

	rawWide(bytes, p) {
		let v = 0;
		for (let i = 0; i < p.size; i++)
			v = v * 16 + (bytes[this.nibbleAt(p, i)] & 15);
		return v;
	}

	widthOf(p) {
		return p.field ? p.field[1] : p.size === 1 ? 4 : p.size * 4;
	}

	decodeWide(bytes, p) {
		let v = this.rawWide(bytes, p);
		if (p.field)
			v = Math.floor(v / 2 ** p.field[0]) % 2 ** p.field[1];
		const w = this.widthOf(p);
		return p.signed && v >= 2 ** (w - 1) ? v - 2 ** w : v;
	}

	encodeWide(bytes, p, v) {
		const w = this.widthOf(p);
		if (v < 0)
			v += 2 ** w;
		if (p.field) {
			const raw = this.rawWide(bytes, p), unit = 2 ** p.field[0];
			const was = Math.floor(raw / unit) % 2 ** w;
			v = raw + (v - was) * unit;
		}
		for (let i = p.size - 1; i >= 0; i--) {
			bytes[this.nibbleAt(p, i)] = v % 16;
			v = Math.floor(v / 16);
		}
	}

	// a value outside its parameter's range reads as the parameter's fallback where it has one: an effect's
	// parameter left from the type before, which the unit keeps and plays and shows as the new type's initial value
	get(at, name) {
		const p = this.param(at, name);
		const v = this.decode(this.leaf(at).bytes, p);
		return p.fallback != null && (v < p.min || v > p.max) ? p.fallback : v;
	}

	text(at, name) {
		return this.param(at, name).fmt.text(this.get(at, name));
	}

	// a name made of the block's first n ASCII parameters; or the one shown for it until the unit's comes (showName)
	name(at, n = this.nameLen || 12) {
		const l = this.leaf(at);
		if (l.shown != null)
			return l.shown;
		// a NUL ends it (the XV-5080's deleted USER entries are named with them)
		return String.fromCharCode(...l.bytes.slice(0, n)).replace(/\0[^]*$/, '').replace(/\s+$/, '');
	}

	// set a value: the unit hears it, the controls bound to it redraw, and it can be undone; a run of sets of
	// one parameter within a gesture (a drag) is one step
	// force: sent even where the store holds the value already, no edit then (a sound's bank select and program
	// number, which the unit takes as one message: see flush)
	set(at, name, v, history = true, force = false) {
		const p = this.param(at, name);
		v = Math.max(p.min, Math.min(p.max, Math.round(v)));
		// (a linked one a leaf, the same parameter there, or [leaf, name] another parameter of the same form)
		const ats = [[at, p], ...((history && this.linked && this.linked(at, p)) || []).map((x) => (Array.isArray(x) ? [x[0], this.param(x[0], x[1])] : [x, p]))];
		const step = [];
		for (const [a, pp] of ats) {
			const l = this.leaf(a);
			const old = this.decode(l.bytes, pp);
			if (old === v) {
				if (force)
					this.queue(l.base + pp.offset, [...l.bytes.slice(pp.offset, pp.offset + pp.size)], pp);
				continue;
			}
			this.encode(l.bytes, pp, v);
			if (pp.offset < (this.nameLen || 12))
				l.shown = null;
			// what the edit brings with it that the unit does not do itself, in the same step and sent with it
			const more = (history && pp === p && a === at && this.follows && this.follows(a, pp, v, old)) || [];
			const was = more.map(([q]) => this.decode(l.bytes, q));
			for (const [q, w] of more)
				this.encode(l.bytes, q, w);
			this.notify(l.base, pp);
			this.queue(l.base + pp.offset, [...l.bytes.slice(pp.offset, pp.offset + pp.size)], pp);
			step.push({ at: a, p: pp, old, v });
			more.forEach(([q, w], i) => {
				this.notify(l.base, q);
				this.queue(l.base + q.offset, [...l.bytes.slice(q.offset, q.offset + q.size)], q);
				if (was[i] !== w)
					step.push({ at: a, p: q, old: was[i], v: w });
			});
		}
		if (!step.length)
			return;
		if (history) {
			this.record(step);
			this.onEdit(at, p);
		}
	}

	// a value the unit already has (a channel message it heard set it): kept and the controls told, nothing sent and
	// nothing to undo
	local(at, name, v) {
		const p = this.param(at, name);
		if (p.absent)
			return;
		const l = this.leaf(at);
		v = Math.max(p.min, Math.min(p.max, Math.round(v)));
		if (this.decode(l.bytes, p) === v)
			return;
		this.encode(l.bytes, p, v);
		this.notify(l.base, p);
	}

	// several sets as one step to undo (a part's bank select and program change)
	group(fn) {
		const outer = !!this.grouping;
		if (!outer)
			this.grouping = [];
		try {
			fn();
		} finally {
			if (!outer)
				this.end();
		}
	}

	// the sets of a gesture (a drag of an envelope's point, which moves a time and a level) as one step, taken when
	// it ends: each value from where it was to where it is left
	begin() {
		if (this.grouping)
			this.end();          // a gesture whose end was lost (the window left mid-drag)
		this.grouping = [];
	}
	end() {
		const step = (this.grouping || []).filter((x) => x.old !== x.v);
		this.grouping = null;
		if (step.length)
			this.push(step);
	}

	// The edit buffers' histories over the one list.  A step is on the buffers whose leaves it changed (a step on two,
	// a program and its drum kit, is on both); UNDO and REDO take the latest step on the buffers the page in front
	// acts on.  A buffer's marks: the step on top of its history as it was last written into a slot (writtenAt), and
	// whether it holds edits its history no longer has (stale: filled anew, or changed by the unit unasked)
	ownKey() { const f = this.front ? this.front() : null; return f ? f[0] : ''; }
	frontKeys() { return this.front ? this.front() : null; }
	stepKeys(step) { return [...new Set(step.map((s) => (this.keysOf ? this.keysOf(s.at) : '')))]; }
	touches(e, keys) { return !keys || (e.keys || ['']).some((k) => keys.includes(k)); }
	lastIn(stack, keys) {
		for (let i = stack.length - 1; i >= 0; i--)
			if (this.touches(stack[i], keys))
				return stack[i];
		return null;
	}
	// the step UNDO (or REDO) takes on these buffers, or null
	topOf(keys = this.frontKeys(), stack = 'undoStack') { return this.lastIn(this[stack], keys); }
	canUndo(keys = this.frontKeys()) { return !!this.topOf(keys); }
	canRedo(keys = this.frontKeys()) { return !!this.topOf(keys, 'redoStack'); }
	mark(key = this.ownKey()) {
		let m = this.marks.get(key);
		if (!m)
			this.marks.set(key, m = { writtenAt: null, stale: false, replaced: null, from: null, since: 0 });
		return m;
	}
	// steps taken out of the history; a buffer they were on that keeps its history keeps its marks: written where the
	// step it was written at goes (the one before it its mark), holding edits its history lacks where an unwritten one
	// goes
	dropSteps(drop) {
		for (const e of this.undoStack.filter(drop))
			for (const k of e.keys || ['']) {
				const m = this.marks.get(k);
				if (!m)
					continue;
				const at = this.undoStack.indexOf(e), w = m.writtenAt ? this.undoStack.indexOf(m.writtenAt) : -1;
				if (m.writtenAt === e) {
					let i = at - 1;
					while (i >= 0 && (drop(this.undoStack[i]) || !this.touches(this.undoStack[i], [k])))
						i--;
					m.writtenAt = i >= 0 ? this.undoStack[i] : null;
				} else if (at > w)
					m.stale = true;
			}
		this.undoStack = this.undoStack.filter((e) => !drop(e));
		this.redoStack = this.redoStack.filter((e) => !drop(e));
	}
	// what is edited is replaced (another sound chosen into a buffer): that buffer's steps (keys), or every one, no
	// longer apply; its marks start again
	clearHistory(keys = null) {
		if (!keys) {
			this.undoStack = [];
			this.redoStack = [];
			this.marks.clear();
		} else {
			this.dropSteps((e) => this.touches(e, keys));
			for (const k of keys)
				this.marks.delete(k);
		}
		this.onHistory();
	}
	// a buffer written into a slot, its history kept: the edits up to here are written (an edit after it a step of its
	// own), and an undo past here makes them unwritten again
	markWritten(key = this.ownKey()) {
		const m = this.mark(key);
		m.writtenAt = this.lastIn(this.undoStack, [key]);
		m.stale = false;
		m.replaced = null;
		if (m.writtenAt)
			m.writtenAt.time = -Infinity;
		this.onHistory();
	}
	// whether a buffer holds edits not written into a slot: its history moved on from where it was written (or loaded),
	// or edits its history does not hold
	unwritten(key = this.ownKey()) {
		const m = this.marks.get(key);
		return !!(m && m.stale) || this.lastIn(this.undoStack, [key]) !== (m ? m.writtenAt : null);
	}
	// a buffer's edit state, and put back as it was (a sound auditioned over it, then put back)
	editState(key = this.ownKey()) {
		return { key, mark: { ...this.mark(key) }, undo: this.undoStack.filter((e) => this.touches(e, [key])), redo: this.redoStack.filter((e) => this.touches(e, [key])) };
	}
	restoreEdits(E) {
		const k = E.key, bySeq = (a, b) => a.seq - b.seq;
		const mine = (e) => this.touches(e, [k]);
		this.undoStack = [...this.undoStack.filter((e) => !mine(e)), ...E.undo].sort(bySeq);
		this.redoStack = [...this.redoStack.filter((e) => !mine(e)), ...E.redo].sort(bySeq);
		this.marks.set(k, { ...E.mark });
		this.onHistory();
	}
	// whether an edit is a step: not where the unit is out of reach, which did not hear it
	reached() { return !this.midi.held; }

	record(step) {
		if (this.grouping) {
			for (const x of step) {
				const was = this.grouping.find((g) => g.at.base === x.at.base && g.p === x.p);
				if (was)
					was.v = x.v;
				else
					this.grouping.push(x);
			}
			return;
		}
		this.push(step);
	}

	// a step to undo, run on into the one before where it sets the same parameters soon after it (a drag)
	push(step) {
		if (!this.reached())
			return;
		const now = platform.now(), keys = this.stepKeys(step);
		const top = this.undoStack[this.undoStack.length - 1];
		const same = top && top.step && now - top.time < 700 && top.step.length === step.length
			&& top.step.every((s, i) => s.at.base === step[i].at.base && s.p === step[i].p);
		if (same) {
			top.step.forEach((s, i) => { s.v = step[i].v; });
			top.time = now;
		} else
			this.undoStack.push({ step, time: now, keys, seq: ++this.seq });
		if (this.undoStack.length > 500) {
			const first = this.undoStack[0];
			this.dropSteps((e) => e === first);
		}
		this.redoStack = this.redoStack.filter((e) => !this.touches(e, keys));
		this.onHistory();
	}

	// a step that is no values (a wave edited on the host): { kind, undo(), redo(), busy() } its own, undo and redo
	// each a promise of whether it was done (the step moves from one stack to the other only then); only the last of a
	// kind stays undoable where `one` (what it undoes is kept one deep)
	pushAction(action, one = false, keys = [this.ownKey()]) {
		if (one)
			this.dropActions(action.kind);
		this.undoStack.push({ action, time: platform.now(), keys, seq: ++this.seq });
		this.redoStack = this.redoStack.filter((e) => !this.touches(e, keys));
		this.onHistory();
	}
	dropActions(kind) {
		const keep = (e) => !e.action || e.action.kind !== kind;
		this.undoStack = this.undoStack.filter(keep);
		this.redoStack = this.redoStack.filter(keep);
		this.onHistory();
	}

	undo(keys = this.frontKeys()) {
		const top = this.topOf(keys);
		if (top && top.action && top.action.busy && top.action.busy())
			return;
		if (top && top.action)
			return this.runAction(top, 'undoStack', 'redoStack', 'undo');
		if (!top)
			return;
		const e = this.undoStack.splice(this.undoStack.indexOf(top), 1)[0];
		this.replay(e, 'old');
		this.redoStack.push(e);
		this.onHistory();
	}

	redo(keys = this.frontKeys()) {
		const top = this.topOf(keys, 'redoStack');
		if (top && top.action && top.action.busy && top.action.busy())
			return;
		if (top && top.action)
			return this.runAction(top, 'redoStack', 'undoStack', 'redo');
		if (!top)
			return;
		const e = this.redoStack.splice(this.redoStack.indexOf(top), 1)[0];
		this.replay(e, 'v');
		this.undoStack.push(e);
		this.onHistory();
	}
	// a step's values set as they were (old) or as it left them (v), nothing recorded
	replay(e, which) {
		for (const s of e.step)
			s.p.name === '\u0000name' ? this.setName(s.at, s[which], s.n, false) : this.set(s.at, s.p, s[which], false);
		this.onEdit(e.step[0].at, null);
		this.onReplay(e.step);
	}

	// an action's undo or redo (`how`) run, one at a time; its step moved from the stack named `from` to `to` once it
	// says it was done
	// (a step since pushed on top clears the other stack, so it then just leaves `from`)
	runAction(e, from, to, how) {
		if (this.acting)
			return Promise.resolve(false);
		this.acting = true;
		return Promise.resolve(e.action[how]()).then((ok) => {
			const stack = this[from], at = stack.indexOf(e);
			if (ok !== false && at >= 0) {
				const last = !stack.slice(at + 1).some((x) => this.touches(x, e.keys));
				stack.splice(at, 1);
				if (last)
					this[to].push(e);
			}
			return ok !== false;
		}, () => false).finally(() => {
			this.acting = false;
			this.onHistory();
		});
	}

	// a name shown for a block before it is read (a sound chosen, its name known from a list): nothing sent, the block
	// not taken as read, and the name the unit's own once its bytes come or one is set
	showName(at, text) {
		const l = this.leaf(at);
		l.shown = text.replace(/\s+$/, '');
		this.notify(l.base, null);
	}

	setName(at, text, n = 12, history = true) {
		const l = this.leaf(at);
		l.shown = null;
		const old = this.name(at, n);
		const s = text.padEnd(n).slice(0, n);
		for (let i = 0; i < n; i++)
			l.bytes[i] = Math.max(32, Math.min(127, s.charCodeAt(i)));
		this.notify(l.base, null);
		this.queue(l.base, [...l.bytes.slice(0, n)]);
		if (history) {
			this.record([{ at, p: { name: '\u0000name' }, n, old, v: text }]);
			this.onEdit(at, null);
		}
	}

	// (p: the parameter written, for a store whose unit is sent parameters rather than addresses)
	queue(addr, bytes, p = null) {
		this.pending.set(addr, bytes);
		if (!this.flushTimer)
			this.flushTimer = platform.timer(() => this.flush(), 20);
	}

	// What is queued, sent: writes to neighbouring addresses as one message.  The unit takes a sound's bank select
	// and program number together only so: as messages back to back its MIDI input stops while the first loads the
	// sound.  A message stays within one row of 128 addresses.
	flush() {
		this.flushTimer = null;
		if (this.runs === 'param')
			return this.flushWhole();
		const runs = [];
		for (const [addr, bytes] of [...this.pending].sort((a, b) => a[0] - b[0])) {
			const last = runs[runs.length - 1];
			if (last && last.addr + last.bytes.length === addr && Math.floor(last.addr / 128) === Math.floor((addr + bytes.length - 1) / 128))
				last.bytes.push(...bytes);
			else
				runs.push({ addr, bytes: [...bytes] });
		}
		this.pending.clear();
		for (const { addr, bytes } of runs) {
			this.midi.dt1(addr, bytes);
			for (let i = 0; i < bytes.length; i++)
				this.written.set(addr + i, this.midi.writes);
		}
	}

	// What is queued, for a unit that takes one parameter a message (runs 'param'): each write sent as the whole
	// parameter it is in, from the leaf's bytes (a name's every letter, a sound's bank and program together)
	flushWhole() {
		const sent = new Set();
		for (const [addr] of [...this.pending].sort((a, b) => a[0] - b[0])) {
			// the leaf whose parameter the write is in (two may share an address: a drum map's name and its note 0)
			const holds = (x) => addr >= x.base && addr < x.base + x.bytes.length;
			const runOf = (x) => this.runsOf(x.id).find(([a, b]) => addr - x.base >= a && addr - x.base < b);
			const all = [...this.leaves.values()].filter(holds);
			const l = all.find(runOf) || all[0];
			const run = l && runOf(l);
			const [a, b] = run || [addr - (l ? l.base : 0), addr - (l ? l.base : 0) + this.pending.get(addr).length];
			const at = (l ? l.base : 0) + a;
			if (sent.has(at))
				continue;
			sent.add(at);
			const bytes = l ? [...l.bytes.slice(a, b)] : this.pending.get(addr);
			this.midi.dt1(at, bytes);
			for (let i = 0; i < bytes.length; i++)
				this.written.set(at + i, this.midi.writes);
		}
		this.pending.clear();
	}

	// whether what the unit sends for an address is older than what the editor holds: a write of it not sent yet,
	// or sent after the request the data answers (the unit takes MIDI in order, so the answer was made before it)
	newer(a, asOf) {
		for (const [addr, bytes] of this.pending)
			if (a >= addr && a < addr + bytes.length)
				return true;
		return asOf != null && (this.written.get(a) || 0) > asOf;
	}

	// bytes from the unit: every leaf they fall in
	apply(addr, data, quiet, asOf = null, own = false) {
		// the bytes the editor wrote since, kept (null in what is applied)
		if (this.pending.size || this.written.size) {
			const fresh = [...data];
			for (let i = 0; i < fresh.length; i++)
				if (this.newer(addr + i, asOf))
					fresh[i] = null;
			data = fresh;
		}
		const changed = [];
		for (const l of this.leaves.values()) {
			const lo = Math.max(addr, l.base), hi = Math.min(addr + data.length, l.base + l.bytes.length);
			if (lo >= hi)
				continue;
			let from = -1, to = -1;
			for (let a = lo; a < hi; a++)
				if (data[a - addr] != null) {
					if (own && l.bytes[a - l.base] !== data[a - addr]) {
						if (from < 0)
							from = a - l.base;
						to = a - l.base + 1;
					}
					l.bytes[a - l.base] = data[a - addr];
				}
			if (from >= 0)
				for (const p of this.map.block(l.id).params)
					if (p.offset < to && p.offset + (p.whole || p.size) > from)
						changed.push({ at: { id: l.id, base: l.base }, p });
			// some of it heard from the unit (a row of a parameter across leaves gives each a byte)
			l.seen = true;
			const whole = lo === l.base && hi === l.base + l.bytes.length;
			if (whole) {
				l.known = true;
				l.when = ++this.tick;
			}
			// a name's twelve bytes at the head of a common
			if (lo === l.base && hi - lo >= Math.min(12, l.bytes.length)) {
				l.named = true;
				l.shown = null;
				l.namedWhen = whole ? l.when : ++this.tick;
			}
			if (!quiet)
				this.notify(l.base, null);
		}
		if (changed.length)
			this.onUnitEdit(changed);
	}

	// What a block is read as, where a unit answers no request for a whole block: the contiguous stretches of its
	// parameters (a unit that answers only as far as the next gap in its map: runs 'stretch'), or each parameter alone
	// (one that answers a request for one parameter only: runs 'param'), [start, end) each
	runsOf(id, only = null) {
		const ps = this.map.block(id).params.filter((p) => !only || only.includes(p.name)).sort((a, b) => a.offset - b.offset);
		// a parameter the map keeps byte by byte but the unit as one (a name, a scale's twelve notes: `whole`) asked
		// for whole
		if (this.runs === 'param') {
			const out = [];
			for (const p of ps)
				if (!out.length || p.offset >= out[out.length - 1][1])
					out.push([p.offset, p.offset + (p.whole || p.size)]);
			return out;
		}
		const out = [];
		for (const p of ps) {
			const last = out[out.length - 1];
			if (last && p.offset <= last[1])
				last[1] = Math.max(last[1], p.offset + p.size);
			else
				out.push([p.offset, p.offset + p.size]);
		}
		return out;
	}

	// bytes from the unit at an address, a run however many leaves it spans (a drum setup's row of a parameter for
	// every note): each leaf it falls in takes its own.  alive(), where given, false once the asker no longer wants
	// it: what is not sent by then is not (midi.rq1)
	async readRange(addr, n, alive = null) {
		const got = await this.midi.rq1(addr, n, null, alive);
		if (isHeld(got))
			return HELD;
		if (got)
			this.apply(addr, [...got], false, got.asOf);
		return !!got;
	}

	// a leaf read from the unit: whole (or its first n bytes), or as the unit answers (runs); `only` some of its
	// parameters; alive() as readRange's.  Whether it was read: HELD (midi.js) where the unit was held back
	async read(at, n, only = null, alive = null) {
		const l = this.leaf(at);
		if (this.runs && !n || only) {
			let ok = true;
			for (const [a, b] of this.runsOf(at.id, only)) {
				if (alive && !alive())
					return false;
				const got = await this.midi.rq1(l.base + a, b - a, null, alive);
				if (isHeld(got))
					return HELD;
				if (got)
					this.apply(l.base + a, [...got], false, got.asOf);
				ok = ok && !!got;
			}
			l.unheard = ok ? 0 : ++this.tick;
			if (ok && !only) {
				l.known = true;
				l.when = ++this.tick;
			}
			return ok;
		}
		const got = await this.midi.rq1(l.base, n || l.bytes.length, null, alive);
		if (isHeld(got))
			return HELD;
		l.unheard = got || (alive && !alive()) ? 0 : ++this.tick;
		if (got) {
			this.apply(l.base, [...got], false, got.asOf);
			if (!n)
				l.known = true;
		}
		return !!got;
	}

	// a sound or a mode chosen (by the editor or on the unit): the buffers' leaves heard before it are read again
	// before they are relied on; all, the unit switched on or found again: everything it holds
	chose(all = false) {
		this.chosen = ++this.tick;
		if (all)
			this.foundAt = this.chosen;
	}

	// whether the store holds a leaf (its first n bytes: a name) as the unit has it now: heard from the unit, or sent
	// to it, since a sound was last chosen anywhere (chose) and since its buffer's own was (its mark's since)
	holds(at, n = 0) {
		const l = this.leaves.get(`${at.base}:${at.id}`);
		return !!l && this.since(at, Math.max(l.known ? l.when || 0 : 0, n && l.named ? l.namedWhen || 0 : 0));
	}
	// whether the unit left the last request for a leaf unanswered, as holds' since then: what only shows it (a copy's
	// list of names) does not ask again
	unheard(at) {
		const l = this.leaves.get(`${at.base}:${at.id}`);
		return !!l && this.since(at, l.unheard || 0);
	}
	since(at, when) {
		if (!when)
			return false;
		const key = this.keysOf ? this.keysOf(at) : '', m = key ? this.marks.get(key) : null;
		return when > Math.max(this.chosen, m ? m.since || 0 : 0);
	}

	async readAll(ats) {
		let ok = true;
		for (const at of ats)
			ok = (await this.read(at)) && ok;
		return ok;
	}

	bind(at, fn) {
		const l = this.leaf(at);
		let s = this.binds.get(l.base);
		if (!s)
			this.binds.set(l.base, s = new Set());
		s.add(fn);
	}

	unbindAll() { this.binds.clear(); }

	notify(base, p) {
		const s = this.binds.get(base);
		if (s)
			for (const fn of s)
				fn(p);
	}
}

// a parameter's value before the unit says otherwise: an initialized sound's, near enough to draw and play
const REST = [
	[/Range Upper$/, (p) => p.max], [/Velocity Range Lower$/, () => 1],
	[/^(TMT1 Tone Switch|WMT1 Wave Switch|Receive Switch|Receive MIDI[12]|Receive (Program|Bank|Bender|Modulation|Volume|Pan|Expression|Hold-1)|Tone Receive (Bender|Expression|Hold-1)|Legato Retrigger|Mono\/Poly)$/, (p) => p.max > 1 ? 1 : p.max],
	[/(Wave Number L \(Mono\)|Wave Group ID)$/, () => 1],
	[/^(Patch|Rhythm|Part|Tone|MFX|Chorus|Reverb|Master) Level/, () => 100], [/Wave Level$/, () => 127],
	[/^Part Level/, () => 100], [/TVF Filter Type/, () => 1], [/TVF Cutoff Frequency/, () => 127],
	[/TVA Env Level [123]/, () => 127], [/TVF Env Level [12]/, () => 127], [/TVF Env Level 3/, () => 96],
	[/Env Time 1$/, () => 0], [/Env Time 2$/, () => 40], [/Env Time 3$/, () => 70], [/Env Time 4$/, () => 30],
	[/Patch Tempo|System Tempo|Rhythm Tempo/, () => 120], [/Chorus Send Level|Reverb Send Level/, () => 0],
	[/Voice Reserve/, () => 0], [/Bias Position/, () => 64], [/^Patch Bank Select MSB/, () => 87], [/^Tone Coarse Tune$/, (p) => (p.max === 127 ? 60 : 64)],
];
function rest(p) {
	if (p.fmt.ascii)
		return 32;
	// a map that gives its parameters' defaults (a Sound Canvas's, from its manual)
	if (p.default != null)
		return p.default;
	for (const [re, f] of REST)
		if (re.test(p.name))
			return Math.max(p.min, Math.min(p.max, f(p)));
	if (p.fmt.center != null)
		return p.fmt.center;
	return p.min;
}
