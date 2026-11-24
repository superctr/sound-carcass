# /// script
# requires-python = ">=3.9"
# dependencies = ["numpy>=1.24"]
# ///
"""Finds the RAM byte a firmware keeps its sound mode in, for scemu_mode's table (src/scemu/modes.c).

    uv run tools/find_mode_byte.py MODEL [--romdir DIR] [--plans FILE] [--keep DIR] [--screens] [--lamps [ADDR]]
                                   [-- SCEMU-CLI ARGS]

Runs the machine (build/scemu-cli) through the plan tools/mode_plans.json has for MODEL: a step every few seconds,
each a label (the mode the machine is in after it) and what is done to get there (panel keys, messages), and the
RAM ranges dumped some seconds after each step.  The bytes that hold one value in every step of a label and
values no other mode shares are printed, the likeliest first (small values, the same for every label of a mode),
with the program ROM's id and, for the best, the line modes.c takes.  A new firmware is done by running its model's
plan (or a new plan) and checking the line on the machine: every mode reached from its panel, menus between.  What
follows "--" goes to scemu-cli as it is (--board, --nvram).  A byte must hold however the firmware lays its work
memory out: a plan's "variants" are runs with other arguments (boards fitted: "{roms}" is the ROM directory's parent),
and only the bytes that follow the mode alike in every one of them are kept, so that what a heap allocates, which
the boards move, drops out.  --lamps prints each step of the first run with the best candidate's value (or ADDR's)
and the panel's lamps lit then (by the editor's panel map, src/editor/panel/MODEL.json), to see the two agree.

A step's actions, done 0.6 s apart:
    KEY              a panel key (build/scemu-cli's names), pressed and let go
    HOLD+KEY         HOLD held while KEY is pressed (shift+perform)
    gm1 gm2 gs xg    GM System On, GM2 System On, GS Reset, XG System On
    dt1:MODEL:ADDR:DATA   a Roland data set to device 10H (hex; MODEL one or more bytes, ADDR 3 or 4)
    sysex:HEX        any exclusive message, F0 to F7
    cc:CH:NUM:VAL    pc:CH:PROG    a control or program change (CH 0-15)
With "noise" in the plan, random program changes and controllers (modulation, volume, pan, expression, reverb,
chorus) on the sixteen channels are sent between each step and its dump, so that the parts' data, which follows no
mode, drops out.
"""
import argparse
import json
import os
import random
import shutil
import subprocess
import sys
import tempfile

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
NAMED = {
    'gm1': 'F07E7F0901F7', 'gm2': 'F07E7F0903F7', 'gs': 'F04110421240007F0041F7',
    'xg': 'F043104C00007E00F7',
}
MODE_ENUM = {'patch': 'P', 'performance': 'F', 'rhythm': 'R', 'gm': 'G', 'multitimbre': 'M'}


def dt1(model, addr, data):
    body = bytes.fromhex(addr) + bytes.fromhex(data)
    return bytes([0xF0, 0x41, 0x10]) + bytes.fromhex(model) + bytes([0x12]) + body + bytes([(128 - sum(body) % 128) % 128, 0xF7])


def smf(events):
    """A format-0 file at 120 bpm, 480 ticks a quarter: 960 ticks a second."""
    def vlq(n):
        out = [n & 0x7F]
        n >>= 7
        while n:
            out.insert(0, (n & 0x7F) | 0x80)
            n >>= 7
        return bytes(out)
    track, last = b'', 0
    for t, msg in sorted(events, key=lambda e: e[0]):
        tick = int(round(t * 960))
        track += vlq(tick - last)
        last = tick
        track += (b'\xF0' + vlq(len(msg) - 1) + msg[1:]) if msg[0] == 0xF0 else msg
    track += b'\x00\xFF\x2F\x00'
    return b'MThd' + (6).to_bytes(4, 'big') + (0).to_bytes(2, 'big') + (1).to_bytes(2, 'big') + (480).to_bytes(2, 'big') \
        + b'MTrk' + len(track).to_bytes(4, 'big') + track


