// The SC-880's patches and performances, listed on LIBRARY and picked by the mode bar's name on the PATCH and
// PERFORMANCE tabs: a patch is parts A01 to A06 with the effects, a performance all 32 parts; either is loaded into
// the temporary area by the setup's two bytes at 00 00 00, its bank the bank select that chooses it
// (machine.patchBanks: 50H and 51H the preset and user patches, 60H and 61H the preset and user performances), and
// the unit reads them back as the sound last loaded.
// The user memories are the unit's own under model ID 45H (ctx.user: maps/sc880u.json), each laid out as the
// temporary area's blocks: their names are read there, and WRITE copies the temporary area into one, block by block.
// The unit lists its preset patches' names (0C 00 05, library_sc.js); its eight preset performances' are the
// machine's (machine.presetPerformances).  Before each kind's first preset is a blank one, P-000 (slot -1 here), which
// bank 00 and number 00 load in whichever mode the unit is in, and which reads back so.

import { h, section, live, signal, watchSignal, watchStore } from './ui.js';
import { platform } from './platform.js';
import { view } from './view.js';
import { presetNames, presetsBusy, readPresetNames, loaded, loadSound } from './library_sc.js';
import { sc } from './families/sc.js';

const range = (n) => Array.from({ length: n }, (_, i) => i);
// a bank's slots: the presets from the blank one at -1
const slots = (K, g) => (g ? range(K.count) : [-1, ...range(K.count)]);
const BLANK = 'SC-880';
const pad = (n, w = 3) => String(n).padStart(w, '0');

// a user memory's top block and its common (the block that holds the name), in the 45H map
const userTop = (ctx, K, k) => ctx.user.map.top(K.top(k));
const userCommon = (ctx, K, k) => ctx.user.map.child(userTop(ctx, K, k), K.common);
function userName(ctx, K, k) {
	const U = ctx.user.store, at = userCommon(ctx, K, k);
	return U.leaf(at).seen ? U.name(at, 16) : '';
}

// a group's blocks in the temporary area, as a user memory names them: its common blocks, then its parts
const commonOf = (G, g, x = '') => [['System', G.system], ['Common', G.common], ['EQ', G.eq], ['EFX', G.efx]]
	.map(([n, at]) => [`${n}${x}`, g ? G.atGroup(at, 1) : at]);
const partsOf = (G, g, n, x = '') => range(n).flatMap((k) => {
	const p = g * 16 + k;
	return [[`Part ${x}${k + 1}`, G.part(p)], [`Part ${x}${k + 1} Controllers`, G.ctrl(p)], [`Part ${x}${k + 1} Extension`, G.ext(p)]];
});

// The two kinds: their banks, their slots, their names, and what a user memory holds, from the temporary area (each
// [its block's name, the temporary area's block])
const KINDS = {
	patch: {
		label: 'Patches', count: 128, key: 'patch', banks: (ctx) => [ctx.machine.patchBanks.preset, ctx.machine.patchBanks.user],
		top: (k) => `User Patch (${pad(k + 1)})`, common: 'Common',
		name: (ctx, g, k) => (g ? userName(ctx, KINDS.patch, k) : k < 0 ? BLANK : (presetNames(ctx) || [])[k] || ''),
		what: 'a patch: parts A01 to A06 and the effects', holds: 'its system, effects and parts A01 to A06',
		sources: (G) => [...commonOf(G, 0), ...partsOf(G, 0, 6)],
	},
	performance: {
		label: 'Performances', count: 8, key: 'performance', banks: (ctx) => [ctx.machine.perfBanks.preset, ctx.machine.perfBanks.user],
		top: (k) => `User Performance (${k + 1})`, common: 'Common A',
		name: (ctx, g, k) => (g ? userName(ctx, KINDS.performance, k) : k < 0 ? BLANK : ctx.machine.presetPerformances[k]),
		what: 'a performance: all 32 parts and the effects', holds: 'its system, both groups’ effects and all 32 parts',
		// group B's blocks are group A's at the other group's address
		sources: (G) => [['System', G.setup], ...commonOf(G, 0, ' A'), ...commonOf(G, 1, ' B'), ...partsOf(G, 0, 16, 'A'), ...partsOf(G, 1, 16, 'B')],
	},
};

