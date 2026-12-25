// A Sound Canvas's library: its sounds as the sound browser lists them (soundbrowser.js), by kind.
//   - SETUPS: what the unit plays, every part and the effects, which the units keep in no memory: "The setup now" (the
//     unit's own bulk dump of its setup, both groups' patches and drum setups) and the setups of system exclusive files.
//     A file's setups are its runs of setup Data Sets (fileSetups).
//   - INSTRUMENTS and DRUM SETS: each map's tones and drum sets (maps/names/<model>.json), the model's own first, and
//     the User Instruments (variations 64 and 65 of the model's own map, each a source tone with offsets of its own)
//     and User Drum Sets (65 and on), which are slots.
//   - PATCHES (the SC-88Pro, the SC-880) and PERFORMANCES (the SC-880): the presets and the user memories, loaded
//     into the temporary patch (or area) by the setup's two bytes at 00 00 00 and read back so; the SC-880's user
//     memories are its own under model ID 45H (ctx.user).  WRITE stores the temporary patch in a user memory
//     parameter by parameter, as the unit's own WRITE does.
//   - The SC-88Pro's 64 User Effects, a page of LIBRARY's own (scUserEffects).
// Files are the library's (libfiles.js), read here: a setup sent whole, a User Instrument or User Drum Set or user
// memory sent to a slot; what the unit sends of itself asked for by its bulk dump requests.

import { h, listSection, live, signal, watchSignal, watchStore } from '../../ui.js';
import { toAddr } from '../../map.js';
import { view } from '../../view.js';
import * as syx from '../../syx.js';
import { platform } from '../../platform.js';
import { unitTells, unitParam } from '../../direct.js';
import { isReset } from '../../midi.js';
import { singular } from '../../unit.js';
import { gmGroups } from '../../banks.js';
import { partMap, userInstName, userSource, toneName, rhythmOf, drumMapOf, keepPart, MONITOR, monitorAnswers } from '../../gs.js';
import { slotIn, readSlots, forgetUser, banksOf, isKit } from '../../library.js';
import { copyToSlots, picksOf, soundPicker } from '../../soundbrowser.js';
import {
	listedFiles, fileOf, contentsText, rewrite, writeBytes, dt1, folderPick, syxName, today, freePath, folders, newFileDialog, restorePicker,
	removeFromFile, usedFile,
} from '../../libfiles.js';

const range = (n) => Array.from({ length: n }, (_, i) => i);
const pad = (n, w = 2) => String(n).padStart(w, '0');
const pad3 = (n) => pad(n, 3);
const plural = (n, kind) => `${n} ${n === 1 ? singular(kind) : kind.toLowerCase()}`;
const GS_ID = [0x42];

// ---------------------------------------------------------------- the maps

// the maps the model's names have (the SC-55's one to the SC-8850's four), the last its own
export const mapCount = (ctx) => (ctx.nameFile ? Object.keys(ctx.nameFile.maps).length : 1);
export function mapName(ctx, m) {
	return m === mapCount(ctx) ? ctx.machine.title : ['SC-55', 'SC-88', 'SC-88Pro', 'SC-8850'][m - 1] || `Map ${m}`;
}
const named = (ctx, m) => ctx.nameFile && ctx.nameFile.maps[String(m)];
// a map's tones by program, then variation; its drum sets by program (sorted once)
const sorted = new WeakMap();
function tonesOf(ctx, m) {
	const own = named(ctx, m);
	if (!own)
		return [];
	if (!sorted.has(own))
		sorted.set(own, { tones: [...own.tones].sort((a, b) => a[1] - b[1] || a[0] - b[0]), drums: [...own.drums].sort((a, b) => a[0] - b[0]) });
	return sorted.get(own).tones;
}
const drumsOf = (ctx, m) => (tonesOf(ctx, m), named(ctx, m) ? sorted.get(named(ctx, m)).drums : []);
// a tone's General MIDI group, by its program, as the browser numbers categories (0 none)
const groupOf = (pc) => (pc >> 3) + 1;

// ---------------------------------------------------------------- the banks

const SRC = { INST: { id: 'INST', label: 'Instruments' }, UINST: { id: 'UINST', label: 'User instruments' },
	DRUM: { id: 'DRUM', label: 'Drum sets' }, NOW: { id: 'NOW', label: 'The setup now' } };

// the User Instruments' bank b (64 or 65), read by their sources, a row of the map a request
function userInstBank(ctx, b) {
	const G = ctx.gs, own = mapCount(ctx), id = `UI${64 + b}`;
	const source = (k) => userSource(G, G.userInst(b, k));
	return { id, label: `User ${64 + b}`, src: SRC.UINST, user: true, count: 128, map: own, inst: b,
		sel: (k) => [64 + b, own, k], name: (k) => (source(k) ? userInstName(ctx, G, b, k) : ''), entry: (k) => G.userInst(b, k),
		tag: (k) => `${pad3(k + 1)}/${64 + b}`, slot: (k) => `${pad3(k + 1)}/${64 + b}`, category: (k) => (source(k) ? groupOf(source(k).pc) : 0), area: (k) => G.userInst(b, k),
		async readNames(c, alive, progress) {
			const read = readSlots('INSTRUMENTS', id);
			if (read.size >= 128)
				return true;
			range(128).forEach((k) => G.store.leaf(G.userInst(b, k)));
			for (const q of G.map.block(G.userInst(0, 0).id).params.filter((x) => x.name.startsWith('Source Tone'))) {
				if (!alive())
					return false;
				if (!(await G.store.readRange(G.userInst(b, 0).base + q.offset, 128, alive)))
					return true;
			}
			range(128).forEach((k) => read.add(k));
			if (progress)
				progress();
			return true;
		} };
}
// the User Drum Sets (65 and on; the SC-880's sixteen User Rhythm Sets in its own memory)
function userDrumBank(ctx) {
	const G = ctx.gs, own = mapCount(ctx), D = (k) => G.userDrum(k), S = (D(0) && D(0).store) || G.store;
	return { id: 'UDRUM', label: `User ${ctx.machine.words && ctx.machine.words['User Drum Set'] ? 'rhythm sets' : 'drum sets'}`, user: true, count: G.userDrums,
		map: own, store: S, sel: (k) => [0, own, 64 + k], tag: (k) => pad3(65 + k), entry: (k) => D(k).name,
		name: (k) => (S.leaf(D(k).name).seen ? S.name(D(k).name, 12) || `USER ${65 + k}` : ''), area: (k) => D(k).at,
		async readNames(c, alive, progress) {
			const read = readSlots('DRUM SETS', 'UDRUM');
			for (let k = 0; k < G.userDrums; k++) {
				if (read.has(k))
					continue;
				if (!alive())
					return false;
				if (await S.read(D(k).name))
					read.add(k);
				if (progress)
					progress();
			}
			return true;
		} };
}
function instBanks(ctx) {
	const out = [];
	for (let m = mapCount(ctx); m >= 1; m--) {
		const t = tonesOf(ctx, m);
		const tag = (k) => `${pad3(t[k][1] + 1)}/${pad3(t[k][0])}`;
		out.push({ id: `MAP${m}`, label: `${mapName(ctx, m)} map`, src: SRC.INST, map: m, count: t.length, names: () => t.map((x) => x[2]),
			sel: (k) => [t[k][0], m, t[k][1]], tag, slot: tag, category: (k) => groupOf(t[k][1]) });
	}
	const G = ctx.gs;
	if (G && G.userInst && G.userInst(0, 0))
		out.push(userInstBank(ctx, 0), userInstBank(ctx, 1));
	return out;
}
function drumBanks(ctx) {
	const out = [];
	for (let m = mapCount(ctx); m >= 1; m--) {
		const d = drumsOf(ctx, m);
		out.push({ id: `DMAP${m}`, label: `${mapName(ctx, m)} map`, src: SRC.DRUM, map: m, count: d.length, names: () => d.map((x) => x[1]),
			sel: (k) => [0, m, d[k][0]], tag: (k) => pad3(d[k][0] + 1), slot: (k) => pad3(d[k][0] + 1) });
	}
	const G = ctx.gs;
	if (G && G.userDrum && G.userDrum(0))
		out.push(userDrumBank(ctx));
	return out;
}
// the ROM's banks of a kind alone (a User Instrument's or a User Drum Set note's source)
export const romBanks = (ctx, kind) => (kind === 'INSTRUMENTS' ? instBanks(ctx) : drumBanks(ctx)).filter((b) => !b.user);

// ---------------------------------------------------------------- the patches and performances

// the setup's patch banks (a preset's and a user patch's) and the sound last loaded, [bank, number], or null since a
// reset
export const patchBanks = (ctx) => ctx.machine.patchBanks || { preset: 1, user: 0x40 };
export function loaded(ctx) {
	const S = ctx.store, at = ctx.gs.setup;
	const bank = S.get(at, 'Patch Bank');
	return bank ? [bank, S.get(at, 'Patch Number')] : null;
}
const hasPatches = (ctx) => !!ctx.gs && !!ctx.gs.setup && ctx.gs.has(ctx.gs.setup, 'Patch Bank');

// a sound into the temporary patch by the setup's bank and number; what is loaded said by `what`
export async function loadSound(ctx, bank, k, what) {
	const S = ctx.store, at = ctx.gs.setup;
	S.group(() => { S.set(at, 'Patch Bank', bank, false, true); S.set(at, 'Patch Number', k, false, true); });
	S.flush();
	ctx.loaded();
	ctx.status(`${what} loaded.`);
	ctx.reloadSoon(600);
}

// the presets' names: the unit's list, each entry its program and its name after the number ("001 RB STRAT"); kept
// by the editor once read
const presetKey = (ctx) => `sc-presets:${ctx.map.model}`;
let presetsReading = false;
export const presetNames = (ctx) => platform.storage.get(presetKey(ctx)) || null;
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

// The kinds a unit keeps in memories of its own, each: its banks' bytes, how many, the user memories' map and store
// (the SC-880's under model ID 45H), a memory's top block and the block of it that holds the name, the name's
// parameters (none: the block's first sixteen bytes), the temporary area's blocks a memory takes (each [the memory's
// block, the temporary area's blocks with the same parameters]), the blank preset before the first (the SC-880's
// P-000), and what it holds in a few words.
const SC880_BLANK = 'SC-880';
const NAME16 = range(16).map((i) => `Patch Name ${i + 1}`);
// (the system is one for both groups: group B's is taken from it, as its address answers nothing)
const commonOf = (G, g, x = '') => [['System', G.system, true], ['Common', G.common], ['EQ', G.eq], ['EFX', G.efx]]
	.map(([n, at, one]) => [`${n}${x}`, [g && !one ? G.atGroup(at, 1) : at]]);
