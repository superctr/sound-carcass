// What the editor knows of a machine's sounds beside its address map, gathered when it starts: the wave names, the
// fitted boards' banks and names, the names of the sounds without an address, the effect tables and the curves.
//
// The machine's own are maps made from its firmware (make_rom_names.py, make_fx.py): the internal waves' names
// (maps/waves/<model>.json), the presets' (maps/names/<model>.json), the effect tables (maps/fx_<model>.json), the
// velocity curves and the filter's tables (maps/curves_<model>.json).  A fitted board's are what the host lists of
// its image (platform.board): its waves, and its banks of patches and rhythm sets, an SRX board's bank selects and
// short name with them.  A board the host cannot list (the web editor without run.py's board contents) has no names:
// its waves are numbers and its sounds unnamed.
//
// readXV, readJV1080 and readJV880 (model, cards, say), one a family (the machine names its own), give
// { waves, boards, boardNames, names, fx, curves }, cards the sockets' boards ({a: 'srjv8002'}), say(text) what it
// is reading.

import { platform } from './platform.js';

// srjv8002 is SR-JV80-02, srx05 is SRX-05, srx33 the plugin set numbered 33
export function cardNumber(card) {
	const m = /(\d+)/.exec(card);
	return m ? +m[1] % 100 : 0;
}

// Python's str.rstrip(), of the characters a board's names have
const rstrip = (s) => s.replace(/[ \t\n\v\f\r\x1c-\x1f\x85\xa0]+$/, '');

// an SRX board's patch and rhythm-set banks each host reads, by their class and type: its bank select and count from
// the first, its sounds from the first there is (the XV-5080 takes the XV-3080's patches where a board has none of
// its own)
const SRX_BANKS = { xv3080: ['4:6', '5:5'], xv5080: ['4:7', '5:6'] };
const SRX_SOUNDS = { xv3080: [['4:6'], ['5:5']], xv5080: [['4:7', '4:6'], ['5:6', '5:5']] };

const bankOf = (c, tags) => tags.map((t) => c.banks.find((b) => b.tag === t)).find(Boolean);

// an SR-JV80 board's patches and rhythm sets as the XVs and the JV-1080 play them: a patch number from the JV-1080's
// table (type 5) while it has that many, else from the JV-880's (type 2); a rhythm set from the JV-1080's (type 4),
// else the JV-880's, which carries no name.  Each table is the first of its type the board lists.
function srjvSounds(c) {
	const out = {};
	const first = (kind, tag) => c.banks.find((b) => b.kind === kind && b.tag === tag);
	const merged = (own, old, name) => {
		const n = Math.max(own ? own.names.length : 0, old ? old.names.length : 0);
		return n ? Array.from({ length: n }, (_, i) => (own && i < own.names.length ? rstrip(own.names[i]) : name(i))) : null;
	};
	const p5 = first('patch', '5'), p2 = first('patch', '2');
	const patches = merged(p5, p2, (i) => rstrip(p2.names[i]));
	if (patches)
		out.PATCHES = { names: patches, categories: null };
	const r4 = first('rhythm', '4'), r2 = first('rhythm', '2');
	const rhythms = merged(r4, r2, (i) => `JV-880 set ${i + 1}`);
	if (rhythms)
		out['RHYTHM SETS'] = { names: rhythms, categories: null };
	return out;
}

function srxSounds(c, model) {
	const out = {};
	['PATCHES', 'RHYTHM SETS'].forEach((kind, i) => {
		const b = bankOf(c, SRX_SOUNDS[model][i]);
		if (b)
			out[kind] = { names: b.names.map(rstrip), categories: kind === 'PATCHES' ? b.categories || null : null };
	});
	return out;
}

// {name, patch, patches, rhythm, rhythms}, a bank as MSB * 128 + LSB
function srxBanks(c, model) {
	const out = {};
	[['patch', 'patches'], ['rhythm', 'rhythms']].forEach(([k, count], i) => {
		const b = bankOf(c, [SRX_BANKS[model][i]]);
		if (b && b.select != null) {
			out[k] = b.select;
			out[count] = b.names.length;
		}
	});
	return out;
}

const load = async (path) => {
	try {
		return (await platform.load(path)) || {};
	} catch {
		return {};
	}
};

// the fitted boards: their waves under their wave groups (`group` of an SRX socket or not), an SRX board's banks and
// short name, and their sounds under their sockets' tags (`tag`, none where the machine names none)
async function boards(model, cards, out, say, group, tag) {
	for (const [sock, card] of Object.entries(cards)) {
		const srx = sock >= 'e';
		let c = null;
		try {
			c = platform.board ? await platform.board(sock) : null;
		} catch (e) {
			say(`${card}: ${e.message}`);
		}
		if (!c)
			continue;
		const n = cardNumber(card);
		if (c.waves && c.waves.length)
			out.waves[`${group(srx)}:${n}`] = c.waves.map(rstrip);
		if (srx && SRX_BANKS[model]) {
			out.boards[sock] = srxBanks(c, model);
			if (c.short && /^[\x20-\x7e]+$/.test(c.short))
				out.boardNames[`2:${n}`] = `SRX-${String(c.number).padStart(2, '0')} ${c.short}`;
		}
		const t = tag && tag(sock);
		if (t)
			for (const [k, v] of Object.entries(srx ? (SRX_SOUNDS[model] ? srxSounds(c, model) : {}) : srjvSounds(c)))
				(out.names[k] = out.names[k] || {})[t] = v;
	}
}

