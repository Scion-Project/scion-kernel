#!/usr/bin/env python3
"""swift-timebase.py CACHEDIR [--numer N --denom D] [--dry-run] : make Swift concurrency's sleeps wait on the S9.

libswift_Concurrency's swift_dispatchEnqueueWithDeadline turns a deadline in nanoseconds into mach ticks for dispatch_after /
dispatch_source_set_timer with a constant ns * 3 / 125: Apple's 24 MHz timebase (mach_timebase_info 125/3). The S9's counter
runs at 26 MHz (timebase 500/13), so every deadline lands about 7.7 % of the uptime in the past and fires at once:
Task.sleep, ContinuousClock.sleep and SuspendingClock.sleep return in ~0.1 ms whatever the duration (docs/ios27/TIMEBASE.md).
Every Swift loop of the kind "poll; try await sleep" spins (Settings' indexing-progress poll, searchpartyd's NVRAM retries...).

This finds that conversion in the arm64e dyld shared cache in CACHEDIR (by its instruction sequence, so no address list is
needed and another iOS build is found the same way; exactly one site must match) and rewrites 7 words:
  the "ns < 0x5555555555555555 ? (ns * 3) / 125 : (ns / 125) * 3" split becomes one path for every deadline, and that path
  computes ticks = umulh(ns, ceil(DENOM * 2^64 / NUMER)), i.e. ns * 13 / 500 for the S9, never early, at most one tick late.
Idempotent: a cache already patched for this timebase is said and left alone. Undo: the original words are printed.
"""
import glob, struct, sys

args = sys.argv[1:]
def opt(n, d):
    if n in args:
        i = args.index(n); v = args[i + 1]; del args[i:i + 2]; return v
    return d
NUMER = int(opt('--numer', '500')); DENOM = int(opt('--denom', '13'))
DRY = '--dry-run' in args
args = [a for a in args if a != '--dry-run']
if len(args) != 1:
    sys.exit(__doc__)
