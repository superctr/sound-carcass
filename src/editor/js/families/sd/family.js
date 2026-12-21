// The Studio Canvases' ways (the SD-80, the SD-90): one multitimbre, in the unit's native mode, with no patch mode
// beside it; each of its 32 parts plays a sound of a set, chosen by bank select and program change, and keeps an edit
// buffer of it.  The unit's mode (native, GM2, GS, XG) is not a parameter: it is set by SD Native On and the GM, GS
// and XG resets, and outside native mode its effects and edit buffers do not answer.  The multitimbre's name says the
// mode in every mode ("Native Mode", "GM2 Mode", "GS Mode", "XG Mode"): the MULTITIMBRE tab (NATIVE) is native
// mode, the GM tab the others.

import { platform } from '../../platform.js';
import { readNamed } from '../../tables.js';

// the sets a bank select's MSB names: the instrument sets, the drum sets, the SD-80's user patches and drum sets, GM2
const SETS = { 80: 'SP1', 81: 'SP2', 96: 'CLA', 97: 'CON', 98: 'SOL', 99: 'ENH', 87: 'USR',
	104: 'CLA', 105: 'CON', 106: 'SOL', 107: 'ENH', 86: 'USR', 120: 'GM2', 121: 'GM2' };
const RHYTHM_MSB = [86, 104, 105, 106, 107, 120];
// a part's GM2 Instrument Set Select, by value: the set its GM2 bank select plays
const GM2_SETS = ['CLA', 'CON', 'SOL', 'ENH'];

// the sounds a part's GM2 bank select plays, { id, sel, names }: its GM2 Instrument Set's, the Classical set's where
// the set has none of its own (the unit plays the Classical set's for those), each under 121 (a rhythm set's 120)
function gm2Set(ctx, kind, at) {
	const known = (ctx.soundNames || {})[kind] || {}, id = GM2_SETS[ctx.store.get(at, 'GM2 Instrument Set Select')];
	const own = known[id], cla = known.CLA;
	if (!own || !cla)
		return null;
	const msb = kind === 'RHYTHM SETS' ? 120 : 121, key = ([, lsb, pc]) => pc * 128 + lsb;
	const by = new Map(cla.sel.map((x, k) => [key(x), cla.names[k]]));
	own.sel.forEach((x, k) => by.set(key(x), own.names[k]));
	const keys = [...by.keys()].sort((a, b) => a - b);
	return { id, sel: keys.map((k) => [msb, k % 128, k >> 7]), names: keys.map((k) => by.get(k)) };
}

