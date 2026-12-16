#!/usr/bin/env python3
"""cntfrq-fix.py CACHEDIR [--freq HZ] [--dry-run] : make every reader of CNTFRQ_EL0 in the dyld shared cache get the S9's
counter frequency instead of 0.

On the S9 the firmware never programmed CNTFRQ_EL0, and EL1 cannot write it, so `mrs xN, CNTFRQ_EL0` reads 0 from EL0
(CNTVCT_EL0 still ticks at 26 MHz; docs/ios27/TIMEBASE.md, "CNTFRQ_EL0 reads zero"). Code that divides by the frequency to
get a per-tick scale then gets +inf. The one that broke Safari is JavaScriptCore's WTF monotonic/approximate-time calibration:
it stores 1e9 / CNTFRQ_EL0 as nanoseconds-per-tick, so WTF::ApproximateTime::now() becomes +inf and every Approximate-clock
wait "times out" at once; every WebContent then fails its first sync IPC and Safari relaunches for ever. VisualLocalization
computes microseconds-per-tick the same way for its profiling timers. Any reader of CNTFRQ_EL0 is wrong here.

This rewrites only sites that have been read and classified as "frequency -> per-tick scale": the exact shape

    mrs   Xn, CNTFRQ_EL0        ; the broken read (Xn = 0 on the S9)
    ucvtf Dm, Xn               ; Dm = (double)frequency
    <numerator K into Dnum>    ; either  adrp Xr,#page ; ldr Dnum,[Xr,#off]   (K a double constant, e.g. 1e9)
                               ;     or  movz/movk Xr,#... ; fmov Dnum, Xr    (K built inline, e.g. 1e6)
    fdiv  Dr, Dnum, Dm         ; Dr = K / frequency   (the divisor Dm is the ucvtf's result)

found by instruction shape, so no address list is needed and another iOS build is found the same way. The span from the mrs
through the fdiv is rewritten to materialise the result the division should have given, Dr = K / FREQ, as a 64-bit double
constant:

    movz Xn, #lane0 ; movk Xn, #lane1, lsl #16 ; movk Xn, #lane2, lsl #32 ; movk Xn, #lane3, lsl #48 ; fmov Dr, Xn ; (nop...)

(Xn, which held the frequency, is dead once the ucvtf is gone, so it is the scratch register.) K is read from the site itself,
so the correct scale is baked in whatever the numerator is; the frequency itself (FREQ, default 26 000 000 for the S9's 500/13
timebase) is the one named constant. CNTVCT_EL0 (0xd53be040|N) and CNTPCT_EL0 (0xd53be020|N) are left alone: those tick
correctly and are not read as a frequency.

Idempotent: a patched cache has no `mrs xN, CNTFRQ_EL0` left (the read is overwritten), so a cache with zero such reads is
said to be already patched and left alone; a cache whose only CNTFRQ_EL0 reads are in a shape this pass does not recognise is
refused and nothing is written (reader sites it does recognise are still fixed, and the rest are listed). Every changed word
is printed with its old value (the undo). No Apple code is in this file: it carries only the instruction patterns it matches
and the words it writes.
"""
import glob, struct, sys

CNTFRQ_EL0 = 0xd53be000          # mrs xN, CNTFRQ_EL0, N = word & 31
MRS_MASK   = 0xFFFFFFE0
NOP        = 0xD503201F

# --- arm64 encoders / matchers (assembled from their encodings, not copied from a binary) ------------------------------
def movz(rd, imm16, hw):   return 0xD2800000 | (hw << 21) | ((imm16 & 0xFFFF) << 5) | rd
def movk(rd, imm16, hw):   return 0xF2800000 | (hw << 21) | ((imm16 & 0xFFFF) << 5) | rd
def fmov_d_x(dd, xn):      return 0x9E670000 | (xn << 5) | dd        # fmov Dd, Xn  (GPR64 -> double)
def is_ucvtf_d_x(w):       return (w & 0xFFFFFC00) == 0x9E630000     # ucvtf Dd, Xn
def is_fmov_d_x(w):        return (w & 0xFFFFFC00) == 0x9E670000     # fmov  Dd, Xn
def is_fdiv_d(w):          return (w & 0xFFE0FC00) == 0x1E601800     # fdiv  Dd, Dn, Dm  (double)
def is_adrp(w):            return (w & 0x9F000000) == 0x90000000
def is_ldr_d_uimm(w):      return (w & 0xFFC00000) == 0xFD400000     # ldr  Dt, [Xn, #uimm12*8]
def is_movz_x(w):          return (w & 0xFF800000) == 0xD2800000     # movz Xd, #imm16, lsl #(16*hw)
def is_movk_x(w):          return (w & 0xFF800000) == 0xF2800000     # movk Xd, #imm16, lsl #(16*hw)
def mov_rd(w):             return w & 31
def mov_hw(w):             return (w >> 21) & 3
def mov_imm(w):            return (w >> 5) & 0xFFFF

