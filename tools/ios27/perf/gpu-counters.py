#!/usr/bin/env python3
# gpu-counters.py LAYOUT_XML LOG [MARKS] [--l2fix]: the Mali hardware counter dumps of the fork kernel's sgu_pc=S diagnostic
# ("STARLTE GPU PC ..." lines in a USB console log), decoded with Arm's counter layout for the GPU (Mesa ships Arm's database:
# src/panfrost/perf/database/hardwarelayout/Mali-G72.xml, MIT). With MARKS (lines "HH:MM:SS K<knob> R<round> start"), the dumps
# are grouped by the round they were armed in. Per group and run-time bin (>= 8 ms, 4-8 ms): chains, mean run time, and the
# counters per chain and per rasterized 2x2 quad. --l2fix: for logs of the first build (28 Nov 20:0x, 'cores 21'), where L2
# slices 1-3 were summed into the shader-core sums: those are taken back out as 3x slice 0 (an approximation).
import re, sys
args = [a for a in sys.argv[1:] if not a.startswith('--')]
fix = '--l2fix' in sys.argv
if len(args) < 2:
    sys.exit(__doc__ or 'usage: gpu-counters.py LAYOUT_XML LOG [MARKS] [--l2fix]')
s = open(args[0]).read()
names = {}
for kind, blk in zip(['JM', 'TILER', 'SC', 'L2'], re.findall(r'<CounterBlock type="[^"]+"[^>]*>(.*?)</CounterBlock>', s, re.S)):
    names[kind] = {int(i): n for n, i in re.findall(r'name="([^"]+)" index="(\d+)"', blk)}
inv = {k: {v: i for i, v in names[k].items()} for k in names}
L = open(args[1], 'rb').read().decode('latin1').splitlines()
marks = [l.split() for l in open(args[2]) if ' start' in l] if len(args) > 2 else []
def group_at(t):
    k = 'all'
    for m in marks:
        if m[0] <= t:
            k = m[1]
    return k
dumps, armed = [], None
for l in L:
    if 'STARLTE GPU PC: armed' in l:
        armed = l[:8]
    if 'STARLTE GPU PC: done' in l:
        hm = re.search(r'chains (\d+)/(\d+)/(\d+)/(\d+) us (\d+)/(\d+)/(\d+)/(\d+)', l)
        dumps.append({'t': armed or l[:8], 'n': [int(hm.group(i)) for i in range(1, 5)], 'us': [int(hm.group(i)) for i in range(5, 9)], 'v': {}})
    m = re.search(r'STARLTE GPU PC (\S+) (JM|TILER|L2|SC) (\d+):((?: \d+)+)', l)
    if m and dumps:
        b, k, o = m.group(1), m.group(2), int(m.group(3))
        for j, v in enumerate(m.group(4).split()):
            dumps[-1]['v'].setdefault(b, {}).setdefault(k, {})[o + j] = int(v)
agg = {}
for d in dumps:
    g = group_at(d['t'])
    for bi, b in enumerate(['long>=8ms', 'mid4-8ms', 'short1-4ms', 'tiny<1ms']):
        a = agg.setdefault((g, b), {'n': 0, 'us': 0, 'v': {}})
        a['n'] += d['n'][bi]
        a['us'] += d['us'][bi]
        for k, vals in d['v'].get(b, {}).items():
            for i, x in vals.items():
                a['v'].setdefault(k, {}).setdefault(i, 0)
                a['v'][k][i] += x
for (g, b), a in sorted(agg.items(), key=lambda x: (str(x[0][0]), x[0][1])):
    if a['n'] == 0 or b not in ('long>=8ms', 'mid4-8ms'):
        continue
    v = a['v']; sc = dict(v.get('SC', {})); l2 = v.get('L2', {}); jm = v.get('JM', {}); n = a['n']
    if fix:
        for i in sc:
            sc[i] -= 3 * l2.get(i, 0)
    S = lambda nm: sc.get(inv['SC'][nm], 0)
    L2 = lambda nm: l2.get(inv['L2'][nm], 0)
    q = S('FRAG_QUADS_RAST') or 1
    print(f"{g} {b}: {n} chains, {a['us']/n/1000:.2f} ms each | per chain: {S('FRAG_QUADS_RAST')*4/n/1e6:.2f} Mpx shaded, "
          f"prims {S('FRAG_PRIMITIVES')/n:.0f} (rasterized {S('FRAG_PRIM_RAST')/n:.0f}), tiles {S('FRAG_PTILES')/n:.0f}")
    print(f"   per quad: FRAG_ACTIVE {S('FRAG_ACTIVE')/q:.1f} core-cycles, EXEC_INSTR_COUNT {S('EXEC_INSTR_COUNT')/q:.1f}, "
          f"EXEC_INSTR_STARVING {S('EXEC_INSTR_STARVING')/q:.1f}, TEX_INSTR {S('TEX_INSTR')/q:.2f}, TEX_STARVE_CACHE {S('TEX_STARVE_CACHE')/q:.2f}, "
          f"VARY_INSTR {S('VARY_INSTR')/q:.2f}, LS reads {(S('LS_MEM_READ_FULL')+S('LS_MEM_READ_SHORT'))/q:.2f}, QUAD_FPK_KILLER {S('QUAD_FPK_KILLER')/q:.2f}")
    print(f"   L2 read beats per quad: texture {S('BEATS_RD_TEX')/q:.2f} (external {S('BEATS_RD_TEX_EXT')/q:.2f}), load/store {S('BEATS_RD_LSC')/q:.2f}, "
          f"fragment front-end {S('BEATS_RD_FTC')/q:.2f}, other {S('BEATS_RD_OTHER')/q:.2f}; tile buffer write beats {S('BEATS_WR_TIB')/q:.2f}")
    print(f"   L2 slice 0 per chain: external read beats {L2('L2_EXT_READ_BEATS')/n:.0f}, write beats {L2('L2_EXT_WRITE_BEATS')/n:.0f}, "
          f"read lookups {L2('L2_READ_LOOKUP')/n:.0f}; JM GPU_ACTIVE {jm.get(inv['JM']['GPU_ACTIVE'],0)/n:.0f} cycles")
