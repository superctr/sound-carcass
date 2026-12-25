// What the pages see, `ctx`: the machine (its description), its address map and the store of the unit's memory over it
// (none for a machine without a map yet), the MIDI to it, the GS map where it answers one, the channels' state, the
// view's state, the wave groups and the sounds' names read from the firmware.  The shell (shell.js) fills in what
// draws: render, goto, status and the mode bar's signal.

import { AddressMap, toAddr } from './map.js';
import { Midi } from './midi.js';
import { Store } from './store.js';
import { Channels } from './channels.js';
import { gsArea, gsDefaults, GS_CHANNEL, userSetsFrom } from './gs.js';
import { platform } from './platform.js';
import { MACHINES, machineOf } from './machines/index.js';
import { cardNumber } from './tables.js';

// the view's state kept per model, under the name it had when the editor was the XVs' alone
export const VIEW_KEY = (model) => `xv-editor-view:${model}`;
// LIBRARY's place and its MEDIA pages' filters, kept apart from the view where the view lasts only the session
export const LIBRARY_KEY = (model) => `xv-editor-library:${model}`;

// The MIDI channels' state the mixers show (channels.js), and what a channel message the unit heard from elsewhere
// sets besides: the level, pan and sends of the performance's parts that take the channel (by their receive
// channel, switch and, on the XV-5080, MIDI IN 1 or 2), and the GS parts' on it (by their Rx. channel) with their
// sounds.  An edit on the GS map's pages is the channel's state too.
const RX_SWITCH = { Volume: 'Receive Volume', Pan: 'Receive Pan' };
const GS_NAMES = GS_CHANNEL;
const range = (n) => Array.from({ length: n }, (_, i) => i);

function wireChannels(ctx) {
	const { map, store, gs, channels, machine } = ctx;
	const PART_NAMES = machine.partNames || {};
	const has = (at, name) => map.has(at.id, name) && !map.param(at.id, name).absent;
	const perfPart = (p) => ctx.partAt(p);
	// the MIDI IN (0 A, 1 B) and channel a performance part takes, as the channels' leaf
	if (!machine.partNames)
		ctx.partChannel = () => null;
	else ctx.partChannel = (p) => {
		const at = perfPart(p);
		// an XV-5080's part on MIDI 2 alone, a Studio Canvas's on port B
		const port = has(at, 'Receive MIDI Port') ? store.get(at, 'Receive MIDI Port')
			: has(at, 'Receive MIDI1') && !store.get(at, 'Receive MIDI1') && store.get(at, 'Receive MIDI2') ? 1 : 0;
		return channels.at(port, store.get(at, PART_NAMES.channel));
	};
	channels.onSet = (at, name, v) => {
		const P = PART_NAMES[name];
		for (let p = 0; P && machine.partNames && p < map.parts; p++) {
			const pa = perfPart(p);
			if (store.get(pa, PART_NAMES.channel) !== at.ch || (has(pa, PART_NAMES.on) && !store.get(pa, PART_NAMES.on)))
				continue;
			const port = has(pa, 'Receive MIDI1') ? (at.port ? 'Receive MIDI2' : 'Receive MIDI1') : null;
			const own = has(pa, 'Receive MIDI Port');
			if (own ? store.get(pa, 'Receive MIDI Port') !== at.port : (port && !store.get(pa, port)) || (at.port && !port) || (RX_SWITCH[name] && has(pa, RX_SWITCH[name]) && !store.get(pa, RX_SWITCH[name])))
				continue;
			store.local(pa, P, v);
		}
		if (gs && GS_NAMES[name])
			for (let p = 0; p < gs.parts; p++)
				if ((gs.group ? gs.group(p) : 0) === at.port && gs.store.get(gs.part(p), 'Rx. Channel') === at.ch)
					gs.store.local(gs.part(p), GS_NAMES[name], v);
	};
	// A program change takes the tone map its channel's bank select LSB names (a Sound Canvas's: 0 the map the part
	// was set to), so the parts on the channel are on that map from then on: kept as the unit has it, without a read
	channels.onProgram = (at, pc, lsb) => {
		if (!gs || lsb == null)
			return;
		for (let p = 0; p < gs.parts; p++) {
			const ext = gs.ext ? gs.ext(p) : null;
			if (ext && gs.has(ext, 'Tone Map Number') && (gs.group ? gs.group(p) : 0) === at.port && gs.store.get(gs.part(p), 'Rx. Channel') === at.ch
				&& lsb <= gs.map.param(ext.id, 'Tone Map Number').max)
				gs.store.local(ext, 'Tone Map Number', lsb);
		}
	};
	if (gs)
		gs.store.onEdit = (at, q) => {
			const name = q && Object.keys(GS_NAMES).find((k) => GS_NAMES[k] === q.name);
			const p = name ? range(gs.parts).find((i) => gs.part(i).base === at.base) : undefined;
			const ch = p != null ? gs.store.get(at, 'Rx. Channel') : 16;
			if (ch >= 16)
				return;
			const chan = channels.at(gs.group ? gs.group(p) : 0, ch);
			channels.keep(chan, name, gs.store.get(at, q), false);
			// a tone number set as the part's names no GM2 variation
			if ((name === 'Bank MSB' || name === 'Program') && !(ctx.nameFile && ctx.nameFile.maps))
				channels.keep(chan, 'Bank LSB', 0, false);
		};
}