def adrp_page(pc, w):
    immlo = (w >> 29) & 3; immhi = (w >> 5) & 0x7FFFF; imm = (immhi << 2) | immlo
    if imm & (1 << 20):
        imm -= (1 << 21)
    return (pc & ~0xFFF) + (imm << 12)

def scale_words(rd_x, dd, u64):
    """the patched span: build the 64-bit pattern u64 into Xrd, move it to Dd."""
    lanes = [(u64 >> (16 * k)) & 0xFFFF for k in range(4)]
    return [movz(rd_x, lanes[0], 0), movk(rd_x, lanes[1], 1), movk(rd_x, lanes[2], 2), movk(rd_x, lanes[3], 3),
            fmov_d_x(dd, rd_x)]

# --- cache reader (same shape as audio-timebase.py) --------------------------------------------------------------------
def load(d):
    files = {}
    for p in sorted(glob.glob(d + '/dyld_shared_cache_arm64e*')):
        if p.endswith(('.map', '.atlas', '.symbols', '.a2s')):
            continue
        f = open(p, 'rb'); h = f.read(0x400)
        if h.startswith(b'dyld_v1'):
            mo, mc = struct.unpack_from('<II', h, 0x10); f.seek(mo)
            files[p] = (f, [struct.unpack('<QQQII', f.read(32))[:3] for _ in range(mc)])
    return files

