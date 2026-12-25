#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""board-test.py : the Galaxy S9 (starlte) and S9+ (star2lte) told apart, from the device tree to the image (--board).

  - the S9's tree is what it was: no word of the S9+ in it, and --board starlte is the default;
  - the S9+'s tree differs from it in its names alone, and still answers to samsung,starlte;
  - image-board.py reads the board back from a serialised tree, says none for a file without one, and refuses the wrong one;
  - the S9+'s command line fits the payload, sets nothing twice and names only arguments a kernel source reads;
  - make-boot-image.sh refuses what the S9+ has not got (the camera node, scion-boot's loader) and a payload of the other phone.
No Apple input is needed: the donor tree is made here. Run: python3 tools/ios27/s9/board-test.py
"""
import os
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
T27 = HERE.parent
sys.path.insert(0, str(T27 / 'herolte'))
sys.path.insert(0, str(T27))
import adt  # noqa: E402
import mkadt  # noqa: E402
import mkadt_starlte  # noqa: E402

fails = 0


def check(what, ok, more=''):
    global fails
    print(('ok   ' if ok else 'FAIL ') + what + ('' if ok else ': %s' % more))
    fails += 0 if ok else 1


def donor(path):
    root = mkadt.node('device-tree', [('compatible', mkadt.cstr('Donor'))])
    root.children = [mkadt.node('product', [('product-name', mkadt.cstr('iPhone'))])]
    Path(path).write_bytes(adt.serialize(root))
    return str(path)


def flat(node, at=''):
    """{path/property: value} of a tree"""
    here = at + '/' + node.name
    out = {here + ':' + k: v for k, _, v in node.props}
    for c in node.children:
        out.update(flat(c, here))
    return out


def run(*cmd):
    return subprocess.run([str(c) for c in cmd], capture_output=True, text=True)


with tempfile.TemporaryDirectory() as tmp:
    tmp = Path(tmp)
    d = donor(tmp / 'donor.adt')
    mkadt.D22AP_ADT = d
    os.urandom = lambda n: b'\x5a' * n              # the tree's random seed: the same in each
    trees = {b: mkadt_starlte.build(big=True, iphone11=d, **k) for b, k in
             (('default', {}), ('starlte', {'board': 'starlte'}), ('star2lte', {'board': 'star2lte'}))}
    blob = {b: adt.serialize(t) for b, t in trees.items()}
    check('the default board is the S9', blob['default'] == blob['starlte'])
    check('no word of the S9+ in the S9\'s tree', b'star2' not in blob['starlte'])
    a, b = flat(trees['starlte']), flat(trees['star2lte'])
    differ = sorted(k.split(':')[1] for k in set(a) | set(b) if a.get(k) != b.get(k))
    check('the S9+\'s tree differs in its names alone', differ == ['compatible', 'firmware-version', 'system-firmware-version'], differ)
    names = trees['star2lte'].prop('compatible').split(b'\0')
    check('the S9+ is a star2lte first and still a starlte', b'samsung,star2lte' in names and
          names.index(b'samsung,star2lte') < names.index(b'samsung,starlte'), names)

    board = HERE / 'image-board.py'
    for name in ('starlte', 'star2lte'):
        other = 'star2lte' if name == 'starlte' else 'starlte'
        f = tmp / (name + '.payload')
        f.write_bytes(b'SWEETXNU' + b'\0' * 5000 + blob[name] + b'\0' * 100)
        p = run(sys.executable, board, f)
        check('image-board reads %s back' % name, p.returncode == 0 and p.stdout.strip() == name, p.stdout + p.stderr)
        check('image-board --want %s takes it' % name, run(sys.executable, board, '--want', name, f).returncode == 0)
        p = run(sys.executable, board, '--want', other, f)
        check('image-board --want %s refuses it' % other, p.returncode == 1 and 'made for' in p.stderr, p.stderr)
    for what, data in (('an empty file', b''), ('Android\'s BOOT', b'ANDROID!' * 100)):
        (tmp / 'x').write_bytes(data)
        p = run(sys.executable, board, '--want', 'star2lte', tmp / 'x')
        check('image-board: %s names no board' % what, p.returncode == 0 and p.stdout.strip() == 'none', p.stdout + p.stderr)

    line = (T27 / 'cmdline' / 'star2lte.txt').read_text()
    keys = [w.split('=')[0] for w in line.split()]
    known = {w.split('\t')[2] for w in (HERE.parents[2] / 'configs' / 'symbols.tsv').read_text().splitlines() if w.count('\t') > 2}
    # read by the fork's own files, which the list of this repository's drivers does not have
    known |= {'sweetfb_lh', 'cam_switch', 'cp'}
    check('the S9+\'s line: one line, room for the time and the libraries', '\n' not in line and len(line) < 400, len(line))
    check('the S9+\'s line sets nothing twice', len(keys) == len(set(keys)), keys)
    check('the S9+\'s line names only known arguments', set(keys) <= known, sorted(set(keys) - known))

    mk = HERE / 'make-boot-image.sh'
    for what, args, say in (
            ('an unknown board', ('--board', 'crownlte'), '--board starlte or star2lte'),
            ('the S9+ with the camera node', ('--board', 'star2lte', '--camera-node', 'yes'), 'its cameras'),
            ('the S9+ with scion-boot\'s loader', ('--board', 'star2lte', '--loader-kind', 'scion'), 'for the S9 only'),
            ('the S9\'s payload for the S9+', ('--board', 'star2lte', '--payload', tmp / 'starlte.payload'), 'the other phone'),
            ('the S9+\'s payload for the S9', ('--payload', tmp / 'star2lte.payload'), 'the other phone')):
        p = run('bash', mk, *args)
        check('make-boot-image refuses %s' % what, p.returncode != 0 and say in p.stderr, p.stderr)
    p = run('bash', mk, '--board', 'star2lte', '--payload', tmp / 'star2lte.payload')
    check('make-boot-image takes the S9+\'s payload for the S9+ (and then wants its template)', '--template' in p.stderr, p.stderr)

sys.exit(1 if fails else 0)
