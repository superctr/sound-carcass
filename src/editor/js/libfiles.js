// LIBRARY's files: the system exclusive files under the library's folders (MEDIA › Sysex, the host's index) and the
// other profiles' memories, each read into the sounds it holds and listed by the sound browser as a source (PINNED
// FILES, a file opened while it is open, OTHER PROFILES).  A file's sound is auditioned in the edit buffer of its
// kind, sent to slots or to parts, exported into another file or removed from its own; a file is made (NEW FILE…), the
// machine backed up into one and restored from one.  A file is rewritten whole, every Data Set not touched kept in its
// order; a .mid, an .svd and a profile's memory are read only.
//   A file: { path, name, item (the host's row), model (whose it is), foreign (another model's the machine converts
// itself), mark (that model's short mark), readOnly, raw (its exclusive messages), sets (the models' Data Sets the
// machine takes, each with its map), sounds: kind -> [{ name, cat, area, msgs, set, place }], system, groups }.

import { h } from './ui.js';
import { view } from './view.js';
import { platform } from './platform.js';
import * as syx from './syx.js';
import { fromAddr } from './map.js';
import { editing, singular } from './unit.js';
import { kinds, whole, banksOf, tempOf, partFor, forgetUser, foreignMap, foreignView, throughBuffer, userLabel, slotLabel } from './library.js';
import { mediaLibrary } from './media.js';

const plural = (n, kind) => `${n} ${n === 1 ? singular(kind) : kind.toLowerCase()}`;
const hex = (id) => id.map((b) => b.toString(16).padStart(2, '0').toUpperCase()).join('');
const baseName = (p) => String(p).split(/[\\/]/).pop();
const dirOf = (p) => String(p).replace(/[\\/][^\\/]*$/, '');
const checksum = (bytes) => (128 - (bytes.reduce((a, b) => a + b, 0) % 128)) % 128;
// a profile's memory is listed as "memory:MODEL:FILE"
const fileOfPath = (p) => String(p).replace(/^memory:[^:]*:/, '');
// a family's own ways with files (a Sound Canvas's: its setups, User Instruments and user memories), or none
const ownLib = (ctx) => ctx.machine.family.library || null;

// ---- what the machine takes

// the other models' maps the machine takes Data Sets of, loaded once (the page drawn again when they are in)
const loaded = new Map();
function takesOf(ctx) {
	const out = [];
	for (const t of ctx.machine.takes || []) {
		if (!loaded.has(t.map)) {
			loaded.set(t.map, null);
			Promise.resolve(foreignMap(t.map)).then((m) => { loaded.set(t.map, m); ctx.render(false); for (const f of [...mapsIn]) f(); }).catch(() => {});
		}
		const map = loaded.get(t.map);
		if (map)
			out.push({ ...t, map });
	}
	return out;
}
// fn() told as each map a file is read by comes in (an open dialog drawn again: the page is by ctx.render); answers a
// function that stops it
const mapsIn = new Set();
export const onMapsIn = (fn) => { mapsIn.add(fn); return () => mapsIn.delete(fn); };
// whether every map the machine takes is in
const takesReady = (ctx) => takesOf(ctx).length === (ctx.machine.takes || []).length;
// the model IDs the machine lists the files of: its own and those it takes
const idsOf = (ctx) => [hex(ctx.map.modelId), ...(ctx.user ? [hex(ctx.user.map.modelId)] : []), ...takesOf(ctx).map((t) => hex(t.map.modelId))];
// a model's mark beside a source of its sounds: the JV-1080's JV
const markOf = (model) => (String(model).match(/^[A-Z]+/) || [''])[0];

// whether the machine has the sound browser's files (the families with sound kinds and a map), and the samplers'
export const filesHere = (ctx) => !!(ctx.map && ctx.midi && kinds(ctx) && ctx.map.modelId && !ctx.noMachine);

// ---- the host's lists

// the files listed for the machine: those of its own model's or another it takes (by the host's reading, else by the
// model IDs of their Data Sets), the files added from elsewhere, and empty ones (any model's)
const idsIn = (x) => String(x.card || '').split(' ').filter(Boolean);
export function listedFiles(ctx) {
	const L = mediaLibrary();
	if (!L)
		return [];
	const ids = idsOf(ctx);
	const items = L.items('sysex').filter((x) => x.type || x.card === '-' || idsIn(x).some((id) => ids.includes(id)));
	const added = (platform.storage.get(addedKey(ctx)) || []).filter((p) => !items.some((x) => x.path === p));
	return [...items, ...added.map((p) => ({ path: p, name: baseName(p), type: '', card: '', contents: '', size: 0, folder: baseName(dirOf(p)), read: true, added: true }))];
}
// the other profiles whose memories the machine takes (the playing one's is the machine itself)
export function otherProfiles(ctx) {
	const L = mediaLibrary();
	return L ? L.items('profiles', 30000).filter((x) => !x.running) : [];
}
// the library's folders, the first where new files go
export const folders = () => (mediaLibrary() ? mediaLibrary().folders() : []);

// ---- pins, the files added, the ones used last: per model, as the sounds' favorites are
const pinKey = (ctx) => `sysex-pins:${ctx.map.model}`;
const addedKey = (ctx) => `sysex-added:${ctx.map.model}`;
const recentKey = (ctx) => `sysex-recent:${ctx.map.model}`;
export const pins = (ctx) => platform.storage.get(pinKey(ctx)) || [];
export const isPinned = (ctx, path) => pins(ctx).includes(path);
export function setPinned(ctx, path, on) {
	const p = pins(ctx).filter((x) => x !== path);
	platform.storage.set(pinKey(ctx), on ? [...p, path] : p);
}
export const recentFiles = (ctx) => platform.storage.get(recentKey(ctx)) || [];
export function usedFile(ctx, path) {
	platform.storage.set(recentKey(ctx), [path, ...recentFiles(ctx).filter((x) => x !== path)].slice(0, 32));
}
export function addFile(ctx, path) {
	const a = (platform.storage.get(addedKey(ctx)) || []).filter((x) => x !== path);
	platform.storage.set(addedKey(ctx), [path, ...a].slice(0, 32));
}

// ---- a file read

const cache = new Map();
const keyOf = (item) => `${item.size}:${item.mtime || 0}`;
export const forget = (path) => cache.delete(path);
// a file as it was read last, without reading it
export const cachedFile = (path) => (cache.get(path) || {}).F || null;
// a row's model before the file is read: the host's reading of it, else the model its ID names
export function modelOfItem(ctx, x) {
	const ids = idsIn(x);
	if (ids.includes(hex(ctx.map.modelId)) && !/\.svd$/i.test(x.path))
		return ctx.machine.title;
	if (x.type)
		return x.type.replace(/ user memory$/, '');
	if (x.card === '-')
		return '—';
	const t = takesOf(ctx).find((y) => ids.includes(hex(y.map.modelId)));
	return t ? t.map.model : '';
}
// the file's bytes: a .syx or .mid as it is, an .svd's or a memory's Data Sets as synthfs reads them
function bytesOf(item) {
	const p = item.path;
	if (/\.(syx|mid|smf)$/i.test(p) && platform.readPath)
		return platform.readPath(p);
	const L = mediaLibrary(), r = L ? L.ask(`library-syx -1\n${p}`) : null;
	if (!r || !r.hex)
		return null;
	const b = new Uint8Array(r.hex.length / 2);
	for (let k = 0; k < b.length; k++)
		b[k] = parseInt(r.hex.substr(2 * k, 2), 16);
	return b;
}
// a file as the browser lists it, read the first time it is asked for; null while the maps it needs are loading or
// where it cannot be read (why in .error)
export function fileOf(ctx, item) {
	const c = cache.get(item.path);
	if (c && c.key === keyOf(item))
		return c.F;
	if (!takesReady(ctx))
		return null;
	const bytes = bytesOf(item);
	const read = ownLib(ctx) && ownLib(ctx).readFile ? ownLib(ctx).readFile : readFile;
	const F = bytes ? read(ctx, item, bytes) : { item, path: item.path, name: item.name, error: 'cannot be read', sounds: {}, raw: [], sets: [], groups: [] };
	cache.set(item.path, { key: keyOf(item), F });
	return F;
}

