#!/usr/bin/env python3
# Copyright (c) 2026 ian karlsson
# SPDX-License-Identifier: BSD-3-Clause
"""Builds a machine's program ROM images from its system update, as scemu and MAME take them.

    python3 tools/roms_from_update.py [-o DIR] UPDATE...

UPDATE is the update as you have it, packed or unpacked: an archive, a folder, or the files themselves.  Archives
inside archives are opened too.  Each update found is written as DIR/SET/NAME (DIR defaults to the current folder),
under the names MAME's sets use, so DIR may be scemu's ROM folder or ~/.mame/roms.  An update is recognised by its
contents, never by its file names.  The machines: the XV-3080, XV-5080, JV-2080, SD-90 and Fantom.

An update holds only what the machine rewrites in the field: what else a set needs is printed after it.  An image
whose CRC32 scemu does not list (another version, say) is still written, with a note: scemu then takes it only as a
file of your own (docs/roms.md).
"""

import argparse
import io
import os
import re
import struct
import sys
import zipfile
import zlib

MIB = 0x100000

# crc32: (set, file name, what it is)
KNOWN = {
    0x4d5b2473: ('xv3080', 'xv-3080_v1.11.ic1', 'XV-3080 program flash 1.11'),
    0x598f5c14: ('xv5080', 'xv-5080_v1.30.ic1', 'XV-5080 program flash 1.30'),
    0x91da248e: ('xv5080', 'xv-5080_v1.28.ic1', 'XV-5080 program flash 1.28'),
    0x8f2e7ede: ('jv2080', 'jv2080_1.02.ic2', 'JV-2080 program flash 1.02'),
    0xe44fb343: ('sd90', 'sd90_v1.03.bin', 'SD-90 program flash 1.03'),
    0x318821c0: ('fantom', 'fantom_v1.20.ic5', 'Fantom program flash 1.20'),
    0xf9fae390: ('fantom', 'fantom_v1.18.ic5', 'Fantom program flash 1.18'),
}

# set: (machine, what the update does not give)
NEEDS = {
    'xv3080': ('XV-3080', 'the CPU ROM (IC3) and the wave ROMs (IC26, IC29)'),
    'xv5080': ('XV-5080', 'the CPU ROM (IC3) and the wave ROMs (IC26, IC29)'),
    'jv2080': ('JV-2080', "the CPU ROM and the JV-1080's four wave ROMs"),
    'sd90': ('SD-90', 'the wave ROMs (IC28, IC29)'),
    'fantom': ('Fantom', "the wave ROMs (IC48, IC51)"),
}


class UpdateError(Exception):
    pass


# --- LHA archives (-lh0- to -lh7-), alone or after a self-extractor's code

def crc16(data, crc=0):
    table = _CRC16
    for b in data:
        crc = (crc >> 8) ^ table[(crc ^ b) & 0xff]
    return crc


def _crc16_table():
    t = []
    for i in range(256):
        c = i
        for _ in range(8):
            c = (c >> 1) ^ 0xa001 if c & 1 else c >> 1
        t.append(c)
    return t


_CRC16 = _crc16_table()
_LH = re.compile(rb'-lh[0-7]-')


def lha_find(data):
    """The offset of the first header of an LHA archive in data (a self-extractor's after its code), or None."""
    for m in _LH.finditer(data):
        at = m.start() - 2
        if at < 0 or at + 24 > len(data) or data[at + 20] > 2:
            continue
        try:
            next(lha_members(data, at))
            return at
        except (UpdateError, StopIteration, struct.error, IndexError):
            continue
    return None


