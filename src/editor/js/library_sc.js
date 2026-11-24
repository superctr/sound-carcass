// A Sound Canvas's LIBRARY: its memories, and its settings as .syx files.
//   - The SC-88Pro's patches: the 128 presets, named as the unit lists them (0C 00 05, asked once and kept), and the
//     16 user patches.  Either is loaded into the temporary patch by the setup's two bytes at 00 00 00 (the bank, 1
//     a preset and 40H a user patch, and the number; the SC-880's banks are its own, machine.patchBanks, and its
//     patches are listed and written on its PATCH tab), which the unit reads back as the patch last loaded; the
//     temporary patch is written into a user patch parameter by parameter (the system, the common, the EQ and the
//     EFX, and parts A01 and A02, as the unit's own WRITE stores them).
//   - The SC-88Pro's 64 User Effects: chosen as EFX type 40 pp, which lays the effect, and written from the EFX
//     block: its source type and its twenty parameters.
//   - Every model's bulk dumps, asked for and saved as the unit sends them; a file's data sets sent back as they
//     are, in order.

import { h, section, listSection, live, signal, watchSignal, watchStore } from './ui.js';
import { toAddr } from './map.js';
import { view } from './view.js';
import * as syx from './syx.js';
import { platform } from './platform.js';

const range = (n) => Array.from({ length: n }, (_, i) => i);
const pad = (n, w = 2) => String(n).padStart(w, '0');
const USER_EFX = 0x40;
// the setup's patch banks: a preset's and a user patch's
export const patchBanks = (ctx) => ctx.machine.patchBanks || { preset: 1, user: 0x40 };

const hasPatches = (ctx) => !!ctx.gs.setup && ctx.gs.has(ctx.gs.setup, 'Patch Bank');
const hasUserEfx = (ctx) => !!ctx.gs.userEfxTypes;
// the patches listed here, unless the machine has lists of its own (machine.libraryLists: groups of [label, page],
// the SC-880's performances and patches), which come first
const OWN = (ctx) => [...(hasPatches(ctx) && !ctx.machine.patchBanks ? ['Preset Patches', 'User Patches'] : []),
	...(hasUserEfx(ctx) ? ['User Effects'] : []), 'Files'];
const lists = (ctx) => ctx.machine.libraryLists || [];
const listOf = (ctx, s) => (lists(ctx).flatMap(([, ps]) => ps).find(([l]) => l === s) || [])[1];
const NAV = (ctx) => [...lists(ctx).flatMap(([, ps]) => ps.map(([l]) => l)), ...OWN(ctx)];
const sub = (ctx) => (NAV(ctx).includes(ctx.state.sub.LIBRARY) ? ctx.state.sub.LIBRARY : NAV(ctx)[0]);

// the selection on each list, kept while the page is drawn again
const chosen = { 'Preset Patches': 0, 'User Patches': 0, 'User Effects': 0 };

// ---------------------------------------------------------------- the patches

const userPatch = (ctx, k) => ctx.map.top(`User Patch (${pad(k + 1)})`);
const userCommon = (ctx, k) => ctx.map.child(userPatch(ctx, k), 'Common');
const NAME = range(16).map((i) => `Patch Name ${i + 1}`);
function userPatchName(ctx, k) {
	const S = ctx.store, at = userCommon(ctx, k);
	if (!S.leaf(at).seen)
		return '';
	return String.fromCharCode(...NAME.map((n) => S.get(at, n))).trimEnd();
}

