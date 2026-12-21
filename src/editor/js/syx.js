// Bulk dumps: Roland Data Set messages (DT1) in a .syx file, or in a Standard MIDI File's System Exclusive events,
// read into the sounds they carry and written out from the unit's memory.  What a dump holds is worked out from
// the model's address map, so the same code serves every model: a "sound" is an area of the map whose block is
// made of parameter blocks (a patch, a rhythm set, a performance, the system), and a message belongs to the sound
// whose span holds its address.

import { toAddr, fromAddr } from './map.js';
import { platform } from './platform.js';

const checksum = (bytes) => (128 - (bytes.reduce((a, b) => a + b, 0) % 128)) % 128;

// whether a file's bytes are a Standard MIDI File's, whatever its name
export const isSmf = (bytes) => bytes.length >= 4 && bytes[0] === 0x4d && bytes[1] === 0x54 && bytes[2] === 0x68 && bytes[3] === 0x64;     // MThd

// every exclusive message of a .syx or .mid file
export const exclusivesOf = (bytes) => exclusives(bytes);
function exclusives(bytes) {
	const out = [];
	if (!isSmf(bytes)) {
		for (let i = 0; i < bytes.length; i++) {
			if (bytes[i] !== 0xf0)
				continue;
			let j = i + 1;
			while (j < bytes.length && bytes[j] !== 0xf7)
				j++;
			out.push(bytes.slice(i, j + 1));
			i = j;
		}
		return out;
	}
	// a Standard MIDI File: walk each track's events, keeping the F0 ones (a packet may be split over F7 events)
	let p = 14;
	const vlq = () => { let v = 0, b; do { b = bytes[p++]; v = (v << 7) | (b & 0x7f); } while (b & 0x80); return v; };
	while (p + 8 <= bytes.length) {
		const len = (bytes[p + 4] << 24) | (bytes[p + 5] << 16) | (bytes[p + 6] << 8) | bytes[p + 7];
		const end = p + 8 + len;
		if (String.fromCharCode(...bytes.slice(p, p + 4)) !== 'MTrk') { p = end; continue; }
		p += 8;
		let status = 0, pending = null;
		while (p < end) {
			vlq();
			let st = bytes[p];
			if (st & 0x80) p++; else st = status;
			if (st === 0xff) { p++; const n = vlq(); p += n; continue; }
			if (st === 0xf0 || st === 0xf7) {
				const n = vlq();
				const body = bytes.slice(p, p + n);
				p += n;
				pending = st === 0xf0 ? [0xf0, ...body] : [...(pending || []), ...body];
				if (body[body.length - 1] === 0xf7) { out.push(Uint8Array.from(pending)); pending = null; }
				continue;
			}
			status = st;
			p += (st & 0xf0) === 0xc0 || (st & 0xf0) === 0xd0 ? 1 : 2;
		}
		p = end;
	}
	return out;
}

// a Data Set's fields, or null for another message
function dataSet(m, alen) {
	if (m[1] !== 0x41 || m.length < 10)
		return null;
	const n = m[3] === 0x00 ? 2 : 1;
	const c = 3 + n;
	if (m[c] !== 0x12)
		return null;
	const body = [...m.slice(c + 1, m.length - 2)];
	return { model: [...m.slice(3, c)], device: m[2], addr: toAddr(body.slice(0, alen)), data: body.slice(alen),
		ok: checksum(body) === m[m.length - 2] };
}

// the Data Sets in a file, with the model they name; a model ID is one byte (the JV-1080's 6A, GS's 42) or two
// (00 10); an address four bytes, or a GS map's three (alen)
export function parse(bytes, alen = 4) {
	return exclusives(bytes).map((m) => dataSet(m, alen)).filter(Boolean);
}

// every exclusive message of a file in its order, { bytes }, a Data Set's with its fields and dt1 true
export function messages(bytes, alen = 4) {
	const entry = (m) => {
		const d = dataSet(m, alen);
		return d ? { bytes: m, dt1: true, ...d } : { bytes: m, dt1: false };
	};
	if (isSmf(bytes))
		return exclusives(bytes).map(entry);
	// (a .syx file's bytes between its messages kept as entries of their own, so that it is written back as it was)
	const out = [];
	for (let i = 0; i < bytes.length;) {
		let j = i;
		if (bytes[i] !== 0xf0) {
			while (j < bytes.length && bytes[j] !== 0xf0)
				j++;
			out.push({ bytes: bytes.slice(i, j), dt1: false, gap: true });
		} else {
			j = i + 1;
			while (j < bytes.length && bytes[j] !== 0xf7)
				j++;
			j = Math.min(bytes.length, j + 1);
			out.push(entry(bytes.slice(i, j)));
		}
		i = j;
	}
	return out;
}
// a Data Set's address and data as a map of `alen` address bytes reads them (another model's width than the file
// was first parsed with)
export function fieldsOf(m, alen) {
	return dataSet(m.bytes, alen);
}

// the map's sounds: areas whose block is made of parameter blocks, with their span
export function sounds(map) {
	const extent = new Map();
	const span = (id) => {
		if (extent.has(id))
			return extent.get(id);
		const b = map.block(id);
		let e = b.size || 0;
		for (const x of b.entries || [])
			if (x.block)
				e = Math.max(e, toAddr(x.addr) + span(x.block));
		extent.set(id, e);
		return e;
	};
	const out = [];
	const walk = (base, id, name) => {
		const b = map.block(id);
		if (!b.entries)
			return;
		if (b.entries.every((x) => !x.block || map.block(x.block).params)) {
			out.push({ base, id, name, end: base + span(id), kind: b.name });
			return;
		}
		for (const x of b.entries)
			if (x.block)
				walk(base + toAddr(x.addr), x.block, id === 'top' ? x.name : `${name} › ${x.name}`);
	};
	walk(0, 'top', '');
	return out.sort((a, b) => a.base - b.base);
}