def lha_members(data, at):
    """Yield (name, contents) of every member from the header at offset at."""
    while at < len(data) and data[at] != 0:
        level = data[at + 20]
        method = data[at + 2:at + 7]
        packed, size = struct.unpack_from('<II', data, at + 7)
        if level == 2:
            header_size, = struct.unpack_from('<H', data, at)
            name, crc = '', struct.unpack_from('<H', data, at + 21)[0]
            next_size, = struct.unpack_from('<H', data, at + 24)
            pos = at + 26
            while next_size:
                kind = data[pos]
                body = data[pos + 1:pos + next_size - 2]
                if kind == 1:
                    name = body.decode('latin1')
                elif kind == 2:
                    name = body.replace(b'\xff', b'/').decode('latin1') + name
                pos += next_size - 2
                next_size = data[pos] | data[pos + 1] << 8
                pos += 2
            start = at + header_size
        elif level in (0, 1):
            header_size = data[at] + 2
            name_len = data[at + 21]
            name = data[at + 22:at + 22 + name_len].decode('latin1').replace('\\', '/')
            crc, = struct.unpack_from('<H', data, at + 22 + name_len)
            start = at + header_size
            if level == 1:
                next_size, = struct.unpack_from('<H', data, at + header_size - 2)
                pos = start
                while next_size:
                    kind = data[pos]
                    if kind == 1:
                        name = data[pos + 1:pos + next_size - 2].decode('latin1')
                    pos += next_size
                    packed -= next_size
                    next_size, = struct.unpack_from('<H', data, pos - 2)
                start = pos
        else:
            raise UpdateError('LHA header level %d' % level)
        body = data[start:start + packed]
        if len(body) != packed:
            raise UpdateError('LHA member %s runs past the archive' % name)
        if method in (b'-lh0-', b'-lz4-'):
            out = bytes(body)
        elif method in (b'-lh5-', b'-lh6-', b'-lh7-'):
            out = lh_decode(body, size, {b'-lh5-': 13, b'-lh6-': 15, b'-lh7-': 16}[method])
        elif method == b'-lhd-':
            out = None
        else:
            raise UpdateError('LHA method %s' % method.decode('latin1'))
        if out is not None:
            if crc16(out) != crc:
                raise UpdateError('LHA member %s: CRC mismatch' % name)
            yield name, out
        at = start + packed


def _huffman_table(lengths):
    """(table, bits): table[next `bits` bits] = symbol << 5 | code length, the codes canonical."""
    bits = max(lengths)
    table = [0] * (1 << bits)
    code = 0
    for length in range(1, bits + 1):
        for sym, n in enumerate(lengths):
            if n == length:
                span = 1 << (bits - length)
                lo = code << (bits - length)
                if lo + span > len(table):
                    raise UpdateError('LHA: bad Huffman code lengths')
                table[lo:lo + span] = [sym << 5 | length] * span
                code += 1
        code <<= 1
    return table, bits


def lh_decode(src, size, dicbits):
    np, pbit = dicbits + 1, 4 if dicbits == 13 else 5
    out = bytearray()
    buf = cnt = pos = 0
    n_src = len(src)

    def get(n):
        nonlocal buf, cnt, pos
        while cnt < n:
            buf = (buf << 8) | (src[pos] if pos < n_src else 0)
            pos += 1
            cnt += 8
        cnt -= n
        v = buf >> cnt
        buf &= (1 << cnt) - 1
        return v

    def decode(tb):
        nonlocal buf, cnt, pos
        table, bits = tb
        while cnt < bits:
            buf = (buf << 8) | (src[pos] if pos < n_src else 0)
            pos += 1
            cnt += 8
        e = table[buf >> (cnt - bits)]
        cnt -= e & 31
        buf &= (1 << cnt) - 1
        return e >> 5

    def pt_lengths(nn, nbit, special):
        n = get(nbit)
        if n == 0:
            return [get(nbit) << 5], 0
        lengths = [0] * nn
        i = 0
        while i < n:
            c = get(3)
            if c == 7:
                while get(1):
                    c += 1
            lengths[i] = c
            i += 1
            if i == special:
                i += get(2)
        return _huffman_table(lengths[:nn])

    def c_lengths(pt):
        n = get(9)
        if n == 0:
            return [get(9) << 5], 0
        lengths = [0] * 510
        i = 0
        while i < n:
            c = decode(pt)
            if c <= 2:
                i += 1 if c == 0 else get(4) + 3 if c == 1 else get(9) + 20
            else:
                lengths[i] = c - 2
                i += 1
        return _huffman_table(lengths)

    while len(out) < size:
        count = get(16)
        pt = pt_lengths(19, 5, 3)
        ct = c_lengths(pt)
        pt = pt_lengths(np, pbit, -1)
        for _ in range(count):
            c = decode(ct)
            if c < 256:
                out.append(c)
                continue
            length = c - 253
            p = decode(pt)
            if p > 1:
                p = (1 << (p - 1)) + get(p - 1)
            start = len(out) - p - 1
            if start < 0:
                raise UpdateError('LHA: a match before the start')
            if p + 1 >= length:
                out += out[start:start + length]
            else:
                for k in range(length):
                    out.append(out[start + k])
            if len(out) >= size:
                break
    return bytes(out[:size])


