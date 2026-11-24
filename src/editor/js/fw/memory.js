// The running machine's memory as the readers see it: a space read in 64 KB pages through the platform
// (platform.read), kept once read.  The readers are plain synchronous code over the pages they have; a page not
// read yet throws Missing, and settle() reads it and runs the code again from the start, until it needs no more.

import { platform } from '../platform.js';

export const PAGE = 0x10000;

export class Missing {
	constructor(space, n) { this.space = space; this.n = n; }
}

// a space of the machine, 'program' (the CPU's) or 'wave' (the tone generator's), `width` bits a read, from `base`
// (an address of the space: a byte's, or a halfword's where width is 16); `swap` reads halfwords the other way
export class Space {
	constructor(space, width = 8, base = 0, swap = false) {
		Object.assign(this, { space, width, base, swap });
		this.pages = new Map();
	}

	page(n) {
		const p = this.pages.get(n);
		if (!p)
			throw new Missing(this, n);
		return p;
	}

	byte(a) { return this.page(Math.floor(a / PAGE))[a % PAGE]; }

	at(a, n) {
		const out = new Uint8Array(n);
		let o = 0;
		while (o < n) {
			const off = (a + o) % PAGE, take = Math.min(n - o, PAGE - off);
			out.set(this.page(Math.floor((a + o) / PAGE)).subarray(off, off + take), o);
			o += take;
		}
		return out;
	}

	// pages read ahead in one request, those not read yet
	async fetch(ns) {
		ns = ns.filter((n) => !this.pages.has(n));
		if (!ns.length)
			return;
		const step = this.width / 8;
		const got = await platform.read(ns.map((n) => [this.space, this.base + n * PAGE / step, PAGE / step, this.width]));
		ns.forEach((n, i) => {
			const b = got[i];
			if (this.swap)
				for (let k = 0; k + 1 < b.length; k += 2)
					[b[k], b[k + 1]] = [b[k + 1], b[k]];
			this.pages.set(n, b);
		});
	}
}

// the spaces a reading shares, one for each way of reading the machine: the code settle() runs again finds the
// pages the runs before it read
const spaces = new Map();
export function space(name, width = 8, base = 0, swap = false) {
	const k = `${name}:${width}:${base}:${swap}`;
	if (!spaces.has(k))
		spaces.set(k, new Space(name, width, base, swap));
	return spaces.get(k);
}
// a new reading: the machine's memory read again
export const forget = () => spaces.clear();

// fn() run until every page it reads is in
export async function settle(fn) {
	for (;;) {
		try {
			return fn();
		} catch (e) {
			if (!(e instanceof Missing))
				throw e;
			await e.space.fetch([e.n]);
		}
	}
}

// the pages a span covers, to read ahead
export const pagesOf = (a, n) => Array.from({ length: Math.ceil((a % PAGE + n) / PAGE) }, (_, i) => Math.floor(a / PAGE) + i);

// big-endian fields and texts out of bytes
export const u16 = (b, o = 0) => (b[o] << 8) | b[o + 1];
export const s16 = (b, o = 0) => (u16(b, o) << 16) >> 16;
export const u32 = (b, o = 0) => ((b[o] << 24) | (b[o + 1] << 16) | (b[o + 2] << 8) | b[o + 3]) >>> 0;
export const latin1 = (b) => String.fromCharCode(...b);
export const cstr = (b) => { const z = b.indexOf(0); return latin1(z < 0 ? b : b.subarray(0, z)); };

// Python's str.strip() and rstrip(): the whitespace it strips, of the characters a latin-1 text has
const WS = ' \t\n\v\f\r\x1c\x1d\x1e\x1f\x85\xa0';
export const rstrip = (s) => { let e = s.length; while (e && WS.includes(s[e - 1])) e--; return s.slice(0, e); };
export const strip = (s) => { let b = 0; while (b < s.length && WS.includes(s[b])) b++; return rstrip(s.slice(b)); };