// the kinds of a map's areas, by their block: the machine's own by its kinds, another model's by its user areas
const OWN_PLACES = { PATCHES: 'userPatch', 'RHYTHM SETS': 'userRhythm', PERFORMANCES: 'userPerformance', MULTITIMBRES: 'userMultitimbre' };
function kindIds(ctx, map) {
	const out = new Map();
	const add = (kind, f) => {
		try {
			const a = f();
			if (a && !out.has(a.id))
				out.set(a.id, kind);
		} catch { /* none of the kind */ }
	};
	for (const [kind, K] of Object.entries(kinds(ctx))) {
		if (map === ctx.map) {
			if (K.user)
				add(kind, () => map[K.user](0));
			add(kind, () => tempOf(ctx, kind, whole(kind) ? null : 0));
			add(kind, () => tempOf(ctx, kind, null));
		} else
			add(kind, () => map[OWN_PLACES[kind]](0));
	}
	return out;
}

// the places a kind's sounds are kept at in a file of a map, in order: its user slots, else (a machine with no user
// memory, the SD-90) its parts' edit buffers
export function placesOf(ctx, map, kind) {
	const K = kinds(ctx)[kind], out = [];
	const fn = map === ctx.map ? K.user : OWN_PLACES[kind];
	if (fn && map[fn])
		for (let k = 0; k < 512; k++) {
			try {
				out.push(map[fn](k));
			} catch {
				break;
			}
		}
	if (!out.length && map === ctx.map && !whole(kind))
		for (let p = 0; p < (map.parts || 0); p++) {
			try {
				out.push(tempOf(ctx, kind, p));
			} catch {
				break;
			}
		}
	return out;
}
// a sound's number in its file: its place's (USER 001, a part's P01), TMP for an edit buffer
function placeText(i, area, user) {
	// (as the unit numbers the place, the digits of the map's name for it: USER:001, a performance's 01)
	const digits = ((/\((\d+)\)\s*$/.exec(area.name) || [])[1] || '000').length;
	if (i >= 0)
		return user ? String(i + 1).padStart(digits, '0') : `P${String(i + 1).padStart(2, '0')}`;
	return /^Card /.test(area.name) ? 'CRD' : 'TMP';
}

// a byte of a sound's messages at an address, or null
function byteAt(msgs, addr) {
	for (const m of msgs)
		if (addr >= m.addr && addr < m.addr + m.data.length)
			return m.data[addr - m.addr];
	return null;
}

function readFile(ctx, item, bytes) {
	const raw = syx.messages(bytes, ctx.map.addrBytes);
	// (a Standard MIDI File, whatever its name, an .svd and a profile's memory are read only)
	const F = { item, path: item.path, name: item.name || baseName(item.path), raw, bytes, sounds: {}, sets: [], groups: [], system: false,
		readOnly: !/\.syx$/i.test(item.path) || syx.isSmf(bytes) || /^memory:/.test(item.path) || !platform.writePath, profile: /^memory:/.test(item.path) };
	const dt1 = raw.filter((m) => m.dt1);
	const ofId = (id) => (m) => m.model.length === id.length && m.model.every((b, i) => b === id[i]);
	// each set's Data Sets read with its own map's address width
	const of = (map) => dt1.filter(ofId(map.modelId)).map((m) => ({ ...m, ...syx.fieldsOf(m, map.addrBytes) }));
	const sets = [{ map: ctx.map, own: true, msgs: of(ctx.map) },
		...takesOf(ctx).map((t) => ({ map: t.map, areas: t.areas, places: t.places, via: foreignView(ctx, t.map), msgs: of(t.map) }))];
	F.device = dt1.length ? dt1[0].device : null;
	for (const s of sets) {
		if (!s.msgs.length)
			continue;
		F.sets.push(s);
		const ids = kindIds(ctx, s.map);
		const c = syx.classify(s.map, syx.fit(s.map, s.msgs).msgs);
		for (const g of c.groups) {
			if (s.areas && !s.areas.test(g.area.name))
				continue;
			if (/^System/.test(g.area.name) && s.own) {
				F.system = true;
				F.systemMsgs = g.msgs;
				continue;
			}
			const kind = ids.get(g.area.id);
			if (!kind || !kinds(ctx)[kind])
				continue;
			const places = placesOf(ctx, s.map, kind);
			const i = places.findIndex((a) => a.base === g.area.base);
			const user = !!(s.map === ctx.map ? kinds(ctx)[kind].user : OWN_PLACES[kind]);
			let cat = null;
			const K = kinds(ctx)[kind], catName = ctx.machine.family.categoryParam || 'Patch Category';
			if (s.own && kind === 'PATCHES' && K.common) {
				try {
					const common = s.map.child(g.area, K.common);
					if (s.map.has(common.id, catName))
						cat = byteAt(g.msgs, common.base + s.map.param(common.id, catName).offset);
				} catch { /* no common */ }
			}
			(F.sounds[kind] = F.sounds[kind] || []).push({ name: g.name, cat, area: g.area, msgs: g.msgs, set: s, place: i, num: placeText(i, g.area, user) });
		}
	}
	for (const k of Object.keys(F.sounds))
		F.sounds[k].sort((a, b) => a.area.base - b.area.base);
	F.own = F.sets.some((s) => s.own);
	const first = F.sets[0];
	F.map = first ? first.map : ctx.map;
	F.foreign = !!first && !first.own;
	// (a .syx of the machine's own model ID: its own, whichever model of that ID the host reads it as)
	F.model = first && first.own && /\.syx$/i.test(item.path) ? ctx.machine.title : item.type ? item.type.replace(/ user memory$/, '') : first ? first.map.model : '—';
	F.mark = F.foreign ? markOf(F.model) : '';
	// the groups a restore sends back: the system, each kind's user sounds, the edit buffers
	if (F.system)
		F.groups.push({ id: 'system', label: 'System', sounds: [{ msgs: F.systemMsgs, set: F.sets.find((s) => s.own), area: null }] });
	for (const [kind, list] of Object.entries(F.sounds)) {
		const users = list.filter((x) => x.place >= 0 && /^User /.test(x.area.name) || x.place >= 0 && x.set.own && !kinds(ctx)[kind].user);
		if (users.length) {
			const lo = Math.min(...users.map((x) => x.place)), hi = Math.max(...users.map((x) => x.place));
			F.groups.push({ id: kind, label: `User ${kind.toLowerCase()}`, sounds: users, n: users.length,
				where: `${userLabel(ctx)}:${String(lo + 1).padStart(users[0].num.length, '0')}${hi > lo ? `–${String(hi + 1).padStart(users[0].num.length, '0')}` : ''}` });
		}
		const temps = list.filter((x) => x.place < 0 && /^Temporary/.test(x.area.name));
		if (temps.length)
			F.groups.push({ id: `${kind}:temp`, label: `Edit buffers (${kind.toLowerCase()})`, sounds: temps, n: temps.length, temp: true });
	}
	// a backup: the system, or a whole user bank of a kind
	F.backup = F.own && (F.system || Object.entries(F.sounds).some(([kind, list]) => {
		const K = kinds(ctx)[kind];
		return K.user && K.count && list.filter((x) => x.set.own && /^User /.test(x.area.name)).length >= K.count;
	}));
	return F;
}

