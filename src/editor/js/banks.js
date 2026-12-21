// How a GM module reads a channel's bank select and program into a sound, by the standard it is in: GM2's, GS's and
// XG's.  A scheme says what a selection is (its bank, and whether it is a drum kit), how the mixer's strip and a sound
// list number and call it, the tabs of the list where its banks are its own (XG's), and which of the machine's named
// sounds it plays.
//
// A machine's family says which scheme it is in (gmScheme), else a machine with GM2's names is in GM2's.  Its sounds
// are its family's (gmNames), else its names file's under the scheme's key (GM2, GS, XG), else the GM2 sounds its
// firmware gave (soundNames' PATCHES.GM2).  Where it plays a selection its own way it says so (gmResolve: the sound,
// null for none, or undefined for the scheme's own rule).

const pad = (pc) => String(pc + 1).padStart(3, '0');

// GM2's bank selects (MSB): its drum kits' and its melodic sounds'
export const GM2_MSB = [120, 121];

// a sound's number, variation:program: the variation GM2's LSB (MSB 120 and 121) or GS's bank number (the MSB)
export const soundNumber = (msb, lsb, pc) => `${msb === 120 || msb === 121 ? lsb : msb}:${pad(pc)}`;

// the sound of a selection: its own, else its program's capital tone
function capital(list, { msb, lsb, pc }) {
	return list.find((x) => x.pc === pc && x.msb === msb && x.lsb === lsb) || list.find((x) => x.pc === pc && x.lsb === 0) || null;
}

// GM2's and GS's: a channel's drum part says it plays a kit; the list's tabs the part's (gs.js)
const GM2 = {
	id: 'gm2', key: 'GM2',
	selection: (msb, lsb, pc, rhythm) => ({ msb, lsb, pc, kit: rhythm }),
	number: (s) => soundNumber(s.msb, s.lsb, s.pc),
	word: null,
	banks: null,
	resolve: capital,
	// the GM2 bank's MSBs (120, 121) left out: GS's (0) chooses the same sound
	current: (x, s) => x.pc === s.pc && x.lsb === s.lsb && (s.kit || x.msb >= 120 || x.msb === s.msb),
};
const GS = { ...GM2, id: 'gs', key: 'GS' };

// XG's: a bank by the MSB (its voices, SFX voices, SFX kits and drum kits), a variation by the LSB; a drum part on a
// bank of voices plays the drum kits, and a bank select XG has no bank for chooses nothing
const XG_BANKS = [[0, 'NORMAL'], [64, 'SFX'], [126, 'SFXKIT'], [127, 'DRUM']];
const XG = {
	id: 'xg', key: 'XG',
	selection: (msb, lsb, pc, rhythm) => {
		const bank = rhythm && msb < 126 ? 127 : msb;
		return { msb: bank, lsb, pc, kit: bank >= 126 };
	},
	number: (s) => `${s.lsb}:${pad(s.pc)}`,
	word: (s) => (XG_BANKS.find(([m]) => m === s.msb) || [0, String(s.msb)])[1],
	banks: XG_BANKS.map(([msb, label]) => ({ msb, label, kit: msb >= 126 })),
	// a variation the bank lacks plays the bank's capital tone (the voices' alone)
	resolve: (list, s) => list.find((x) => x.msb === s.msb && x.lsb === s.lsb && x.pc === s.pc)
		|| (s.msb === 0 ? list.find((x) => x.msb === 0 && x.lsb === 0 && x.pc === s.pc) : null) || null,
	current: (x, s) => x.msb === s.msb && x.lsb === s.lsb && x.pc === s.pc,
};

export const SCHEMES = { gm2: GM2, gs: GS, xg: XG };

const family = (ctx) => (ctx.machine && ctx.machine.family) || {};

// the scheme the machine is in, or null where it has none (General MIDI's own programs)
export function gmScheme(ctx) {
	const f = family(ctx);
	const id = f.gmScheme ? f.gmScheme(ctx) : (((ctx.soundNames || {}).PATCHES || {}).GM2 ? 'gm2' : null);
	return SCHEMES[id] || null;
}

// a scheme's sounds of a kind (kits or not), each { msb, lsb, pc, name, kit }, in the order the names give them
export function schemeSounds(ctx, scheme, kit) {
	const kind = kit ? 'RHYTHM SETS' : 'PATCHES', f = family(ctx), names = ctx.soundNames || {};
	const g = (f.gmNames && f.gmNames(ctx, scheme, kind)) || (names[scheme.key] || {})[kind] || (names[kind] || {})[scheme.key];
	return g ? g.sel.map(([msb, lsb, pc], k) => ({ msb, lsb, pc, name: g.names[k], kit })) : [];
}

// the sound a selection plays in a scheme, from a list of its kind, or null
export function schemeSound(ctx, scheme, list, s) {
	const f = family(ctx), own = f.gmResolve ? f.gmResolve(ctx, scheme, list, s) : undefined;
	return own !== undefined ? own : scheme.resolve(list, s);
}

// the sound of a selection where no scheme names it: its own, else its program's capital tone
export const capitalSound = capital;

// General MIDI's instrument groups, eight programs each, as the sound browser numbers categories (0 none): a
// program's is (program >> 3) + 1
const GM_GROUPS = [['PNO', 'Piano'], ['CHR', 'Chromatic perc.'], ['ORG', 'Organ'], ['GTR', 'Guitar'], ['BAS', 'Bass'], ['STR', 'Strings & orch.'],
	['ENS', 'Ensemble'], ['BRS', 'Brass'], ['RED', 'Reed'], ['PIP', 'Pipe'], ['LEAD', 'Synth lead'], ['PAD', 'Synth pad'], ['SFX', 'Synth SFX'],
	['ETH', 'Ethnic'], ['PRC', 'Percussive'], ['FX', 'SFX']];
export const gmGroups = { abbr: ['', ...GM_GROUPS.map(([a]) => a)], full: ['', ...GM_GROUPS.map(([, f]) => f)] };