const partsOf = (G, g, n, x = '') => range(n).flatMap((k) => {
	const p = g * 16 + k;
	return [[`Part ${x}${k + 1}`, [G.part(p)]], [`Part ${x}${k + 1} Controllers`, [G.ctrl(p)]], [`Part ${x}${k + 1} Extension`, [G.ext(p)]]];
});
export function memoryOf(ctx, kind) {
	const M = ctx.machine;
	if (kind === 'PERFORMANCES' && M.perfBanks)
		return { kind, banks: [M.perfBanks.preset, M.perfBanks.user], count: 8, blank: true, map: ctx.user.map, store: ctx.user.store,
			top: (k) => `User Performance (${k + 1})`, common: 'Common A', presets: () => M.presetPerformances, holds: 'its system, both groups’ effects and all 32 parts',
			sources: (G) => [['System', [G.setup]], ...commonOf(G, 0, ' A'), ...commonOf(G, 1, ' B'), ...partsOf(G, 0, 16, 'A'), ...partsOf(G, 1, 16, 'B')] };
	if (kind === 'PATCHES' && M.patchBanks)
		return { kind, banks: [M.patchBanks.preset, M.patchBanks.user], count: 128, blank: true, map: ctx.user.map, store: ctx.user.store,
			top: (k) => `User Patch (${pad3(k + 1)})`, common: 'Common', presets: () => presetNames(ctx), holds: 'its system, effects and parts A01 to A06',
			sources: (G) => [...commonOf(G, 0), ...partsOf(G, 0, 6)] };
	if (kind === 'PATCHES' && hasPatches(ctx))
		return { kind, banks: [1, 0x40], count: 16, presetCount: 128, blank: false, map: ctx.map, store: ctx.store, names: NAME16,
			top: (k) => `User Patch (${pad(k + 1)})`, common: 'Common', presets: () => presetNames(ctx), holds: 'its system, effects and parts A01 and A02',
			sources: (G) => [['Common', [G.system, G.common, G.eq, G.efx]], ['Part 1', [G.part(0), G.ctrl(0)]], ['Part 1 Controllers', [G.ctrl(0), G.ext(0)]],
				['Part 2', [G.part(1), G.ctrl(1)]], ['Part 2 Controllers', [G.ctrl(1), G.ext(1)]]] };
	return null;
}
const memTop = (P, k) => P.map.top(P.top(k));
const memCommon = (P, k) => P.map.child(memTop(P, k), P.common);
function memName(P, k) {
	const S = P.store, at = memCommon(P, k);
	if (!S.leaf(at).seen)
		return '';
	return P.names ? String.fromCharCode(...P.names.map((n) => S.get(at, n))).trimEnd() : S.name(at, 16);
}
function memoryBanks(ctx, kind) {
	const P = memoryOf(ctx, kind);
	if (!P)
		return [];
	const off = P.blank ? 1 : 0;
	const presets = P.presetCount || P.count;
	const preset = { id: 'PRESET', label: 'Preset', count: presets + off, memory: P,
		names: () => [...(P.blank ? [SC880_BLANK] : []), ...range(presets).map((k) => (P.presets() || [])[k] || '')],
		num: (k) => k + 1 - off, sel: (k) => [P.banks[0], 0, k - off], slot: (k) => memNumber(0, k - off) };
	const user = { id: 'USER', label: 'User', user: true, count: P.count, memory: P, store: P.store,
		sel: (k) => [P.banks[1], 0, k], slot: (k) => memNumber(1, k), name: (k) => memName(P, k), entry: (k) => memCommon(P, k),
		async readNames(c, alive, progress) {
			const read = readSlots(kind, 'USER');
			for (let k = 0; k < P.count; k++) {
				if (read.has(k))
					continue;
				if (!alive())
					return false;
				const ok = P.names ? await P.store.read(memCommon(P, k), null, P.names, alive) : await P.store.read(memCommon(P, k), 16, null, alive);
				if (ok)
					read.add(k);
				if (progress && k % 8 === 7)
					progress();
			}
			return true;
		} };
	return [preset, user];
}

// What the setup's bank says was loaded, and so the SC-880's mode: a load by its two bytes reads back 50H, 51H, 60H
// or 61H, but the PATCH key reads back the SC-88Pro's banks, 01H a preset patch and 40H a user one.  The blank preset
// reads back 00 00, as a GS reset leaves it in either mode: it is taken for the blank one of the mode the emulator
// reads from RAM, or else of the tab shown, where blank is asked for.  { kind, g (0 preset, 1 user), k (-1 the blank) }
const SC880_BANKS = { 0x50: ['PATCHES', 0], 0x01: ['PATCHES', 0], 0x51: ['PATCHES', 1], 0x40: ['PATCHES', 1], 0x60: ['PERFORMANCES', 0], 0x61: ['PERFORMANCES', 1] };
const KIND_OF_MODE = { patch: 'PATCHES', performance: 'PERFORMANCES' };
export const ramKind = () => (unitTells() ? KIND_OF_MODE[unitParam('play-mode')] || null : null);
export function current(ctx, blank = false) {
	const L = loaded(ctx);
	if (!ctx.machine.perfBanks) {
		const B = patchBanks(ctx);
		return L && (L[0] === B.preset || L[0] === B.user) ? { kind: 'PATCHES', g: L[0] === B.user ? 1 : 0, k: L[1] } : null;
	}
	const b = L && SC880_BANKS[L[0]];
	if (b)
		return { kind: b[0], g: b[1], k: L[1] };
	const S = ctx.store, at = ctx.gs.setup, kind = blank && (ramKind() || { PATCH: 'PATCHES', PERFORMANCE: 'PERFORMANCES' }[ctx.state.mode]);
	return kind && S.leaf(at).seen && !S.get(at, 'Patch Bank') && !S.get(at, 'Patch Number') ? { kind, g: 0, k: -1 } : null;
}
// each kind's sound last seen loaded ([preset or user, number]), which the SC-880's tab loads again when the unit is in
// the other mode: until one is seen, the ones the unit starts on (U-001 and P-1)
export const lastLoaded = { PATCHES: [1, 0], PERFORMANCES: [0, 0] };
const memNumber = (g, k) => `${g ? 'U' : 'P'}-${pad3(k + 1)}`;
// a memory's sound into the temporary area; the SC-880's blank one by 00 00 once the unit is in its kind's mode, put
// there by the kind's first preset where it is not (or where the editor cannot tell)
export async function sendMemory(ctx, kind, g, k) {
	const P = memoryOf(ctx, kind), what = `${kind === 'PATCHES' ? 'Patch' : 'Performance'} ${memNumber(g, k)}`;
	lastLoaded[kind] = [g, k];
	if (k >= 0)
		return loadSound(ctx, P.banks[g], k, what);
	const c = current(ctx);
	if ((ramKind() || (c && c.kind)) !== kind) {
		await loadSound(ctx, P.banks[0], 0, what);
		await platform.sleep(300);
	}
	await loadSound(ctx, 0, 0, what);
}

// the temporary area into user memory k, block by block: each block read from the unit, its parameters set by name in
// the memory's, sent, and its time on the wire waited out (31250 baud: 0.32 ms a byte, a message's own bytes for
// every 32 of data, and a little over).  What the unit only takes (a MODE SET) is read around and not written.  False
// where it is not connected or a read went unanswered (said in the status line)
let writing = false;
// a block's parameters that the unit answers for: all but its mode sets, which it takes and does not send
const RECEIVED_ONLY = /Mode Set$/;
const answered = (G, at) => G.map.block(at.id).params.map((q) => q.name).filter((n) => !RECEIVED_ONLY.test(n));
// a block the unit answers no request for: group B's common, EQ and EFX on a unit of two groups (an SC-880 answers
// for them at no address)
const unanswered = (G, at) => G.groups > 1 && [G.common, G.eq, G.efx].some((x) => x && G.atGroup(x, 1).base === at.base);
export async function writeMemory(ctx, kind, k) {
	if (writing)
		return false;
	writing = true;
	try {
		const P = memoryOf(ctx, kind), S = ctx.store, U = P.store, M = P.map, G = ctx.gs, top = memTop(P, k);
		const plan = P.sources(G).map(([n, srcs]) => [n, srcs.filter(Boolean)]).filter(([, srcs]) => srcs.length);
		const what = `user ${singular(kind)} ${memNumber(1, k)}`;
		for (const [i, [name, srcs]] of plan.entries()) {
			ctx.status(`Writing ${what}: ${name} (${i + 1}/${plan.length})…`);
			if (!ctx.midi.connected())
				return false;
			// (a block the unit answers for nowhere is left as the memory has it)
			const read = [];
			for (const src of srcs)
				if (await S.read(src, null, answered(G, src)))
					read.push(src);
				else if (!unanswered(G, src)) {
					ctx.status(`The unit did not answer: ${what} not written past ${name}.`);
					return false;
				}
			const dst = M.child(top, name);
			let bytes = 0;
			U.group(() => {
				for (const q of M.block(dst.id).params) {
					const src = !RECEIVED_ONLY.test(q.name) && read.find((s) => G.has(s, q.name) && G.map.param(s.id, q.name).size === q.size);
					if (src) {
						U.set(dst, q.name, S.get(src, q.name), false, true);
						bytes += q.size;
					}
				}
			});
			U.flush();
			await platform.sleep(Math.ceil((bytes + 14 * Math.ceil(bytes / 32)) * 0.32) + 20);
		}
		readSlots(kind, 'USER').delete(k);
		await U.read(memCommon(P, k), P.names ? null : 16, P.names || null);
		readSlots(kind, 'USER').add(k);
		return true;
	} finally {
		writing = false;
	}
}

// ---------------------------------------------------------------- the family's ways (family.js)

const KIT_KINDS = ['INSTRUMENTS', 'DRUM SETS'];
const isPartKind = (kind) => KIT_KINDS.includes(kind);
const findSel = (bs, want) => {
	for (const b of bs) {
		if (b.fav)
			continue;
		for (let k = 0; k < b.count; k++) {
			const s = b.sel(k);
			if (s && s[0] === want[0] && s[1] === want[1] && s[2] === want[2])
				return { bank: b, k };
		}
	}
	return null;
};
const partOf = (ctx, part) => Math.min(part ?? ctx.state.gsPart ?? 0, ctx.gs.parts - 1);