// a file's Data Sets sorted into the sounds they fill
export function classify(map, msgs) {
	const all = sounds(map);
	const groups = new Map();
	let stray = 0;
	for (const m of msgs) {
		const s = all.find((x) => m.addr >= x.base && m.addr < x.end);
		if (!s) { stray++; continue; }
		if (!groups.has(s.base))
			groups.set(s.base, { area: s, msgs: [] });
		groups.get(s.base).msgs.push(m);
	}
	// a sound's name: its first block's first bytes when they are text, as many as the block's name has characters
	for (const g of groups.values()) {
		const first = g.msgs.find((m) => m.addr === g.area.base);
		const leaf = map.leaves(g.area)[0], ps = leaf ? map.block(leaf.id).params : [];
		let n = 0;
		while (n < ps.length && ps[n].offset === n && ps[n].size === 1 && ps[n].fmt && ps[n].fmt.ascii)
			n++;
		n = Math.max(12, n);
		const t = first && first.data.length >= n ? first.data.slice(0, n) : null;
		g.name = t && t.every((b) => b >= 32 && b < 127) ? String.fromCharCode(...t).trim() : '';
	}
	return { groups: [...groups.values()], stray, all };
}

// the map's leaf blocks in address order, each with its size
function leafIndex(map) {
	if (!map.leafIndex)
		map.leafIndex = map.leaves({ base: 0, id: 'top' }).map((l) => ({ ...l, size: map.block(l.id).size || 0 }))
			.filter((l) => l.size).sort((a, b) => a.base - b.base);
	return map.leafIndex;
}

// a file's Data Sets cut to the map's blocks: a model under the same ID (an XV-5080's split keys on a Fantom, a
// Fantom's MFX2 on an XV) loses what falls between them, and a value past the end of a list (an effect type the unit
// lacks, the Fantom's GM2 chorus on an XV) becomes the list's first.  `outside` counts the messages left out
// whole, `cut` those that lost bytes, `set` the values changed
export function fit(map, msgs) {
	const leaves = leafIndex(map);
	const out = [];
	let outside = 0, cut = 0, set = 0;
	for (const m of msgs) {
		const end = m.addr + m.data.length;
		let lo = 0, hi = leaves.length;
		while (lo < hi) {
			const mid = (lo + hi) >> 1;
			if (leaves[mid].base + leaves[mid].size <= m.addr) lo = mid + 1; else hi = mid;
		}
		let kept = 0;
		for (let i = lo; i < leaves.length && leaves[i].base < end; i++) {
			const l = leaves[i];
			const from = Math.max(m.addr, l.base), to = Math.min(end, l.base + l.size);
			const data = m.data.slice(from - m.addr, to - m.addr);
			for (const p of map.block(l.id).params) {
				const at = l.base + p.offset - from;
				if (p.size === 1 && p.fmt && p.fmt.labels && at >= 0 && at < data.length && (data[at] < p.min || data[at] > p.max)) {
					data[at] = p.min;
					set++;
				}
			}
			out.push({ ...m, addr: from, data });
			kept += to - from;
		}
		if (!kept && m.data.length)
			outside++;
		else if (kept < m.data.length)
			cut++;
	}
	return { msgs: out, outside, cut, set };
}

// where a sound of a file may go: its own place, or any area of the same kind
export function targets(all, area) {
	return all.filter((x) => x.id === area.id);
}

// a Data Set message per block of the given areas, from the store (read from the unit first when connected)
export async function dump(ctx, areas, filter = () => true, progress = () => {}) {
	const out = [];
	let n = 0, total = 0;
	const lists = areas.map((a) => ctx.map.leaves(a, filter));
	lists.forEach((l) => { total += l.length; });
	for (const leaves of lists)
		for (const l of leaves) {
			if (ctx.midi.connected())
				await ctx.store.read(l);
			const body = [...fromAddr(l.base), ...ctx.store.leaf(l).bytes];
			out.push(0xf0, 0x41, ctx.midi.device, ...ctx.map.modelId, 0x12, ...body, checksum(body), 0xf7);
			progress(++n, total);
		}
	return new Uint8Array(out);
}

// A unit that takes nothing in for a while after it has answered a request (machine.pace.settle, ms: its receive
// buffer filled as it answered): that while waited out before a sound is written after a read
export const settled = (ctx) => (ctx.machine.pace && ctx.machine.pace.settle ? platform.sleep(ctx.machine.pace.settle) : null);

// send a sound's messages, moved by `shift`, at a pace a unit keeps up with; `via` another model's view of the
// ports (midi.view), whose messages the editor's own store does not hold
export async function send(ctx, msgs, shift, progress = () => {}, via = null) {
	let n = 0;
	for (const m of msgs) {
		// (the unit out of reach: the rest not sent, nor taken as the unit's; false)
		if (ctx.midi.held) {
			ctx.midi.onDropped();
			return false;
		}
		if (!via)
			ctx.store.apply(m.addr + shift, m.data, true);
		if ((via || ctx.midi).dt1(m.addr + shift, m.data) === false)
			return false;
		progress(++n, msgs.length);
		// a unit that takes its messages no faster than the cable carries them (machine.pace.cable: its receive buffer
		// fills): a byte's 320 microseconds each, and half as long again
		await platform.sleep(ctx.machine.pace && ctx.machine.pace.cable ? Math.ceil((m.data.length + 12) * 0.48) + 10 : m.data.length > 128 ? 40 : 20);
	}
	return true;
}