// the slot chosen in each kind's PRESET and USER lists
const chosen = { patch: [0, 0], performance: [0, 0] };

// What the setup's bank says was loaded, and so the unit's mode: a load by its two bytes reads back 50H, 51H, 60H or
// 61H, but the PATCH key reads back the SC-88Pro's banks, 01H a preset patch and 40H a user one.  The blank preset
// reads back 00 00, as a GS reset leaves it in either mode: it is taken for the blank one of the mode the emulator
// reads from RAM, or else of the tab shown, where blank is asked for.
const BANKS = { 0x50: ['patch', 0], 0x01: ['patch', 0], 0x51: ['patch', 1], 0x40: ['patch', 1], 0x60: ['performance', 0], 0x61: ['performance', 1] };
const ramMode = () => (platform.panel && platform.panel.mode ? KINDS[platform.panel.mode()] || null : null);
function current(ctx, blank = false) {
	const L = loaded(ctx), b = L && BANKS[L[0]];
	if (b)
		return { K: KINDS[b[0]], g: b[1], k: L[1] };
	const S = ctx.store, at = ctx.gs.setup, K = blank && (ramMode() || TABS[ctx.state.mode]);
	return K && S.leaf(at).seen && !S.get(at, 'Patch Bank') && !S.get(at, 'Patch Number') ? { K, g: 0, k: -1 } : null;
}
const isCurrent = (ctx, K, g, k) => { const c = current(ctx, true); return !!c && c.K === K && c.g === g && c.k === k; };
// the tab of each kind, and each kind's sound last seen loaded ([PRESET or USER, slot]), which its tab loads again
// when the unit is in the other mode: until one is seen, the ones the unit starts on (U-001 and P-1)
const TABS = { PATCH: KINDS.patch, PERFORMANCE: KINDS.performance };
const tabOf = (K) => (K === KINDS.patch ? 'PATCH' : 'PERFORMANCE');
const last = { patch: [1, 0], performance: [0, 0] };
const num = (g, k) => `${g ? 'U' : 'P'}-${pad(k + 1)}`;
const noun = (K) => (K === KINDS.patch ? 'patch' : 'performance');

// a sound into the temporary area; the blank one by 00 00 once the unit is in its kind's mode, put there by the kind's
// first preset where it is not (or where the editor cannot tell)
async function send(ctx, K, g, k, what) {
	if (k >= 0)
		return loadSound(ctx, K.banks(ctx)[g], k, what);
	const c = current(ctx);
	if ((ramMode() || (c && c.K)) !== K) {
		await loadSound(ctx, K.banks(ctx)[0], 0, what);
		await platform.sleep(300);
	}
	await loadSound(ctx, 0, 0, what);
}

async function load(ctx, K, g, k) {
	if (ctx.dirty() && !(await platform.confirm('Drop the edits to the temporary area and load another sound?')))
		return;
	await send(ctx, K, g, k, `${noun(K) === 'patch' ? 'Patch' : 'Performance'} ${num(g, k)}`);
	last[K.key] = [g, k];
}

let writing = false;
// the temporary area into user memory k, block by block: each block read from the unit, its parameters set by name in
// the memory's, sent, and its time on the wire waited out (31250 baud: 0.32 ms a byte, a message's own bytes for
// every 32 of data, and a little over)
async function write(ctx, K, k) {
	if (writing)
		return;
	const what = `user ${noun(K)} ${num(1, k)}`;
	if (!(await platform.confirm(`Write the temporary area (${K.holds}) into ${what}?`)))
		return;
	writing = true;
	const S = ctx.store, U = ctx.user.store, M = ctx.user.map, G = ctx.gs, top = userTop(ctx, K, k);
	const plan = K.sources(G).filter(([, src]) => src);
	for (const [i, [name, src]] of plan.entries()) {
		ctx.status(`Writing ${what}: ${name} (${i + 1}/${plan.length})…`);
		await S.read(src);
		const dst = M.child(top, name);
		let bytes = 0;
		U.group(() => {
			for (const q of M.block(dst.id).params)
				if (G.has(src, q.name)) {
					U.set(dst, q.name, S.get(src, q.name), false, true);
					bytes += q.size;
				}
		});
		U.flush();
		await platform.sleep(Math.ceil((bytes + 14 * Math.ceil(bytes / 32)) * 0.32) + 20);
	}
	writing = false;
	ctx.written();
	ctx.status(`The temporary area written into ${what}.`);
	ctx.render(true);
}

