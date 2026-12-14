#!/usr/bin/env python3
"""The S9's device tree names a platform (root platform-name), as the identity it presents has it.

MobileGestalt answers HardwarePlatform from the root's platform-name. Without it CoreVideo logs "Failed to read
HardwarePlatform, MG query returned NULL" and PosterBoard's poster snapshot path aborts: Settings > Wallpaper spins for
ever. mkadt_starlte.py takes the name from the donor tree and, when the donor has none, from the SoC its chip-id names.
Run: python3 tools/ios27/s9/adt-platform-name-test.py (no Apple input needed: the donor trees are made here)."""
import os
import sys
import tempfile
from pathlib import Path

T27 = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(T27 / 'herolte'))
sys.path.insert(0, str(T27))
import adt  # noqa: E402
import mkadt  # noqa: E402
import mkadt_starlte  # noqa: E402

fails = 0


def check(what, ok):
    global fails
    print(('ok   ' if ok else 'FAIL ') + what)
    fails += 0 if ok else 1


def donor(path, platform=None):
    root = mkadt.node('device-tree', [('compatible', mkadt.cstr('Donor'))] +
                      ([('platform-name', mkadt.cstr(platform))] if platform else []),
                      [mkadt.node('product', [('product-name', mkadt.cstr('Donor'))])])
    Path(path).write_bytes(adt.serialize(root))


def platform_of(tree):
    root, _ = adt.parse(adt.serialize(tree))
    return dict((k, v) for k, f, v in root.props).get('platform-name')


with tempfile.TemporaryDirectory() as d:
    plain, named = os.path.join(d, 'plain.adt'), os.path.join(d, 'named.adt')
    donor(plain)
    donor(named, 't8030')
    mkadt.D22AP_ADT = plain    # the base tree's /product comes from a donor too (mkadt_starlte.py's __main__)
    for flag, soc in (('iphone11', 't8030'), ('ipad', 't8010'), ('iphone7', 't8010')):
        got = platform_of(mkadt_starlte.build(big=True, **{flag: plain}))
        check(f'--{flag} with a donor without platform-name: {got!r} (want {soc!r})', got == mkadt.cstr(soc))
    got = platform_of(mkadt_starlte.build(big=True, iphone11=named))
    check(f'--iphone11 with a donor that names t8030: {got!r}', got == mkadt.cstr('t8030'))
    mkadt.D22AP_ADT = named
    got = platform_of(mkadt_starlte.build(big=True, iphone7=named))
    check(f'--iphone7 keeps the donor\'s own name: {got!r}', got == mkadt.cstr('t8030'))

sys.exit(1 if fails else 0)
