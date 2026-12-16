#!/usr/bin/env python3
# panvk-sbfs.py LOG: the SBFS lines of mesa26-panvk-fps60-diag.patch (one per PanVK fragment shader compile) in a USB console log,
# summed per process: count, mean/max binary size, registers, FAU words (reserved = PanVK sysvals + push constants), UBOs,
# textures, spilling shaders; the six largest binaries; and the last SBDRAW lines (per-draw means).
import re, sys, collections
L = open(sys.argv[1], 'rb').read().decode('latin1').splitlines()
per = collections.defaultdict(list)
for l in L:
    m = re.search(r'SBFS pid (\d+) k (\w+): size (\d+) regs (\d+) tls (\d+) fau (\d+) \(reserved (\d+)\) ubo_mask (\w+) ubos (\d+) tex (\d+) preload (\w+) (.*)', l)
    if m:
        per[m.group(1)].append(dict(k=m.group(2), size=int(m.group(3)), regs=int(m.group(4)), tls=int(m.group(5)), fau=int(m.group(6)),
                                    res=int(m.group(7)), ubos=int(m.group(9)), tex=int(m.group(10)), name=m.group(12).strip()[:40]))
for pid, v in per.items():
    n = len(v); f = lambda k: sum(x[k] for x in v) / n
    print(f"pid {pid} sbpv {v[0]['k']}: {n} fragment shaders; mean size {f('size'):.0f} B (max {max(x['size'] for x in v)}), regs {f('regs'):.1f}, "
          f"fau words {f('fau'):.1f} (reserved {f('res'):.1f}, max {max(x['fau'] for x in v)}), ubos {f('ubos'):.2f}, tex {f('tex'):.2f}, "
          f"spilling {sum(1 for x in v if x['tls'])}")
    for x in sorted(v, key=lambda x: -x['size'])[:6]:
        print(f"   {x['size']:6d} B regs {x['regs']:2d} fau {x['fau']:3d} res {x['res']:3d} tls {x['tls']} {x['name']}")
for l in [l for l in L if 'SBDRAW' in l][-6:]:
    print(l[l.index('SBDRAW'):][:240])
