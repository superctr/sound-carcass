// The partials in the XV-5080's sample memory, by number, with their names: what a Multi-Partial Patch's split keys
// name.  The sample memory is a heap of blocks in the SIMMs, each a header of six cells {next, key, size} (big-endian
// longs) and its data; a partial's key is 0x10000 + its number, and its data starts with its 16-character name.  The
// firmware keeps 1024 chains of blocks in its DRAM, one for each value of a key's low ten bits, the head of each a
// cell address in the wave space; a chain is followed one link at a time for every chain at once.

import { platform } from '../platform.js';
import { u32 } from './memory.js';

// the chains' heads (1024 longs), in the firmware's DRAM, and where the sample memory's cells may lie
const XV5080 = { heads: 0x01045D30, chains: 1024, cells: [0x0C000000, 0x10000000] };
const HEADER = 14;

// a halfword of a cell read: the platform gives a 16-bit read's bytes in one order or the other
const order = (b) => (b[4] === 0 && (b[5] === 1 || b[5] === 2) ? 'be' : b[5] === 0 && (b[4] === 1 || b[4] === 2) ? 'le' : null);
const cellsOf = (b, o) => Array.from({ length: b.length / 2 }, (_, i) => (o === 'be' ? (b[2 * i] << 8) | b[2 * i + 1] : b[2 * i] | (b[2 * i + 1] << 8)));

// Map of number -> name, or null where the machine's memory cannot be read
export async function readPartials(model) {
	if (model !== 'xv5080' || !platform.read)
		return null;
	const [heads] = await platform.read([['program', XV5080.heads, XV5080.chains * 4, 8]]);
	const inside = (a) => a >= XV5080.cells[0] && a < XV5080.cells[1];
	let todo = Array.from({ length: XV5080.chains }, (_, k) => u32(heads, 4 * k)).filter(inside);
	const names = new Map(), seen = new Set();
	let o = null;
	for (let round = 0; todo.length && round < 64; round++) {
		todo = todo.filter((a) => !seen.has(a));
		todo.forEach((a) => seen.add(a));
		const got = await platform.read(todo.map((a) => ['wave', a, HEADER, 16]));
		const next = [];
		got.forEach((b) => {
			o = o || order(b);
			if (!o)
				return;
			const c = cellsOf(b, o);
			const link = ((c[0] << 16) | c[1]) >>> 0, key = ((c[2] << 16) | c[3]) >>> 0;
			if (key >>> 16 === 1 && (key & 0xffff) >= 1 && (key & 0xffff) <= 4096)
				names.set(key & 0xffff, String.fromCharCode(...c.slice(6, 14).flatMap((v) => [v >> 8, v & 0xff]))
					.replace(/[^\x20-\x7e]/g, ' ').replace(/\s+$/, ''));
			if (inside(link))
				next.push(link);
		});
		todo = next;
	}
	return new Map([...names].sort((a, b) => a[0] - b[0]));
}