def build(plan):
    """The presses (scemu-cli arguments), the MIDI events and the dump times of a plan."""
    first, every, settle = plan.get('first', 10), plan.get('every', 6), plan.get('settle', 5)
    presses, events, dumps = [], [], []
    rng = random.Random(1)
    for i, (label, actions) in enumerate(plan['steps']):
        t = first + every * i
        for k, a in enumerate(actions):
            at = t + 0.6 * k
            if a in NAMED:
                events.append((at, bytes.fromhex(NAMED[a])))
            elif a.startswith('dt1:'):
                _, model, addr, data = a.split(':')
                events.append((at, dt1(model, addr, data)))
            elif a.startswith('sysex:'):
                events.append((at, bytes.fromhex(a[6:])))
            elif a.startswith('cc:'):
                _, ch, num, val = a.split(':')
                events.append((at, bytes([0xB0 | int(ch), int(num), int(val)])))
            elif a.startswith('pc:'):
                _, ch, prog = a.split(':')
                events.append((at, bytes([0xC0 | int(ch), int(prog)])))
            elif '+' in a:
                hold, key = a.split('+')
                presses += ['--press', f'{at:.2f}', hold, '1.2', '--press', f'{at + 0.4:.2f}', key, '0.3']
            else:
                presses += ['--press', f'{at:.2f}', a]
        if plan.get('noise'):
            for ch in range(16):
                at = t + settle - 2.5 + 0.05 * ch
                events.append((at, bytes([0xC0 | ch, rng.randrange(128)])))
                for k, cc in enumerate((1, 7, 10, 11, 91, 93)):
                    events.append((at + 0.005 * (k + 1), bytes([0xB0 | ch, cc, rng.randrange(128)])))
        dumps.append(t + settle)
    return presses, events, dumps


def run(model, romdir, plan, work, screens, extra):
    os.makedirs(work, exist_ok=True)
    presses, events, dumps = build(plan)
    cli = os.path.join(ROOT, 'build', 'scemu-cli')
    pid = subprocess.run([cli, romdir, os.devnull, '--model', model, '--program-id'], capture_output=True, text=True).stdout.strip()
    snaps = []
    for r, (base, size) in enumerate(plan['ranges']):
        d = os.path.join(work, f'range{r}')
        os.makedirs(d, exist_ok=True)
        args = [cli, romdir, os.devnull, '--model', model, '--seconds', f'{dumps[-1] + 1:.1f}', '--dump-ram', d, base, size] + presses + extra
        for t in dumps:
            args += ['--dump-at', f'{t:.2f}']
        if events:
            mid = os.path.join(work, 'plan.mid')
            with open(mid, 'wb') as f:
                f.write(smf(events))
            args += ['--midi', mid, '--midi-at', '0']
        if screens and r == 0:
            args += ['--lcd-every', '1', '--lcd-pgm', os.path.join(work, 'screen')]
        out = subprocess.run(args, capture_output=True, text=True)
        if out.returncode:
            sys.exit(out.stderr)
        if screens and r == 0:
            with open(os.path.join(work, 'screens.txt'), 'w') as f:
                f.write(out.stdout + out.stderr)
        snaps.append((int(base, 0), np.stack([np.fromfile(os.path.join(d, f'ram_{i:02d}.bin'), dtype=np.uint8) for i in range(len(dumps))])))
        if r == 0:
            with_leds = [int(open(os.path.join(d, f'leds_{i:02d}.txt')).read()) for i in range(len(dumps))]
    return pid, snaps, work, with_leds


def lamp_names(model):
    """the panel's lamps by their bit in scemu_leds, from the editor's panel map"""
    try:
        with open(os.path.join(ROOT, 'src', 'editor', 'panel', f'{model}.json')) as f:
            panel = json.load(f)
    except OSError:
        return {}
    names = {k['lamp']['led']: k['name'] for k in panel.get('keys', []) if k.get('lamp') and k['lamp'].get('led') is not None}
    names.update({l['led']: l['name'] for l in panel.get('lamps', []) if l.get('led') is not None})
    return names