# --- gathering the files

def members(path):
    """Yield (name, contents) of every file in path, archives opened, recursively."""
    if os.path.isdir(path):
        for root, dirs, files in os.walk(path):
            dirs.sort()
            for f in sorted(files):
                yield from expand(os.path.join(root, f), open(os.path.join(root, f), 'rb').read())
    else:
        yield from expand(path, open(path, 'rb').read())


def expand(name, data, depth=0):
    if depth > 4:
        return
    if data[:4] == b'PK\x03\x04':
        with zipfile.ZipFile(io.BytesIO(data)) as z:
            for info in sorted(z.infolist(), key=lambda i: i.filename):
                if not info.is_dir():
                    yield from expand(name + '/' + info.filename, z.read(info), depth + 1)
        return
    if data[:2] == b'MZ' or _LH.match(data, 2):
        at = lha_find(data)
        if at is not None:
            for inner, contents in lha_members(data, at):
                yield from expand(name + '/' + inner, contents, depth + 1)
            return
    yield name, data


# --- standard MIDI files of DT1 exclusive carrying the flash

def smf_events(data):
    """(exclusive messages, text metas) of every track; a track's length may overrun the file."""
    if data[:4] != b'MThd':
        raise UpdateError('not a standard MIDI file')
    pos = 8 + struct.unpack_from('>I', data, 4)[0]
    sysex, text = [], []
    while pos + 8 <= len(data):
        tag = data[pos:pos + 4]
        length, = struct.unpack_from('>I', data, pos + 4)
        pos += 8
        if tag == b'MTrk':
            _track(data, pos, min(pos + length, len(data)), sysex, text)
        pos += length
    return sysex, text


def _track(data, pos, end, sysex, text):
    def vlq():
        nonlocal pos
        value = 0
        while True:
            b = data[pos]
            pos += 1
            value = (value << 7) | (b & 0x7f)
            if not b & 0x80:
                return value

    status = 0
    try:
        while pos < end:
            vlq()
            b = data[pos]
            if b == 0xff:
                kind = data[pos + 1]
                pos += 2
                n = vlq()
                if kind in (1, 3):
                    text.append(data[pos:pos + n].decode('latin1'))
                pos += n
            elif b in (0xf0, 0xf7):
                pos += 1
                n = vlq()
                sysex.append(data[pos:pos + n])
                pos += n
            else:
                if b & 0x80:
                    status = b
                    pos += 1
                pos += 1 if (status & 0xf0) in (0xc0, 0xd0) else 2
    except IndexError:
        pass


def unpack7(septets):
    """Seven bytes packed in eight: a septet of their top bits, then their low seven bits."""
    out = bytearray()
    for i in range(0, len(septets), 8):
        msb = septets[i]
        for j, v in enumerate(septets[i + 1:i + 8]):
            out.append(v | ((msb >> j) & 1) << 7)
    return bytes(out)