// the presets' names: the unit's list, each entry its program and its name after the number ("001 RB STRAT"); kept
// by the editor once read
const presetKey = (ctx) => `sc-presets:${ctx.map.model}`;
let presetsReading = false;
export const presetNames = (ctx) => platform.storage.get(presetKey(ctx)) || null;
export const presetsBusy = () => presetsReading;
export async function readPresetNames(ctx) {
	if (presetsReading || !ctx.midi.connected())
		return;
	presetsReading = true;
	ctx.status('Reading the preset patches’ names…');
	const got = await ctx.midi.collect(toAddr([0x0c, 0x00, 0x05]), 0, { progress: (n) => ctx.status(`Reading the preset patches’ names: ${n * 6}…`) });
	presetsReading = false;
	const names = [];
	for (const d of got || []) {
		const set = ctx.midi.dataSet(d);
		if (!set)
			continue;
		for (let i = 0; i + 20 <= set.data.length; i += 20) {
			const e = set.data.slice(i, i + 20);
			names[e[2]] = String.fromCharCode(...e.slice(4)).replace(/^\d{3} /, '').trimEnd();
		}
	}
	if (names.length) {
		platform.storage.set(presetKey(ctx), range(128).map((k) => names[k] || ''));
		ctx.status(`${names.filter(Boolean).length} preset patch names read.`);
	} else
		ctx.status('The unit did not list its preset patches.');
	ctx.render(false);
}

// the sound last loaded, as the setup has it: [bank, number], or null for none since a reset
export function loaded(ctx) {
	const S = ctx.store, at = ctx.gs.setup;
	const bank = S.get(at, 'Patch Bank');
	return bank ? [bank, S.get(at, 'Patch Number')] : null;
}
const loadedPatch = (ctx) => {
	const L = loaded(ctx), B = patchBanks(ctx);
	return L && (L[0] === B.preset || L[0] === B.user) ? L : null;
};

// a sound into the temporary patch by the setup's bank and number; what is loaded said by `what`
export async function loadSound(ctx, bank, k, what) {
	const S = ctx.store, at = ctx.gs.setup;
	S.group(() => { S.set(at, 'Patch Bank', bank, false, true); S.set(at, 'Patch Number', k, false, true); });
	S.flush();
	ctx.loaded();
	ctx.status(`${what} loaded.`);
	ctx.reloadSoon(600);
}

async function loadPatch(ctx, bank, k) {
	if (ctx.dirty() && !(await platform.confirm('Drop the edits to the temporary patch and load another?')))
		return;
	loadSound(ctx, bank, k, `${bank === patchBanks(ctx).user ? `User patch U${pad(k + 1)}` : `Preset patch ${pad(k + 1, 3)}`} into the temporary patch`);
}

// What a user patch holds, from where in the temporary patch: each of its blocks from the blocks whose parameters it
// keeps under the same names
const patchSources = (G) => [['Common', [G.system, G.common, G.eq, G.efx]],
	['Part 1', [G.part(0), G.ctrl(0)]], ['Part 1 Controllers', [G.ctrl(0), G.ext(0)]],
	['Part 2', [G.part(1), G.ctrl(1)]], ['Part 2 Controllers', [G.ctrl(1), G.ext(1)]]];

async function writePatch(ctx, k) {
	const G = ctx.gs, S = ctx.store, M = ctx.map;
	if (!(await platform.confirm(`Write the temporary patch (its system, effects and parts A01 and A02) into user patch U${pad(k + 1)}?`)))
		return;
	const plan = patchSources(G);
	if (ctx.midi.connected())
		for (const src of new Set(plan.flatMap(([, s]) => s)))
			await S.read(src);
	S.group(() => {
		for (const [name, srcs] of plan) {
			const dst = M.child(userPatch(ctx, k), name);
			for (const q of M.block(dst.id).params) {
				const src = srcs.find((s) => M.has(s.id, q.name) && M.block(s.id).params.find((x) => x.name === q.name).size === q.size);
				if (src)
					S.set(dst, q.name, S.get(src, q.name), false, true);
			}
		}
	});
	S.flush();
	ctx.written();
	ctx.status(`The temporary patch written into U${pad(k + 1)}.`);
	ctx.reloadSoon(400);
}

// ---------------------------------------------------------------- the User Effects