export const scWays = {
	// the library's kinds a part chooses from
	partKinds: (ctx, part) => (part == null ? [] : KIT_KINDS),
	// a part's sound chosen on LIBRARY goes to the part being edited
	partFor: (ctx, kind) => (isPartKind(kind) ? partOf(ctx, null) : null),
	pickerOpensBank: true,
	async prepareRead() {},
	restoreAfterScan() {},
	userSel: () => () => null,
	// Put back in a part's picker: the part's own bytes as they were (gs.js keepPart)
	keepPart: (ctx, part) => keepPart(ctx, ctx.gs, partOf(ctx, part)),
	categoryNames: (ctx, kind) => ({ ...(kind === 'INSTRUMENTS' ? gmGroups : { abbr: [], full: [] }), words: ['MAP', 'GROUP'] }),
	banks(ctx, kind) {
		if (kind === 'INSTRUMENTS')
			return instBanks(ctx);
		if (kind === 'DRUM SETS')
			return drumBanks(ctx);
		if (kind === 'SETUPS')
			// (named as the unit's temporary patch is, as its name arrives)
			return [{ id: 'NOW', label: SRC.NOW.label, src: SRC.NOW, count: 1, now: true, user: true, name: () => setupNowName(ctx), entry: () => ctx.gs.common,
				sel: () => null, num: () => 'NOW', slot: () => '' }];
		return memoryBanks(ctx, kind);
	},
	// what a part plays (a tone part an instrument, a drum part a drum set; a variation the map lacks by its capital
	// tone), and the patch or performance last loaded
	currentSound(ctx, kind, part, bs) {
		const G = ctx.gs;
		if (isPartKind(kind)) {
			const p = partOf(ctx, part), at = G.part(p), S = G.store, rhythm = rhythmOf(G, p) !== 0;
			if (rhythm !== (kind === 'DRUM SETS'))
				return null;
			const m = partMap(ctx, G, p), msb = S.get(at, 'Tone Number CC#00 Value'), pc = S.get(at, 'Tone Number PC Value');
			return rhythm ? findSel(bs, [0, m, pc]) : findSel(bs, [msb, m, pc]) || findSel(bs, [0, m, pc]);
		}
		const P = memoryOf(ctx, kind), c = P ? current(ctx, true) : null;
		return c && c.kind === kind ? findSel(bs, [P.banks[c.g], 0, c.k]) : null;
	},
	// a part's sound by its own parameters (a program change would choose for every part on its channel): its map, a
	// tone part or a drum part (a drum part keeping its map), the tone number; a memory loaded by the setup's bytes
	choose(ctx, kind, [msb, lsb, pc], part) {
		if (isPartKind(kind)) {
			const G = ctx.gs, S = G.store, p = partOf(ctx, part), at = G.part(p), ext = G.ext(p);
			const kit = kind === 'DRUM SETS', rhythm = rhythmOf(G, p);
			const tone = () => {
				S.group(() => {
					if (G.has(ext, 'Tone Map Number') && partMap(ctx, G, p) !== lsb)
						S.set(ext, 'Tone Map Number', lsb, true, true);
					S.set(at, 'Tone Number CC#00 Value', msb, true, true);
					S.set(at, 'Tone Number PC Value', pc, true, true);
				});
				S.flush();
			};
			// (a part made a drum part or a tone part takes its first sound with it: the sound chosen a moment after)
			if (kit !== !!rhythm) {
				S.set(at, 'Use for Rhythm Part', kit ? drumMapOf(G, p) : 0, true, true);
				S.flush();
				platform.timer(tone, 150);
			} else
				tone();
			return undefined;
		}
		const P = memoryOf(ctx, kind);
		if (P)
			sendMemory(ctx, kind, P.banks.indexOf(msb), pc);
		return undefined;
	},
};

// the name of what the unit plays: the temporary patch's, as its common keeps it
const setupNowName = (ctx) => {
	const n = ctx.gs ? ctx.store.name(ctx.gs.common, 16) : '';
	return n && n !== 'INIT' ? `The setup now: ${n}` : 'The setup now';
};

// ---------------------------------------------------------------- the unit's bulk dumps

// The bulk dumps a unit sends, each a request (RQ1) whose size names what it holds: the SC-88 and later take the
// requests at 0C 00 00; the SC-55s give their system and patch as the packed block 48 00 00 for its size
const req = (size) => [toAddr([0x0c, 0x00, 0x00]), toAddr(size)];
const DUMPS = {
	all: { label: 'Everything', req: req([0, 0, 0]) },
	patch: { label: 'The setup now', req: req([0, 0, 1]) },
	userEfx: { label: 'The user effects', req: req([0, 3, 0]) },
};
const SC55_DUMP = { label: 'The setup now', req: [toAddr([0x48, 0x00, 0x00]), toAddr([0x00, 0x1d, 0x10])] };
const dumpOf = (ctx, id) => (ctx.gs.setup ? DUMPS[id] : id === 'userEfx' ? null : SC55_DUMP);

// a bulk dump as the unit sends it, whole messages only (each with its end and a checksum that adds up); null where
// the unit sent none
let dumping = false;
async function takeDump(ctx, d) {
	if (!ctx.midi.connected() || dumping)
		return null;
	dumping = true;
	let got;
	try {
		got = await ctx.midi.collect(d.req[0], d.req[1], { progress: (n) => ctx.status(`Receiving ${d.label.toLowerCase()}: ${n} messages…`) });
	} finally {
		dumping = false;
	}
	const whole = (got || []).filter((m) => m[m.length - 1] === 0xf7 && syx.parse(m, ctx.map.addrBytes).some((x) => x.ok));
	if (!whole.length)
		return null;
	const bytes = new Uint8Array(whole.reduce((a, m) => a + m.length, 0));
	let o = 0;
	for (const m of whole) { bytes.set(m, o); o += m.length; }
	return bytes;
}
export const setupNow = (ctx) => takeDump(ctx, dumpOf(ctx, 'patch'));

// a user memory's areas as Data Sets read from the unit (the SC-880's under model ID 45H), or null where it did not
// answer
async function readMemoryOut(ctx, P, ks) {
	const out = [];
	for (const k of ks)
		for (const l of P.map.leaves(memTop(P, k))) {
			if (ctx.midi.connected() && !(await P.store.read(l)))
				return null;
			out.push(...dt1(ctx.midi.device, P.map.modelId, l.base, [...P.store.leaf(l).bytes], P.map.addrBytes));
		}
	return out;
}
// User Instruments as Data Sets a parameter a message (they lie a row of the map apart), read first
async function readInstOut(ctx, list) {
	const G = ctx.gs, S = G.store, params = G.map.block(G.userInst(0, 0).id).params, out = [];
	for (const [b, k] of list) {
		const at = G.userInst(b, k);
		if (ctx.midi.connected() && !(await S.read(at)))
			return null;
		for (const q of params)
			out.push(...dt1(ctx.midi.device, GS_ID, at.base + q.offset, [S.get(at, q.name)], 3));
	}
	return out;
}
// User Drum Sets as Data Sets: the name, and each parameter's row of every note
async function readDrumOut(ctx, ds) {
	const G = ctx.gs, out = [];
	for (const d of ds) {
		const D = G.userDrum(d), S = D.store || G.store, M = S.map;
		const rows = M.block(D.note(0).id).params;
		if (ctx.midi.connected()) {
			range(128).forEach((k) => S.leaf(D.note(k)));
			if (!(await S.read(D.name)))
				return null;
			for (const q of rows)
				if (!(await S.readRange(D.at.base + q.offset, 128)))
					return null;
		}
		out.push(...dt1(ctx.midi.device, M.modelId, D.name.base, [...S.leaf(D.name).bytes], M.addrBytes));
		for (const q of rows)
			out.push(...dt1(ctx.midi.device, M.modelId, D.at.base + q.offset, range(128).map((k) => S.get(D.note(k), q.name)), M.addrBytes));
	}
	return out;
}

// ---------------------------------------------------------------- files

// The setups of a file: its runs of the model's Data Sets to the setup (00), the parts and the system (40, 50), the
// drum setups (41, 51) and the packed bulk dump of them (08, 48, 49, 58, 59).  A reset (GS Reset, System Mode Set, GM
// System On), a Data Set at an address the run holds already, or one packed after unpacked ones or the other way,
// starts another once the run holds something; a Data Set to a user memory ends it; a run of resets alone is none.
// (So setups added one after another stay apart: a bulk dump's blocks come again at the same addresses, and two
// setups of a song set the same parts.)
const SETUP_HI = new Set([0x00, 0x08, 0x40, 0x41, 0x48, 0x49, 0x50, 0x51, 0x58, 0x59]);
const hiOf = (addr) => Math.floor(addr / 16384);
const isGs = (m) => m.dt1 && m.model.length === 1 && m.model[0] === 0x42;
// what a user memory's Data Sets are, by their first address byte (the packed ones restored whole)
const MEMORY_HI = { 0x20: 'User instruments', 0x28: 'User instruments', 0x21: 'User drum sets', 0x29: 'User drum sets',
	0x22: 'User effects', 0x2a: 'User effects', 0x23: 'User patches', 0x24: 'User patches', 0x25: 'User patches', 0x26: 'User patches',
	0x27: 'User patches', 0x2b: 'User patches' };

function fileSetups(ctx, raw) {
	const runs = [];
	let run = null;
	const close = () => {
		if (run && run.data)
			runs.push(run);
		run = null;
	};
	raw.forEach((m, i) => {
		const reset = isReset(m.bytes);
		if (reset || isGs(m) && SETUP_HI.has(hiOf(m.addr))) {
			const packed = !reset && (hiOf(m.addr) & 0x08) !== 0;
			if (run && run.data && (reset || run.blocks.has(m.addr) || packed !== run.packed))
				close();
			run = run || { raw: [], data: false, packed, blocks: new Set(), parts: new Set(), name: null };
			if (!reset && !run.data)
				run.packed = packed;
			if (!reset)
				run.blocks.add(m.addr);
			run.raw.push(i);
			if (reset)
				return;
			const hi = hiOf(m.addr), mid = Math.floor(m.addr / 128) % 128;
			run.data = true;
			if ((hi === 0x40 || hi === 0x50) && mid >= 0x10 && mid < 0x30)
				run.parts.add((hi === 0x50 ? 16 : 0) + (mid & 15));
			// the patch's name, the common's first sixteen bytes (40 01 00)
			if (m.addr === toAddr([0x40, 0x01, 0x00]) && m.data.length >= 16)
				run.name = String.fromCharCode(...m.data.slice(0, 16).map((b) => (b >= 32 && b < 127 ? b : 32))).trim();
		} else if (isGs(m))
			close();
	});
	close();
	return runs.map((r, n) => ({ name: r.name || `Setup ${n + 1}`, num: pad(n + 1), place: -1, raw: r.raw, msgs: r.raw.map((i) => raw[i]),
		tag: r.packed ? 'dump' : r.parts.size ? `${r.parts.size} pt` : 'sys', set: { map: ctx.map } }));
}