export const sd = {
	id: 'sd',
	// no sound mode the tabs put the unit in: the multitimbre is all it plays
	soundMode: null,
	async wake() { return false; },
	select: () => false,
	rhythmPart: () => null,
	isRhythm: (msb) => RHYTHM_MSB.includes(msb),
	// every set keeps an edit buffer for the part that plays it, GM2's too (the part's GM2 Instrument Set's sound)
	partEdits: (msb) => SETS[msb] != null,
	playsRhythm(ctx, part, area) {
		const at = ctx.partAt(part, area);
		return this.isRhythm(ctx.store.get(at, 'Patch Bank Select MSB (CC# 0)'));
	},
	bankName(msb, lsb, pc) {
		const set = SETS[msb];
		const kind = msb >= 120 ? 'GM' : this.isRhythm(msb) ? 'RHY' : set ? 'PAT' : `${msb}`;
		return { kind, text: `${set || msb}:${String(pc + 1).padStart(3, '0')}${lsb ? `.${lsb}` : ''}` };
	},
	reportsSlot: false,
	// a part plays a patch or a rhythm set, chosen from the sets by bank select (the SD-80's USER ones too)
	partKinds: () => ['PATCHES', 'RHYTHM SETS'],
	userCategories: true,
	userSel: (K) => (k) => [K.msb, 0, k],
	// the sets, each a bank of the sounds its names file lists (maps/names/<model>.json: their bank selects and names,
	// as the unit gives them); GM2's are the browser's own bank
	banks(ctx, kind) {
		const known = (ctx.soundNames || {})[kind] || {};
		// numbered as the unit numbers them: the program, and a variation after it (001.1)
		const num = (sels) => (k) => { const [, lsb, pc] = sels[k]; return lsb ? `${String(pc + 1).padStart(3, '0')}.${lsb}` : pc + 1; };
		const sets = Object.keys(known).map((id) => ({ id, label: id, count: known[id].names.length, sel: (k) => known[id].sel[k], num: num(known[id].sel) }));
		// GM2's bank select (121, a rhythm set's 120) plays the part's GM2 Instrument Set: that set's sounds under it
		const set = gm2Set(ctx, kind, ctx.partAt(ctx.state.part));
		if (set)
			sets.push({ id: 'GM2', label: `GM2 (${set.id})`, count: set.names.length, sel: (k) => set.sel[k], num: num(set.sel), names: () => set.names });
		return sets;
	},
	// the GM tab's bank scheme (banks.js): the unit's mode's, GM2's in native mode and where the mode is not known; GS's
	// and XG's sounds are its names file's
	gmScheme: (ctx) => ({ gs: 'gs', xg: 'xg' }[ctx.state.sdMode] || 'gm2'),
	// GM2's sounds: part 1's GM2 Instrument Set's (which the unit answers for in native mode alone)
	gmNames: (ctx, scheme, kind) => (scheme.id === 'gm2' ? gm2Set(ctx, kind, ctx.partAt(0)) : null),
	// in GM2 mode the LSB chooses the variation under MSB 0 as under GM2's own (121, a kit's 120); another MSB nothing
	gmResolve(ctx, scheme, list, s) {
		if (scheme.id !== 'gm2')
			return undefined;
		if (s.msb !== 0 && s.msb !== (s.kit ? 120 : 121))
			return null;
		return scheme.resolve(list, { ...s, msb: s.kit ? 120 : 121 });
	},
	// the part a kind is edited on: the one being edited where it plays the kind, else the first that does
	partFor(ctx, kind) {
		const want = kind === 'RHYTHM SETS';
		const plays = (p) => this.playsRhythm(ctx, p) === want;
		if (plays(ctx.state.part))
			return ctx.state.part;
		const p = Array.from({ length: ctx.map.parts }, (_, i) => i).find(plays);
		return p != null ? p : ctx.state.part;
	},
	// what is being edited: the part's patch or rhythm set on a PART page, where the unit has a memory to write it to
	editing(ctx) {
		const K = ctx.machine.kinds || {};
		if (ctx.state.mode !== 'MULTITIMBRE' || ctx.part == null || !(K.PATCHES && K.PATCHES.user))
			return null;
		return { kind: this.playsRhythm(ctx, ctx.part) ? 'RHYTHM SETS' : 'PATCHES', part: ctx.part };
	},
	// the edit buffer the page in front edits: a part's patch or rhythm set on a PART page, else the multitimbre
	buffer(ctx) {
		if (ctx.state.mode !== 'MULTITIMBRE')
			return null;
		return ctx.part == null ? { kind: 'MULTITIMBRES', part: null } : { kind: this.playsRhythm(ctx, ctx.part) ? 'RHYTHM SETS' : 'PATCHES', part: ctx.part };
	},
	// the USER slot a part's sound is, where it is one
	currentSlot(ctx, kind, part) {
		const K = (ctx.machine.kinds || {})[kind];
		const at = ctx.partAt(part != null ? part : this.partFor(ctx, kind));
		const g = (n) => ctx.store.get(at, n);
		return K && K.user && g('Patch Bank Select MSB (CC# 0)') === K.msb && g('Patch Bank Select LSB (CC# 32)') === 0 ? g('Patch Program Number (PC)') : null;
	},
	// a sound chosen on a part: by its bank select and program number parameters (one step to undo), or `again` by
	// bank select and program change on its channel (port A's), which the unit takes even for the sound it is on
	choose(ctx, kind, [msb, lsb, pc], part, again, select, partAt) {
		const S = ctx.store, at = partAt(part != null ? part : this.partFor(ctx, kind));
		if (again && S.get(at, 'Receive MIDI Port') === 0)
			return select(S.get(at, 'Receive Channel'));
		S.group(() => {
			S.set(at, 'Patch Bank Select MSB (CC# 0)', msb, true, true);
			S.set(at, 'Patch Bank Select LSB (CC# 32)', lsb, true, true);
			S.set(at, 'Patch Program Number (PC)', pc, true, true);
		});
		S.flush();
		return undefined;
	},
	// a place in the unit's memory as a file's sounds are sent to it: a part's edit buffer by the unit's mode and the
	// part ("Native Mode Part 4"), and the multitimbre
	placeName: (name) => name.replace(/^Temporary Patch\/Rhythm \(\w+ Mode Part (\d+)\) › Temporary (Patch|Rhythm)$/, 'Native Mode Part $1')
		.replace(/^Temporary \w+$/, 'Native Mode Multitimbre'),
	async prepareRead() {},
	restoreAfterScan() {},
	// its one wave group, the internal waves (the map's)
	boardGroup: () => 0,
	groupNumber: () => '',
	groupName: () => 'INT',
	// the part being edited, and the channel and port it plays on (a part on port B: channels 16 and on, midi.note)
	channel(ctx) {
		const at = ctx.partAt(ctx.state.part);
		return 16 * ctx.store.get(at, 'Receive MIDI Port') + ctx.store.get(at, 'Receive Channel');
	},
	// the unit's mode, as its multitimbre's name says it: 'native', 'gm2', 'gs' or 'xg' (null where it does not answer)
	async readMode(ctx) {
		const common = ctx.map.child(ctx.multiAt(), `${ctx.multi} Common`);
		const ok = await ctx.store.read(common, 12);
		const m = ok ? /^(Native|GM2|GS|XG) Mode/.exec(ctx.store.name(common)) : null;
		ctx.state.sdMode = m ? m[1].toLowerCase() : null;
		return ctx.state.sdMode;
	},
	modeLabel: (ctx) => ({ native: 'native mode', gm2: 'GM2 mode', gs: 'GS mode', xg: 'XG mode' }[ctx.state.sdMode] || 'an unknown mode'),
	// the sound tab of the unit's mode: NATIVE for native mode, GM for the others (the mode read, not a value given)
	tabFor: (ctx) => (ctx.state.sdMode === 'native' ? 'MULTITIMBRE' : 'GM'),
	// the editor on a sound tab follows the unit's mode, as it is when the editor connects and after it heard a switch
	async follow(ctx) {
		await this.readMode(ctx);
		if (['MULTITIMBRE', 'GM'].includes(ctx.state.mode) && ctx.state.sdMode)
			ctx.state.mode = this.tabFor(ctx);
	},
	async connect(ctx) {
		const { store, sys } = ctx;
		for (let k = 0; k < 20; k++) {
			if (await store.read(sys)) {
				await this.follow(ctx);
				return true;
			}
			ctx.status(`Waiting for the unit to answer… (${k + 1})`);
		}
		ctx.status('The unit does not answer: check the ports and the device ID.');
		return false;
	},
	// a tab chosen puts the unit in its mode where it is not, as an XV's tabs do: NATIVE sends SD Native On (the
	// multitimbre at its defaults), GM GM2 System On; LIBRARY needs native mode too, where alone the user memory answers
	async enter(ctx, tab) {
		const want = tab === 'GM' ? 'GM' : tab === 'MULTITIMBRE' || tab === 'LIBRARY' ? 'MULTITIMBRE' : null;
		if (!want || !ctx.midi.connected())
			return;
		await this.readMode(ctx);
		if (!ctx.state.sdMode || this.tabFor(ctx) === want)
			return;
		if (want === 'GM')
			ctx.midi.gmOn(2);
		else {
			// the setup's one parameter (received only), named for its model
			const setup = ctx.map.top('Setup'), on = ctx.map.block(setup.id).params[0];
			ctx.store.set(setup, on, 0, false, true);
			ctx.store.flush();
		}
		await platform.sleep(600);
		await this.readMode(ctx);
		ctx.status(`The unit is in ${this.modeLabel(ctx)}.`);
	},
	// the GM tab's mode buttons: the modes the unit has besides native, each the message that sets it, and the one it is in
	gmModes: (ctx) => [
		{ label: 'GM2', on: ctx.state.sdMode === 'gm2', kind: 'gm2', send: () => ctx.midi.gmOn(2) },
		{ label: 'GS', on: ctx.state.sdMode === 'gs', kind: 'gs', send: () => { ctx.gs.store.set(ctx.gs.system, 'Mode Set', 0, false, true); ctx.gs.store.flush(); } },
		{ label: 'XG', on: ctx.state.sdMode === 'xg', kind: 'xg', send: () => ctx.midi.send([0xf0, 0x43, 0x10, 0x4c, 0x00, 0x00, 0x7e, 0x00, 0xf7]) },
	],
};

// the Studio Canvases: their effect tables are the XV-5080's map with their own additions (maps/fx_sd.json: its base,
// the types it adds, the initial values it changes), their control destinations the XV-5080's; their sets' sounds'
// names their names files; their waves are named in their own maps
export const readSD = (model) => readNamed('sd', model);
