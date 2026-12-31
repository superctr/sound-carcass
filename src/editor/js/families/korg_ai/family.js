// The Korgs' ways (the M1R and the 01R/W): their records over Korg's exclusive messages (store.js), the unit found on
// its global channel by the mode request, its mode followed and set.  COMBINATION is the unit's COMBI mode and its
// edit mode, PROGRAM its PROG mode and its edit mode (a DRUMS program's kit edited there, the kits' dump taken in any
// mode); a tab chosen puts the unit in its mode at once (which cuts the notes sounding), unless the unit is in that
// mode or its edit mode already.  The unit's panel changing the mode takes a sound tab to the mode's.  A 03R/W's MULTI
// is its MULTI mode, its tracks read from the emulated unit's memory (the host's region of the record's name).

import { fx } from '../../machine_kit.js';
import { KorgStore, KorgUnit } from './store.js';
import { platform } from '../../platform.js';
import { enumFormat } from '../../map.js';
import { korgFollows, paramsOf, typeAt } from './fx.js';
import { soundChanged, KIND, cardMoved, storedAgain } from './copy.js';
import { watchSlots, unitRegion } from '../../direct.js';
import { empty } from '../../tables.js';

const TABS = { COMBINATION: [0, 1], PROGRAM: [2, 3] };
// the tabs a machine has, with the unit's modes each is: MULTI where the machine has it (a 03R/W's mode 4)
const tabsOf = (ctx) => (ctx.machine.modes.includes('MULTI') ? { ...TABS, MULTI: [4] } : TABS);
const isSound = (ctx, tab) => !!tabsOf(ctx)[tab];
export const unitOf = (ctx) => ctx.store.unit;
// the editor's own of a Korg: the number of the program or combination it knows the unit to be on, by record; the
// row of the drum kit chosen; the programs' names as read; the combination to give back to the unit after a timbre's program
export const korgOf = (ctx) => ctx.own.korg || (ctx.own.korg = { number: {} });
// the tab of a mode, or null (SEQ, DISK)
const tabOf = (ctx, mode) => Object.keys(tabsOf(ctx)).find((t) => tabsOf(ctx)[t].includes(mode)) || null;

// the unit's callbacks, wired once the shell stands
function wire(ctx) {
	const U = unitOf(ctx);
	if (U.wired)
		return;
	U.wired = true;
	const title = ctx.machine.title;
	ctx.store.memory = (r) => unitRegion(ctx, r.name.toLowerCase().replace(/ /g, '-'), r.size);
	U.onMode = (mode) => {
		const tab = tabOf(ctx, mode);
		if (!isSound(ctx, ctx.state.mode) || !tab || tab === ctx.state.mode)
			return;
		ctx.status(`The ${title} is in ${U.modes[mode]} mode: the editor followed.`);
		ctx.goto(tab);
	};
	U.onSound = (r) => {
		soundChanged(ctx, r.name);
		if (ctx.state.mode !== { Program: 'PROGRAM', Combination: 'COMBINATION' }[r.name])
			return;
		ctx.loaded(r.name);
		ctx.render(false);
	};
	// (an undo or redo on the other mode's edit buffer: the unit put in that mode, the editor following, as its tab chosen)
	ctx.store.toMode = (r) => {
		const tab = { Program: 'PROGRAM', Combination: 'COMBINATION' }[r.name];
		if (!tab || tabsOf(ctx)[tab].includes(U.mode) || U.silent || !ctx.midi.connected())
			return null;
		return Promise.resolve(ctx.goto(tab)).then(() => tabsOf(ctx)[tab].includes(U.mode));
	};
	U.onStored = () => storedAgain(ctx);
	U.onRefused = (what) => ctx.status(`The ${title} refused the ${what === 'parameter' ? 'parameter change' : what}.`);
	// (a card put in or taken out of the emulated unit, as its host tells it; a unit over MIDI alone tells it by its mode
	// data when asked)
	watchSlots(ctx, (now, was) => {
		if (now.pcm !== was.pcm) {
			delete korgOf(ctx).pcm;
			ctx.render(false);
		}
		if (now.card !== was.card)
			cardMoved(ctx, now.card);
	});
}

// the unit asked for its channel and mode: where it does not answer, said once
async function ask(ctx) {
	const U = unitOf(ctx);
	wire(ctx);
	const was = U.silent;
	if (await U.ask())
		return true;
	if (!was)
		ctx.status(`The ${ctx.machine.title} does not answer: EXCL is at DIS in its GLOBAL MIDI filter, or it is not there.`);
	return false;
}

// a list's names over a parameter's values, as the map lays them out (name_values): runs [from, count, first] of the
// names from the value `from` on, `first` the list's first there; the other values as the map's display reads them
function labelsOf(p, names, runs) {
	const out = Array.from({ length: p.max - p.min + 1 }, (_, i) => p.fmt.text(p.min + i));
	for (const [from, count, first] of runs)
		for (let k = 0; k < count && first + k < names.length; k++)
			if (from + k <= p.max)
				out[from + k - p.min] = names[first + k];
	return out;
}

