// What the editor reads and sets straight in the machine it runs on, rather than asks of the unit by MIDI.  Every
// reach of the emulated machine but MIDI and the host's own pages (the panel, MACHINE, the library) goes through here.
// The host calls it makes, the whole of what a host offers the editor beyond MIDI for it:
//   platform.read(reqs)                  the machine's memory, [[space, address, count, width]] -> bytes each
//   platform.panel.mode()                the unit's sound mode as the firmware keeps it ('patch', 'performance', ...)
//   platform.panel.slot(kind)            the patch, performance or rhythm set the firmware is on, as a number
//   platform.board(socket)               a fitted board's image read: its waves and banks
//   platform.machine('unit-setting KEY [VALUE]')
//                                        a setting the emulated unit keeps in its memory, read or set
//
// A family says what it can read as a thing: { reads(ctx) -> [[space, address, count, width]], take(bytes, ctx) ->
// its value, or null where the memory is not as the family expects it }, the spaces the host's ('cpu', 'wave',
// 'card').  get(ctx, thing, midi) answers it from the memory where the editor runs on the emulated unit and take
// holds, else by midi() (the family's way over MIDI; null without one).

import { platform } from './platform.js';

// whether the editor runs on the emulated unit, whose memory it may read (ctx.midiOnly: a scenario's, as for a unit
// that is not)
export const emulated = (ctx) => !ctx.midiOnly && !!platform.read && !!ctx.run && ctx.run.model === ctx.model;

// the bytes of each read, or null where the editor runs on no emulated unit or the host could not read them
export async function memory(ctx, reqs) {
	if (!emulated(ctx))
		return null;
	try {
		return await platform.read(reqs);
	} catch (err) {
		return null;
	}
}

// (a take that throws, on memory not as it expects, is taken as null: MIDI's way then)
export async function get(ctx, thing, midi = null) {
	const got = thing ? await memory(ctx, thing.reads(ctx)) : null;
	let v = null;
	try {
		v = got ? thing.take(got, ctx) : null;
	} catch (err) {
		v = null;
	}
	return v != null ? v : midi ? midi() : null;
}

// The unit's sound mode and the sound it is on, as the firmware keeps them in its RAM, where the host reads them
// (null where it does not): what a unit that reports neither over MIDI is on
export const readsMode = () => !!(platform.panel && platform.panel.mode);
export const ramMode = () => (readsMode() ? platform.panel.mode() : null);
export const ramSlot = (kind) => (platform.panel && platform.panel.slot ? platform.panel.slot(kind) : null);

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

// whether the host keeps the emulated unit's settings: the editor on the emulated unit, and a host that answers
// requests
export const keepsSettings = (ctx) => emulated(ctx) && !!platform.machine;

// a setting the emulated unit keeps in its memory, which its firmware reads as it starts: { value, wanted } as the
// host has it, the host's { error } where it refuses, or null where it keeps none; with a value, that value set (held
// for the next start, or written at once where the host does so)
export const setting = (ctx, key, value = null) =>
	(keepsSettings(ctx) ? ask(value == null ? `unit-setting ${key}` : `unit-setting ${key} ${value}`) : null);