const efxTypes = (ctx) => ctx.gs.userEfxTypes;
const userEfx = (ctx, k) => ctx.map.top(`User Effect (${pad(k + 1)})`);
const typeOf = (ctx, msb, lsb) => ((ctx.scEfx || {}).types || []).find((t) => t.msb === msb && t.lsb === lsb);
// a User Effect's source type, or null before it is read
export function userEfxSource(ctx, k) {
	const S = ctx.store, at = efxTypes(ctx);
	if (!at || !S.leaf(at).seen)
		return null;
	const msb = S.get(at, `User Effect ${pad(k + 1)} Type`), lsb = S.get(at, `User Effect ${pad(k + 1)} Type LSB`);
	return typeOf(ctx, msb, lsb) || { msb, lsb, name: `${msb}:${lsb}` };
}

function loadUserEfx(ctx, k) {
	const S = ctx.store, E = ctx.gs.efx;
	S.group(() => { S.set(E, 'EFX Type', USER_EFX, true, true); S.set(E, 'EFX Type LSB', k, true, true); });
	S.flush();
	ctx.status(`User Effect ${pad(k + 1)}x chosen as the insertion effect.`);
	ctx.reloadSoon(400);
}

// the EFX block into User Effect k: its type (a User Effect's own source where the EFX is one) and its parameters
async function writeUserEfx(ctx, k) {
	const S = ctx.store, E = ctx.gs.efx, T = efxTypes(ctx), U = userEfx(ctx, k);
	if (!(await platform.confirm(`Write the insertion effect into User Effect ${pad(k + 1)}?`)))
		return;
	if (ctx.midi.connected()) {
		await S.read(E);
		await S.read(T);
	}
	let msb = S.get(E, 'EFX Type'), lsb = S.get(E, 'EFX Type LSB');
	if (msb === USER_EFX) {
		const s = userEfxSource(ctx, lsb);
		[msb, lsb] = s ? [s.msb, s.lsb] : [msb, lsb];
	}
	if (!typeOf(ctx, msb, lsb)) {
		ctx.status('The insertion effect has no type to store.');
		return;
	}
	// the type is set a word an address (22 00 pp), though it reads a byte an address (22 00 2pp: the map's)
	ctx.midi.dt1(T.base + k, [msb, lsb]);
	S.apply(T.base + 2 * k, [msb, lsb], false);
	await platform.sleep(60);
	S.group(() => range(20).forEach((i) => S.set(U, `EFX Parameter ${i + 1}`, S.get(E, `EFX Parameter ${i + 1}`), false, true)));
	S.flush();
	ctx.status(`The insertion effect written into User Effect ${pad(k + 1)}.`);
	ctx.reloadSoon(400);
}

// ---------------------------------------------------------------- the lists

// a list of slots in the library's columns: a click selects, a double-click loads; the loaded one marked
function slots(ctx, list, count, num, name, isLoaded, load) {
	const picked = signal();
	const entry = (k) => h('div', { class: 'it' + (chosen[list] === k ? ' sel' : ''), key: k,
		onclick: () => { chosen[list] = k; picked.emit(); }, ondblclick: () => load(k) },
	h('span', { class: 'n' }, num(k)), h('span', {}, name(k) || '—'), h('span', { class: 'c' }, isLoaded(k) ? '◀' : ''), h('span'));
	return { picked, node: h('div', { class: 'lib', style: { gridTemplateRows: `repeat(${Math.ceil(count / 4)}, auto)` } },
		range(count).map((k) => live(watchSignal(picked), () => entry(k), { lazy: true }))) };
}

function presetPage(ctx) {
	const names = presetNames(ctx), L = loadedPatch(ctx);
	const s = slots(ctx, 'Preset Patches', 128, (k) => pad(k + 1, 3), (k) => (names ? names[k] : ''),
		(k) => !!L && L[0] === patchBanks(ctx).preset && L[1] === k, (k) => loadPatch(ctx, patchBanks(ctx).preset, k));
	return [listSection('PRESET PATCHES', '128, each a sound on parts A01 and A02 with its insertion effect', s.node),
		h('div', { class: 'grid' },
			h('button', { class: 'on', title: 'The selected patch into the temporary patch (double-click does the same); it resets parts A03 to A16 where the unit’s P.Load Init is on (its factory setting)',
				onclick: () => loadPatch(ctx, patchBanks(ctx).preset, chosen['Preset Patches']) }, 'LOAD'),
			h('button', { disabled: !ctx.midi.connected() || presetsReading, onclick: () => readPresetNames(ctx) }, names ? 'READ NAMES AGAIN' : 'READ NAMES'),
			h('span', { class: 'hint' }, names ? 'Names as the unit lists them, kept by the editor.' : 'The names are asked of the unit, once.'))];
}