// the GS map an XV answers in GS mode, as a map and a store of its own on the same ports
async function gsOf(machine, map, midi) {
	if (!machine.gs || !map)
		return null;
	// a machine's port groups in GS mode (a Studio Canvas's two, each on its own port at the same addresses)
	const groups = machine.gsGroups || 1;
	const gmap = new AddressMap({ ...(await platform.load(`maps/${machine.gs}.json`)), model: `${map.model} GS`, groups });
	const gstore = new Store(gmap, midi.view(gmap.modelId, 3, groups));
	const gs = gsArea(gmap, gstore);
	gsDefaults(gs);
	return gs;
}

export async function makeContext() {
	// run.py's configuration when it started the editor (the model, the ports, the boards); else the model option
	const opt = platform.options;
	const run = opt.run ? await platform.load('run/config.json') : null;
	const model = run ? run.model : MACHINES[opt.model] ? opt.model : Object.keys(MACHINES)[0];
	const machine = machineOf(model);
	// a machine without an address map yet has its panel and MACHINE alone
	const map = machine.map === null ? null : await AddressMap.load(machine.map || model);
	// what a machine's pages read of its map under names of their own (a Korg's)
	if (map && machine.family.mapMade)
		await machine.family.mapMade(map, machine);
	const midi = new Midi(map ? map.modelId : [], map ? map.addrBytes : 4);
	// a unit whose own pace between an answer's messages is longer than the default's (machine.pace.gap, ms)
	if (machine.pace && machine.pace.gap)
		midi.gap = machine.pace.gap;
	// a unit that loses data sets that come one upon another (machine.pace.between, ms from one to the next)
	if (machine.pace && machine.pace.between)
		midi.between = machine.pace.between;
	// a unit that holds a data set sent soon after it answered (machine.pace.after, ms)
	if (machine.pace && machine.pace.after)
		midi.after = machine.pace.after;
	// a unit that now and then cuts an answer short: a request it left unanswered asked once more (machine.pace.retry)
	if (machine.pace && machine.pace.retry)
		midi.retry = true;
	// a unit whose answer runs past the end of its ring where it starts at some places (machine.pace.ring)
	if (machine.pace && machine.pace.ring)
		midi.ring = { ...machine.pace.ring, pad: toAddr(machine.pace.ring.pad) };
	if (machine.universalAll)
		midi.universalAll = true;
	// (a family whose unit is reached another way than by addresses makes its own: a Korg's)
	const store = map ? (machine.family.makeStore ? machine.family.makeStore(map, midi, machine) : new Store(map, midi)) : null;
	if (store)
		store.runs = machine.runs || null;
	// a name's characters where a machine's are not twelve
	if (store && machine.nameLen)
		store.nameLen = machine.nameLen;
	const F0 = machine.family;
	const sys = !map ? null : F0.sys ? F0.sys(map) : map.child(map.system(), 'System Common');
	// the system's own settings, where the mode and selections are apart from them (the Fantom's setup)
	const common = !map ? null : F0.common ? F0.common(map) : sys;
	// a Sound Canvas's map is a GS map: its GS area on the editor's own store
	// a Sound Canvas's port groups, each reached at its own addresses (midi.js)
	if (map && machine.gs === 'self')
		Object.assign(midi, { groups: map.groups, otherGroup: map.otherGroup });
	const gs = machine.gs === 'self' && map ? gsArea(map, store, midi) : await gsOf(machine, map, midi);
	// the memories a machine keeps under a model ID of its own (the SC-880's, 45H), a map and a store on the same ports;
	// their edits told as the editor's own store's are
	const umap = machine.userMap ? new AddressMap(await platform.load(`maps/${machine.userMap}.json`)) : null;
	const user = umap ? { map: umap, store: new Store(umap, midi.view(umap.modelId, umap.addrBytes)) } : null;
	if (user && store) {
		user.store.runs = machine.runs || null;
		user.store.onEdit = (...a) => store.onEdit(...a);
	}
	if (user && gs)
		userSetsFrom(gs, user);
	const channels = new Channels(midi);
	// the machine's names file (machine.nameFile: maps/names/<file>.json): what it calls its sounds, its presets
	const nameFile = machine.nameFile ? await platform.load(`maps/names/${machine.nameFile}.json`, 'json') : null;
	// an audio mixer's effect types and their parameters (machine.afx: maps/<afx>.json)
	const afx = machine.afx ? await platform.load(`maps/${machine.afx}.json`, 'json') : null;
	// the insertion effects' types and parameters, on a machine with a names file whose map has an EFX block
	// (maps/sc_efx.json)
	const efx = machine.nameFile && map.blocks.top.entries.some((e) => e.name === 'EFX') ? await platform.load('maps/sc_efx.json', 'json') : null;

	// the tabs that edit an area of parts, each by the map's word for it
	const multis = machine.multis || {};
	const state = {
		mode: 'PATCH', sub: {}, soundMode: 1, part: 0, partBank: 0, tones: [0, 1, 2, 3], linked: [], wavesLinked: [], key: 36,
		fxSel: 'mfx1', libKind: 'PATCHES', libSel: [], libFilter: '', libCat: null, libBank: null, libFav: false, gsPart: 0,
		lastPatch: null, lastRhythm: null, writeFrom: null,
	};
	Object.assign(state, platform.storage.get(VIEW_KEY(model)) || {});
	// a copy: the page changes its own, and the stored one must stay as it was to tell the change
	const lib = JSON.parse(JSON.stringify(platform.storage.get(LIBRARY_KEY(model)) ?? null));
	if (lib && typeof lib === 'object') {
		if (lib.sub)
			state.sub.LIBRARY = lib.sub;
		for (const k of ['libKind', 'libFilter', 'libCat', 'libBank', 'libFav', 'libSel', 'media'])
			if (lib[k] != null)
				state[k] = lib[k];
	}
	if (!Array.isArray(state.libSel))
		state.libSel = [];

	// the wave names, gathered once the editor stands (tables.js), with the effect tables, the
	// velocity curves and the names of the sounds without an address
	let waveLists = {};
	// a map that names its machine's waves itself (a Studio Canvas's: its one wave group, by the ID its tones give it)
	if (map && map.names.waves)
		waveLists[`0:${map.names.waves.group}`] = map.names.waves.names;
	// the names the fitted boards give themselves, by wave group: an SR-JV80's its image's header (the run's
	// board_names), an SRX's as the unit shows it (read off the board with the tables)
	const F = machine.family;
	const boardNames = {};
	for (const [sock, name] of Object.entries((run && run.board_names) || {})) {
		const card = run.cards && run.cards[sock];
		if (card)
			boardNames[`${F.boardGroup(sock >= 'e')}:${cardNumber(card)}`] = name;
	}
	// a wave group's label: a board by the name it gives itself, its number set apart from the rest ("SRX-02
	// ConcertPno") and put first where the name leaves it out (SR-JV80-01's "POP Exp  Ver1.00"); else by its number
	function groupLabel(type, id) {
		const nn = String(id).padStart(2, '0');
		const number = F.groupNumber(type, nn);
		let own = boardNames[`${type}:${id}`] ? boardNames[`${type}:${id}`].replace(/^(SRX-\d\d|SR-JV80-\d\d)(?=\S)/, '$1 ') : '';
		if (own && number && !/^(SRX|SR-JV80)-\d\d/.test(own))
			own = `${number} ${own.replace(/\s+/g, ' ')}`;
		return own || number || F.groupName(type, id);
	}
	// the wave groups the machine has, with their names: the internal waves, each fitted board, the sample memory
	function waveGroups() {
		const out = [];
		for (const [k, names] of Object.entries(waveLists)) {
			const [type, id] = k.split(':').map(Number);
			out.push({ type, id, label: groupLabel(type, id), names });
		}
		return out.sort((a, b) => a.type - b.type || a.id - b.id);
	}

	const ctx = {
		model, opt, machine, map, midi, store, state, fx: null, curves: {}, sys, common, N: machine.names, gs, run, soundNames: {}, channels, nameFile, efx, afx, user,
		// what a machine's or family's own code keeps for the session (its records read, its program's store, its scans),
		// each under a key of its own
		own: {},
		partChannel: () => null,
		waveNames: (type, id) => waveLists[`${type}:${id}`] || null,
		waveGroups,
		groupLabel,
		// wave names the machine learns as it runs (a sampler's samples, by group), beside the firmware's
		wavesKnown(lists) {
			waveLists = { ...waveLists, ...lists };
		},
		// the firmware's tables in: the wave names, the boards' names, the effects, the curves and the sounds' names
		tablesRead(t) {
			// a map's own wave names kept (a Studio Canvas's), the firmware's added
			waveLists = { ...waveLists, ...t.waves };
			Object.assign(boardNames, t.boardNames);
			Object.assign(ctx, { fx: t.fx, curves: t.curves, soundNames: t.names });
			if (Object.keys(t.boards).length)
				run.boards = t.boards;
		},
		// no machine to edit (scemu's player without a profile, or with one whose machine did not load): MACHINE alone
		noMachine: false,
		// the part a page edits (a performance's or multitimbre's PART pages), or null for the patch mode's sounds
		get part() {
			return multis[state.mode] && (state.sub[state.mode] || '').startsWith('Part › ') ? state.part : null;
		},
		// the area of parts the editor is on, by the map's word: the tab's (PERFORMANCE, MULTITIMBRE), else the one the
		// unit's sound mode plays, else the machine's first
		get multi() {
			if (multis[state.mode])
				return multis[state.mode];
			const F = machine.family, tab = F.soundMode && Object.keys(multis).find((t) => F.soundMode[t] === state.soundMode || (F.keeps && F.keeps(t, state.soundMode)));
			return multis[tab] || Object.values(multis)[0] || 'Performance';
		},
		// (area: another area of parts than the one the editor is on)
		multiAt: (area = ctx.multi) => map.top(`Temporary ${area}`),
		partAt: (p, area = ctx.multi) => map.child(ctx.multiAt(area), `${area} Part (Part ${p + 1})`),
		tempPatch: (p, area = ctx.multi) => map.tempPatch(p, area),
		tempRhythm: (p, area = ctx.multi) => map.tempRhythm(p, area),
	};
	if (map)
		wireChannels(ctx);
	// (a family's own: what an edit brings with it, as one step to undo)
	if (store && machine.family && machine.family.follows)
		store.follows = (at, p, v, old) => machine.family.follows(ctx, at, p, v, old);
	return ctx;
}