// a file's unpacked User Instruments: each the bytes of its parameters, a row of the map apart
function fileInsts(ctx, raw) {
	const G = ctx.gs;
	if (!G.userInst || !G.userInst(0, 0))
		return [];
	const base = G.userInst(0, 0).base, params = G.map.block(G.userInst(0, 0).id).params, rows = params.length;
	const found = new Map();
	raw.forEach((m) => {
		if (!isGs(m) || hiOf(m.addr) !== 0x20)
			return;
		m.data.forEach((v, j) => {
			const rel = m.addr + j - base, b = Math.floor(rel / 2048), row = Math.floor((rel % 2048) / 128), k = rel % 128;
			if (b > 1 || row >= rows)
				return;
			const key = b * 128 + k;
			if (!found.has(key))
				found.set(key, { b, k, vals: new Array(rows).fill(null) });
			found.get(key).vals[row] = v;
		});
	});
	return [...found.values()].sort((x, y) => x.b * 128 + x.k - (y.b * 128 + y.k)).map((x) => {
		const at = G.userInst(x.b, x.k);
		const [map, msb, pc] = x.vals;
		return { name: map != null && msb != null && pc != null ? toneName(ctx, map, msb, pc) || `${msb}:${pad3(pc + 1)}` : '(part of one)',
			num: `${64 + x.b}:${pad3(x.k + 1)}`, place: x.b * 128 + x.k, inst: x, set: { map: ctx.map }, area: at,
			spans: params.map((q) => [at.base + q.offset, at.base + q.offset + 1]),
			cat: pc != null ? groupOf(pc) : 0 };
	});
}
// a file's User Drum Sets (each its area's Data Sets), and the SC-880's user memories under model ID 45H, each as the
// map's sounds are read (syx.classify)
function fileDrums(ctx, raw) {
	const M = ctx.map, out = [];
	for (let d = 0; M.topEntry(`User Drum Set (${65 + d})`); d++) {
		const at = M.top(`User Drum Set (${65 + d})`), lo = at.base, hi = lo + 16 * 128;
		const msgs = raw.filter((m) => isGs(m) && m.addr < hi && m.addr + m.data.length > lo);
		if (!msgs.length)
			continue;
		// the notes' rows by the parameters' names, and the name, as the file has them (null where it has none)
		const name = M.child(at, 'Name'), notes = M.block(M.child(at, 'Note (000)').id).params;
		const byte = (a) => {
			const m = msgs.find((x) => a >= x.addr && a < x.addr + x.data.length);
			return m ? m.data[a - m.addr] : null;
		};
		const rows = new Map(notes.map((q) => [q.name, range(128).map((k) => byte(lo + k + q.offset))]));
		const nm = range(12).map((i) => byte(name.base + i));
		out.push({ name: nm.every((b) => b != null) ? String.fromCharCode(...nm).trim() : `USER ${65 + d}`, num: pad3(65 + d), place: d, set: { map: M },
			spans: [[lo, hi]], msgs, drum: { name: nm.every((b) => b != null) ? String.fromCharCode(...nm) : null, rows } });
	}
	return out;
}
// The SC-880's user memories (model ID 45H) by their blocks, which lie apart (a patch's parts a row away from its
// common): each memory's leaves in order, and a leaf's memory by its address, made once
const memIndexes = new WeakMap();
function memIndex(ctx) {
	const U = ctx.user.map;
	if (memIndexes.has(U))
		return memIndexes.get(U);
	const tops = [];
	for (const kind of ['PERFORMANCES', 'PATCHES']) {
		const P = memoryOf(ctx, kind);
		if (P && P.map === U)
			range(P.count).forEach((k) => tops.push({ kind, k, top: memTop(P, k), name: [memCommon(P, k), 16] }));
	}
	const G = ctx.gs;
	if (G.userDrum && G.userDrum(0) && G.userDrum(0).store)
		range(G.userDrums).forEach((k) => tops.push({ kind: 'DRUM SETS', k, top: G.userDrum(k).at, name: [G.userDrum(k).name, 12] }));
	const all = [];
	for (const t of tops) {
		t.leaves = U.leaves(t.top).map((l) => ({ base: l.base, size: U.block(l.id).size || 0 })).filter((l) => l.size);
		t.leaves.forEach((l, i) => all.push({ ...l, t, i }));
	}
	all.sort((a, b) => a.base - b.base);
	const find = (addr) => {
		let lo = 0, hi = all.length;
		while (lo < hi) {
			const mid = (lo + hi) >> 1;
			if (all[mid].base + all[mid].size <= addr) lo = mid + 1; else hi = mid;
		}
		return all[lo] && all[lo].base <= addr ? all[lo] : null;
	};
	const ix = { find, of: (kind, k) => tops.find((t) => t.kind === kind && t.k === k) };
	memIndexes.set(U, ix);
	return ix;
}
function fileMemories(ctx, raw) {
	const out = {};
	if (!ctx.user)
		return out;
	const U = ctx.user.map, id = U.modelId, ix = memIndex(ctx), found = new Map();
	raw.forEach((m) => {
		if (!m.dt1 || m.model.length !== id.length || !m.model.every((b, i) => b === id[i]))
			return;
		const f = syx.fieldsOf(m, U.addrBytes), at = f && ix.find(f.addr);
		if (!at)
			return;
		if (!found.has(at.t))
			found.set(at.t, []);
		found.get(at.t).push({ ...m, ...f, leaf: at.i });
	});
	const set = { map: U, user: true };
	for (const [t, msgs] of [...found].sort((a, b) => a[0].k - b[0].k)) {
		const nm = msgs.find((m) => m.addr === t.name[0].base && m.data.length >= t.name[1]);
		const name = nm ? String.fromCharCode(...nm.data.slice(0, t.name[1]).map((b) => (b >= 32 && b < 127 ? b : 32))).trim() : '';
		(out[t.kind] = out[t.kind] || []).push({ name, num: t.kind === 'DRUM SETS' ? pad3(65 + t.k) : memNumber(1, t.k), place: t.k, msgs, set, mem: t,
			spans: t.leaves.map((l) => [l.base, l.base + l.size]) });
	}
	return out;
}
// a SC-88Pro file's user patches (unpacked): a patch's rows lie at 23 to 27, its number the middle byte
function filePatches(ctx, raw) {
	const P = memoryOf(ctx, 'PATCHES');
	if (!P || P.map !== ctx.map)
		return [];
	const by = new Map();
	raw.forEach((m) => {
		const hi = hiOf(m.addr), n = Math.floor(m.addr / 128) % 128;
		if (isGs(m) && hi >= 0x23 && hi <= 0x27 && n < 16)
			(by.get(n) || by.set(n, []).get(n)).push(m);
	});
	return [...by.entries()].sort((a, b) => a[0] - b[0]).map(([n, msgs]) => {
		const nm = msgs.find((m) => m.addr === memCommon(P, n).base && m.data.length >= 24);
		return { name: nm ? String.fromCharCode(...nm.data.slice(8, 24)).trim() : `User patch ${n + 1}`, num: `U${pad(n + 1)}`, place: n, msgs, set: { map: ctx.map },
			spans: [0x23, 0x24, 0x25, 0x26, 0x27].map((hi) => [toAddr([hi, n, 0]), toAddr([hi, n, 0]) + 128]), base: toAddr([0x23, n, 0]) };
	});
}

// A file as the browser lists it (libfiles.js fileOf): its setups and the sounds it holds for the unit's slots, and
// the groups RESTORE… sends (each setup, each user memory's Data Sets)
export function readScFile(ctx, item, bytes) {
	const raw = syx.messages(bytes, ctx.map.addrBytes);
	const F = { item, path: item.path, name: item.name || String(item.path).split(/[\\/]/).pop(), raw, bytes, sounds: {}, sets: [], groups: [], system: false,
		readOnly: !/\.syx$/i.test(item.path) || syx.isSmf(bytes) || /^memory:/.test(item.path) || !platform.writePath, profile: /^memory:/.test(item.path) };
	const gs = raw.filter(isGs);
	F.device = gs.length ? gs[0].device : null;
	const setups = fileSetups(ctx, raw), insts = fileInsts(ctx, raw), drums = fileDrums(ctx, raw), patches = filePatches(ctx, raw);
	const mem = fileMemories(ctx, raw);
	const add = (kind, list) => { if (list && list.length) F.sounds[kind] = [...(F.sounds[kind] || []), ...list]; };
	add('SETUPS', setups);
	add('INSTRUMENTS', insts);
	add('DRUM SETS', drums);
	add('DRUM SETS', mem['DRUM SETS']);
	add('PATCHES', patches);
	add('PATCHES', mem.PATCHES);
	add('PERFORMANCES', mem.PERFORMANCES);
	for (const k of Object.keys(F.sounds))
		if (!ctx.machine.kinds[k])
			delete F.sounds[k];
	F.own = gs.length > 0 || Object.keys(mem).length > 0;
	F.sets = F.own ? [{ map: ctx.map, own: true }] : [];
	F.map = ctx.map;
	F.foreign = false;
	F.mark = '';
	F.model = F.own ? ctx.machine.title : item.type ? item.type.replace(/ user memory$/, '') : '—';
	// RESTORE…'s groups: each setup, each user memory's Data Sets as they are
	const entries = (idx) => ({ send: (c, said) => sendEntries(c, F, idx, said) });
	setups.forEach((s) => F.groups.push({ id: `setup:${s.num}`, label: s.name, sounds: [entries(s.raw)], n: 0 }));
	const memory = new Map();
	raw.forEach((m, i) => {
		const what = isGs(m) ? MEMORY_HI[hiOf(m.addr)] : m.dt1 && ctx.user && m.model.length === ctx.user.map.modelId.length
			&& m.model.every((b, j) => b === ctx.user.map.modelId[j]) ? 'User memories' : null;
		if (what)
			(memory.get(what) || memory.set(what, []).get(what)).push(i);
	});
	for (const [label, idx] of memory)
		F.groups.push({ id: label, label, sounds: [entries(idx)], n: idx.length, where: `${idx.length} data sets` });
	F.backup = memory.size > 0;
	return F;
}