function userPatchPage(ctx) {
	const S = ctx.store, L = loadedPatch(ctx), USER = patchBanks(ctx).user;
	const s = slots(ctx, 'User Patches', 16, (k) => `U${pad(k + 1)}`, (k) => userPatchName(ctx, k),
		(k) => !!L && L[0] === USER && L[1] === k, (k) => loadPatch(ctx, USER, k));
	const names = live(range(16).map((k) => watchStore(S, userCommon(ctx, k))), () => s.node);
	return [listSection('USER PATCHES', '16, each the temporary patch’s system, effects and parts A01 and A02', names),
		h('div', { class: 'grid' },
			h('button', { class: 'on', title: 'The selected patch into the temporary patch (double-click does the same)',
				onclick: () => loadPatch(ctx, USER, chosen['User Patches']) }, 'LOAD'),
			h('button', { class: 'warm', title: 'Store the temporary patch in the selected user patch',
				onclick: () => writePatch(ctx, chosen['User Patches']) }, 'WRITE'),
			h('button', { onclick: () => exportDump(ctx, DUMPS.userPatches) }, 'EXPORT ALL…')),
		h('div', { class: 'hint' }, 'A user patch keeps no drum setup, and parts A01 and A02’s channels as group A’s.')];
}

function userEfxPage(ctx) {
	const S = ctx.store, E = ctx.gs.efx;
	const cur = () => (S.get(E, 'EFX Type') === USER_EFX ? S.get(E, 'EFX Type LSB') : null);
	const s = slots(ctx, 'User Effects', 64, (k) => `${pad(k + 1)}x`, (k) => (userEfxSource(ctx, k) || {}).name, (k) => cur() === k, (k) => loadUserEfx(ctx, k));
	const list = live([watchStore(S, efxTypes(ctx)), watchStore(S, E)], () => s.node);
	const now = live(watchStore(S, E), () => {
		const msb = S.get(E, 'EFX Type'), lsb = S.get(E, 'EFX Type LSB');
		const t = msb === USER_EFX ? userEfxSource(ctx, lsb) : typeOf(ctx, msb, lsb);
		return h('span', { class: 'hint' }, `The insertion effect now: ${msb === USER_EFX ? `User Effect ${pad(lsb + 1)}x, ` : ''}${t ? t.name : `${msb}:${lsb}`}.`);
	});
	return [listSection('USER EFFECTS', '64, each an insertion effect’s type and parameters, named by its type', list),
		h('div', { class: 'grid' },
			h('button', { class: 'on', title: 'Choose the selected User Effect as the insertion effect (double-click does the same)',
				onclick: () => loadUserEfx(ctx, chosen['User Effects']) }, 'LOAD'),
			h('button', { class: 'warm', title: 'Store the insertion effect in the selected User Effect',
				onclick: () => writeUserEfx(ctx, chosen['User Effects']) }, 'WRITE'),
			h('button', { onclick: () => exportDump(ctx, DUMPS.userEfx) }, 'EXPORT ALL…'), now)];
}

// ---------------------------------------------------------------- the files

