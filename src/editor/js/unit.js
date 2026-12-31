// The unit's side of the shell: what the sound tabs edit, the channel it plays on, and the unit's mode followed and
// set.  The unit follows the mode tabs, as its mode buttons: PERFORMANCE and GM are sound modes of their own; PATCH
// and RHYTHM are the patch mode with a patch or a rhythm set chosen on an XV, a JV's patch mode and the
// performance's rhythm part.  The family says which mode each tab is (families/).  A machine without an address map
// has no mode to follow.

import { platform } from './platform.js';

const SOUND_TABS = ['PATCH', 'PERFORMANCE', 'MULTITIMBRE', 'RHYTHM', 'GM'];

export const singular = (kind) => ({ PATCHES: 'patch', PROGRAMS: 'program', PERFORMANCES: 'performance', MULTITIMBRES: 'multitimbre', 'RHYTHM SETS': 'rhythm set',
	SETUPS: 'setup', INSTRUMENTS: 'instrument', 'DRUM SETS': 'drum set', COMBINATIONS: 'combination', 'DRUM KITS': 'drum kit' }[kind]);

// what the sound tabs edit: a kind of sound, and the part it belongs to (null for the patch mode's buffers and the
// performance or multitimbre itself); null on the other tabs
export function editing(ctx) {
	const { state, machine: { family: F } } = ctx;
	// a family of its own ways (a Studio Canvas: a part's patch or rhythm set, on the PART pages)
	if (ctx.map && F.editing)
		return F.editing(ctx);
	// a Sound Canvas's temporary patch is the unit's whole state, kept in no slot
	if (!ctx.map || !F.soundMode)
		return null;
	if (state.mode === 'PATCH')
		return { kind: 'PATCHES', part: null };
	if (state.mode === 'RHYTHM')
		return { kind: 'RHYTHM SETS', part: F.rhythmPart(ctx) };
	if (!(ctx.machine.multis || {})[state.mode])
		return null;
	if (ctx.part == null)
		return { kind: ctx.multi === 'Multitimbre' ? 'MULTITIMBRES' : 'PERFORMANCES', part: null };
	return { kind: F.playsRhythm(ctx, ctx.part) ? 'RHYTHM SETS' : 'PATCHES', part: ctx.part };
}

// The keyboard below on Auto plays what is being edited, on the page in front: the part, patch, rhythm set, timbre or
// combination row there.  heard(ctx) says where that is heard: { ch } a channel (null: nothing plays it, and nothing
// is played), or { part } a performance's part, on its channel.  The page's own where it says (DRUM: the part that
// plays the drum map or the User Drum Set), then the family's.
function heard(ctx) {
	const { state, map, store, sys, N, machine: { family: F } } = ctx;
	const page = ctx.modes && ctx.modes[state.mode];
	if (page && page.channel)
		return { ch: page.channel(ctx) };
	if (state.mode === 'GM')
		return { ch: state.gsPart };
	if (!map)
		return { ch: 0 };
	// a family with a way of its own (a Studio Canvas: the part chosen, on its port)
	if (F.channel)
		return { ch: F.channel(ctx) };
	// a Sound Canvas's part chosen on its pages, on its channel (part 1's while it has none)
	// (on its group's port: channels from 16 on are the later ports', midi.note)
	if (!F.soundMode) {
		const G = ctx.gs, p = Math.min(state.gsPart, G.parts - 1), ch = store.get(G.part(p), 'Rx. Channel');
		return { ch: G.group(p) * 16 + (ch < 16 ? ch : 0) };
	}
	// a JV's rhythm set is a performance part's, heard on that part's channel
	const jvRhythm = state.mode === 'RHYTHM' && F.soundMode.RHYTHM === F.soundMode.PERFORMANCE;
	// a tab of parts, or another tab while the unit plays one (an XV in performance mode)
	const multis = ctx.machine.multis || {};
	const playing = Object.keys(multis).some((t) => F.soundMode[t] === state.soundMode || (F.keeps && F.keeps(t, state.soundMode)));
	if (jvRhythm || !!multis[state.mode] || (!['PATCH', 'RHYTHM'].includes(state.mode) && playing))
		return { part: jvRhythm ? F.rhythmPart(ctx) : state.part };
	// the patch mode's (or the rhythm mode's) channel, where the family may name a part's instead ({ part })
	const c = F.patchChannel ? F.patchChannel(ctx) : store.get(sys, N.patchChannel);
	return c != null && typeof c === 'object' ? c : { ch: c };
}

// the channel of what is being edited, which the keyboard below plays on Auto; null where nothing plays it
export function channel(ctx) {
	const w = heard(ctx);
	return w.part != null ? ctx.store.get(ctx.partAt(w.part), ctx.N.partChannel) : w.ch;
}

// what Auto's channel is read from beside a sound page's own blocks (the system before it): a part's, where the sound
// edited off a tab of parts is heard on one (a JV's rhythm set on its rhythm part's channel)
export function channelReads(ctx) {
	const { state, map, machine: { family: F } } = ctx;
	if (!map || !F.soundMode || (ctx.machine.multis || {})[state.mode])
		return [];
	const w = heard(ctx);
	return w.part != null ? [ctx.partAt(w.part)] : [];
}

// the GM modes among the system's sound modes, and the one to take: the one the editor last knew, else GM2 (GM on a
// JV-1080)
function gmMode(ctx) {
	const { map, store, sys, N } = ctx;
	const p = map.param(sys.id, N.soundMode);
	const gms = p.fmt.labels.map((l, i) => [l, p.min + i]).filter(([l]) => /^G[MS]/.test(l)).map(([, v]) => v);
	const cur = store.get(sys, N.soundMode);
	return { p, cur, want: gms.includes(cur) ? cur : gms.includes(3) ? 3 : gms[0] };
}