export const korg = {
	...fx,
	id: 'korg',
	makeStore: (map, midi) => new KorgStore(map, new KorgUnit(midi, map)),
	// the edit buffers: the program's and the combination's records (the drum kits and the global data are the unit's
	// own, in none); the page's own its tab's
	buffers: (ctx) => ctx.store.records.filter((r) => r.change && r.dump != null).map((r) => ({ key: r.name, kind: KIND[r.name], part: null, area: r.at })),
	buffer: (ctx) => ({ PROGRAM: 'Program', COMBINATION: 'Combination' }[ctx.state.mode] || null),
	// the names the unit gives its multisounds, drum sounds and effect types (maps/names/<model>.json), as the values'
	// of the parameters that choose one
	async mapMade(map, machine) {
		// (the 01R/W's waveshaping tables: their names, and each curve a hundred points, for WS's picture)
		const ws = machine.id === '01rw' ? await platform.load('maps/ws_01rw.json', 'json') : null;
		if (ws) {
			map.korgWs = ws;
			for (const b of Object.values(map.blocks))
				for (const p of b.params || [])
					if (/ WS Table$/.test(p.name))
						p.fmt = enumFormat(p, ws.names.slice(p.min, p.max + 1));
		}
		const names = await platform.load(`maps/names/${machine.id}.json`, 'json');
		if (!names)
			return;
		// (the lists by name, for what no parameter names: a ROM bank's programs, a 03R/W's ROM kits)
		map.korgNames = names;
		const lists = map.json.name_values || {};
		for (const b of Object.values(map.blocks))
			for (const p of b.params || [])
				if (p.names && names[p.names] && lists[p.names])
					p.fmt = enumFormat(p, labelsOf(p, names[p.names], lists[p.names]));
	},
	// an effect's type chosen: its initial values with it, one step to undo
	follows: (ctx, at, p, v) => korgFollows(ctx, at, p, v),
	// an effect's parameters as its type now has them, [{ d: the table's, p: the store's }]
	effectParams: (ctx, at, e) => { const T = typeAt(ctx, ctx.store.get(at, `Effect ${e} Type`)); return T ? paramsOf(ctx, at, e, T) : []; },
	// the global settings: an M1R's are the global data's head, beside its drum kits
	sys: (map) => (map.hasTop('Global') ? map.top('Global') : map.child(map.top('Global Data'), 'Global')),
	sysParams: null,
	channel: (ctx) => unitOf(ctx).channel ?? 0,
	tabFor: (ctx, mode) => tabOf(ctx, mode) || 'MACHINE',
	// the tabs a heard mode switch (a song's GM System On, which takes a 03R/W to MULTI) is followed on
	soundTab: (ctx, tab) => isSound(ctx, tab),
	modeLabel: (ctx) => `${unitOf(ctx).modes[unitOf(ctx).mode] || 'another'} mode`,
	// the unit found as the ports are chosen: its tab followed where the editor is on a sound tab
	async connect(ctx) {
		if (!(await ask(ctx)))
			return false;
		const U = unitOf(ctx), tab = tabOf(ctx, U.mode);
		if (tab && isSound(ctx, ctx.state.mode))
			ctx.state.mode = tab;
		ctx.status(`The ${ctx.machine.title} answers on channel ${U.channel + 1}, in ${U.modes[U.mode] || 'another'} mode.`);
		return true;
	},
	// the refresh icon: the mode asked again, the tab following it
	async follow(ctx) {
		if (!(await ask(ctx)))
			return;
		const tab = tabOf(ctx, unitOf(ctx).mode);
		if (tab && isSound(ctx, ctx.state.mode))
			ctx.state.mode = tab;
	},
	// a tab chosen: the unit put in its mode, where it is in neither the mode nor its edit mode
	async enter(ctx, tab) {
		const U = unitOf(ctx), TABS = tabsOf(ctx);
		if (!TABS[tab] || !ctx.midi.connected())
			return false;
		if (U.silent && !(await ask(ctx)))
			return false;
		const K = korgOf(ctx), back = tab === 'COMBINATION' ? K.back : null;
		K.back = null;
		if (TABS[tab].includes(U.mode))
			return false;
		// (an M1R left on the card's bank for a timbre's program goes back to the bank the combination is in)
		const ok = await U.setMode(TABS[tab][0], back && back.bank != null ? back.bank : null);
		if (ok === false)
			ctx.status(`The ${ctx.machine.title} did not go to ${U.modes[TABS[tab][0]]} mode.`);
		// (a bank changed loads the combination stored: the edit buffer as the editor holds it sent back)
		if (ok && back && back.bytes)
			await U.dump(ctx.store.records.find((r) => r.name === 'Combination'), back.bytes);
		return false;
	},
};

// the Korgs' effects (maps/fx_<model>.json, make_korg_fx.py): every type's parameters by the bytes they take, their
// texts, groups, lines and drawings
export async function readKorg(model) {
	return { ...empty(), fx: (await platform.load(`maps/fx_${model}.json`)) || {} };
}