// the machine's own: its internal waves, its presets' names, its effect tables and their control destinations
async function own(model, out, say) {
	say('Reading the wave names…');
	Object.assign(out.waves, await load(`maps/waves/${model}.json`));
	say('Reading the sounds’ names…');
	const names = await load(`maps/names/${model}.json`);
	out.names = Object.fromEntries(Object.entries(names).map(([k, v]) => [k, { ...v }]));
	say('Reading the effect tables…');
	out.fx = await load(`maps/fx_${model}.json`);
	const controls = await load('maps/mfx_controls.json');
	if (controls[model])
		out.fx.mfx_controls = controls[model];
}

const empty = () => ({ waves: {}, boards: {}, boardNames: {}, names: {}, fx: {}, curves: {} });

// the XV-5080 and XV-3080: an SR-JV80 board's waves in group 1, an SRX board's in group 2, a board's sounds under XP-A
export async function readXV(model, cards, say = () => {}) {
	const out = empty();
	await own(model, out, say);
	await boards(model, cards, out, say, (srx) => (srx ? 2 : 1), (sock) => `XP-${sock.toUpperCase()}`);
	out.curves = await load(`maps/curves_${model}.json`);
	return out;
}

// the JV-1080: its boards' waves in group 2, their sounds under EXP-A
export async function readJV1080(model, cards, say = () => {}) {
	const out = empty();
	await own(model, out, say);
	await boards(model, cards, out, say, () => 2, (sock) => `EXP-${sock.toUpperCase()}`);
	out.curves = await load(`maps/curves_${model}.json`);
	return out;
}

// the JV-2080: the JV-1080's, its internal waves, velocity curves and resonance table the JV-1080's own (the same
// tables in its flash)
export async function readJV2080(model, cards, say = () => {}) {
	const out = empty();
	await own(model, out, say);
	Object.assign(out.waves, await load('maps/waves/jv1080.json'));
	await boards(model, cards, out, say, () => 2, (sock) => `EXP-${sock.toUpperCase()}`);
	out.curves = await load('maps/curves_jv1080.json');
	return out;
}

// the JV-880: its board's waves in group 1; the board's sounds are read through its addresses, as INT's
export async function readJV880(model, cards, say = () => {}) {
	const out = empty();
	await own(model, out, say);
	await boards(model, cards, out, say, () => 1, null);
	out.curves = await load(`maps/curves_${model}.json`);
	return out;
}

// the Studio Canvases: their effect tables are the XV-5080's map with their own additions (maps/fx_sd.json: its base,
// the types it adds, the initial values it changes), their control destinations the XV-5080's; their sets' sounds'
// names their names files; their waves are named in their own maps
export const readSD = (model) => readNamed('sd', model);
// the Fantom's effects are the XV-5080's with GM2's chorus and reverb (make_fx.py fantom), their controls the same
export const readFantom = (model) => readNamed('fantom', model, 'xv5080');

// a machine whose tables are files alone: its effects (maps/fx_<fx>.json, whole or as another model's with its own
// types added and initial values changed) and its sounds' names
async function readNamed(file, model, controlsOf = null) {
	let sd = null;
	try {
		sd = await platform.load(`maps/fx_${file}.json`);
	} catch { /* not made yet */ }
	if (!sd)
		sd = { mfx: null };
	const fx = { ...(sd.base ? (await platform.load(`maps/fx_${sd.base}.json`)) || {} : sd) };
	for (const [kind, types] of Object.entries(sd.add || {})) {
		fx[kind] = [...(fx[kind] || [])];
		for (const [t, defs] of Object.entries(types))
			fx[kind][+t] = defs;
	}
	for (const [kind, types] of Object.entries(sd.init || {}))
		for (const [t, inits] of Object.entries(types))
			fx[kind][+t] = fx[kind][+t].map((d) => (inits[d.n] != null ? { ...d, init: inits[d.n] } : d));
	const controls = await platform.load('maps/mfx_controls.json');
	// the types a second and third MFX take, where the unit limits them (the Fantom's)
	if (sd.mfx_bc)
		fx.mfx_bc = sd.mfx_bc;
	const own = controlsOf || sd.base || file;
	if (controls && controls[own])
		fx.mfx_controls = controls[own];
	// the sets' sounds by name, as the unit gives them (maps/names/<model>.json, make_sd_names.py)
	let names = {};
	try {
		names = (await platform.load(`maps/names/${model}.json`)) || {};
	} catch { /* not made yet */ }
	return { waves: {}, boards: {}, boardNames: {}, names, fx, curves: {} };
}