// a file's raw entries sent as they are, in order, at a pace the unit keeps up with (31250 baud: 0.32 ms a byte, and
// a little over): the model's Data Sets as the editor's own (the store keeping what they set), the SC-880's user
// memories under their model ID, a reset as it is (the editor told of it after); a Data Set with a bad checksum left
// out (F.bad counts them)
async function sendEntries(ctx, F, idx, said = () => {}) {
	const U = ctx.user;
	let n = 0, reset = false;
	F.bad = 0;
	F.cut = false;
	for (const i of idx) {
		const m = F.raw[i];
		// (the unit out of reach: the rest not sent)
		if (!ctx.midi.reaches()) {
			F.cut = true;
			ctx.midi.onDropped();
			break;
		}
		if (m.dt1 && !m.ok) {
			F.bad++;
			continue;
		}
		if (isReset(m.bytes)) {
			if (isGs(m))
				ctx.midi.dt1(m.addr, m.data);
			else
				ctx.midi.send([...m.bytes]);
			reset = true;
		} else if (isGs(m)) {
			ctx.midi.dt1(m.addr, m.data);
			ctx.store.apply(m.addr, m.data, true);
		} else if (U && m.dt1 && m.model.every((b, j) => b === U.map.modelId[j])) {
			const f = syx.fieldsOf(m, U.map.addrBytes);
			U.store.midi.dt1(f.addr, f.data);
			U.store.apply(f.addr, f.data, true);
		} else
			continue;
		said(++n, idx.length);
		await platform.sleep(Math.ceil(m.bytes.length * 0.32) + (isReset(m.bytes) ? 60 : 10));
	}
	if (reset)
		ctx.unitReset();
	return n;
}

// SEND ALL… (a file's head, MEDIA › Sysex): every Data Set of the file the unit takes, as it is, in order
export async function sendScFile(ctx, F) {
	const idx = F.raw.map((m, i) => (isGs(m) || isReset(m.bytes) || (ctx.user && m.dt1 && m.model.every((b, j) => b === ctx.user.map.modelId[j])) ? i : -1)).filter((i) => i >= 0);
	if (!idx.length)
		return ctx.status(`${F.name}: nothing the ${ctx.machine.title} takes.`);
	if (!(await platform.confirm(`Send the ${idx.length} messages of ${F.name} to the ${ctx.machine.title} as they are? They replace what they reach.`)))
		return;
	const n = await sendEntries(ctx, F, idx, (k, t) => k % 8 === 0 && ctx.status(`Sending ${F.name}: ${k}/${t}…`));
	forgetUser();
	usedFile(ctx, F.path);
	ctx.loaded();
	ctx.status(`${F.name}: ${n} messages sent${F.cut ? `, the rest not: the ${ctx.machine.title} is out of reach` : ''}${F.bad ? `; ${F.bad} with a bad checksum left out` : ''}.`);
	ctx.reloadSoon(600);
}

// SEND: a file's setup to the unit, whole, after it is agreed to
async function sendSetup(ctx, F, s) {
	if (!(await platform.confirm(`Send ${s.name} to the ${ctx.machine.title}? It replaces the setup it plays${ctx.dirty() ? ', edits and all' : ''}.`)))
		return;
	const n = await sendEntries(ctx, F, s.raw, (k, t) => k % 8 === 0 && ctx.status(`Sending ${s.name}: ${k}/${t}…`));
	usedFile(ctx, F.path);
	ctx.loaded();
	ctx.status(`${s.name}: ${n} messages sent${F.cut ? `, the rest not: the ${ctx.machine.title} is out of reach` : ''}${F.bad ? `; ${F.bad} with a bad checksum left out` : ''}.`);
	ctx.reloadSoon(600);
}

// ---------------------------------------------------------------- COPY TO SLOT…, SEND TO SLOT…

// a drum set's rows written into User Drum Set D (in its store S) by the parameters' names, a row a message, each row
// the source has whole; and its name.  src: { name, rows: Map name -> 128 values }
async function writeDrum(ctx, D, S, src) {
	for (const q of S.map.block(D.note(0).id).params) {
		const vals = src.rows.get(q.name);
		if (!vals || vals.some((v) => v == null))
			continue;
		S.midi.dt1(D.at.base + q.offset, vals);
		S.apply(D.at.base + q.offset, vals, true);
		await platform.sleep(80);
	}
	if (src.name != null) {
		S.setName(D.name, src.name, 12, false);
		S.flush();
	}
}

// A ROM drum set as a User Drum Set takes it: each note's source (the map, the set, the note itself), and its
// level, pan, sends, pitch, group and switches as the set has them, read off a drum map's setup with the set on a
// part of group A that plays it (part 10 made one where none does); the part and the setup put back after.  { name,
// rows, levels: whether they were read }
const DRUM_ROWS = { 'Play Note Number': 'Play Note' };
async function romDrumSet(ctx, map, pc) {
	const G = ctx.gs, S = G.store, name = (drumsOf(ctx, map).find(([p]) => p === pc) || [0, ''])[1];
	const rows = new Map([['Source Drum Set Map', range(128).map(() => map)], ['Source Drum Set PC Value', range(128).map(() => pc)],
		['Source Note Number', range(128).map((k) => k)]]);
	const out = { name, rows, levels: false };
	if (!ctx.midi.connected() || !G.drum(0, 0))
		return out;
	for (let p = 0; p < 16; p++)
		if (!(await S.read(G.part(p), null, ['Use for Rhythm Part', 'Tone Number CC#00 Value', 'Tone Number PC Value'])))
			return out;
	const p = range(16).find((x) => S.get(G.part(x), 'Use for Rhythm Part') === 1) ?? 9;
	if (G.ext(p) && !(await S.read(G.ext(p), null, ['Tone Map Number'].filter((n) => G.has(G.ext(p), n)))))
		return out;
	const D = G.drum(0, 0), params = G.map.block(D.note(0).id).params;
	range(128).forEach((k) => S.leaf(D.note(k)));
	// the setup as it is, to put back
	const readRows = async () => {
		for (const q of params)
			if (!(await S.readRange(D.at.base + q.offset, 128)))
				return null;
		return params.map((q) => [q, range(128).map((k) => S.get(D.note(k), q.name))]);
	};
	const before = await readRows();
	if (!before)
		return out;
	const back = keepPart(ctx, G, p);
	scWays.choose(ctx, 'DRUM SETS', [0, map, pc], p);
	await platform.sleep(600);
	const got = await readRows();
	back();
	await platform.sleep(600);
	for (const [q, vals] of before) {
		ctx.midi.dt1(D.at.base + q.offset, vals);
		S.apply(D.at.base + q.offset, vals, true);
		await platform.sleep(80);
	}
	if (!got)
		return out;
	for (const [q, vals] of got)
		rows.set(DRUM_ROWS[q.name] || q.name, vals);
	out.levels = true;
	return out;
}

// The temporary area as it is, to put back after memories have passed through it: its system (but what the unit only
// takes), common, EQ and EFX, every part's blocks and the drum maps' setups, each group's, as [address, bytes] runs;
// null where the unit did not answer
async function keepTemporary(ctx) {
	const G = ctx.gs, S = G.store, out = [];
	const blocks = [];
	// (the system is the unit's, one for both groups: group B's address answers nothing)
	blocks.push(G.system);
	for (let g = 0; g < G.groups; g++)
		blocks.push(...[G.common, G.eq, G.efx].filter(Boolean).map((at) => (g ? G.atGroup(at, 1) : at)));
	for (let p = 0; p < G.parts; p++)
		blocks.push(...[G.part(p), G.ctrl(p), G.ext(p)].filter(Boolean));
	for (const at of blocks) {
		const only = answered(G, at);
		if (!(await S.read(at, null, only))) {
			if (unanswered(G, at))
				continue;
			return null;
		}
		const l = S.leaf(at);
		for (const [a, b] of S.runsOf(at.id, only))
			out.push([l.base + a, [...l.bytes.slice(a, b)]]);
	}
	for (let g = 0; g < G.groups; g++)
		for (const m of [0, 1]) {
			const D = G.drum(m, g);
			if (!D)
				continue;
			range(128).forEach((k) => S.leaf(D.note(k)));
			if (!(await S.read(D.name)))
				return null;
			out.push([D.name.base, [...S.leaf(D.name).bytes]]);
			for (const q of G.map.block(D.note(0).id).params) {
				if (!(await S.readRange(D.at.base + q.offset, 128)))
					return null;
				out.push([D.at.base + q.offset, range(128).map((k) => S.get(D.note(k), q.name))]);
			}
		}
	return out;
}
async function putTemporary(ctx, kept) {
	for (const [addr, bytes] of kept) {
		ctx.midi.dt1(addr, bytes);
		ctx.store.apply(addr, bytes, true);
		await platform.sleep(Math.ceil((bytes.length + 14) * 0.32) + 10);
	}
}