// what a file holds, as its row and its head say it
export function contentsText(F) {
	const parts = [F.system ? 'system' : null, ...Object.entries(F.sounds).map(([k, l]) => plural(l.length, k))].filter(Boolean);
	return parts.length ? parts.join(' · ') : F.error || (F.raw.length ? 'nothing the machine takes' : 'empty');
}

// ---- the sources

// a file's sounds of a kind as a bank of the browser: no address and no bank select; the numbers and names its own,
// the categories where the patches keep one
export function fileBank(ctx, kind, F, item) {
	const list = (F && F.sounds[kind]) || [];
	const cats = list.some((x) => x.cat != null) ? list.map((x) => x.cat) : null;
	return { id: `F:${item.path}`, label: (F && F.name) || item.name, file: F, item, count: list.length, names: () => list.map((x) => x.name),
		categories: cats, category: cats ? (k) => cats[k] : undefined, num: (k) => (list[k] ? list[k].num : ''), sel: () => null, sound: (k) => list[k],
		tag: list.some((x) => x.tag != null) ? (k) => (list[k] ? list[k].tag : '') : undefined };
}

// the sources the browser lists after the machine's own (soundbrowser.js addSources): the pinned files and the one
// opened, the other profiles
export function fileSources(ctx, kind, o = {}) {
	if (!filesHere(ctx) || o.noFiles)
		return [];
	const out = [], used = new Set();
	const label = (name) => {
		let l = name, n = 2;
		while (used.has(l))
			l = `${name} (${n++})`;
		used.add(l);
		return l;
	};
	const listed = listedFiles(ctx), open = ctx.state.libOpen;
	const byPath = new Map(listed.map((x) => [x.path, x]));
	const paths = [...pins(ctx).filter((p) => byPath.has(p)), ...(open && byPath.has(open) && !isPinned(ctx, open) ? [open] : [])];
	const src = (item, group) => {
		const F = fileOf(ctx, item);
		const b = fileBank(ctx, kind, F, item);
		return { id: b.id, label: label(item.name), group, banks: [b], file: F, item, dim: !!(F && F.foreign), mark: F && F.foreign ? F.mark : '', pending: !F };
	};
	for (const p of paths)
		out.push(src(byPath.get(p), 'PINNED FILES'));
	for (const x of otherProfiles(ctx))
		out.push(src(x, 'OTHER PROFILES'));
	return out;
}

// ---- writing a file

// a Data Set's bytes
export const dt1 = (device, modelId, addr, data, alen) => {
	const body = [...fromAddr(addr, alen), ...data];
	return [0xf0, 0x41, device, ...modelId, 0x12, ...body, checksum(body), 0xf7];
};
// the file's messages as bytes again
function bytesOfRaw(raw) {
	const n = raw.reduce((a, m) => a + m.bytes.length, 0), out = new Uint8Array(n);
	let o = 0;
	for (const m of raw) {
		out.set(m.bytes, o);
		o += m.bytes.length;
	}
	return out;
}
// a raw message's span as a set's map reads it: { from, to, f (its address and data) }, or null for another model's
// or none that is a Data Set
const spanOf = (set, m) => {
	if (!m.dt1 || m.model.length !== set.map.modelId.length || !m.model.every((b, i) => b === set.map.modelId[i]))
		return null;
	const f = syx.fieldsOf(m, set.map.addrBytes);
	return f ? { from: f.addr, to: f.addr + f.data.length, f } : null;
};
// whether a raw message holds any of a sound's bytes
const inSound = (set, area, end) => (m) => {
	const r = spanOf(set, m);
	return !!r && r.to > area.base && r.from < end;
};
const areaEnd = (map, area) => syx.sounds(map).find((x) => x.base === area.base)?.end ?? area.base + 1;
const sameBytes = (a, b) => !!a && !!b && a.length === b.length && a.every((x, i) => x === b[i]);

// A file written whole: its bytes as they were read, with the bytes of `remove` (its sounds) left out and `put`
// ({ at, msgs } lists: a sound's new messages, at the place of the raw entry `at`, else at the end); everything else
// as it was, byte for byte.  A message that holds bytes of a sound and of something else keeps the rest as Data Sets
// of their own.  A sound is its area's span, or where it says so its own spans ([from, to) addresses: a User
// Instrument's bytes, a row apart) and raw entries taken whole (a setup's resets).  Refused where the file changed on
// disk since it was read, or a sound to remove is not in it; false where it was not written
export function rewrite(ctx, F, remove = [], put = []) {
	const now = platform.readPath ? platform.readPath(F.path) : null;
	if (!sameBytes(now, F.bytes)) {
		forget(F.path);
		ctx.status(`${F.name} changed on disk: read again, nothing written.`);
		ctx.render();
		return false;
	}
	// what of each raw entry goes: [lo, hi) spans, with the set that reads it
	const cuts = new Map();
	const gone = new Set();
	for (const x of remove) {
		const spans = x.spans || (x.area ? [[x.area.base, areaEnd(x.set.map, x.area)]] : []);
		let found = false;
		for (const i of x.raw || []) {
			gone.add(i);
			found = true;
		}
		F.raw.forEach((m, i) => {
			const r = spanOf(x.set, m);
			for (const [lo, hi] of spans) {
				if (!r || gone.has(i) || r.to <= lo || r.from >= hi)
					continue;
				found = true;
				const c = cuts.get(i) || { set: x.set, r, spans: [] };
				c.spans.push([Math.max(r.from, lo), Math.min(r.to, hi)]);
				cuts.set(i, c);
			}
		});
		if (!found) {
			ctx.status(`${x.num || ''} ${x.name || ''} is not in ${F.name}: nothing written.`.trim());
			return false;
		}
	}
	const placed = new Map();
	for (const p of put) {
		const at = p.at == null ? F.raw.length : p.at;
		placed.set(at, [...(placed.get(at) || []), ...p.msgs]);
	}
	const out = [];
	F.raw.forEach((m, i) => {
		for (const x of placed.get(i) || [])
			out.push({ bytes: x });
		if (gone.has(i))
			return;
		const c = cuts.get(i);
		if (!c) {
			out.push(m);
			return;
		}
		// the bytes outside the spans cut, each run a Data Set at its own address
		let at = c.r.from;
		const spans = c.spans.sort((a, b) => a[0] - b[0]);
		for (const [lo, hi] of [...spans, [c.r.to, c.r.to]]) {
			if (lo > at)
				out.push({ bytes: dt1(m.device, m.model, at, c.r.f.data.slice(at - c.r.from, lo - c.r.from), c.set.map.addrBytes) });
			at = Math.max(at, hi);
		}
	});
	for (const x of placed.get(F.raw.length) || [])
		out.push({ bytes: x });
	return writeBytes(ctx, F.path, bytesOfRaw(out));
}
export function writeBytes(ctx, path, bytes) {
	if (!platform.writePath || !platform.writePath(path, bytes)) {
		ctx.status(`${baseName(path)}: not written.`);
		return false;
	}
	forget(path);
	const L = mediaLibrary();
	if (L)
		L.rescan(ctx);
	usedFile(ctx, path);
	return true;
}

// ---- reading sounds out of the machine