d = args[0]
M = -(-DENOM * 2**64 // NUMER)

# The stock sequence is what a compiler emits for "ns < 0x5555555555555555 ? ns * 3 / 125 : ns / 125 * 3" (x8 = ns, x21 = ticks).
# Its words are assembled here from that arithmetic (unsigned division by 125: multiply by ceil(2^71 / 125) - 2^64, the
# "add" variant), not copied; the branch words are checked by kind.
def movz(rd, imm, hw): return 0xD2800000 | (hw << 21) | (imm << 5) | rd
def movk(rd, imm, hw): return 0xF2800000 | (hw << 21) | (imm << 5) | rd
def umulh(rd, rn, rm): return 0x9BC07C00 | (rm << 16) | (rn << 5) | rd
def add_sh(rd, rn, rm, sh, amt): return 0x8B000000 | (sh << 22) | (rm << 16) | (amt << 10) | (rn << 5) | rd   # sh 0 lsl, 1 lsr
def sub(rd, rn, rm): return 0xCB000000 | (rm << 16) | (rn << 5) | rd
def lsr_imm(rd, rn, n): return 0xD3400000 | (n << 16) | (63 << 10) | (rn << 5) | rd                            # ubfm rd, rn, #n, #63
DIV125 = -(-2**71 // 125) - 2**64                                                                                # 0x0624dd2f1a9fbe77
SPLIT = [0xB2000000 | (0x3C << 10) | (31 << 5) | 9,   # mov x9, #0x5555555555555555 (orr x9, xzr, #bitmask)
         0xEB000000 | (9 << 16) | (8 << 5) | 31]      # cmp x8, x9  (then b.lo SMALL)
SMALL = [add_sh(8, 8, 8, 0, 1)] + [movz(9, DIV125 & 0xffff, 0)] + [movk(9, (DIV125 >> 16 * k) & 0xffff, k) for k in (1, 2, 3)] + \
        [umulh(9, 8, 9), sub(8, 8, 9), add_sh(8, 9, 8, 1, 1), lsr_imm(21, 8, 6)]
#        x8 = ns * 3 | x9 = DIV125 (4 words) | x8 / 125 = (((x8 - hi) >> 1) + hi) >> 6 into x21 ; then b BACK

def b(src, dst): return 0x14000000 | (((dst - src) >> 2) & 0x3ffffff)
def b_target(src, w):
    o = w & 0x3ffffff
    return src + ((o - (1 << 26)) if o & (1 << 25) else o) * 4
def blo_target(src, w):
    o = (w >> 5) & 0x7ffff
    return src + ((o - (1 << 19)) if o & (1 << 18) else o) * 4

def new_words(blo_va, small_va, back):
    return [(blo_va, b(blo_va, small_va)), (small_va, movz(9, M & 0xffff, 0)), (small_va + 4, movk(9, (M >> 16) & 0xffff, 1)),
            (small_va + 8, movk(9, (M >> 32) & 0xffff, 2)), (small_va + 12, movk(9, (M >> 48) & 0xffff, 3)),
            (small_va + 16, umulh(21, 8, 9)), (small_va + 20, b(small_va + 20, back))]

hits = []
for p in sorted(glob.glob(d + '/dyld_shared_cache_arm64e*')):
    if p.endswith(('.map', '.atlas', '.symbols')):
        continue
    with open(p, 'rb') as f:
        data = f.read()
    if not data.startswith(b'dyld_v1'):
        continue
    mo, mc = struct.unpack_from('<II', data, 0x10)
    maps = [struct.unpack_from('<QQQII', data, mo + 32 * i)[:3] for i in range(mc)]
    def va_of(off):
        for a, s, o in maps:
            if o <= off < o + s:
                return a + off - o
    def off_of(va):
        for a, s, o in maps:
            if a <= va < a + s:
                return o + va - a
    def w(off): return struct.unpack_from('<I', data, off)[0]
    pat = struct.pack('<2I', *SPLIT)
    i = data.find(pat)
    while i >= 0:
        blo = i + 8; bw = w(blo); bva = va_of(blo)
        if bva is not None and (bw & 0xff00001f) == 0x54000003:          # b.lo
            sva = blo_target(bva, bw); so = off_of(sva)
            if so is not None and [w(so + 4 * k) for k in range(9)] == SMALL and (w(so + 36) & 0xfc000000) == 0x14000000:
                hits.append((p, bva, sva, b_target(sva + 36, w(so + 36)), 'stock'))
        elif bva is not None and (bw & 0xfc000000) == 0x14000000:         # already b: patched before?
            sva = b_target(bva, bw); so = off_of(sva)
            if so is not None and (w(so + 20) & 0xfc000000) == 0x14000000 and w(so + 16) == umulh(21, 8, 9):
                back = b_target(sva + 20, w(so + 20))
                cur = [w(so + 4 * k) for k in range(4)]
                hits.append((p, bva, sva, back, 'patched' if cur == [x for _, x in new_words(bva, sva, back)[1:5]] else 'patched-other'))
        i = data.find(pat, i + 4)

if len(hits) != 1:
    print(f'swift-timebase: {len(hits)} matching sites (need exactly 1): {[(h[0].split("/")[-1], hex(h[1]), h[4]) for h in hits]}; nothing changed')
    sys.exit(1)
p, bva, sva, back, state = hits[0]
print(f'swift-timebase: {p.split("/")[-1]}: split at {bva:#x}, conversion at {sva:#x}, back to {back:#x}; timebase {NUMER}/{DENOM}, '
      f'multiplier {M:#018x}; state {state}')
if state == 'patched':
    print('already patched for this timebase'); sys.exit(0)
if state == 'patched-other':
    print('patched for another timebase: put the stock words back first'); sys.exit(1)
with open(p, 'rb' if DRY else 'r+b') as f:
    data = f.read() if DRY else None
    mo, mc = struct.unpack_from('<II', open(p, 'rb').read(0x200), 0x10)
    hdr = open(p, 'rb').read(mo + 32 * mc)
    maps = [struct.unpack_from('<QQQII', hdr, mo + 32 * i)[:3] for i in range(mc)]
    for va, nw in new_words(bva, sva, back):
        off = next(o + va - a for a, s, o in maps if a <= va < a + s)
        f.seek(off); old = struct.unpack('<I', f.read(4))[0]
        print(f'  {va:#x} +{off:#x}: {old:08x} -> {nw:08x}' + (' (dry run)' if DRY else ''))
        if not DRY:
            f.seek(off); f.write(struct.pack('<I', nw))
print('SWIFT-TIMEBASE-DONE' if not DRY else 'dry run: nothing written')