// the unit put in the mode a tab is; MACHINE leaves it in the one it is in.  True where it chose another sound into the
// patch mode's edit buffer for it (an XV's RHYTHM tab its rhythm set), which takes the place of the one there
export async function unitMode(ctx, m) {
	const { midi, store, sys, N, state, machine: { family: F } } = ctx;
	if (m === 'MACHINE')
		return;
	// a family that puts the unit in a tab's mode its own way (a Studio Canvas: native mode)
	if (ctx.map && F.enter)
		return F.enter(ctx, m);
	if (!ctx.map || !midi.connected() || !F.soundMode)
		return;
	// every tab but GM reads the unit, which a JV in a GM mode does not answer: woken first (LIBRARY's USER names too)
	if (await F.wake(ctx, m))
		state.soundMode = store.get(sys, N.soundMode);
	if (!SOUND_TABS.includes(m))
		return;
	const cur = store.get(sys, N.soundMode);
	// a tab whose mode the unit is in already, under another number (the Fantom's multitimbre in a GM mode)
	const want = m === 'GM' ? gmMode(ctx).want : F.keeps && F.keeps(m, cur) ? cur : F.soundMode[m];
	// sent whether or not the editor takes the unit to be in it already: its panel may have changed the mode unseen,
	// and the same mode again leaves the edit buffers as they are
	let changed = cur !== want;
	store.set(sys, N.soundMode, want, false, true);
	const chose = !!F.select(ctx, m, want);
	if (chose)
		changed = true;
	store.flush();
	state.soundMode = want;
	if (changed)
		await platform.sleep(250);
	// a family that takes the unit further than its sound mode (the JV-1080's RHYTHM key)
	if (F.entered)
		await F.entered(ctx, m);
	return chose;
}

// what the unit says it is on, read before READ or WRITE acts on it: the system, and the part's selection
export async function readSelection(ctx, ed) {
	const { midi, store, sys, map } = ctx;
	if (!map || !midi.connected())
		return;
	await store.read(sys);
	if (ed.part != null)
		await store.read(ctx.partAt(ed.part));
}

// the unit's mode and the patch or performance it is on
export async function readSystem(ctx) {
	if (!ctx.map || !ctx.midi.connected())
		return;
	const F = ctx.machine.family;
	if (!F.soundMode) {
		await ctx.store.read(ctx.sys, null, F.sysParams);
		// a family that reads its mode its own way (a Studio Canvas's multitimbre names it)
		if (F.readMode)
			await F.readMode(ctx);
		return;
	}
	await ctx.store.read(ctx.sys);
	// the system's channels, where the sound mode is apart from them (the Fantom's setup)
	for (const at of F.sysMore ? F.sysMore(ctx.map) : [])
		await ctx.store.read(at);
	ctx.state.soundMode = ctx.store.get(ctx.sys, ctx.N.soundMode);
}

// the unit taken to be in a GM mode, which one it does not say (or a mode switch it heard does: 'gm1', 'gm2', 'gs'):
// kept as the system's Sound Mode without a message
export function inGmMode(ctx, kind = null) {
	const { store, sys } = ctx;
	const { p, want } = gmMode(ctx);
	const named = { gm1: /^GM1?$/, gm2: /^GM2/, gs: /^GS/ }[kind];
	const heard = named ? p.fmt.labels.findIndex((l) => named.test(l)) : -1;
	store.encode(store.leaf(sys).bytes, p, heard >= 0 ? p.min + heard : want);
	ctx.status('The unit is in a GM mode, where it answers no requests: the GM tab is shown.');
}

// the tab that matches the unit's mode, when the editor is on a sound tab
export function followUnit(ctx) {
	const { state, map, sys, N, machine: { family: F } } = ctx;
	if (!map || !F.soundMode || !SOUND_TABS.includes(state.mode))
		return;
	const v = state.soundMode;
	const p = map.param(sys.id, N.soundMode);
	// a GM mode on the GM tab, where the machine has one (the Fantom's are its multitimbre's)
	const mode = /^G[MS]/.test(p.fmt.text(v)) && ctx.modes.GM ? 'GM' : F.tabFor(ctx, v);
	if (ctx.modes[mode])
		state.mode = mode;
}

// a sound mode switch the unit heard (a song's GS Reset, a sequencer's GM2 System On: midi.modeSwitch), followed
// while the editor is on a sound tab: the tab that matches the mode the unit is now in, the unit sent nothing.  An XV
// or a JV says its mode in its system, and answers nothing in a GM mode; a family of its own ways asks its own (a
// Studio Canvas: its multitimbre's name; a Korg, whose sound tabs are its own (F.soundTab), its mode).  True when the
// tab changed.
export async function followHeard(ctx, kind) {
	const { state, midi, store, sys, N, machine: { family: F } } = ctx;
	if (!ctx.map || !midi.connected() || !(SOUND_TABS.includes(state.mode) || (F.soundTab && F.soundTab(ctx, state.mode))) || !ctx.modes)
		return false;
	const was = state.mode;
	// the unit given a moment to switch
	await platform.sleep(300);
	if (F.follow)
		await F.follow(ctx);
	else if (F.soundMode) {
		if (!(await store.read(sys)) && ['gm1', 'gm2', 'gs'].includes(kind))
			inGmMode(ctx, kind);
		state.soundMode = store.get(sys, N.soundMode);
		followUnit(ctx);
	} else
		return false;
	return state.mode !== was;
}