def main():
    args = sys.argv[1:]
    def opt(n, dflt):
        if n in args:
            i = args.index(n); v = args[i + 1]; del args[i:i + 2]; return v
        return dflt
    FREQ = int(opt('--freq', '26000000'))
    DRY = '--dry-run' in args
    args = [a for a in args if a != '--dry-run']
    if len(args) != 1 or FREQ <= 0:
        sys.exit(__doc__)
    d = args[0]
    files = load(d)
    if not files:
        sys.exit(f'cntfrq-fix: no dyld_shared_cache_arm64e* in {d}')

    def where(va):
        for p, (f, maps) in files.items():
            for a, s, o in maps:
                if a <= va < a + s:
                    return p, o + va - a
        return None, None

    def rd(va, n):
        p, o = where(va)
        if p is None:
            return None
        f = files[p][0]; f.seek(o); return f.read(n)

    def w32(va):
        b = rd(va, 4)
        return struct.unpack('<I', b)[0] if b and len(b) == 4 else None

    # image table from the main cache
    mf = files[min(files)][0]; mf.seek(0); head = mf.read(0x400)
    io, ic = struct.unpack_from('<II', head, 0x1C0)
    if not ic:
        io, ic = struct.unpack_from('<II', head, 0x18)
    mf.seek(io); itab = mf.read(32 * ic)
    images = []
    for k in range(ic):
        addr, _, _, poff, _ = struct.unpack_from('<QQQII', itab, 32 * k)
        mf.seek(poff); name = mf.read(400).split(b'\0')[0].decode('latin1').split('/')[-1]
        images.append((addr, name))

    def exec_sections(addr):
        mh = rd(addr, 32)
        if not mh or struct.unpack_from('<I', mh)[0] != 0xFEEDFACF:
            return []
        ncmds, sz = struct.unpack_from('<II', mh, 16)
        lc = rd(addr + 32, sz); off = 0; out = []
        for _ in range(ncmds):
            cmd, cs = struct.unpack_from('<II', lc, off)
            if cmd == 0x19:
                ns = struct.unpack_from('<I', lc, off + 64)[0]
                for j in range(ns):
                    so = off + 72 + 80 * j
                    sa, ss = struct.unpack_from('<QQ', lc, so + 32)
                    flags = struct.unpack_from('<I', lc, so + 64)[0]
                    if flags & 0x80000000 and ss:          # S_ATTR_PURE_INSTRUCTIONS
                        out.append((sa, ss))
            off += cs
        return out

    def classify(va):
        """Return ('stock', [new words], note) or ('patched', None, note) or (None, None, reason) for the site at the mrs va."""
        w0 = w32(va)
        if w0 is None or (w0 & MRS_MASK) != CNTFRQ_EL0:
            return (None, None, 'not a CNTFRQ read')
        xn = w0 & 31
        w1 = w32(va + 4)
        if w1 is None or not is_ucvtf_d_x(w1) or ((w1 >> 5) & 31) != xn:
            return (None, None, 'no ucvtf of the frequency')
        dm = w1 & 31                                        # the divisor register
        # numerator: const (adrp+ldr) or inline (movz/movk...+fmov)
        K = None; i = va + 8
        w = w32(i)
        if w is not None and is_adrp(w):
            page = adrp_page(i, w); xr = w & 31
            w = w32(i + 4)
            if w is None or not is_ldr_d_uimm(w) or ((w >> 5) & 31) != xr:
                return (None, None, 'adrp not followed by ldr Dnum,[Xr,#imm]')
            dnum = w & 31; off = ((w >> 10) & 0xFFF) * 8
            kb = rd(page + off, 8)
            if kb is None or len(kb) != 8:
                return (None, None, 'numerator constant not mapped')
            K = struct.unpack('<d', kb)[0]; i += 8
        elif w is not None and (is_movz_x(w) or is_movk_x(w)):
            xr = mov_rd(w); acc = 0; seen_movz = False; n = 0
            while True:
                w = w32(i)
                if w is None or mov_rd(w) != xr or not (is_movz_x(w) or is_movk_x(w)):
                    break
                lane = mov_hw(w) * 16
                acc = (acc & ~(0xFFFF << lane)) | (mov_imm(w) << lane)
                seen_movz = seen_movz or is_movz_x(w)
                i += 4; n += 1
                if n > 4:
                    return (None, None, 'more than four moves building the numerator')
            if not seen_movz or n == 0:
                return (None, None, 'inline numerator not built by movz/movk')
            w = w32(i)
            if w is None or not is_fmov_d_x(w) or ((w >> 5) & 31) != xr:
                return (None, None, 'inline numerator not moved to a double by fmov')
            dnum = w & 31; K = struct.unpack('<d', struct.pack('<Q', acc & ((1 << 64) - 1)))[0]; i += 4
        else:
            return (None, None, 'numerator is neither a constant load nor an inline build')
        wf = w32(i)
        if wf is None or not is_fdiv_d(wf):
            return (None, None, 'no fdiv closing the sequence')
        if ((wf >> 16) & 31) != dm or ((wf >> 5) & 31) != dnum:
            return (None, None, 'fdiv does not divide the numerator by the frequency')
        dr = wf & 31                                        # the scale register the sequence produces
        span = (i + 4 - va) // 4                            # words from mrs through fdiv, inclusive
        if span < 5:
            return (None, None, f'sequence too short to rewrite ({span} words)')
        scale = K / FREQ
        u64 = struct.unpack('<Q', struct.pack('<d', scale))[0]
        new = scale_words(xn, dr, u64) + [NOP] * (span - 5)
        return ('stock', new, f'K={K:g} -> {K / FREQ:.10g} ns-or-us/tick, Xr=x{xn}, Dr=d{dr}, span {span}')

    # scan every image's instruction sections for `mrs xN, CNTFRQ_EL0` anchors; classify each.
    # A patched cache has NO such anchor left (the mrs is overwritten by the first movz), so "patched" == zero anchors;
    # that test is false-positive-free (unlike matching the movz/movk+fmov output, which also spells the inline numerator
    # of a stock reader).
    edits = {}          # va -> (image, [new words], note)
    anchors = 0
    unmatched = []      # (image, va, reason): a CNTFRQ_EL0 read whose surrounding shape is not recognised
    for addr, name in images:
        for sa, ss in exec_sections(addr):
            p, o = where(sa)
            if p is None:
                continue
            f = files[p][0]; f.seek(o); data = f.read(ss)
            for n in range(32):
                pat = struct.pack('<I', CNTFRQ_EL0 | n); k = data.find(pat)
                while k >= 0:
                    if k % 4 == 0:
                        va = sa + k
                        anchors += 1
                        st, new, note = classify(va)
                        if st == 'stock':
                            edits[va] = (name, new, note)
                        else:
                            unmatched.append((name, va, note))
                    k = data.find(pat, k + 4)

    nstock = len(edits)
    print(f'cntfrq-fix: frequency {FREQ} Hz; {anchors} CNTFRQ_EL0 read(s), {nstock} in the recognised scale shape')
    by = {}
    for va, (name, _, _) in edits.items():
        by[name] = by.get(name, 0) + 1
    for name in sorted(by):
        print(f'    {name}: {by[name]}')
    for name, va, reason in unmatched:
        print(f'    left alone (not the recognised shape): {name} {va:#x} ({reason})')

    if nstock == 0:
        if anchors == 0:
            print('no CNTFRQ_EL0 read remains: already patched (or this build has none)')
            sys.exit(0)
        print('CNTFRQ_EL0 is read only in shapes this pass does not recognise; nothing changed')
        sys.exit(1)

    touched = set()
    for va in sorted(edits):
        name, new, note = edits[va]
        p, o = where(va)
        old = [w32(va + 4 * k) for k in range(len(new))]
        print(f'  {name} {va:#x} ({note}):')
        for k, (ow, nw) in enumerate(zip(old, new)):
            print(f'    +{4 * k:#04x} {ow:08x} -> {nw:08x}' + (' (dry run)' if DRY else ''))
        touched.add(p)
    if DRY:
        print(f'dry run: {nstock} site(s), nothing written')
        sys.exit(0)
    for p in sorted(touched):
        with open(p, 'r+b') as g:
            for va in sorted(edits):
                if where(va)[0] != p:
                    continue
                _, new, _ = edits[va]
                _, o = where(va)
                g.seek(o); g.write(struct.pack(f'<{len(new)}I', *new))
    print(f'CNTFRQ-FIX-DONE ({nstock} site(s) in {len(touched)} file(s))')


if __name__ == '__main__':
    main()
