"""Checks the editor's hand-written list of the files built into the binary (src/editor/files.cmake).

    python3 tools/editor_files.py [EMU]

Reports every file under src/editor/js, maps and panel (and editor.css) that the list does not name, every one of
synthfs's address maps (thirdparty/synthfs/maps/*.json) that it does not name, every file it names that is not there,
and every file it names twice.  Exits 1 on any of them.  A synthfs map of a model the editor does not list (no entry
in src/editor/js/machines/index.js' MACHINES) is skipped where files.cmake does not name it: synthfs keeps maps of
machines a tree may leave out.  EMU is the tree's root, by default this script's parent's.
Standard library only.
"""

import os
import re
import sys

OWN = ('js', 'maps', 'panel')
SYNTHFS = 'thirdparty/synthfs/maps'


def listed(text):
    """The entries of set(EDITOR_FILES ...) in files.cmake, comments dropped."""
    text = re.sub(r'#[^\n]*', '', text)
    m = re.search(r'set\(\s*EDITOR_FILES\s+([^)]*)\)', text)
    if not m:
        raise SystemExit('files.cmake: no set(EDITOR_FILES ...)')
    return m.group(1).split()


def models(editor):
    """The model ids of MACHINES in js/machines/index.js."""
    with open(os.path.join(editor, 'js/machines/index.js'), encoding='utf-8') as f:
        text = f.read()
    m = re.search(r'export const MACHINES = \{([^}]*)\}', text)
    if not m:
        raise SystemExit('js/machines/index.js: no MACHINES')
    return {a or b for a, b in re.findall(r"^\s*(?:'([^']+)'|(\w+))\s*[:,]", m.group(1), re.M)}


def main():
    root = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), '..'))
    editor = os.path.join(root, 'src/editor')
    synthfs = os.path.join(root, SYNTHFS)
    with open(os.path.join(editor, 'files.cmake'), encoding='utf-8') as f:
        entries = listed(f.read())

    names, paths, twice = set(), set(), []
    for e in entries:
        name, _, path = e.partition('=')
        path = path.replace('${EDITOR_SYNTHFS_MAPS}', synthfs) if path else os.path.join(editor, name)
        if name in names:
            twice.append(name)
        names.add(name)
        paths.add(os.path.normpath(path))

    present = {os.path.join(editor, 'editor.css')}
    for top in OWN:
        for d, _, fs in os.walk(os.path.join(editor, top)):
            present.update(os.path.join(d, f) for f in fs)
    if os.path.isdir(synthfs):
        known = models(editor)
        present.update(os.path.join(synthfs, f) for f in os.listdir(synthfs)
                       if f.endswith('.json') and (f[:-5] in known or os.path.normpath(os.path.join(synthfs, f)) in paths))
    present = {os.path.normpath(p) for p in present}

    rel = lambda p: os.path.relpath(p, root)
    unlisted = sorted(rel(p) for p in present - paths)
    missing = sorted(rel(p) for p in paths if not os.path.isfile(p))
    for p in unlisted:
        print(f'not listed: {p}')
    for p in missing:
        print(f'listed, missing: {p}')
    for n in twice:
        print(f'listed twice: {n}')
    if unlisted or missing or twice:
        print(f'src/editor/files.cmake: {len(unlisted)} not listed, {len(missing)} missing, {len(twice)} twice')
        return 1
    print(f'src/editor/files.cmake: {len(entries)} files, every one there and none left out')
    return 0


if __name__ == '__main__':
    sys.exit(main())