// the leaves a sound is written out with: a patch's split keys only where it is a multi-partial one (the XV-5080's)
function outLeaves(ctx, area) {
	const b = ctx.map.block(area.id);
	if (!(b.entries || []).some((e) => /Split Key/.test(e.name)))
		return ctx.map.leaves(area);
	const common = ctx.map.child(area, 'Patch Common');
	const multi = ctx.map.has(common.id, 'Tone Type') && ctx.store.get(common, 'Tone Type') === 1;
	return ctx.map.leaves(area, (n) => multi || !/Split Key/.test(n));
}
// an area's leaves as the unit has them now, for a file: [[offset, bytes]]; null where the unit did not answer
async function readOut(ctx, area, said = () => {}) {
	const S = ctx.store, b = ctx.map.block(area.id);
	if (ctx.midi.connected() && (b.entries || []).some((e) => /Split Key/.test(e.name)) && !(await S.read(ctx.map.child(area, 'Patch Common'))))
		return null;
	const rows = [];
	for (const l of outLeaves(ctx, area)) {
		if (ctx.midi.connected() && !(await S.read(l)))
			return null;
		rows.push([l.base - area.base, [...S.leaf(l).bytes]]);
		said();
	}
	return rows;
}
// Areas written out as Data Sets, each block a message where it was read from, read in turn (a failed read stops
// it: null)
export async function dumpAreas(ctx, areas, what) {
	const out = [];
	let n = 0;
	const total = areas.reduce((a, x) => a + ctx.map.leaves(x).length, 0);
	for (const area of areas) {
		const rows = await readOut(ctx, area, () => { if (++n % 8 === 0) ctx.status(`${what}: ${Math.min(n, total)} of about ${total} blocks…`); });
		if (!rows)
			return null;
		for (const [off, bytes] of rows)
			out.push(...dt1(ctx.midi.device, ctx.map.modelId, area.base + off, bytes, ctx.map.addrBytes));
	}
	return new Uint8Array(out);
}

// The selected sounds' data, each { name, map, rows [[offset, bytes]], from }: a slot read where it lies, a sound with
// no address passed through the edit buffer (throughBuffer), a file's from its messages; null and why where a read
// failed
async function soundsData(ctx, kind, picks) {
	const out = [];
	const passed = [];
	for (const p of picks) {
		const b = p.bank;
		if (b.file) {
			const s = b.sound(p.k);
			out.push({ name: s.name, map: s.set.map, set: s.set, rows: s.msgs.map((m) => [m.addr - s.area.base, m.data]), from: p });
		} else if (b.area) {
			const rows = await readOut(ctx, b.area(p.k));
			if (!rows)
				return { why: 'The unit did not answer: nothing written.' };
			out.push({ name: p.name, map: ctx.map, rows, from: p });
		} else {
			const d = { name: p.name, map: ctx.map, rows: null, from: p };
			out.push(d);
			passed.push(d);
		}
	}
	if (passed.length) {
		const done = await throughBuffer(ctx, kind, 'Reading through the edit buffer…', async (area, pass) => {
			for (const d of passed) {
				await pass(d.from.bank, d.from.k, 300);
				d.rows = await readOut(ctx, area);
				if (!d.rows)
					return false;
			}
			return true;
		});
		if (done !== true)
			return { why: done };
	}
	return { list: out };
}

// ---- sending a file's sound to the machine

// another model's edit buffer of a block for a part (none: its patch mode's), as the unit converts it
function foreignTemp(map, area, part) {
	const all = syx.sounds(map).filter((x) => x.id === area.id && /^Temporary/.test(x.name));
	return (part == null ? all.find((x) => /\(Patch Mode\)/.test(x.name)) : all.find((x) => x.name.includes(`Part ${part + 1})`))) || all[0] || null;
}
// a file's sound into an area of its kind: the machine's own Data Sets moved there; another model's to the place of
// that model's the machine converts from (its own user slot k, or its edit buffer)
// (false where the unit was out of reach: not sent)
async function sendSound(ctx, s, to, progress) {
	return syx.send(ctx, s.msgs, to.base - s.area.base, progress, s.set.via || null);
}

// The edit buffer a sound of a kind is auditioned in: the part's where one is given (the picker's), else the one READ
// fills (a performance part's being written from, the family's part for the kind, the patch mode's)
function auditionPart(ctx, kind, part) {
	if (whole(kind))
		return null;
	if (part !== undefined)
		return part;
	const w = ctx.state.writeFrom;
	return w && w.kind === kind ? w.part : partFor(ctx, kind);
}

// The edit buffers kept before sounds are auditioned in them, so that PUT BACK (the picker's Put back) returns each as
// it was: every leaf a sound sent there can overwrite (a multi-partial patch's split keys too), by kind and part, and
// the editor's own state of the edits as it was before the first of them.  keeper() makes an empty one
export const keeper = () => ({ edits: null, kept: new Map(), after: null });
// the buffer of a kind and part kept, once; false where the unit did not answer
export async function keepFor(ctx, K, kind, part) {
	const p = auditionPart(ctx, kind, part), key = `${kind}:${p}`;
	if (K.kept.has(key))
		return true;
	const edits = ctx.editState({ kind, part: p });
	const area = tempOf(ctx, kind, p), rows = [];
	for (const l of ctx.map.leaves(area)) {
		if (ctx.midi.connected() && !(await ctx.store.read(l)))
			return false;
		rows.push([l, [...ctx.store.leaf(l).bytes]]);
	}
	K.kept.set(key, { kind, part: p, rows, name: slotLabel(ctx, kind, p), edits });
	return true;
}
export async function putBack(ctx, K) {
	const S = ctx.store;
	for (const k of K.kept.values())
		for (const [l, bytes] of k.rows) {
			if (ctx.midi.held)
				return void ctx.midi.onDropped();
			S.apply(l.base, bytes, true);
			S.leaf(l).bytes.set(bytes);
			ctx.midi.dt1(l.base, bytes);
			await platform.sleep(20);
		}
	// (each buffer's edit state as it was before the first sound heard in it)
	const back = [...K.kept.values()].map((k) => k.edits);
	if (K.kept.size && K.edits && !back.some((e) => e.key === K.edits.key))
		back.push(K.edits);
	for (const e of back)
		ctx.restoreEdits(e);
	K.kept.clear();
	K.edits = null;
	K.after = null;
	ctx.reload();
}

// a file's sound sent to the edit buffer of its kind and heard there: nothing stored changes, and the editor shows it
// as a sound not written anywhere.  False where it could not be sent (why in the status line)
export async function audition(ctx, kind, bank, k, part) {
	const s = bank.sound(k);
	const p = auditionPart(ctx, kind, part);
	const own = s.set.map === ctx.map;
	const to = own ? tempOf(ctx, kind, p) : foreignTemp(s.set.map, s.area, p);
	if (!to) {
		ctx.status(`The ${ctx.machine.title} takes no ${s.set.map.model} ${singular(kind)} there.`);
		return false;
	}
	if (ctx.machine.family.prepareRead)
		await ctx.machine.family.prepareRead(ctx, kind, p);
	if (!(await sendSound(ctx, s, to)))
		return false;
	ctx.replaced(kind, p);
	usedFile(ctx, bank.item.path);
	ctx.status(`${s.name || 'The sound'} heard from the ${p != null ? `part ${p + 1}’s` : 'edit'} buffer.`);
	return true;
}

// whether a file's sounds can be sent to the machine's slots: the machine's own, or another model's it takes there
export const sendsToSlots = (ctx, kind, F) => !!F && !F.sets.every((s) => s.places) && banksOf(ctx, kind).some((b) => b.user && b.area);

// a file's sounds to slots of a bank (copySounds' part for them): each to slot `to` of the bank, another model's to
// its own user slot of that number, which the machine converts; the count sent
export async function sendToSlots(ctx, kind, list, dst, said) {
	let n = 0;
	for (const [b, k, to] of list) {
		const s = b.sound(k);
		const own = s.set.map === ctx.map;
		let area = null;
		try {
			area = own ? dst.area(to) : s.set.map[OWN_PLACES[kind]](to);
		} catch { /* past the other model's slots */ }
		if (!area || (s.set.places && !s.set.places.test(area.name)))
			continue;
		said(n + 1);
		if (!(await sendSound(ctx, s, area)))
			break;
		n++;
	}
	return n;
}