def word_sum(data):
    return sum(struct.unpack('>%dH' % (len(data) // 2), data[:len(data) & ~1])) & 0xffff


def smf_family(sysex):
    """'jv2080', 'xv', 'fantom' or 'sd' from the first exclusive message, or None."""
    for s in sysex:
        if len(s) < 12 or s[0] != 0x41 or s[-1] != 0xf7:
            return None
        if s[2] == 0x6a and s[3] == 0x12:
            return 'jv2080'
        if s[2:5] == b'\x00\x10\x12':
            return 'xv' if s[1] in (0x10, 0x11) else 'fantom' if s[1] in (0, 1, 2) else None
        if s[2:5] == b'\x00\x48\x12' and s[1] in (0, 1, 2):
            return 'sd'
        return None
    return None


def smf_blocks(family, sysex, text, name):
    """[(address, length, checksum, data)]: data empty for a block the updater only erases."""
    if family == 'jv2080':
        septets, base = bytearray(), None
        for s in sysex:
            if s[2:4] != b'\x6a\x12' or s[4] != 0x70:
                raise UpdateError('%s: unexpected message %s' % (name, s[:8].hex(' ')))
            if (-sum(s[4:-2])) & 0x7f != s[-2]:
                raise UpdateError('%s: exclusive checksum' % name)
            if base is None:
                base = s[5] << 14 | s[6] << 7 | s[7]
            septets += s[8:-2]
        data = unpack7(bytes(septets))
        want = None
        for t in text:
            if 'CHECK SUM' in t:
                want = int(t.split('=')[1], 16)
        return [(base, len(data), word_sum(data) if want is None else want, data)]
    blocks = []
    for s in sysex:
        if s[0] != 0x41 or s[-1] != 0xf7 or s[4] != 0x12:
            raise UpdateError('%s: unexpected message %s' % (name, s[:8].hex(' ')))
        if (-sum(s[5:-2])) & 0x7f != s[-2]:
            raise UpdateError('%s: exclusive checksum' % name)
        kind, at = s[1], 5
        if family != 'xv':
            if s[5] != 0x0a:
                raise UpdateError('%s: area %02x' % (name, s[5]))
            at = 6
        a = s[at:at + 4]
        addr = a[0] << 21 | a[1] << 14 | a[2] << 7 | a[3]
        payload = s[at + 4:-2]
        body = unpack7(payload + b'\x00' * (-len(payload) % 8))
        if kind in (0x00, 0x11):
            n, = struct.unpack('>I', body[3:7] if len(payload) == 8 else body[2:6])
            blocks.append([addr, n, body[0] << 8 | body[1], bytearray()])
        elif kind == 0x02:
            continue
        else:
            if not blocks or addr != blocks[-1][0] + len(blocks[-1][3]):
                raise UpdateError('%s: data out of order at %06x' % (name, addr))
            blocks[-1][3] += body
    return [(a, n, c, bytes(d)[:n]) for a, n, c, d in blocks]


def flash_from_blocks(blocks, size, base=None, name='update'):
    base = min(b[0] for b in blocks) if base is None else base
    image = bytearray(b'\xff' * size)
    for addr, length, want, data in blocks:
        if not data:
            data = b'\xff' * length
        if len(data) != length or word_sum(data) != want:
            raise UpdateError('%s: block %06x: %d of %d bytes, checksum %04x, the update says %04x'
                              % (name, addr, len(data), length, word_sum(data), want))
        at = addr - base
        if at < 0 or at + length > size:
            raise UpdateError('%s: block %06x lies outside the flash' % (name, addr))
        image[at:at + length] = data
    return bytes(image)


# --- the Fantom's .rom update files

ROM_IDENTS = {b'MIGT4': 'fantom'}
FLASH_SIZE = {'fantom': 4 * MIB}
ERASE_ONLY = 0x0100


def rom_kind(data):
    ident = data[:8]
    if len(data) < 32 or ident[5:] != b'   ' or ident[:5] not in ROM_IDENTS:
        return None
    if data[:4] == b'\0\0\0\x10':
        return None
    return ROM_IDENTS[ident[:5]]


def rom_rows(data, name):
    count, = struct.unpack_from('>H', data, 8)
    if not count or 16 + 16 * count > len(data):
        raise UpdateError('%s: no block table' % name)
    rows = []
    for i in range(count):
        addr, length, csum, flags, offset = struct.unpack_from('>IIHHI', data, 16 + 16 * i)
        rows.append((addr & 0x1fffffff, length, csum, flags, offset))
    return rows


def put_rom(image, data, name):
    for addr, length, csum, flags, offset in rom_rows(data, name):
        if flags & ERASE_ONLY:
            continue
        block = data[offset:offset + length]
        if len(block) != length or addr + length > len(image):
            raise UpdateError('%s: block %06x runs past the file or the flash' % (name, addr))
        image[addr:addr + length] = block


# --- putting it together

def build(paths):
    """Yield (set, image) for every image the updates in paths make."""
    smfs, roms = {}, {}
    for path in paths:
        for name, data in members(path):
            if data[:4] == b'MThd':
                try:
                    sysex, text = smf_events(data)
                except UpdateError:
                    continue
                family = smf_family(sysex)
                if family:
                    smfs.setdefault((path, family), []).append((name, sysex, text))
            elif rom_kind(data):
                kind = rom_kind(data)
                roms.setdefault((path, kind), []).append((name, data))

    for (path, family), files in sorted(smfs.items()):
        blocks = []
        for name, sysex, text in files:
            blocks += smf_blocks(family, sysex, text, name)
        size = {'jv2080': 2 * MIB, 'xv': 2 * MIB, 'fantom': 4 * MIB, 'sd': 3 * MIB}[family]
        base = 0 if family in ('jv2080', 'fantom', 'sd') else None
        image = flash_from_blocks(blocks, size, base, path)
        if family == 'xv':
            kind = {b'MIIG4': 'xv5080', b'MIIG5': 'xv3080'}.get(image[:5])
            if kind is None:
                raise UpdateError('%s: an XV-family update for a machine scemu does not emulate (%s)'
                                  % (path, image[:5].decode('latin1')))
        elif family == 'sd':
            if not any('SD-90' in t for _, _, text in files for t in text):
                raise UpdateError('%s: a Studio Canvas update that is not the SD-90' % path)
            kind = 'sd90'
        else:
            kind = family
        yield kind, image

    for (path, kind), files in sorted(roms.items()):
        image = bytearray(b'\xff' * FLASH_SIZE[kind])
        for name, data in files:
            put_rom(image, data, name)
        yield kind, bytes(image)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('update', nargs='+', help='a zip, .exe, .lzh, folder or update file')
    ap.add_argument('-o', '--out', default='.', help='the folder to write the sets into (default: here)')
    args = ap.parse_args()

    written, seen = [], set()
    try:
        for kind, image in build(args.update):
            crc = zlib.crc32(image)
            if crc in seen:
                continue
            seen.add(crc)
            known = KNOWN.get(crc)
            if known:
                set_name, name, what = known
            else:
                set_name, name = kind, '%s_%08x.bin' % (kind, crc)
                what = '%s image scemu does not list' % NEEDS[kind][0]
            folder = os.path.join(args.out, set_name)
            os.makedirs(folder, exist_ok=True)
            path = os.path.join(folder, name)
            with open(path, 'wb') as f:
                f.write(image)
            print('%s: %s, %d bytes, CRC32 %08x' % (path, what, len(image), crc))
            if not known:
                print('  scemu does not recognise this one by its contents: name it as the program file of your '
                      'own on the MACHINE page (docs/roms.md, "Files of your own")')
            written.append(set_name)
    except UpdateError as e:
        sys.exit('error: %s' % e)
    if not written:
        sys.exit('error: no update found in %s' % ', '.join(args.update))
    for set_name in sorted(set(written)):
        machine, needs = NEEDS[set_name]
        if needs:
            print('%s also needs %s.' % (machine, needs))


if __name__ == '__main__':
    main()