// a list of one kind's bank (g: PRESET or USER) on LIBRARY
function listPage(ctx, K, g) {
	const key = K.key;
	const picked = signal();
	const entry = (k) => h('div', { class: 'it' + (chosen[key][g] === k ? ' sel' : ''), key: k,
		onclick: () => { chosen[key][g] = k; picked.emit(); }, ondblclick: () => load(ctx, K, g, k) },
	h('span', { class: 'n' }, pad(k + 1)), h('span', {}, K.name(ctx, g, k) || '—'), h('span', { class: 'c' }, isCurrent(ctx, K, g, k) ? '◀' : ''), h('span'));
	const watch = [watchSignal(picked), ...(g ? range(K.count).map((k) => watchStore(ctx.user.store, userCommon(ctx, K, k))) : [])];
	const list = h('div', { class: 'lib', style: { gridTemplateRows: `repeat(${Math.ceil(slots(K, g).length / 4)}, auto)` } },
		slots(K, g).map((k) => live(watch, () => entry(k), { lazy: true })));
	const off = !ctx.midi.connected();
	const buttons = g
		? [h('button', { class: 'warm', disabled: off || writing, title: 'Store the temporary area in the selected slot',
			onclick: () => write(ctx, K, chosen[key][g]) }, 'WRITE'),
		h('span', { class: 'hint' }, 'Names as the unit keeps them.')]
		: K === KINDS.patch
			? [h('button', { disabled: off || presetsBusy(), onclick: () => readPresetNames(ctx) }, presetNames(ctx) ? 'READ NAMES AGAIN' : 'READ NAMES'),
				h('span', { class: 'hint' }, 'Names as the unit lists them, kept by the editor.')]
			: [];
	return [section(`${['PRESET', 'USER'][g]} ${K.label.toUpperCase()}`, `${K.count}, each ${K.what}`, list),
		h('div', { class: 'grid' },
			h('button', { class: 'on', title: 'The selected sound into the temporary area (double-click does the same)',
				onclick: () => load(ctx, K, g, chosen[key][g]) }, 'LOAD'), ...buttons)];
}

function reads(ctx, K, g) {
	const out = [{ at: ctx.gs.setup, only: ['Patch Bank', 'Patch Number'] }, { at: ctx.gs.common, n: 16 }];
	if (K === KINDS.patch && !g && !presetNames(ctx))
		platform.timer(() => readPresetNames(ctx), 50);
	if (g)
		out.push(...range(K.count).map((k) => ({ at: userCommon(ctx, K, k), n: 16, store: ctx.user.store })));
	return out;
}

// LIBRARY's lists, a group a kind (library_sc.js: machine.libraryLists)
const listsOf = (K) => [K.label.toUpperCase(), [0, 1].map((g) => [`${['Preset', 'User'][g]} ${K.label}`,
	{ build: (ctx) => listPage(ctx, K, g), reads: (ctx) => reads(ctx, K, g) }])];
export const sc880Lists = [listsOf(KINDS.performance), listsOf(KINDS.patch)];