// The bulk dumps a unit sends, each a request (RQ1) whose size names what it holds: the SC-88 and later take the
// requests at 0C 00 00; the SC-55s give their system and patch as the packed block 48 00 00 for its size
const req = (size) => [[toAddr([0x0c, 0x00, 0x00]), toAddr(size)]];
const DUMPS = {
	all: { label: 'Everything', file: 'all', reqs: req([0, 0, 0]), what: 'the setup, both groups’ patches and drum setups, and the user memories' },
	patch: { label: 'The temporary patch', file: 'patch', reqs: req([0, 0, 1]), what: 'the setup, both groups’ patches and drum setups' },
	userInst: { label: 'User Instruments', file: 'user instruments', reqs: req([0, 1, 0]), what: 'banks 64 and 65', has: (ctx) => !!ctx.gs.userInst(0, 0) },
	userDrum: { label: 'User Drum Sets', file: 'user drum sets', reqs: req([0, 2, 0]), what: 'sets 65 and 66', has: (ctx) => !!ctx.gs.userDrum(0) },
	userEfx: { label: 'User Effects', file: 'user effects', reqs: req([0, 3, 0]), what: 'all 64', has: hasUserEfx },
	userPatches: { label: 'User Patches', file: 'user patches', reqs: req([0, 4, 0]), what: 'all 16', has: hasPatches },
};
const SC55_DUMP = { label: 'The temporary patch', file: 'patch', reqs: [[toAddr([0x48, 0x00, 0x00]), toAddr([0x00, 0x1d, 0x10])]], what: 'the system and the patch' };
const dumpsOf = (ctx) => (ctx.gs.setup ? Object.values(DUMPS).filter((d) => !d.has || d.has(ctx)) : [SC55_DUMP]);

let dumping = false;
async function exportDump(ctx, d) {
	if (!ctx.midi.connected()) {
		ctx.status('No unit to ask: choose the MIDI ports first.');
		return;
	}
	if (dumping)
		return;
	dumping = true;
	const all = [];
	for (const [addr, size] of d.reqs) {
		const got = await ctx.midi.collect(addr, size, { progress: (n) => ctx.status(`Receiving ${d.label.toLowerCase()}: ${all.length + n} messages…`) });
		all.push(...(got || []));
	}
	dumping = false;
	// whole messages only: each with its end and a checksum that adds up
	const whole = all.filter((m) => m[m.length - 1] === 0xf7 && syx.parse(m, ctx.map.addrBytes).some((x) => x.ok));
	if (!whole.length) {
		ctx.status(`The unit sent no ${d.label.toLowerCase()}.`);
		return;
	}
	const bytes = new Uint8Array(whole.reduce((a, m) => a + m.length, 0));
	let o = 0;
	for (const m of whole) { bytes.set(m, o); o += m.length; }
	platform.saveFile(`${ctx.map.model} ${d.file}.syx`.replace(/[^\w.-]+/g, '_'), bytes);
	const bad = all.length - whole.length;
	ctx.status(`${d.label}: ${whole.length} messages, ${bytes.length} bytes${bad ? `; ${bad} broken in transit, left out` : ''}.`);
}

// what a file's GS data sets reach, by their first address byte
const AREAS = [[0x08, 'the setup (packed)'], [0x28, 'User Instruments (packed)'], [0x29, 'User Drum Sets (packed)'],
	[0x2a, 'User Effects (packed)'], [0x2b, 'User Patches (packed)'], [0x48, 'group A’s patch (packed)'], [0x49, 'group A’s drum setups (packed)'],
	[0x58, 'group B’s patch (packed)'], [0x59, 'group B’s drum setups (packed)'], [0x00, 'the setup'], [0x20, 'User Instruments'],
	[0x21, 'User Drum Sets'], [0x22, 'User Effects'], [0x23, 'User Patches'], [0x40, 'group A’s patch'], [0x41, 'group A’s drum setups'],
	[0x50, 'group B’s patch'], [0x51, 'group B’s drum setups']];
const areaOf = (hi) => (AREAS.find(([a]) => a === hi) || [0, null])[1] || (hi >= 0x24 && hi <= 0x27 ? 'User Patches' : `address ${hi.toString(16).toUpperCase().padStart(2, '0')}H`);

