// What the editor reads and sets straight in the machine it runs on, rather than asks of the unit by MIDI.  Every
// reach of the emulated machine but MIDI and the host's own pages (the panel, MACHINE, the library) goes through here.
// The host calls it makes, the whole of what a host offers the editor beyond MIDI for it:
//   platform.unit.param(name)            a fact of the unit's state by name: its sound mode, the sound it is on,
//                                        its channel
//   platform.unit.region(name, offset, count)
//                                        a part of the unit's memory by name, where the host knows the firmware
//   platform.board(socket)               a fitted board's image read: its waves and banks
//   platform.panel.lamps(), platform.machine('card-in'), ('pcm-in')
//                                        the cards in the unit's slots
//   platform.machine('unit-setting KEY [VALUE]')
//                                        a setting the emulated unit keeps in its memory, read or set
//
// The editor holds no address of a machine's memory: what it reads there has a name, and the host knows where a
// firmware keeps it.

import { platform } from './platform.js';

// whether the editor runs on the emulated unit, which tells it things beside MIDI (ctx.midiOnly: a scenario's, as for
// a unit that is not)
export const emulated = (ctx) => !ctx.midiOnly && !!platform.unit && !!ctx.run && ctx.run.model === ctx.model;

// A fact of the unit's state by its name, as the host tells it where it runs the unit (platform.unit.param), null
// where it does not or does not know the unit's firmware: what the unit reports none of over MIDI.
//   'play-mode'            the sound mode: 'patch', 'performance', 'rhythm', 'gm', 'multitimbre'
//   'patch-number', 'performance-number', 'rhythm-number'
//                          the sound each mode is on, as a number from 0 (a JV's: 64 a bank)
//   'omni', 'receive-channel'
//                          whether the unit takes every channel (0 or not), and the channel it takes (from 0)
//   'performance-number', 'patch-group', 'patch-group-id', 'patch-in-group'
//                          the sound each mode chose, as a JV-1080's system numbers it
// unitTells: whether a host tells the sound mode (the editor then follows the unit's mode without asking it).
// With a context, only where the editor runs on that emulated unit (a number read from its memory is this unit's).
export const unitTells = () => !!(platform.unit && platform.unit.modes);
export const unitParam = (name, ctx = null) => (platform.unit && platform.unit.param && (!ctx || emulated(ctx)) ? platform.unit.param(name) : null);

// The sound each mode chose, as the host reads it from the firmware's memory where the unit tells none of it by
// itself (a JV-1080's dial sends nothing, even with Tx Edit on), put into the editor's copy of the unit's system as the
// unit holds it, nothing sent and nothing to undo.  Whether any was read.
const HELD = [
	['performance-number', 'Performance number'], ['patch-group', 'Patch mode patch group'], ['patch-group-id', 'Patch mode patch group ID'],
	['patch-in-group', 'Patch mode patch number'],
];
export function takeHeld(ctx) {
	if (!emulated(ctx) || !ctx.sys || !ctx.map)
		return false;
	let any = false;
	for (const [n, p] of HELD) {
		const v = unitParam(n, ctx);
		if (v != null && ctx.map.has(ctx.sys.id, p)) {
			ctx.store.local(ctx.sys, p, v);
			any = true;
		}
	}
	return any;
}