// SEND TO PART… (a machine whose parts each keep a sound, the SD-90): the parts with what each plays; a press chooses
// the part the first sound goes to, the others follow.  picks [{ bank, k, name }]; partOf(ctx, p) what a part plays,
// { at (its name's block), edits, gm, name() }: a part's name shown once it is read, its number alone till then
export function sendToParts(ctx, kind, picks, partOf) {
	const parts = ctx.map.parts || 16;
	let first = 0, busy = false, alive = true;
	const named = new Set();
	const nameOf = (p) => {
		const x = partOf(ctx, p);
		return x.gm != null || named.has(p) ? x.name() : '';
	};
	const plan = () => new Map(picks.slice(0, parts - first).map((p, i) => [first + i, p]));
	const go = async () => {
		const P = plan();
		busy = true;
		d.update();
		let n = 0, cut = false;
		try {
			for (const [part, p] of P) {
				const s = p.bank.sound(p.k);
				ctx.status(`Sending ${n + 1} of ${P.size}…`);
				if (s.set.map !== ctx.map)
					continue;
				if ((cut = !(await sendSound(ctx, s, tempOf(ctx, kind, part)))))
					break;
				named.delete(part);
				n++;
			}
		} finally {
			busy = false;
			d.close();
		}
		ctx.status(cut ? `${n} of ${plural(P.size, kind)} sent, the rest not: the ${ctx.machine.title} is out of reach.` : `${plural(n, kind)} sent.`);
		ctx.reload();
	};
	const cols = window.innerWidth < 1200 ? 2 : 4;
	const build = () => {
		const P = plan(), per = Math.ceil(parts / cols);
		const rows = Array.from({ length: parts }, (_, p) => {
			const now = nameOf(p), x = P.get(p);
			return h('div', { class: `sbrow${x ? ' new' : ''}${p === first ? ' cur' : ''}`, key: `p${p}`, onclick: () => { first = p; d.update(); } },
				h('span', { class: 'no' }, `${p + 1}`.padStart(2, '0')), h('span', { class: 'nm' }, x ? x.name || '—' : now || '—'), h('span'),
				h('span', { class: 'tag' }, x && now ? `replaces ${now}` : ''));
		});
		return [h('div', { class: 'sbsend' },
			h('h3', {}, `Send ${picks.length === 1 ? picks[0].name || 'a sound' : plural(picks.length, kind)} to a part`),
			h('div', { class: 'hint' }, `From part ${first + 1} on${P.size < picks.length ? `: ${picks.length - P.size} left out` : ''}.`),
			h('div', { class: 'sbslots' }, h('div', { class: 'sbgrid', style: { gridTemplateColumns: `repeat(${cols}, minmax(0, 1fr))`, gridTemplateRows: `repeat(${per}, auto)` } }, rows)),
			h('div', { class: 'sbfoot' }, h('span', { style: { flex: 1 } }), h('span', { class: 'hint' }, busy ? 'Sending…' : !ctx.midi.connected() ? 'Not connected.' : !ctx.midi.reaches() ? ctx.reach.why() : ''),
				h('button', { disabled: busy, onclick: () => d.close() }, 'Cancel'),
				h('button', { class: 'warm', disabled: busy || !ctx.midi.reaches(), onclick: go }, 'SEND')))];
	};
	const d = view.dialog(build, { cls: 'sbdialog send', onKey: () => busy, onClose: () => { alive = false; } });
	(async () => {
		for (let p = 0; p < parts && alive && ctx.midi.connected(); p++) {
			const x = partOf(ctx, p);
			if (x.edits && (await ctx.store.read(x.at, ctx.store.nameLen || 12)))
				named.add(p);
			if (alive && p % 8 === 7)
				d.update();
		}
		if (alive)
			d.update();
	})();
	return d;
}

// SEND ALL…: every sound of a file the machine takes to its own place, after it is agreed to
export async function sendAll(ctx, F) {
	if (ownLib(ctx) && ownLib(ctx).sendAll)
		return ownLib(ctx).sendAll(ctx, F);
	const all = Object.entries(F.sounds).flatMap(([kind, l]) => l.map((s) => ({ kind, s })))
		.filter(({ s }) => !s.set.places || s.set.places.test(s.area.name));
	if (!all.length)
		return ctx.status(`${F.name}: nothing the ${ctx.machine.title} takes.`);
	const users = all.filter(({ s }) => s.place >= 0).length;
	if (!(await platform.confirm(`Send the ${all.length} sound${all.length === 1 ? '' : 's'} of ${F.name} to their places?${users ? ` ${users} replace${users === 1 ? 's' : ''} what is there.` : ''}`)))
		return;
	let n = 0;
	for (const { s } of all) {
		if (!(await syx.send(ctx, s.msgs, 0, (k, t) => ctx.status(`Sending ${F.name}: sound ${n + 1} of ${all.length}, block ${k} of ${t}…`), s.set.via || null)))
			break;
		n++;
	}
	forgetUser();
	usedFile(ctx, F.path);
	ctx.status(n < all.length ? `${F.name}: ${n} of ${all.length} sounds sent, the rest not: the ${ctx.machine.title} is out of reach.`
		: `${F.name}: ${n} sound${n === 1 ? '' : 's'} sent.`);
	ctx.reload();
}

// ---- dialogs

export const toggleRow = (on, label, flip, right = '') => h('div', { class: `toggle${on ? ' on' : ''}`, onclick: flip }, h('div', { class: 'sw' }), h('span', {}, label),
	right ? h('small', {}, right) : null);
