// The MIDI ports, chosen in the status line and remembered, and the unit found on them: its device ID from its
// answer to the identity request, its mode, and the tab that follows it.  Opening a port changes the ports' state,
// so a state change only redraws the lists, and only when the set of ports is a different one.  Where the unit's
// own ports are the host's to tie (scgui), the status line ties its MIDI IN A and B and its MIDI OUT to the host's
// devices instead, and where the host routes the MIDI itself (a plugin), it has the ID alone.

import { h } from './ui.js';
import { platform } from './platform.js';
import { inGmMode, followUnit } from './unit.js';

const NONE = { in: 'in: —', out: 'out: —', thru: 'thru: —' };
const ROUTED = { a: 'in A: —', b: 'in B: —', c: 'in C: —', d: 'in D: —', out: 'out: —' };
const PORTS_KEY = 'xv-editor-ports';

// `changed` the signal the status line's ports follow; `render` the page drawn again once the unit is found; `shown`
// whether the editor is shown, without which the unit is not asked (resume asks it once it is)
export function makePorts(ctx, { changed, render, shown }) {
	const { midi, run, state } = ctx;
	let portSet = '', ports = { inputs: [], outputs: [] }, waiting = false;
	const DEV = ctx.machine.device ?? 0x10;
	const chosen = { in: '', out: '', thru: '', dev: DEV };

	// the unit on the ports chosen: asked for its ID, read until it answers, followed; `picked` where the ID box chose
	// the ID, which a family that finds the unit by asking then asks alone; `keeping` where the choice is
	// the user's to keep (not a port gone)
	async function apply(picked = false, keeping = true) {
		midi.device = chosen.dev;
		await midi.setPorts(chosen.in, chosen.out, chosen.thru);
		// (another unit, or the same booted again: nothing it holds is taken as known)
		if (ctx.store)
			ctx.store.chose(true);
		const name = (l, k) => (l.find((p) => p.id === chosen[k]) || { name: NONE[k] }).name;
		const keep = () => platform.storage.set(PORTS_KEY,
			{ in: name(ports.inputs, 'in'), out: name(ports.outputs, 'out'), thru: name(ports.inputs, 'thru'), dev: chosen.dev });
		if (keeping)
			keep();
		// (none open: the unit out of reach, which says so: reach.js)
		if (!midi.connected())
			return;
		waiting = !shown();
		if (waiting)
			return;
		ctx.status('Asking the unit…');
		const dev = ctx.machine.identity === false ? null : await midi.askIdentity();
		if (dev != null && dev < 32 && dev !== chosen.dev) {
			chosen.dev = midi.device = dev;
			keep();
			changed.emit();
		}
		if (!ctx.map) {
			ctx.status('');
			await render(true);
			return;
		}
		// a unit with a way of its own to be asked (a Sound Canvas's)
		if (ctx.machine.family.connect) {
			await ctx.machine.family.connect(ctx, { only: picked });
			sync();
			await render(true);
			return;
		}
		const { store, sys, map, N } = ctx;
		// a unit that answers the identity request but no data request is in a GM mode, where it answers none
		let gm = false;
		for (let k = 0; k < 60 && !(await store.read(sys)); k++) {
			if ((await midi.askIdentity()) != null && !(await store.read(sys))) {
				gm = true;
				break;
			}
			ctx.status(`Waiting for the unit to answer… (${k + 1})`);
		}
		if (gm)
			inGmMode(ctx);
		for (const at of !gm && ctx.machine.family.sysMore ? ctx.machine.family.sysMore(map) : [])
			await store.read(at);
		state.soundMode = store.get(sys, N.soundMode);
		followUnit(ctx);
		await render(true);
		// in patch mode the edit buffer answers only for a patch the unit has
		if (state.soundMode === 1 && !(await store.read(map.child(map.tempPatch(null), 'Patch Common'), 1)))
			ctx.status('The unit’s current patch does not answer (its group is not fitted?): select one in LIBRARY or on the unit.');
	}

	// the ports' lists, and at the start the ones saved (a port saved by name, the last that matches); a port in use
	// that is gone closed, one saved that has come back opened.  Whether the ports are being opened
	function update(initial) {
		const list = midi.ports();
		const set = [...list.inputs, ...list.outputs].map((p) => p.id).sort().join();
		if (!initial && set === portSet)
			return false;
		portSet = set;
		ports = list;
		let saved = platform.storage.get(PORTS_KEY) || {};
		if (run)
			saved = { in: run.in, out: run.out, thru: saved.thru, dev: saved.dev ?? DEV };
		const match = (l, v) => l.reduce((id, p) => (v && (p.id === v || p.name === v || p.name.includes(v)) ? p.id : id), '');
		const was = { ...chosen };
		Object.assign(chosen, { in: match(list.inputs, saved.in), out: match(list.outputs, saved.out), thru: match(list.inputs, saved.thru), dev: saved.dev ?? DEV });
		changed.emit();
		if (initial ? !(saved.in || saved.out) : ['in', 'out', 'thru'].every((k) => chosen[k] === was[k]))
			return false;
		apply(false, initial);
		return true;
	}

	// the ID the editor talks to now (a family that finds the unit, or follows a change of its ID, sets midi.device),
	// shown in the box and kept
	function sync() {
		if (midi.device === chosen.dev)
			return;
		chosen.dev = midi.device;
		const kept = platform.storage.get(PORTS_KEY) || {};
		platform.storage.set(PORTS_KEY, { ...kept, dev: chosen.dev });
		changed.emit();
	}

	// the status line's MIDI controls
	function bar() {
		const id = h('select', { title: 'The unit’s device ID (found from its answer to the identity request)', onchange: (e) => { chosen.dev = +e.value; apply(true); } },
			Array.from({ length: 32 }, (_, i) => h('option', { value: i, selected: i === chosen.dev }, `ID ${i + 1}`)));
		const R = platform.midi && platform.midi.routing;
		if (platform.midi && platform.midi.fixed)
			return h('span', { id: 'midi-ctl' }, id);
		if (R) {
			const r = R.get() || { inputs: [], outputs: [] };
			// a plugin's machine: the host's MIDI reaches it through the plugin's ports
			if (r.host)
				return h('span', { id: 'midi-ctl' }, id);
			const tie = (k, list, title) => h('select', { title, onchange: (e) => {
				const got = R.tie(k, e.value);
				if (got && got.error)
					ctx.status(got.error);
				changed.emit();
			} }, h('option', { value: '' }, ROUTED[k]), list.map((n) => h('option', { value: n, selected: n === r[k] }, n)));
			// the SC-8850's port groups C and D too, where the machine has them
			const four = r.groups === 4;
			const named = (i, l) => (r.ports && r.ports[i]) || `MIDI IN ${l}`;
			return h('span', { id: 'midi-ctl' }, tie('a', r.inputs, `The device that plays the unit’s ${named(0, 'A')}`),
				tie('b', r.inputs, `The device that plays the unit’s ${named(1, 'B')}`),
				four ? tie('c', r.inputs, 'The device that plays the unit’s port group C') : null,
				four ? tie('d', r.inputs, 'The device that plays the unit’s port group D') : null,
				tie('out', r.outputs, 'The device the unit’s MIDI OUT plays'), id);
		}
		const pick = (l, k) => h('select', { onchange: (e) => { chosen[k] = e.value; apply(); } }, h('option', { value: '' }, NONE[k]),
			l.map((p) => h('option', { value: p.id, selected: p.id === chosen[k] }, p.name)));
		return h('span', { id: 'midi-ctl' }, pick(ports.inputs, 'in'), pick(ports.outputs, 'out'), pick(ports.inputs, 'thru'), id);
	}

	// the unit asked, where it was not while the editor was put away: the promise of it, else null
	const resume = () => (waiting ? apply() : null);

	// the unit found and read again, as at the start (it has booted again)
	const reconnect = () => apply();

	return { update, bar, resume, sync, reconnect };
}
