#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
# samecode.py OLDCACHE NEWCACHE ADDRESS... : where the code at an unslid ADDRESS of one arm64e shared cache is in another cache, for
# carrying a word of a patch list (tools/ios27/s9/patches-*.txt) to another iPhone's cache or the next iOS. The instructions around the
# address are compared with the numbers that move with the layout masked (adr, adrp, b, bl, load/store and add offsets); the word
# itself is not compared, only printed. Exit 1 unless every address is found exactly once. A bl's target is for you to check.
import glob, mmap, struct, sys

WINDOWS = ((24, 24), (16, 16), (10, 14), (6, 10))      # instructions before and after, widest first

def caches(d):
    for p in sorted(glob.glob(d + '/dyld_shared_cache_arm64e*')):
        if p.endswith(('.map', '.atlas', '.symbols')):
            continue
        f = open(p, 'rb'); h = f.read(0x200)
        if not h.startswith(b'dyld_v1'):
            continue
        mo, mc = struct.unpack_from('<II', h, 0x10)
        m = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
        for i in range(mc):
            a, s, o, _, prot = struct.unpack_from('<QQQII', m, mo + 32 * i)
            if prot & 4:
                yield a, s, o, m

def mask(w):
    if w & 0x1f000000 == 0x10000000: return 0x9f00001f     # adr, adrp
    if w & 0x7c000000 == 0x14000000: return 0xfc000000     # b, bl
    if w & 0x7f800000 == 0x11000000: return 0xffc003ff     # add #imm
    if w & 0x3b000000 == 0x39000000: return 0xffc003ff     # ldr, str #imm
    return 0xffffffff

def find(old, new, va):
    """[(address, word)] in `new` of what is at `va` in `old`, from the widest window that matches anywhere"""
    a, s, o, m = next(t for t in old if t[0] <= va < t[0] + t[1])
    for before, after in WINDOWS:
        n = before + after; at = o + va - a - 4 * before
        if at < o or at + 4 * n > o + s:
            continue
        code = m[at:at + 4 * n]; ws = struct.unpack('<%dI' % n, code)
        ms = [0 if i == before else mask(w) for i, w in enumerate(ws)]
        # the longest run without a masked word is searched as bytes, the rest compared where it is found
        run = max(((j - i, i) for i in range(n) for j in range(i + 1, n + 1) if all(x == 0xffffffff for x in ms[i:j])), default=(0, 0))
        if run[0] < 2:
            continue
        key = code[4 * run[1]:4 * (run[1] + run[0])]; hits = []
        for na, ns, no, nm in new:
            k = nm.find(key, no, no + ns)
            while k >= 0:
                q = k - 4 * run[1]
                if (k - no) % 4 == 0 and q >= no and q + 4 * n <= no + ns and \
                        all((x ^ w) & y == 0 for x, w, y in zip(struct.unpack_from('<%dI' % n, nm, q), ws, ms)):
                    hits.append((na + q - no + 4 * before, struct.unpack_from('<I', nm, q + 4 * before)[0]))
                k = nm.find(key, k + 4, no + ns)
        if hits:
            return struct.unpack_from('<I', code, 4 * before)[0], n, hits
    return None, 0, []

if __name__ == '__main__':
    if len(sys.argv) < 4:
        sys.exit(__doc__ or 'usage: samecode.py OLDCACHE NEWCACHE ADDRESS...')
    old, new = list(caches(sys.argv[1])), list(caches(sys.argv[2])); bad = 0
    for v in sys.argv[3:]:
        was, n, hits = find(old, new, int(v, 16)); bad |= len(hits) != 1
        print('%s (%s): %s' % (v, '%08x' % was if was is not None else '-', ' '.join('%#x (%08x)' % h for h in hits) or 'not found'),
              '' if len(hits) == 1 else '<- %d places' % len(hits), 'by %d instructions' % n, flush=True)
    sys.exit(bad)