// The picker the mode bar's name opens on PERFORMANCE and PATCH: a tab a bank (USER first, and open unless a preset is
// loaded), a search, the list; a click loads the sound (the edits dropped, asked once), a double-click loads and
// closes.  USER's names are read as it opens.
const pk = { filter: '' };
function picker(ctx, K) {
	const c = current(ctx, true);
	let g = c && c.K === K && c.g === 0 ? 0 : 1, alive = true, asked = false, scrolled = false;
	const isLoaded = (k) => isCurrent(ctx, K, g, k);
	const choose = async (k) => {
		scrolled = true;
		if (!asked && ctx.dirty() && !(await platform.confirm('Drop the edits to the temporary area and load another sound?')))
			return;
		asked = true;
		await send(ctx, K, g, k, `${noun(K) === 'patch' ? 'Patch' : 'Performance'} ${num(g, k)}`);
		chosen[K.key][g] = k;
		last[K.key] = [g, k];
		d.update();
	};
	const list = () => {
		const f = pk.filter.trim().toLowerCase();
		return slots(K, g).flatMap((k) => {
			const n = K.name(ctx, g, k) || '';
			if (f && !n.toLowerCase().includes(f) && !(/^\d+$/.test(f) && Number(f) === k + 1))
				return [];
			const sel = isLoaded(k);
			return [h('div', { class: 'it' + (sel ? ' sel' : ''), key: `${g}:${k}`, reveal: sel && !scrolled,
				onclick: () => choose(k), ondblclick: () => d.close() },
			h('span', { class: 'n' }, num(g, k)), h('span', {}, n || '—'), h('span'))];
		});
	};
	const build = () => [h('h3', {}, `The ${noun(K)}`),
		h('div', { class: 'grid' }, [1, 0].map((i) => h('button', { class: i === g ? 'on' : '', onclick: () => { g = i; read(); } }, ['PRESET', 'USER'][i]))),
		h('div', { class: 'grid', style: { margin: '8px 0' } },
			h('input', { type: 'text', placeholder: 'Search name or number', value: pk.filter, spellcheck: 'false', autofocus: true,
				oninput: (e) => { pk.filter = e.value; d.update(); } })),
		h('div', { class: 'wavelist' }, list()),
		h('div', { class: 'grid', style: { marginTop: '10px' } }, h('span', { style: { flex: 1 } }), h('button', { class: 'on', onclick: () => d.close() }, 'Close'))];
	// the names shown: USER's from the unit, a memory at a time, the presets' patch names once
	const read = async () => {
		d.update();
		if (!ctx.midi.connected())
			return;
		if (!g) {
			if (K === KINDS.patch && !presetNames(ctx)) {
				await readPresetNames(ctx);
				alive && d.update();
			}
			return;
		}
		const U = ctx.user.store;
		for (let k = 0; k < K.count && alive && g; k++)
			if (!U.leaf(userCommon(ctx, K, k)).seen) {
				await U.read(userCommon(ctx, K, k), 16);
				alive && d.update();
			}
	};
	const d = view.dialog(build, { cls: 'wide', onClose: () => { alive = false; ctx.reload(); } });
	read();
}

// what the mode bar's name does on each tab
export const sc880Pick = {
	patch: (ctx) => ({ title: 'Choose the patch loaded into the temporary area', run: () => picker(ctx, KINDS.patch) }),
	performance: (ctx) => ({ title: 'Choose the performance loaded into the temporary area', run: () => picker(ctx, KINDS.performance) }),
};

// The SC-880's ways: a Sound Canvas's, with a patch mode and a performance mode, which the PATCH and PERFORMANCE tabs
// follow as an XV's do.  The unit's mode is the kind of sound it last loaded (current): read on a refresh, and followed
// by the tabs when the editor connects and after a mode switch it heard; choosing either tab loads that kind's sound
// last seen where the unit is in the other mode or one it does not say, as its PERFORM and PATCH keys do.
async function readMode(ctx) {
	await ctx.store.read(ctx.gs.setup, null, ['Patch Bank', 'Patch Number']);
	const c = current(ctx);
	if (c)
		last[c.K.key] = [c.g, c.k];
	return c;
}
async function follow(ctx) {
	const c = await readMode(ctx);
	if (c && TABS[ctx.state.mode])
		ctx.state.mode = tabOf(c.K);
}
export const sc880Family = {
	...sc,
	async connect(ctx) {
		if (!(await sc.connect(ctx)))
			return false;
		await follow(ctx);
		return true;
	},
	readMode,
	follow,
	async enter(ctx, tab) {
		const K = TABS[tab];
		if (!K || !ctx.midi.connected())
			return;
		// the mode the emulator reads from RAM, else the setup's (after a GS reset its bank reads 00 in either mode,
		// which is taken to be the other one)
		const ram = platform.panel && platform.panel.mode ? platform.panel.mode() : null;
		const now = ram ? KINDS[ram] : ((await readMode(ctx)) || {}).K;
		if (now === K)
			return;
		if (ctx.dirty() && !(await platform.confirm(`Drop the edits to the temporary area and put the unit in ${noun(K)} mode?`))) {
			if (now)
				ctx.state.mode = tabOf(now);
			return;
		}
		const [g, k] = last[K.key];
		await send(ctx, K, g, k, `${noun(K) === 'patch' ? 'Patch mode: patch' : 'Performance mode: performance'} ${num(g, k)}`);
		await platform.sleep(300);
	},
};