// A part of the unit's memory by its name, as the host gives it (platform.unit.region).  The host knows where a
// firmware keeps a region and how long it is; the editor its name and its layout, and so how long it takes the region
// to be: `size`, the whole region's bytes as the reader's layout has them.  Answered are `count` bytes from `offset`
// on (the whole region without them), exactly; or null where the editor runs on no emulated unit, the unit has no
// such region, or its memory is not as the host expects it (a firmware it does not know).
//   'user-programs', 'user-patches', 'preset-patches'
//                          what the unit keeps of that kind, one after the other in its own order
// Where the host has the region at another size than the reader's, the two disagree on the layout: nothing is given
// (bytes cut at the wrong places would pass for values), and the disagreement is kept as a fault (regionFaults),
// said in the status line once and failing every scenario run on that unit (scripting.js).
// Raw memory (a region whose size is no layout's) is read with a `size` of null, a stretch at a time; its base
// (unitRegionAt) is what the unit's own pointers call its first byte.  A layout's region asked for as raw, or a raw
// one by a size, is a fault too.
export const regionFaults = [];
function fault(ctx, said) {
	if (regionFaults.includes(said))
		return;
	regionFaults.push(said);
	if (ctx.status)
		ctx.status(said);
}
async function held(ctx, name, offset, count) {
	if (!emulated(ctx) || !platform.unit || !platform.unit.region)
		return null;
	try {
		const got = await platform.unit.region(name, offset, count);
		return got && got.size ? got : null;
	} catch (err) {
		return null;
	}
}
export async function unitRegion(ctx, name, size, offset = 0, count = size - offset) {
	const got = await held(ctx, name, offset, count);
	if (!got)
		return null;
	if ((size == null) === got.fixed) {
		fault(ctx, `The unit’s memory '${name}' is ${got.fixed ? 'laid out in records' : 'raw memory'} and the editor reads it as ${got.fixed ? 'raw memory' : 'records'}: not read from it.`);
		return null;
	}
	if (size != null && got.size !== size) {
		fault(ctx, `The unit’s memory '${name}' is ${got.size} bytes and the editor takes it for ${size}: not read from it.`);
		return null;
	}
	return got.bytes && got.bytes.length === count ? got.bytes : null;
}
// a raw region whole as text, cut at a zero (a title the unit keeps), or null
export async function unitText(ctx, name) {
	const at = await unitRegionAt(ctx, name), b = at ? await unitRegion(ctx, name, null, 0, at.size) : null;
	return b ? String.fromCharCode(...b).replace(/\0[^]*$/, '') : null;
}
// a raw region's { size, base }, or null where the unit holds none
export async function unitRegionAt(ctx, name) {
	const got = await held(ctx, name, 0, 0);
	return got ? { size: got.size, base: got.base } : null;
}

// a fitted board's image as the host reads it (its waves, its banks), or null where it has none to give
export const board = async (socket) => (platform.board ? platform.board(socket) : null);

// the host's answer to a request about the emulated unit, parsed; null where none
function ask(request) {
	if (!platform.machine)
		return null;
	try {
		return JSON.parse(platform.machine(request) || 'null');
	} catch {
		return null;
	}
}

// The emulated unit's card slots as the host has them: { card, pcm }, each the image's path in it where the host
// gives it, else 'in' for a card in the slot as its lamps' answer tells it; '' an empty slot, null where the machine
// has no such slot.  null where the editor runs on no emulated unit
export function slots(ctx) {
	if (!emulated(ctx) || !platform.panel || !platform.panel.lamps)
		return null;
	const l = platform.panel.lamps() || {};
	const held = (slot, request) => {
		if (l[slot] == null)
			return null;
		const a = platform.machine ? ask(request) : null;
		return a && typeof a.path === 'string' ? a.path : l[slot] ? 'in' : '';
	};
	return { card: held('card', 'card-in'), pcm: held('pcm', 'pcm-in') };
}
// fn(now, was) told as a card goes into or out of a slot of the emulated unit (slots), looked at every SLOTS_MS; nothing
// is told over MIDI alone.  Answers a function that stops it
const SLOTS_MS = 250;
export function watchSlots(ctx, fn) {
	let was = slots(ctx), timer = null, on = true;
	const look = () => {
		timer = null;
		if (!on)
			return;
		const now = slots(ctx);
		if (now && was && (now.card !== was.card || now.pcm !== was.pcm))
			fn(now, was);
		was = now || was;
		timer = platform.timer(look, SLOTS_MS);
	};
	timer = platform.timer(look, SLOTS_MS);
	return () => { on = false; if (timer) platform.cancel(timer); };
}

// whether the host keeps the emulated unit's settings: the editor on the emulated unit, and a host that answers
// requests
export const keepsSettings = (ctx) => emulated(ctx) && !!platform.machine;

// a setting the emulated unit keeps in its memory, which its firmware reads as it starts: { value, wanted } as the
// host has it, the host's { error } where it refuses, or null where it keeps none; with a value, that value set (held
// for the next start, or written at once where the host does so)
export const setting = (ctx, key, value = null) =>
	(keepsSettings(ctx) ? ask(value == null ? `unit-setting ${key}` : `unit-setting ${key} ${value}`) : null);