// sounds into slots of a user bank, each [bank, k, to] (library.js copySounds): an instrument's source and offsets, a
// drum set's notes' sources and its name, a memory through the temporary area; a file's sent to the slot.  { n, why }
async function copySounds(ctx, kind, list, dst) {
	const G = ctx.gs;
	let n = 0, why = null;
	// (the unit out of reach: the rest not copied)
	const gone = () => !ctx.midi.reaches(), cut = () => ({ n, why: `The ${ctx.machine.title} is out of reach: the rest not copied.` });
	if (kind === 'INSTRUMENTS') {
		const S = G.store, params = G.map.block(G.userInst(0, 0).id).params;
		for (const [b, k, to] of list) {
			if (gone())
				return cut();
			const at = dst.area(to);
			let vals;
			if (b.file)
				vals = b.sound(k).inst.vals;
			else if (b.user) {
				if (!(await S.read(b.area(k))))
					return { n, why: 'The unit did not answer.' };
				vals = params.map((q) => S.get(b.area(k), q.name));
			} else {
				const [msb, map, pc] = b.sel(k);
				vals = params.map((q, i) => [map, msb, pc][i] ?? 64);
			}
			S.group(() => params.forEach((q, i) => { if (vals[i] != null) S.set(at, q.name, vals[i], false, true); }));
			S.flush();
			ctx.status(`Copying ${++n} of ${list.length}…`);
			await platform.sleep(40);
		}
		readSlots(kind, dst.id).clear();
	} else if (kind === 'DRUM SETS') {
		for (const [b, k, to] of list) {
			if (gone())
				return cut();
			const D = G.userDrum(to), S = D.store || G.store;
			let src;
			if (b.file && b.sound(k).set.user)
				await sendMemoryMsgs(ctx, b.sound(k), to);
			else if (b.file)
				src = b.sound(k).drum;
			else if (b.user) {
				const U = G.userDrum(b.sel(k)[2] - 64), US = U.store || G.store;
				if (!(await readDrumOut(ctx, [b.sel(k)[2] - 64])))
					return { n, why: 'The unit did not answer.' };
				src = { name: US.name(U.name, 12), rows: new Map(US.map.block(U.note(0).id).params.map((q) => [q.name, range(128).map((key) => US.get(U.note(key), q.name))])) };
			} else {
				const [, map, pc] = b.sel(k);
				src = await romDrumSet(ctx, map, pc);
				if (!src.levels)
					why = 'The ROM set’s levels could not be read: its sources and name copied.';
			}
			if (src)
				await writeDrum(ctx, D, S, src);
			ctx.status(`Copying ${++n} of ${list.length}…`);
		}
		readSlots(kind, dst.id).clear();
	} else {
		const P = memoryOf(ctx, kind);
		const files = list.filter(([b]) => b.file), passed = list.filter(([b]) => !b.file);
		for (const [b, k, to] of files) {
			if (gone())
				return cut();
			const s = b.sound(k);
			if (s.set.user)
				await sendMemoryMsgs(ctx, s, to);
			else if (s.base != null)
				await syx.send(ctx, s.msgs, toAddr([0x23, to, 0]) - s.base);
			n++;
		}
		if (passed.length) {
			// what the unit plays, put back after: the memory it was loaded from (the SC-880's mode with it), then the
			// temporary area's bytes as they were, edits and all; asked first where they cannot be read
			const area = `temporary ${P.map === ctx.map ? 'patch' : 'area'}`;
			const was = current(ctx, true) || (ramKind() ? { kind: ramKind(), g: lastLoaded[ramKind()][0], k: lastLoaded[ramKind()][1] } : null);
			const setup = [...G.store.leaf(G.setup).bytes.slice(0, 2)], edits = ctx.editState();
			ctx.status(`Keeping the ${area}…`);
			const kept = await keepTemporary(ctx);
			if (!kept && !(await platform.confirm(`The ${area} could not be read back. Copy anyway? What it holds is lost.`)))
				return { n, why: 'Nothing copied.' };
			for (const [b, k, to] of passed) {
				if (gone()) {
					why = `The ${ctx.machine.title} is out of reach: the rest not copied.`;
					break;
				}
				ctx.status(`Copying ${n + 1} of ${list.length}…`);
				const [bank, , pc] = b.sel(k);
				await sendMemory(ctx, kind, P.banks.indexOf(bank), pc);
				await platform.sleep(700);
				if (!(await writeMemory(ctx, kind, to))) {
					why = 'The unit did not answer: the rest not copied.';
					break;
				}
				n++;
			}
			// (a unit that has just stored a memory may let the load go by: loaded again until it reads back so)
			for (let tries = 0; was && tries < 3; tries++) {
				await platform.sleep(500);
				await sendMemory(ctx, was.kind, was.g, was.k);
				await platform.sleep(700);
				if (!ctx.midi.connected() || !(await G.store.read(G.setup, null, ['Patch Bank', 'Patch Number'])))
					break;
				const c = current(ctx, true);
				if (c && c.kind === was.kind && c.g === was.g && c.k === was.k)
					break;
			}
			if (kept) {
				ctx.status(`Putting the ${area} back…`);
				await putTemporary(ctx, kept);
				// (the setup's bytes as they read before, as the editor holds them: not sent, which would load)
				if (!was)
					G.store.apply(G.setup.base, setup, true);
				ctx.restoreEdits(edits);
			} else
				ctx.loaded();
		}
		readSlots(kind, 'USER').clear();
	}
	ctx.reload();
	return { n, why };
}
// a file's user memory sent to memory k of its kind (the SC-880's): each message to its leaf's place there
async function sendMemoryMsgs(ctx, s, k) {
	const U = ctx.user.store, to = memIndex(ctx).of(s.mem.kind, k);
	if (!to)
		return;
	for (const m of s.msgs) {
		const at = to.leaves[m.leaf].base + (m.addr - s.mem.leaves[m.leaf].base);
		U.midi.dt1(at, m.data);
		U.apply(at, m.data, true);
		await platform.sleep(m.data.length > 128 ? 40 : 20);
	}
}

// ---------------------------------------------------------------- EXPORT…

// the Data Sets the selected sounds are written as: the setup now as the unit dumps it, a file's as they are (a User
// Instrument's at its slot), a user memory's read from the unit.  [{ name, place, msgs: [bytes] }], or null where the
// unit did not answer
async function exportData(ctx, kind, picks) {
	const out = [];
	for (const p of picks) {
		const b = p.bank;
		if (b.now) {
			const bytes = await setupNow(ctx);
			if (!bytes)
				return null;
			out.push({ name: setupNowName(ctx), place: -1, msgs: [Array.from(bytes)] });
		} else if (b.file) {
			const s = b.sound(p.k);
			const msgs = s.inst ? s.spans.map(([a], i) => s.inst.vals[i] == null ? null : dt1(ctx.midi.device, GS_ID, a, [s.inst.vals[i]], 3)).filter(Boolean)
				: s.msgs.filter((m) => m.bytes).map((m) => [...m.bytes]);
			out.push({ name: s.name, place: s.place, msgs });
		} else if (kind === 'INSTRUMENTS') {
			const m = await readInstOut(ctx, [[b.inst, p.k]]);
			if (!m)
				return null;
			out.push({ name: p.name, place: b.inst * 128 + p.k, msgs: [m] });
		} else if (kind === 'DRUM SETS') {
			const m = await readDrumOut(ctx, [p.k]);
			if (!m)
				return null;
			out.push({ name: p.name, place: p.k, msgs: [m] });
		} else {
			const m = await readMemoryOut(ctx, b.memory, [p.k]);
			if (!m)
				return null;
			out.push({ name: p.name, place: p.k, msgs: [m] });
		}
	}
	return out;
}
// whether a selection can be exported: the setup now, a file's sounds, the user slots (not the ROM's)
const exportable = (src) => src.banks.every((b) => b.now || b.file || b.user);

// EXPORT…: the selected sounds into a new file or into one of the library's writable files of the model.  A setup is
// added after the file's last setup, or replaces one chosen; a slot's sound goes to its own slot, replacing what the
// file has there
function exportDialog(ctx, kind, picks) {
	const targets = listedFiles(ctx).map((x) => ({ x, F: fileOf(ctx, x) }))
		.filter(({ x, F }) => F && !F.readOnly && !F.error && (F.own || !F.raw.length) && /\.syx$/i.test(x.path));
	const st = { target: null, replace: -1, busy: false };
	const what = picks.length === 1 ? picks[0].name || singular(kind) : plural(picks.length, kind);
	const go = async () => {
		const F = st.target && st.target.F, list = F ? F.sounds[kind] || [] : [];
		const replacing = F && (kind === 'SETUPS' ? (st.replace >= 0 ? [list[st.replace]] : [])
			: list.filter((s) => picks.some((p) => placeOf(p) === s.place)));
		if (replacing && replacing.length && !(await platform.confirm(`Replace ${replacing.map((s) => `${s.num} ${s.name}`.trim()).join(', ')} in ${F.name}?`)))
			return;
		st.busy = true;
		d.update();
		const got = await exportData(ctx, kind, picks);
		st.busy = false;
		if (!got) {
			d.close();
			return ctx.status('The unit did not answer: nothing exported.');
		}
		if (!F) {
			d.close();
			return newFile(ctx, got, kind);
		}
		d.close();
		const at = kind === 'SETUPS' && replacing.length ? replacing[0].raw[0]
			: list.length && list[list.length - 1].raw ? list[list.length - 1].raw[list[list.length - 1].raw.length - 1] + 1 : null;
		if (rewrite(ctx, F, replacing, got.map((x) => ({ at, msgs: x.msgs }))))
			ctx.status(`${what} exported into ${F.name}.`);
		ctx.render();
	};
	const placeOf = (p) => (p.bank.file ? p.bank.sound(p.k).place : p.bank.inst != null ? p.bank.inst * 128 + p.k : p.k);
	const build = () => {
		const F = st.target && st.target.F, list = F ? F.sounds[kind] || [] : [];
		return [h('h3', {}, `Export ${what}`),
			h('div', { class: 'wavelist pickfile' },
				h('div', { class: `it${st.target ? '' : ' sel'}`, onclick: () => { st.target = null; d.update(); } }, h('span', {}, 'A new file…'),
					h('span', { class: 'c' }, folders()[0] ? `in ${folders()[0]}` : '')),
				targets.map((t) => h('div', { class: `it${st.target === t ? ' sel' : ''}`, key: t.x.path,
					onclick: () => { st.target = t; st.replace = -1; d.update(); } }, h('span', {}, t.x.name), h('span', { class: 'c' }, `${contentsText(t.F)} · ${t.x.folder}`)))),
			F && kind === 'SETUPS' ? h('div', { class: 'grid' }, h('span', { class: 'hint' }, 'In the file'),
				h('select', { onchange: (e) => { st.replace = e.value === 'after' ? -1 : +e.value; d.update(); } },
					h('option', { value: 'after', selected: st.replace < 0 }, list.length ? `Added after its last setup (${list[list.length - 1].num})` : 'Added'),
					list.map((s, i) => h('option', { value: String(i), selected: st.replace === i }, `Replacing ${s.num} ${s.name}`)))) : null,
			F && kind !== 'SETUPS' ? h('div', { class: 'hint' }, 'Each to its own slot in the file.') : null,
			h('div', { class: 'grid', style: { marginTop: '10px' } }, h('span', { style: { flex: 1 } }), h('span', { class: 'hint' }, st.busy ? 'Reading…' : ''),
				h('button', { disabled: st.busy, onclick: () => d.close() }, 'Cancel'),
				h('button', { class: 'cool', disabled: st.busy, onclick: go }, st.target ? 'EXPORT' : 'NEW FILE…'))];
	};
	const d = view.dialog(build, { cls: 'wide libfile', onKey: () => st.busy });
	return d;
}
// a new file of what was exported: NEW FILE…'s dialog, starting with it
function newFile(ctx, got, kind) {
	const bytes = Uint8Array.from(got.flatMap((x) => x.msgs.flat()));
	return newFileDialog(ctx, { name: `${got.length === 1 ? got[0].name.replace(/^The setup now: /, '') : `${ctx.machine.title} ${kind.toLowerCase()}`}.syx`,
		start: 'made', made: { id: 'made', label: got.length === 1 ? got[0].name : plural(got.length, kind), right: 'what is exported', bytes: async () => bytes } });
}