// a folder chooser: the library's folders, and OTHER… (the desktop's dialog)
export function folderPick(st, update) {
	const all = [...new Set([...folders(), ...(st.folder ? [st.folder] : [])])];
	return [h('select', { onchange: (e) => { st.folder = e.value; update(); } }, all.map((f) => h('option', { value: f, selected: f === st.folder }, f))),
		platform.browse ? h('button', { onclick: async () => {
			const p = await platform.browse({ kind: 'folder', title: 'A folder for the file', start: st.folder || '~' });
			if (p) {
				st.folder = p;
				update();
			}
		} }, 'OTHER…') : null];
}
// a file's name: no separators or signs a file system refuses, nor a leading dot (a hidden file)
export const syxName = (n) => (/\.syx$/i.test(n) ? n : `${n}.syx`).replace(/[\\/:*?"<>|]+/g, '_').replace(/^\.+/, '_');
export const today = () => {
	const d = new Date();
	return `${d.getFullYear()}-${String(d.getMonth() + 1).padStart(2, '0')}-${String(d.getDate()).padStart(2, '0')}`;
};
// a path not yet taken, or the one asked for after the user agrees to replace it (ask: the question asked, as
// platform.confirm asks it)
export async function freePath(path, ask = platform.confirm) {
	if (!platform.readPath || !platform.readPath(path))
		return path;
	return (await ask(`${baseName(path)} is there already. Replace it?`)) ? path : null;
}

// messages for sounds at places of a map, from their rows
function placedMsgs(ctx, map, device, area, rows) {
	return rows.map(([off, bytes]) => dt1(device ?? ctx.midi.device, map.modelId, area.base + off, bytes, map.addrBytes));
}

// EXPORT…: the selected sounds into a new file or into one of the library's writable files of their model; in an
// existing file each is added after its last sound of the kind, or the first replaces one chosen.  picks [{ bank, k,
// name }]
export function exportDialog(ctx, kind, picks) {
	const own = picks.every((p) => !p.bank.file || p.bank.file.sounds[kind][p.k].set.map === ctx.map);
	const map = own ? ctx.map : picks[0].bank.file.sounds[kind][picks[0].k].set.map;
	if (!picks.every((p) => (p.bank.file ? p.bank.file.sounds[kind][p.k].set.map : ctx.map) === map))
		return ctx.status('One model’s sounds at a time.');
	// the files of the model that can be written, read now
	const targets = listedFiles(ctx).map((x) => ({ x, F: fileOf(ctx, x) }))
		.filter(({ x, F }) => F && !F.readOnly && !F.error && (F.map === map || !F.sets.length) && /\.syx$/i.test(x.path));
	const model = own ? ctx.machine.title : map.model;
	const listed = listedFiles(ctx).filter((x) => !/\.syx$/i.test(x.path) && modelOfItem(ctx, x) === model);
	const st = { target: null, mode: 'after', replace: 0 };
	const what = picks.length === 1 ? picks[0].name || singular(kind) : plural(picks.length, kind);
	const go = async () => {
		if (!st.target) {
			d.close();
			newFileDialog(ctx, { kind, picks });
			return;
		}
		const F = st.target.F, list = F.sounds[kind] || [];
		const replacing = st.mode === 'replace' && list[st.replace];
		if (replacing && !(await platform.confirm(`Replace ${replacing.num} ${replacing.name || ''} in ${F.name}?`)))
			return;
		d.close();
		const got = await soundsData(ctx, kind, picks);
		if (got.why)
			return ctx.status(got.why);
		const places = placesOf(ctx, map, kind);
		const remove = [], put = [];
		let next = Math.max(-1, ...list.map((s) => s.place)) + 1;
		const lastRaw = list.length ? Math.max(...list.map((s) => { const t = inSound(s.set, s.area, areaEnd(s.set.map, s.area)); return F.raw.findLastIndex(t); })) + 1 : null;
		got.list.forEach((x, i) => {
			let area, at;
			if (replacing && i === 0) {
				area = replacing.area;
				remove.push(replacing);
				at = F.raw.findIndex(inSound(replacing.set, replacing.area, areaEnd(map, replacing.area)));
			} else {
				area = places[next++];
				at = lastRaw;
			}
			if (area)
				put.push({ at: at < 0 ? null : at, msgs: placedMsgs(ctx, map, F.device, area, x.rows) });
		});
		if (put.length < got.list.length)
			ctx.status(`${F.name} is full: ${got.list.length - put.length} left out.`);
		if (rewrite(ctx, F, remove, put))
			ctx.status(`${what} exported into ${F.name}.`);
		ctx.render();
	};
	const build = () => {
		const F = st.target && st.target.F, list = F ? F.sounds[kind] || [] : [];
		return [h('h3', {}, `Export ${what}`),
			h('div', { class: 'wavelist pickfile' },
				h('div', { class: `it${st.target ? '' : ' sel'}`, onclick: () => { st.target = null; d.update(); } }, h('span', {}, 'A new file…'),
					h('span', { class: 'c' }, folders()[0] ? `in ${folders()[0]}` : '')),
				targets.map((t) => h('div', { class: `it${st.target === t ? ' sel' : ''}`, key: t.x.path,
					onclick: () => { st.target = t; st.replace = 0; d.update(); } }, h('span', {}, t.x.name), h('span', { class: 'c' }, `${contentsText(t.F)} · ${t.x.folder}`))),
				listed.map((x) => h('div', { class: 'it off', key: x.path }, h('span', {}, x.name), h('span', { class: 'c' }, 'read only')))),
			F ? h('div', { class: 'grid' }, h('span', { class: 'hint' }, 'In the file'),
				h('select', { onchange: (e) => { st.mode = e.value === 'after' ? 'after' : 'replace'; st.replace = e.value === 'after' ? 0 : +e.value; d.update(); } },
					h('option', { value: 'after', selected: st.mode === 'after' }, list.length ? `Added after its last ${singular(kind)} (${list[list.length - 1].num})` : 'Added'),
					list.map((s, i) => h('option', { value: String(i), selected: st.mode === 'replace' && st.replace === i }, `Replacing ${s.num} ${s.name || ''}`)))) : null,
			h('div', { class: 'grid', style: { marginTop: '10px' } }, h('span', { style: { flex: 1 } }),
				h('button', { onclick: () => d.close() }, 'Cancel'),
				h('button', { class: 'cool', onclick: go }, st.target ? 'EXPORT' : 'NEW FILE…'))];
	};
	const d = view.dialog(build, { cls: 'wide libfile' });
	return d;
}

// NEW FILE…: its name, the folder, what it starts with (nothing, the edit buffer, a user bank; or, from EXPORT…, the
// sounds being exported; or o.made alone, { id, label, right, bytes() }: what WRITE… saves), pinned or not
export function newFileDialog(ctx, o = {}) {
	const K = kinds(ctx) || {};
	const banks = Object.keys(K).flatMap((kind) => banksOf(ctx, kind).filter((b) => b.user && b.area).map((b) => ({ kind, b })));
	// the edit buffer READ fills for the kind LIBRARY shows (on an edit page, the one edited)
	const ed = editing(ctx) || (() => {
		const kind = K[ctx.state.libKind] ? ctx.state.libKind : Object.keys(K)[0], w = ctx.state.writeFrom;
		return kind ? { kind, part: whole(kind) ? null : w && w.kind === kind ? w.part : partFor(ctx, kind) } : null;
	})();
	const bufName = () => {
		try {
			const at = ctx.map.child(tempOf(ctx, ed.kind, ed.part), K[ed.kind].common);
			return [slotLabel(ctx, ed.kind, ed.part), ctx.store.name(at)].filter(Boolean).join(' ');
		} catch {
			return singular(ed.kind);
		}
	};
	const starts = o.picks ? [{ id: 'picks', label: o.picks.length === 1 ? o.picks[0].name || singular(o.kind) : plural(o.picks.length, o.kind), right: 'the sounds exported' }]
		: [{ id: 'empty', label: 'Empty', right: 'sounds are exported into it later' },
			...(ed && K[ed.kind] ? [{ id: 'buffer', label: 'The edit buffer', right: bufName() }] : []),
			...banks.map(({ kind, b }) => ({ id: `bank:${kind}:${b.id}`, label: `The ${b.id === 'USER' ? 'user' : b.label.toLowerCase()} ${kind.toLowerCase()}`, right: String(b.count), kind, b }))];
	// (a family's own: what a Sound Canvas sends of itself)
	if (o.made)
		starts.splice(0, starts.length, o.made);
	else if (!o.picks && ownLib(ctx) && ownLib(ctx).starts)
		starts.splice(0, starts.length, ...ownLib(ctx).starts(ctx, o));
	const st = { name: o.name || `${ctx.machine.title} sounds.syx`, folder: folders()[0] || '', start: o.start || starts[0].id, pin: true, busy: false };
	const go = async () => {
		if (!st.folder)
			return ctx.status('No folder for the file.');
		const path = await freePath(`${st.folder}/${syxName(st.name.trim() || 'sounds')}`);
		if (!path)
			return;
		st.busy = true;
		d.update();
		let bytes = new Uint8Array(0), why = null;
		try {
			const s = starts.find((x) => x.id === st.start);
			if (s.id === 'picks') {
				const got = await soundsData(ctx, o.kind, o.picks);
				why = got.why;
				if (!why) {
					const map = got.list[0].map, places = placesOf(ctx, map, o.kind);
					// a USER slot's sound keeps its number; the others take the first free places
					const taken = new Set(), at = got.list.map((x) => (x.from.bank.user && map === ctx.map ? x.from.k : null));
					at.forEach((k) => { if (k != null) taken.add(k); });
					let next = 0;
					const msgs = got.list.flatMap((x, i) => {
						let k = at[i];
						if (k == null) {
							while (taken.has(next))
								next++;
							k = next++;
						}
						return places[k] ? placedMsgs(ctx, map, null, places[k], x.rows) : [];
					});
					bytes = Uint8Array.from(msgs.flat());
				}
			} else if (s.bytes) {
				bytes = await s.bytes();
			} else if (s.id === 'buffer') {
				const area = tempOf(ctx, ed.kind, ed.part);
				bytes = await dumpAreas(ctx, [area], 'Reading the edit buffer');
			} else if (s.b) {
				bytes = await dumpAreas(ctx, Array.from({ length: s.b.count }, (_, k) => s.b.area(k)), `Reading ${s.label.replace(/^The /, '')}`);
			}
			if (!bytes && !why)
				why = 'The unit did not answer: no file made.';
		} finally {
			st.busy = false;
		}
		d.close();
		if (why)
			return ctx.status(why);
		if (!writeBytes(ctx, path, bytes))
			return;
		if (st.pin)
			setPinned(ctx, path, true);
		ctx.status(`${baseName(path)} made.`);
		ctx.render();
	};
	const build = () => [h('h3', {}, 'New system exclusive file'),
		h('div', { class: 'grid' }, h('span', { class: 'hint fl' }, 'Name'), h('input', { type: 'text', value: st.name, spellcheck: 'false', autofocus: true,
			oninput: (e) => { st.name = e.value; } })),
		h('div', { class: 'grid' }, h('span', { class: 'hint fl' }, 'Folder'), folderPick(st, () => d.update())),
		h('div', { class: 'wavelist pickfile' }, starts.map((s) => h('div', { class: `it${st.start === s.id ? ' sel' : ''}`, key: s.id, onclick: () => { st.start = s.id; d.update(); } },
			h('span', {}, s.label), h('span', { class: 'c' }, s.right)))),
		toggleRow(st.pin, 'Pinned', () => { st.pin = !st.pin; d.update(); }),
		h('div', { class: 'grid', style: { marginTop: '10px' } }, h('span', { style: { flex: 1 } }), h('span', { class: 'hint' }, st.busy ? 'Reading…' : ''),
			h('button', { disabled: st.busy, onclick: () => d.close() }, 'Cancel'),
			h('button', { class: 'cool', disabled: st.busy || !st.folder, onclick: go }, 'CREATE'))];
	const d = view.dialog(build, { cls: 'wide libfile', onKey: () => st.busy });
	return d;
}

// the user banks a backup holds and restores: every kind's slots with an address (USER, a JV-880's card)
const backupBanks = (ctx) => Object.keys(kinds(ctx) || {}).flatMap((kind) => banksOf(ctx, kind).filter((b) => b.user && b.area && b.count).map((b) => ({ kind, b })));
// the areas of a backup's choices, in the order the old dumps had them: the system, each bank, the edit buffers
function backupAreas(ctx, st) {
	const areas = [];
	if (st.system)
		areas.push(ctx.map.system());
	for (const { kind, b } of backupBanks(ctx))
		if (st[`${kind}:${b.id}`])
			for (let k = 0; k < b.count; k++)
				areas.push(b.area(k));
	if (st.buffers)
		for (const kind of Object.keys(kinds(ctx))) {
			try {
				areas.push(tempOf(ctx, kind, null));
			} catch { /* none of the kind */ }
		}
	return areas;
}
export const canBackUp = (ctx) => filesHere(ctx) && backupBanks(ctx).length > 0;

// BACKUP…: the system, each user bank, the edit buffers ticked, into a file (Backup DATE.syx in the first of the
// library's folders); o.then(path) once it is written
export function backupDialog(ctx, o = {}) {
	const st = { system: true, buffers: false, name: o.name || `Backup ${today()}.syx`, folder: folders()[0] || '', busy: false };
	for (const { kind, b } of backupBanks(ctx))
		st[`${kind}:${b.id}`] = b.id === 'USER';
	const go = async () => {
		if (!st.folder)
			return ctx.status('No folder for the file.');
		const path = await freePath(`${st.folder}/${syxName(st.name)}`);
		if (!path)
			return;
		st.busy = true;
		d.update();
		const bytes = await backUp(ctx, st);
		st.busy = false;
		d.close();
		if (!bytes)
			return ctx.status('The unit did not answer: no backup made.');
		if (writeBytes(ctx, path, bytes)) {
			ctx.status(`${baseName(path)}: backup made.`);
			ctx.render();
		}
	};
	const build = () => [h('h3', {}, `Back up the ${ctx.machine.title}`),
		h('div', { class: 'wavelist pickfile ticks' },
			h('div', { class: `it${st.system ? ' sel' : ''}`, onclick: () => { st.system = !st.system; d.update(); } }, h('span', { class: 'tick' }, st.system ? '✓' : ''), h('span', {}, 'System'), h('span', { class: 'c' }, 'the settings on MACHINE › System')),
			backupBanks(ctx).map(({ kind, b }) => {
				const id = `${kind}:${b.id}`;
				return h('div', { class: `it${st[id] ? ' sel' : ''}`, key: id, onclick: () => { st[id] = !st[id]; d.update(); } }, h('span', { class: 'tick' }, st[id] ? '✓' : ''),
					h('span', {}, `${b.id === 'USER' ? 'User' : b.label} ${kind.toLowerCase()}`), h('span', { class: 'c' }, String(b.count)));
			}),
			h('div', { class: `it${st.buffers ? ' sel' : ''}`, onclick: () => { st.buffers = !st.buffers; d.update(); } }, h('span', { class: 'tick' }, st.buffers ? '✓' : ''), h('span', {}, 'The edit buffers'), h('span', { class: 'c' }, 'the sounds being edited, unwritten'))),
		h('div', { class: 'grid' }, h('span', { class: 'hint fl' }, 'File'), h('input', { type: 'text', value: st.name, spellcheck: 'false', oninput: (e) => { st.name = e.value; } })),
		h('div', { class: 'grid' }, h('span', { class: 'hint fl' }, 'Folder'), folderPick(st, () => d.update())),
		h('div', { class: 'grid', style: { marginTop: '10px' } }, h('span', { style: { flex: 1 } }), h('span', { class: 'hint' }, st.busy ? 'Reading the machine…' : ''),
			h('button', { disabled: st.busy, onclick: () => d.close() }, 'Cancel'),
			h('button', { class: 'cool', disabled: st.busy || !ctx.midi.reaches() || !backupAreas(ctx, st).length, onclick: go }, 'BACK UP'))];
	const d = view.dialog(build, { cls: 'wide libfile', onKey: () => st.busy });
	return d;
}
async function backUp(ctx, st) {
	return dumpAreas(ctx, backupAreas(ctx, st), 'Backing up');
}

// the machine's areas the sounds' messages write into, each once, in address order
function overwritten(ctx, sounds) {
	const all = syx.sounds(ctx.map), out = new Map();
	for (const x of sounds)
		for (const m of x.msgs)
			for (const a of all)
				if (a.base < m.addr + m.data.length && m.addr < a.end)
					out.set(a.base, a);
	return [...out.values()].sort((a, b) => a.base - b.base);
}
// a path not taken yet: the one given, else with " (2)" and on before its extension
function freeName(path) {
	const taken = (p) => !!(platform.readPath && platform.readPath(p));
	if (!taken(path))
		return path;
	const m = /^(.*?)(\.[^./\\]*)?$/.exec(path);
	for (let n = 2; ; n++)
		if (!taken(`${m[1]} (${n})${m[2] || ''}`))
			return `${m[1]} (${n})${m[2] || ''}`;
}

// RESTORE…: what a backup holds, each group ticked going back to the places it was read from, after a backup of the
// machine first where that is ticked
export function restoreDialog(ctx, F) {
	if (!F.own || !F.groups.length)
		return ctx.status(`${F.name} holds no system or user sounds of the ${ctx.machine.title}.`);
	const st = { first: true, busy: false };
	for (const g of F.groups)
		st[g.id] = g.id !== 'system' && !g.temp;
	const go = async () => {
		const chosen = F.groups.filter((g) => st[g.id]);
		if (!chosen.length)
			return;
		st.busy = true;
		d.update();
		try {
			if (st.first) {
				// every area a message to be sent reaches into, read as it is now
				const L = ownLib(ctx), areas = L && L.backup ? null : overwritten(ctx, chosen.flatMap((g) => g.sounds));
				if (areas && !areas.length)
					return ctx.status('Nothing to back up: nothing restored.');
				const bytes = L && L.backup ? await L.backup(ctx) : await dumpAreas(ctx, areas, 'Backing up');
				if (!bytes || !bytes.length)
					return ctx.status('The unit did not answer: nothing restored.');
				if (!writeBytes(ctx, freeName(`${folders()[0]}/${syxName(`Backup ${today()} before restore`)}`), bytes))
					return ctx.status('The backup was not written: nothing restored.');
			}
			// (sent as one where the family does several writes so; a sound its family's send says the unit refused
			// stops it)
			const all = chosen.flatMap((g) => g.sounds), L = ownLib(ctx);
			let n = 0, stopped = false, cut = false;
			const run = async () => {
				n = 0;
				stopped = false;
				cut = false;
				for (const s of all) {
					if (!ctx.midi.reaches())
						return !(cut = true);
					if (s.send) {
						if ((await s.send(ctx, (k, t) => ctx.status(`Restoring: ${n + 1} of ${all.length}, ${k} of ${t}…`))) === false)
							return !(stopped = true);
					} else if (!(await syx.send(ctx, s.msgs, 0, (k, t) => ctx.status(`Restoring: ${n + 1} of ${all.length}, block ${k} of ${t}…`), s.set.via || null)))
						return !(cut = true);
					n++;
				}
				return true;
			};
			await (L && L.batch ? L.batch(ctx, 'Restoring', run) : run());
			forgetUser();
			usedFile(ctx, F.path);
			ctx.status(cut ? `${F.name}: ${n} of ${all.length} restored, the rest not: the ${ctx.machine.title} is out of reach.`
				: stopped ? `${F.name}: ${n} of ${all.length} restored, then the unit took no more.` : `${F.name}: restored.`);
			if (stopped && L && L.refused)
				await L.refused(ctx);
		} finally {
			st.busy = false;
			d.close();
			ctx.reload();
		}
	};
	const build = () => [h('h3', {}, `Restore from ${F.name}`),
		h('div', { class: 'hint' }, 'Everything ticked goes to the place it was read from and replaces what is there.'),
		h('div', { class: 'wavelist pickfile ticks' }, F.groups.map((g) => h('div', { class: `it${st[g.id] ? ' sel' : ''}`, key: g.id, onclick: () => { st[g.id] = !st[g.id]; d.update(); } },
			h('span', { class: 'tick' }, st[g.id] ? '✓' : ''), h('span', {}, g.label), h('span', { class: 'c' }, g.n ? `${g.n}${g.where ? ` → ${g.where}` : ''}` : '')))),
		toggleRow(st.first, `Back up the machine first, as Backup ${today()} before restore.syx`, () => { st.first = !st.first; d.update(); }),
		h('div', { class: 'grid', style: { marginTop: '10px' } }, h('span', { style: { flex: 1 } }), h('span', { class: 'hint' }, st.busy ? 'Restoring…' : ''),
			h('button', { disabled: st.busy, onclick: () => d.close() }, 'Cancel'),
			h('button', { class: 'warm', disabled: st.busy || !ctx.midi.reaches() || !F.groups.some((g) => st[g.id]) || (st.first && !folders().length), onclick: go }, 'RESTORE'))];
	const d = view.dialog(build, { cls: 'wide libfile', onKey: () => st.busy });
	return d;
}

// RESTORE… on USER's foot: one of the library's backups of the machine, then what of it goes back
export function restorePicker(ctx) {
	const list = listedFiles(ctx).map((x) => ({ x, F: fileOf(ctx, x) })).filter(({ F }) => F && F.backup)
		.sort((a, b) => (b.x.mtime || 0) - (a.x.mtime || 0));
	if (!list.length)
		return ctx.status('No backup of the machine in the library: BACKUP… makes one.');
	const d = view.dialog(() => [h('h3', {}, 'Restore from'),
		h('div', { class: 'wavelist pickfile' }, list.map(({ x, F }) => h('div', { class: 'it', key: x.path, onclick: () => { d.close(); restoreDialog(ctx, F); } },
			h('span', {}, x.name), h('span', { class: 'c' }, `${contentsText(F)} · ${x.folder}`)))),
		h('div', { class: 'grid', style: { marginTop: '10px' } }, h('span', { style: { flex: 1 } }), h('button', { onclick: () => d.close() }, 'Cancel'))], { cls: 'wide libfile' });
	return d;
}

// REMOVE FROM FILE: the selected sounds out of their file, once agreed to
export async function removeFromFile(ctx, kind, picks) {
	const F = picks[0].bank.file;
	const list = picks.map((p) => F.sounds[kind][p.k]);
	if (!(await platform.confirm(`Remove ${list.length === 1 ? `${list[0].num} ${list[0].name || ''}`.trim() : plural(list.length, kind)} from ${F.name}?`)))
		return;
	if (rewrite(ctx, F, list, []))
		ctx.status(`${plural(list.length, kind)} removed from ${F.name}.`);
	ctx.state.libSel = [];
	ctx.render();
}

// ---- a file's head over its list, and what its foot offers

// the file: its name and model, where it is and what it holds, SHOW FILE and SEND ALL… (RESTORE… for a backup)
export function fileHead(ctx, src) {
	const F = src.file, x = src.item;
	if (!F)
		return h('div', { class: 'sbfile' }, h('div', { class: 'about' }, h('b', {}, x.name), h('span', {}, 'Reading…')));
	const conv = F.foreign ? `the ${ctx.machine.title} converts a ${F.model}’s sounds itself` : null;
	const L = mediaLibrary();
	return h('div', { class: 'sbfile' },
		h('div', { class: 'about' }, h('b', {}, F.name, h('span', { class: 'pill model' }, F.model)),
			h('span', {}, [F.profile ? `profile ${x.name}` : fileOfPath(F.path), contentsText(F), x.size ? sizeWords(x.size) : null, conv].filter(Boolean).join(' · '))),
		L ? h('button', { onclick: () => L.show(fileOfPath(F.path)) }, 'SHOW FILE') : null,
		// (what reaches the unit marked so: greyed while it is out of reach)
		F.backup ? h('button', { class: 'warm unit', disabled: !ctx.midi.reaches(), onclick: () => restoreDialog(ctx, F) }, 'RESTORE…')
			: h('button', { class: 'unit', disabled: !ctx.midi.reaches() || !Object.keys(F.sounds).length, onclick: () => sendAll(ctx, F) }, 'SEND ALL…'));
}
const sizeWords = (n) => (n < 1024 ? `${n} bytes` : n < 1048576 ? `${Math.round(n / 1024)} KB` : `${(n / 1048576).toFixed(1)} MB`);