async function importDump(ctx) {
	const f = await platform.openFile('.syx,.mid,.smf');
	if (!f)
		return;
	const msgs = syx.parse(f.bytes, ctx.map.addrBytes).filter((m) => m.model.length === ctx.map.modelId.length && m.model.every((b, i) => b === ctx.map.modelId[i]));
	if (!msgs.length) {
		ctx.status(`${f.name}: no GS data sets in it.`);
		return;
	}
	const bad = msgs.filter((m) => !m.ok).length;
	const counts = new Map();
	for (const m of msgs) {
		const a = areaOf(Math.floor(m.addr / 128 / 128));
		counts.set(a, (counts.get(a) || 0) + 1);
	}
	const send = async () => {
		let n = 0;
		for (const m of msgs) {
			ctx.midi.dt1(m.addr, m.data);
			ctx.store.apply(m.addr, m.data, true);
			if (++n % 8 === 0)
				ctx.status(`Sending ${f.name}: ${n}/${msgs.length}…`);
			// a message's time on the wire (31250 baud: 0.32 ms a byte), and a little over
			await platform.sleep(Math.ceil((m.data.length + 12) * 0.32) + 10);
		}
		ctx.loaded();
		ctx.status(`${f.name}: ${msgs.length} data sets sent${bad ? `, ${bad} of them with a bad checksum` : ''}.`);
		ctx.reloadSoon(600);
	};
	const d = view.dialog(() => [h('h3', {}, f.name),
		h('p', { class: 'hint' }, `${msgs.length} GS data sets${bad ? `, ${bad} with a bad checksum` : ''}, sent to the unit as they are, in order. They reach:`),
		h('table', {}, [...counts].map(([a, n]) => h('tr', {}, h('td', {}, a), h('td', { class: 'hint' }, `${n}`)))),
		h('div', { class: 'grid', style: { marginTop: '12px' } },
			h('button', { onclick: () => d.close() }, 'Cancel'),
			h('button', { class: 'on', onclick: () => { d.close(); send(); } }, 'Send'))]);
}

function filesPage(ctx) {
	const off = !ctx.midi.connected();
	const row = { class: 'grid', style: { alignItems: 'center', marginBottom: '6px' } };
	return [section('EXPORT', 'bulk dumps, as the unit sends them', h('div', {}, dumpsOf(ctx).map((d) => h('div', row,
		h('button', { style: { minWidth: '200px' }, disabled: off, onclick: () => exportDump(ctx, d) }, `${d.label}…`),
		h('span', { class: 'hint' }, d.what))))),
	section('IMPORT', '.syx or .mid', h('div', row,
		h('button', { disabled: off, onclick: () => importDump(ctx) }, 'IMPORT…'),
		h('span', { class: 'hint' }, 'A file’s data sets for this model are sent to the unit as they are, in order, at a pace it keeps up with.')))];
}

// ---------------------------------------------------------------- the page

const PAGES = { 'Preset Patches': presetPage, 'User Patches': userPatchPage, 'User Effects': userEfxPage, Files: filesPage };

function reads(ctx) {
	const G = ctx.gs, s = sub(ctx);
	if (listOf(ctx, s))
		return listOf(ctx, s).reads(ctx);
	if (s === 'Preset Patches') {
		if (!presetNames(ctx))
			platform.timer(() => readPresetNames(ctx), 50);
		return [{ at: G.setup, only: ['Patch Bank', 'Patch Number'] }];
	}
	if (s === 'User Patches')
		return [{ at: G.setup, only: ['Patch Bank', 'Patch Number'] }, ...range(16).map((k) => ({ at: userCommon(ctx, k), only: NAME }))];
	if (s === 'User Effects')
		return [efxTypes(ctx), { at: G.efx, only: ['EFX Type', 'EFX Type LSB'] }];
	return [];
}

export const scLibraryPage = {
	navOf: (ctx) => [...lists(ctx).map(([g, ps]) => [g, ps.map(([l]) => l)]), ['LIBRARY', OWN(ctx)]],
	build: (ctx) => (listOf(ctx, sub(ctx)) ? listOf(ctx, sub(ctx)).build(ctx) : PAGES[sub(ctx)](ctx)),
	reads,
	title: (ctx) => sub(ctx),
	where: () => 'The unit’s memories and files',
};