// NEW FILE…'s starts on a Sound Canvas: nothing, the setup now, what it keeps (as it sends it), everything
function starts(ctx, o = {}) {
	const G = ctx.gs, out = [];
	out.push({ id: 'empty', label: 'Empty', right: 'sounds are exported into it later', bytes: async () => new Uint8Array(0) },
		{ id: 'setup', label: 'The setup now', right: 'every part and the effects', bytes: () => setupNow(ctx) });
	const listed = (label, right, f) => out.push({ id: label, label, right, bytes: async () => { const m = await f(); return m ? Uint8Array.from(m) : null; } });
	if (G.userInst && G.userInst(0, 0))
		listed('The user instruments', '256', () => readInstOut(ctx, [0, 1].flatMap((b) => range(128).map((k) => [b, k]))));
	if (G.userDrum && G.userDrum(0))
		listed(`The user ${G.userDrum(0).store ? 'rhythm' : 'drum'} sets`, String(G.userDrums), () => readDrumOut(ctx, range(G.userDrums)));
	for (const kind of ['PERFORMANCES', 'PATCHES']) {
		const P = memoryOf(ctx, kind);
		if (P)
			listed(`The user ${kind.toLowerCase()}`, String(P.count), () => readMemoryOut(ctx, P, range(P.count)));
	}
	if (dumpOf(ctx, 'userEfx') && G.userEfxTypes)
		out.push({ id: 'userEfx', label: 'The user effects', right: '64, as the unit sends them', bytes: () => takeDump(ctx, DUMPS.userEfx) });
	if (ctx.gs.setup)
		out.push({ id: 'all', label: 'Everything', right: 'as the unit sends it: setup and user memories', bytes: () => backup(ctx) });
	return out;
}
// a backup: everything the unit sends of itself, and the SC-880's user memories after it
async function backup(ctx) {
	const all = await takeDump(ctx, ctx.gs.setup ? DUMPS.all : SC55_DUMP);
	if (!all)
		return null;
	const more = [];
	for (const kind of ['PERFORMANCES', 'PATCHES']) {
		const P = memoryOf(ctx, kind);
		if (P && P.map !== ctx.map) {
			const m = await readMemoryOut(ctx, P, range(P.count));
			if (!m)
				return null;
			more.push(...m);
		}
	}
	if (ctx.user && ctx.gs.userDrum(0) && ctx.gs.userDrum(0).store) {
		const m = await readDrumOut(ctx, range(ctx.gs.userDrums));
		if (!m)
			return null;
		more.push(...m);
	}
	return Uint8Array.from([...all, ...more]);
}

// ---------------------------------------------------------------- LIBRARY's page

const partLabel = (ctx) => `part ${ctx.gs.label(partOf(ctx, null))}`;

// SELECT, a double-click: a part's sound on the part being edited; a patch or performance loaded (the edits asked)
async function readInto(ctx, kind, bank, k) {
	if (isPartKind(kind)) {
		scWays.choose(ctx, kind, bank.sel(k), null);
		ctx.status(`${partLabel(ctx)[0].toUpperCase()}${partLabel(ctx).slice(1)} plays ${slotIn(ctx, kind, bank, k)}.`);
		ctx.reloadSoon(300);
		return;
	}
	if (ctx.dirty() && !(await platform.confirm(`Drop the edits and load ${slotIn(ctx, kind, bank, k)}?`)))
		return;
	scWays.choose(ctx, kind, bank.sel(k), null);
}

// the foot's tools for the selected sounds of a source
function tools(ctx, kind, src, sel) {
	const one = sel.length === 1 ? sel[0] : null, off = !ctx.midi.reaches();
	const user = banksOf(ctx, kind).filter((b) => b.user);
	const write = platform.writePath;
	const exp = write && exportable(src) ? h('button', { disabled: !sel.length || (off && !src.file), onclick: () => exportDialog(ctx, kind, picksOf(ctx, kind, sel)) }, 'EXPORT…') : null;
	if (src.file !== undefined) {
		const F = src.file;
		if (!F)
			return [];
		// (what reaches the unit marked so: greyed while it is out of reach)
		return [kind === 'SETUPS' ? h('button', { class: 'warm unit', disabled: !one || off, onclick: () => sendSetup(ctx, F, one.bank.sound(one.k)) }, 'SEND')
			: user.length ? h('button', { class: 'cool unit', disabled: !sel.length || off, onclick: () => copyToSlots(ctx, kind, picksOf(ctx, kind, sel)) }, 'SEND TO SLOT…') : null,
		exp, F.readOnly ? null : h('button', { disabled: !sel.length, onclick: () => removeFromFile(ctx, kind, picksOf(ctx, kind, sel)) }, 'REMOVE FROM FILE')];
	}
	const backups = src.user && write ? [h('span', { class: 'sep' }),
		h('button', { class: 'unit', disabled: off, onclick: () => newFileDialog(ctx, { name: `Backup ${today()}.syx`, start: 'all' }) }, 'BACKUP…'),
		h('button', { class: 'unit', disabled: off, onclick: () => restorePicker(ctx) }, 'RESTORE…')] : [];
	if (kind === 'SETUPS')
		return [exp];
	const P = memoryOf(ctx, kind);
	return [h('button', { class: 'on', disabled: !one || off, title: isPartKind(kind) ? `Onto ${partLabel(ctx)} (double-click)` : 'Into the temporary patch (double-click)',
		onclick: () => readInto(ctx, kind, one.bank, one.k) }, 'SELECT'),
	user.length ? h('button', { disabled: !sel.length || off, onclick: () => copyToSlots(ctx, kind, picksOf(ctx, kind, sel)) }, 'COPY TO SLOT…') : null,
	P && src.user ? h('button', { class: 'warm', disabled: !one || off, title: `Store the temporary ${P.map === ctx.map ? 'patch' : 'area'} here`, onclick: async () => {
		if (!(await platform.confirm(`Write the temporary ${P.map === ctx.map ? 'patch' : 'area'} (${P.holds}) into user ${singular(kind)} ${memNumber(1, one.k)}?`)))
			return;
		if (await writeMemory(ctx, kind, one.k)) {
			ctx.written();
			ctx.status(`Written into ${memNumber(1, one.k)}.`);
		} else
			ctx.status('The unit did not answer: nothing written.');
		ctx.render();
	} }, 'WRITE') : null,
	exp, ...backups];
}

// the bar's: the presets' names asked of the unit
function bar(ctx, kind, src) {
	if (!src.banks.some((b) => b.memory && !b.user))
		return null;
	return h('button', { class: 'unit', disabled: !ctx.midi.reaches() || presetsReading, onclick: () => readPresetNames(ctx) }, presetNames(ctx) ? 'READ NAMES AGAIN' : 'READ NAMES');
}

// what the page reads: the part being edited (what it plays), the user slots' names, the setup's last load
function reads(ctx, kind, src) {
	const G = ctx.gs, p = partOf(ctx, null), out = [{ at: G.common, only: G.map.block(G.common.id).params.filter((q) => q.fmt.ascii).map((q) => q.name) }];
	if (isPartKind(kind)) {
		out.push({ at: G.part(p), only: ['Rx. Channel', 'Use for Rhythm Part', 'Tone Number CC#00 Value', 'Tone Number PC Value'] });
		if (G.ext(p))
			out.push({ at: G.ext(p), only: ['Tone Map Number', 'Tone Map-0 Number'].filter((n) => G.has(G.ext(p), n)) });
	}
	if (memoryOf(ctx, kind)) {
		out.push({ at: G.setup, only: ['Patch Bank', 'Patch Number'] });
		if (!presetNames(ctx) && src.banks.some((b) => b.memory && !b.user))
			platform.timer(() => readPresetNames(ctx), 50);
	}
	for (const b of src.banks.filter((x) => x.user && x.readNames))
		out.push({ task: (alive) => b.readNames(ctx, alive, () => ctx.render(false)) });
	return out;
}

// a double-click: SELECT; a file's setup SEND
function open(ctx, kind, src, r) {
	if (src.file !== undefined) {
		if (kind === 'SETUPS' && src.file)
			sendSetup(ctx, src.file, r.bank.sound(r.k));
		return;
	}
	if (!r.bank.now)
		readInto(ctx, kind, r.bank, r.k);
}

// the tours' views: the picker over a part, COPY TO SLOT…, EXPORT…
function views(ctx, kind, src) {
	const out = [];
	const b = src.banks[0];
	if (isPartKind(kind) && !src.file)
		out.push({ name: 'Picker', show: () => soundPicker(ctx, partOf(ctx, null)) });
	if (memoryOf(ctx, kind) && !src.file)
		out.push({ name: 'Picker', show: () => soundPicker(ctx, null, kind) });
	if (b && b.count && banksOf(ctx, kind).some((x) => x.user) && kind !== 'SETUPS')
		out.push({ name: 'Copy to slot', show: () => copyToSlots(ctx, kind, picksOf(ctx, kind, [0, 1].filter((k) => k < b.count).map((k) => ({ bank: b, k, name: b.user ? b.name(k) : (b.names ? b.names()[k] : '') })))) });
	if (platform.writePath && exportable(src) && b && b.count)
		out.push({ name: 'Export', show: () => exportDialog(ctx, kind, [{ bank: b, k: 0, name: b.now ? setupNowName(ctx) : b.file ? b.sound(0).name : b.name ? b.name(0) : '' }]) });
	return out;
}

// the family's library (library.js, libfiles.js)
export const scLibrary = { copySounds, readInto, tools, bar, reads, open, views, readFile: readScFile, sendAll: sendScFile, starts, backup };

// ---------------------------------------------------------------- WRITE…

// A part's own blocks (its parameters, controllers and extension) as Data Sets, read as the unit answers them (the
// parameters it only receives left out) and written so: a stretch a message, or on a unit that takes a parameter at a
// time (the SC-55s) a parameter a message, as the store writes them.  A stretch the unit is known not to answer (the
// Part Monitor Level of the units after the SC-88Pro) is left out; null where any other goes unanswered
async function partOut(ctx, p) {
	const G = ctx.gs, S = ctx.store, M = ctx.map, out = [];
	ctx.status(`Reading part ${G.label(p)}…`);
	for (const area of [G.part(p), G.ctrl(p), G.ext(p)].filter(Boolean))
		for (const l of M.leaves(area)) {
			const names = answered(G, l).filter((n) => n !== MONITOR || monitorAnswers(G));
			for (const [from, to] of S.runsOf(l.id, names)) {
				const got = ctx.midi.connected() ? await ctx.midi.rq1(l.base + from, to - from) : null;
				if (got)
					S.apply(l.base + from, [...got], true, got.asOf);
				else if (ctx.midi.connected()) {
					ctx.status('');
					return null;
				}
				out.push(...dt1(ctx.midi.device, M.modelId, l.base + from, [...S.leaf(l).bytes.slice(from, to)], M.addrBytes));
			}
		}
	ctx.status('');
	return Uint8Array.from(out);
}