def candidates(plan, snaps):
    """(sort key..., address, values by label, values by mode) of every byte that follows the plan's modes"""
    labels = [s[0] for s in plan['steps']]
    modes = plan['labels']
    found = []
    for base, s in snaps:
        ok = np.ones(s.shape[1], bool)
        first = {}
        for lab in sorted(set(labels)):
            idx = [i for i, l in enumerate(labels) if l == lab]
            ok &= (s[idx] == s[idx[0]]).all(0)
            first[lab] = s[idx[0]]
        labs = sorted(first)
        for a in range(len(labs)):
            for b in range(a + 1, len(labs)):
                if modes[labs[a]] != modes[labs[b]]:
                    ok &= first[labs[a]] != first[labs[b]]
        for i in np.nonzero(ok)[0]:
            vals = {lab: int(first[lab][i]) for lab in labs}
            per_mode = {}
            for lab, v in vals.items():
                per_mode.setdefault(modes[lab], set()).add(v)
            same = all(len(v) == 1 for v in per_mode.values())
            small = max(vals.values()) < 8
            found.append((not small, not same, max(vals.values()), base + int(i), vals, per_mode))
    found.sort(key=lambda f: f[:4])
    return found


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('model')
    ap.add_argument('--romdir', help='the ROM set (default ~/.mame/roms/MODEL)')
    ap.add_argument('--plans', default=os.path.join(HERE, 'mode_plans.json'))
    ap.add_argument('--keep', help='a directory to keep the dumps, the MIDI file and the screens in')
    ap.add_argument('--screens', action='store_true', help='the glass every second into the kept directory, to check the labels')
    ap.add_argument('--count', type=int, default=20, help='candidates printed')
    ap.add_argument('--lamps', nargs='?', const='best', help='each step\'s value of the best candidate (or ADDR) beside the lamps lit')
    ap.add_argument('extra', nargs='*', help='after --: scemu-cli\'s own arguments, as they are')
    a = ap.parse_args()
    with open(a.plans) as f:
        plan = json.load(f)[a.model]
    romdir = a.romdir or os.path.expanduser(f'~/.mame/roms/{a.model}')
    work = a.keep or tempfile.mkdtemp(prefix='modebyte-')
    try:
        report(a, plan, romdir, work)
    finally:
        if not a.keep:
            shutil.rmtree(work, ignore_errors=True)


def report(a, plan, romdir, work):
    roms = os.path.dirname(os.path.abspath(romdir))
    variants = [[]] + [[x.replace('{roms}', roms) for x in v] for v in plan.get('variants', [])]
    found = None
    for k, v in enumerate(variants):
        pid, snaps, _, leds = run(a.model, romdir, plan, os.path.join(work, f'variant{k}'), a.screens and k == 0, v + a.extra)
        if k == 0:
            first_snaps, first_leds = snaps, leds
        these = candidates(plan, snaps)
        if found is None:
            found = these
        else:
            seen = {(f[3], tuple(sorted(f[4].items()))) for f in these}
            found = [f for f in found if (f[3], tuple(sorted(f[4].items()))) in seen]
    print(f'{a.model}: program id {pid}, {len(found)} candidates in {len(variants)} run(s)' + (f' (kept in {work})' if a.keep else ''))
    for small_not, mixed, _, addr, vals, per_mode in found[:a.count]:
        print(f'  {addr:#010x}  ' + '  '.join(f'{lab}={v}' for lab, v in vals.items()) + ('' if not mixed else '  (a mode with several values: the labels\' screens apart)'))
    if found and not found[0][0]:
        _, _, _, addr, _, per_mode = found[0]
        table = ['0'] * 8
        for mode, vs in per_mode.items():
            for v in vs:
                table[v] = MODE_ENUM[mode]
        while table and table[-1] == '0':
            table.pop()
        print(f'modes.c: {{ 0x{pid}ull, {addr:#x}, {{ {", ".join(table)} }} }},')
    if a.lamps and (found or a.lamps != 'best'):
        addr = found[0][3] if a.lamps == 'best' else int(a.lamps, 0)
        names = lamp_names(a.model)
        print(f'the lamps beside {addr:#010x}:')
        for i, (label, actions) in enumerate(plan['steps']):
            v = next(int(s[i][addr - base]) for base, s in first_snaps if 0 <= addr - base < s.shape[1])
            lit = [names.get(b, f'led{b}') for b in range(32) if first_leds[i] >> b & 1 and names.get(b) != 'midi']
            print(f'  {label} {" ".join(actions)[:28]:28} {v:3}  {" ".join(lit)}')


if __name__ == '__main__':
    main()