// What WRITE… saves as a file (write.js, its file target), by kind: the setup now (and the SC-88Pro's user patches,
// each a setup of its own), each part's own parameters, the User Instruments and User Drum Sets, the SC-88Pro's User
// Effects, all of a kind's at once first; each read from the unit as the file is made
export function scSaves(ctx) {
	const G = ctx.gs, S = ctx.store, title = ctx.machine.title, out = [];
	const msgs = (f) => async () => { const m = await f(); return m ? Uint8Array.from(m) : null; };
	const slot = (kind, b, k) => async () => { const got = await exportData(ctx, kind, [{ bank: b, k, name: '' }]); return got ? Uint8Array.from(got.flatMap((x) => x.msgs.flat())) : null; };
	const named = (b) => (alive, update) => b.readNames(ctx, alive, update);
	const P = memoryOf(ctx, 'PATCHES'), patches = P && P.map === ctx.map ? banksOf(ctx, 'PATCHES').find((b) => b.user) : null;
	out.push({ id: 'perf', label: 'Performance', items: () => [
		{ key: 'now', num: '', name: setupNowName(ctx), file: `${title} setup`, bytes: () => setupNow(ctx) },
		...(patches ? range(patches.count).map((k) => ({ key: `U${k}`, num: memNumber(1, k), name: patches.name(k), file: patches.name(k) || `${title} ${memNumber(1, k)}`,
			bytes: slot('PATCHES', patches, k) })) : [])],
	load: patches ? named(patches) : null });
	// a part's sound, as far as the editor has read it
	const sound = (p) => {
		const at = G.part(p);
		if (!S.leaf(at).seen)
			return '';
		const m = partMap(ctx, G, p) || mapCount(ctx), pc = S.get(at, 'Tone Number PC Value');
		return S.get(at, 'Use for Rhythm Part') ? (drumsOf(ctx, m).find((x) => x[0] === pc) || [])[1] || ''
			: toneName(ctx, m, S.get(at, 'Tone Number CC#00 Value'), pc);
	};
	const parts = range(G.parts).filter((p) => G.reaches(G.group(p)));
	out.push({ id: 'parts', label: 'Parts', items: () => parts.map((p) => ({ key: `P${p}`, num: G.label(p), name: sound(p), file: `${title} part ${G.label(p)}`,
		bytes: () => partOut(ctx, p) })),
	load: async (alive, update) => {
		for (const p of parts) {
			if (!alive() || !ctx.midi.reaches())
				return;
			await S.read(G.part(p), null, ['Use for Rhythm Part', 'Tone Number CC#00 Value', 'Tone Number PC Value'], alive);
			if (G.ext(p) && G.has(G.ext(p), 'Tone Map Number'))
				await S.read(G.ext(p), null, ['Tone Map Number', 'Tone Map-0 Number'].filter((n) => G.has(G.ext(p), n)), alive);
			update();
		}
	} });
	const insts = banksOf(ctx, 'INSTRUMENTS').filter((b) => b.user), drums = banksOf(ctx, 'DRUM SETS').filter((b) => b.user && b.count);
	if (insts.length) {
		const word = drums[0] ? drums[0].label.replace(/^User /, '') : 'drum sets';
		out.push({ id: 'inst', label: 'User Instrument', items: () => [
			{ key: 'insts', num: '', name: `All ${insts.length * 128} user instruments`, file: `${title} user instruments`,
				bytes: msgs(() => readInstOut(ctx, insts.flatMap((b) => range(128).map((k) => [b.inst, k])))) },
			...(drums[0] ? [{ key: 'drums', num: '', name: `All ${G.userDrums} user ${word}`, file: `${title} user ${word}`, bytes: msgs(() => readDrumOut(ctx, range(G.userDrums))) }] : []),
			...insts.flatMap((b) => range(b.count).map((k) => ({ key: `${b.id}:${k}`, num: b.slot(k), name: b.name(k), file: `${title} user instrument ${b.slot(k).replace('/', '-')}`,
				bytes: slot('INSTRUMENTS', b, k) }))),
			...(drums[0] ? range(drums[0].count).map((k) => ({ key: `D${k}`, num: drums[0].tag(k), name: drums[0].name(k), file: drums[0].name(k) || `${title} user ${word} ${drums[0].tag(k)}`,
				bytes: slot('DRUM SETS', drums[0], k) })) : [])],
		load: async (alive, update) => {
			for (const b of [...insts, ...drums])
				if (!(await b.readNames(ctx, alive, update)))
					return;
		} });
	}
	if (G.userEfxTypes && dumpOf(ctx, 'userEfx')) {
		const T = efxTypes(ctx);
		out.push({ id: 'efx', label: 'User Effects', items: () => [
			{ key: 'all', num: '', name: 'All 64 user effects', file: `${title} user effects`, bytes: () => takeDump(ctx, DUMPS.userEfx) },
			...range(64).map((k) => ({ key: `E${k}`, num: `${pad(k + 1)}x`, name: (userEfxSource(ctx, k) || {}).name || '', file: `${title} user effect ${pad(k + 1)}`,
				bytes: msgs(() => userEfxOut(ctx, k)) }))],
		load: async (alive, update) => { if (ctx.midi.connected() && !S.leaf(T).seen) await S.read(T); update(); } });
	}
	return out;
}

// ---------------------------------------------------------------- the User Effects

const USER_EFX = 0x40;
const efxTypes = (ctx) => ctx.gs.userEfxTypes;
const userEfx = (ctx, k) => ctx.map.top(`User Effect (${pad(k + 1)})`);
const typeOf = (ctx, msb, lsb) => ((ctx.efx || {}).types || []).find((t) => t.msb === msb && t.lsb === lsb);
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
	if (!ctx.midi.reaches())
		return ctx.status(`User Effect ${pad(k + 1)}x not chosen.`);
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
	const unwritten = () => ctx.status(`Nothing written into User Effect ${pad(k + 1)}.`);
	if (!ctx.midi.reaches())
		return unwritten();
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
	if (!ctx.midi.dt1(T.base + k, [msb, lsb]))
		return unwritten();
	S.apply(T.base + 2 * k, [msb, lsb], false);
	await platform.sleep(60);
	if (!ctx.midi.reaches()) {
		ctx.reloadSoon(400);
		return ctx.status(`User Effect ${pad(k + 1)} has its type alone: the ${ctx.machine.title} went out of reach.`);
	}
	S.group(() => range(20).forEach((i) => S.set(U, `EFX Parameter ${i + 1}`, S.get(E, `EFX Parameter ${i + 1}`), false, true)));
	S.flush();
	ctx.status(`The insertion effect written into User Effect ${pad(k + 1)}.`);
	ctx.reloadSoon(400);
}
// User Effect k as Data Sets, as WRITE stores one: its type (a word at its own address) and its parameters, a message
// each (the 64 lie interleaved)
async function userEfxOut(ctx, k) {
	const S = ctx.store, T = efxTypes(ctx), U = userEfx(ctx, k), M = ctx.map, dev = ctx.midi.device;
	const params = M.block(U.id).params;
	if (ctx.midi.connected() && (!(await S.read(T)) || !(await S.read(U, null, params.map((q) => q.name)))))
		return null;
	return [...dt1(dev, M.modelId, T.base + k, [S.get(T, `User Effect ${pad(k + 1)} Type`), S.get(T, `User Effect ${pad(k + 1)} Type LSB`)], M.addrBytes),
		...params.flatMap((q) => dt1(dev, M.modelId, U.base + q.offset, [S.get(U, q.name)], M.addrBytes))];
}
let efxChosen = 0;
function userEfxPage(ctx) {
	const S = ctx.store, E = ctx.gs.efx, picked = signal();
	const cur = () => (S.get(E, 'EFX Type') === USER_EFX ? S.get(E, 'EFX Type LSB') : null);
	const entry = (k) => h('div', { class: 'it' + (efxChosen === k ? ' sel' : ''), key: k,
		onclick: () => { efxChosen = k; picked.emit(); }, ondblclick: () => loadUserEfx(ctx, k) },
	h('span', { class: 'n' }, `${pad(k + 1)}x`), h('span', {}, (userEfxSource(ctx, k) || {}).name || '—'), h('span', { class: 'c' }, cur() === k ? '◀' : ''), h('span'));
	const list = live([watchStore(S, efxTypes(ctx)), watchStore(S, E)], () => h('div', { class: 'lib', style: { gridTemplateRows: 'repeat(16, auto)' } },
		range(64).map((k) => live(watchSignal(picked), () => entry(k), { lazy: true }))));
	const now = live(watchStore(S, E), () => {
		const msb = S.get(E, 'EFX Type'), lsb = S.get(E, 'EFX Type LSB');
		const t = msb === USER_EFX ? userEfxSource(ctx, lsb) : typeOf(ctx, msb, lsb);
		return h('span', { class: 'hint' }, `The insertion effect now: ${msb === USER_EFX ? `User Effect ${pad(lsb + 1)}x, ` : ''}${t ? t.name : `${msb}:${lsb}`}.`);
	});
	return [listSection('USER EFFECTS', '64, each an insertion effect’s type and parameters, named by its type', list),
		h('div', { class: 'grid' },
			h('button', { class: 'on', title: 'Choose the selected User Effect as the insertion effect (double-click does the same)',
				onclick: () => loadUserEfx(ctx, efxChosen) }, 'LOAD'),
			h('button', { class: 'warm', title: 'Store the insertion effect in the selected User Effect',
				onclick: () => writeUserEfx(ctx, efxChosen) }, 'WRITE'),
			platform.writePath ? h('button', { disabled: !ctx.midi.reaches(), title: 'All 64 into a new file, as the unit sends them',
				onclick: () => newFileDialog(ctx, { start: 'userEfx', name: `${ctx.machine.title} user effects.syx` }) }, 'EXPORT ALL…') : null, now)];
}
// LIBRARY's page of the User Effects, beside the sources (library.js: machine.libraryFiles)
export const scUserEffects = { group: 'MEMORY', pages: { 'User Effects': {
	// (the unit's own memory: greyed while it is out of reach)
	unit: true,
	build: userEfxPage,
	reads: (ctx) => [efxTypes(ctx), { at: ctx.gs.efx, only: ['EFX Type', 'EFX Type LSB'] }],
} } };
