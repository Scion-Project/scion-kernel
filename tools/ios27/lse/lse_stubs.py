#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""Shared ARMv8.1 LSE detection, liveness analysis, LL/SC stub generation, and pool/cache utilities."""
import bisect
import glob
import os
import struct
import numpy as np

M_CAS = (0x3FA07C00, 0x08A07C00)
M_CASP = (0xBFA07C00, 0x08207C00)
M_ATOM = (0x3F200C00, 0x38200000)
M_LDAPR = (0x3FE00C00, 0x38A00800)

DMB_ISH = 0xD5033BBF
GT, LT, HI, LO, NE = 0xC, 0xB, 0x8, 0x3, 0x1
SCRATCH = list(range(9, 18))            # x9..x17 (x18 platform register: never)
THUNK_SP = 144
BIT_NZCV = 1 << 31
ALL_LIVE = 0xFFFFFFFF

HOT = [
    '/usr/lib/libobjc', 'QuartzCore.framework', '/usr/lib/swift/libswiftCore', '/usr/lib/system/',
    'CoreFoundation.framework', 'Foundation.framework', 'UIKitCore.framework', 'CoreGraphics.framework',
    '/usr/lib/libc++', '/usr/lib/dyld', '/usr/lib/libSystem', '/usr/lib/libxpc', '/usr/lib/swift/',
    '/usr/lib/libswift', 'CoreText.framework', 'IOSurface', 'IOKit.framework', 'BackBoardServices',
    'BaseBoard', 'FrontBoard', 'RunningBoard', 'SpringBoard', 'CoreUI.framework', 'UIFoundation',
    'ImageIO.framework', 'CoreImage.framework', 'Metal.framework', 'OpenGLES', 'libGL', 'CoreServices',
    'Security.framework', 'CFNetwork', 'libsqlite3', 'CoreData.framework', 'SwiftUI', 'Combine',
    'AttributeGraph', 'GraphicsServices', 'CoreAnimation', 'HID', 'CoreMotion', 'AXRuntime',
    'Accessibility', 'TextInput', 'Preferences', 'Settings', 'MobileCoreServices', 'libdispatch', 'libz',
    'AppleJPEG', 'VideoToolbox', 'CoreMedia.framework', 'AudioToolbox', 'CoreAudio', 'Network.framework',
    'libnetwork', 'Contacts', 'UserNotifications', 'SpringBoardServices', 'SpringBoardFoundation',
    'SpringBoardHome', 'Widgets', 'Chrono', 'PosterBoard', 'Intents', 'BoardServices', 'ProtocolBuffer',
    'CoreDuet', 'libFontParser', 'FontServices', 'CoreSVG', 'CoreVideo', 'ColorSync',
]


def lse_kind(w):
    if (w & M_CAS[0]) == M_CAS[1]:
        return 'cas'
    if (w & M_CASP[0]) == M_CASP[1]:
        return 'casp' if ((w >> 10) & 31) == 31 else None
    if (w & M_ATOM[0]) == M_ATOM[1]:
        o3, opc = (w >> 15) & 1, (w >> 12) & 7
        if o3 == 0:
            return 'ldop'
        if opc == 0:
            return 'swp'
        if opc == 4 and (w & M_LDAPR[0]) == M_LDAPR[1]:
            return 'ldapr'
    return None


def census_words(w, c):
    for name, fn, cond in [
        ('lse_cas', lambda x: (x & M_CAS[0]) == M_CAS[1], lambda x: x),
        ('lse_casp', lambda x: ((x & M_CASP[0]) == M_CASP[1]) & (((x >> 10) & 31) == 31), lambda x: x),
    ]:
        k = fn(w)
        n = int(k.sum())
        if n:
            c[name] = c.get(name, 0) + n
    a = (w & M_ATOM[0]) == M_ATOM[1]
    if np.any(a):
        aw = w[a]
        o3, opc = (aw >> 15) & 1, (aw >> 12) & 7
        ldop = aw[o3 == 0]
        if len(ldop):
            c['lse_ldop'] = c.get('lse_ldop', 0) + len(ldop)
            opcs = (ldop >> 12) & 7
            for k, nm in enumerate(('add', 'clr', 'eor', 'set', 'smax', 'smin', 'umax', 'umin')):
                cnt = int((opcs == k).sum())
                if cnt:
                    c[f'lse_ldop({nm})'] = c.get(f'lse_ldop({nm})', 0) + cnt
        for mask, nm in [((o3 == 1) & (opc == 0), 'lse_swp'),
                         ((o3 == 1) & (opc == 4) & ((aw & M_LDAPR[0]) == M_LDAPR[1]), 'lse_ldapr')]:
            cnt = int(mask.sum())
            if cnt:
                c[nm] = c.get(nm, 0) + cnt
    m = ((w & 0xFF000000) == 0xD5000000) & (
        ((w & 0xFFFFFFE0) == 0xD53BD040) | ((w & 0xFFFFFFE0) == 0xD53BD060) |
        ((w & 0xFFFFFFE0) == 0xD53BD000) | ((w & 0xFFFFFFE0) == 0xD53B0020) |
        ((w & 0xFFFFFFE0) == 0xD53800A0)
    )
    if np.any(m):
        c['mrs_other'] = c.get('mrs_other', 0) + int(m.sum())


def ldxr(size, t, n, acq):
    return 0x085F7C00 | size << 30 | int(acq) << 15 | n << 5 | t


def stxr(size, s, t, n, rel):
    return 0x08007C00 | size << 30 | s << 16 | int(rel) << 15 | n << 5 | t


def ldxp(sz, t, t2, n, acq):
    return 0x887F0000 | sz << 30 | int(acq) << 15 | t2 << 10 | n << 5 | t


def stxp(sz, s, t, t2, n, rel):
    return 0x88200000 | sz << 30 | s << 16 | int(rel) << 15 | t2 << 10 | n << 5 | t


def alu(op, sf, d, n, m):
    enc = {'add': 0x0B000000, 'sub': 0x4B000000, 'bic': 0x0A200000, 'eor': 0x4A000000, 'orr': 0x2A000000}[op]
    return enc | sf << 31 | m << 16 | n << 5 | d


def sub_ext(d, n, m, opt):
    return 0x4B200000 | (opt & 7) << 13 | m << 16 | n << 5 | d


def cmp_ext(n, m, opt):
    return 0x6B20001F | (opt & 7) << 13 | m << 16 | n << 5


def cmp_reg(sf, n, m):
    return 0x6B00001F | sf << 31 | m << 16 | n << 5


def sxt(d, n, half):
    return 0x13001C00 | (int(half) << 13) | n << 5 | d


def uxt(d, n, half):
    return 0x53001C00 | (int(half) << 13) | n << 5 | d


def csel(sf, d, n, m, cond):
    return 0x1A800000 | sf << 31 | m << 16 | cond << 12 | n << 5 | d


def cbnz(sf, t, off):
    return 0x35000000 | sf << 31 | ((off // 4) & 0x7FFFF) << 5 | t


def tbz_bit(bit, t, off):
    return 0x36000000 | ((bit >> 4) << 31) | ((bit & 31) << 19) | ((off // 4) & 0x3FFF) << 5 | t


def b_cond(cond, off):
    return 0x54000000 | ((off // 4) & 0x7FFFF) << 5 | (cond & 15)


def mov(sf, d, m):
    return alu('orr', sf, d, 31, m)


def mrs_nzcv(t):
    return 0xD53B4200 | t


def msr_nzcv(t):
    return 0xD51B4200 | t


def add_sp(d, imm):
    return 0x910003E0 | (imm & 0xFFF) << 10 | d


def b(off):
    return 0x14000000 | ((off // 4) & 0x3FFFFFF)


def word_with_rn(w, rn):
    return (w & ~(31 << 5)) | rn << 5


def lse_mask(w):
    return (((w & M_CAS[0]) == M_CAS[1]) |
            (((w & M_CASP[0]) == M_CASP[1]) & (((w >> 10) & 31) == 31)) |
            (((w & M_ATOM[0]) == M_ATOM[1]) & ((((w >> 15) & 1) == 0) | (((w >> 12) & 7) == 0))))


def _rmask(r):
    return (1 << r) if r < 31 else 0


def _decode_live(w, idx, limit):
    """Return (reads_mask, writes_mask, succs) for forward CFG liveness. Unknown/LSE insns are opaque."""
    if w is None or lse_kind(w) is not None:
        return ALL_LIVE, 0, ()
    nxt = [idx + 1 if idx + 1 < limit else -1]

    def br(off_words):
        t = idx + off_words
        return [t if idx < t < limit else -1]

    if (w & 0xFC000000) == 0x14000000:                          # B imm26
        imm = w & 0x03FFFFFF
        if imm & 0x02000000:
            imm -= 0x04000000
        return 0, 0, br(imm)
    if (w & 0xFF000010) == 0x54000000:                          # B.cond imm19
        imm = (w >> 5) & 0x7FFFF
        if imm & 0x40000:
            imm -= 0x80000
        reads = BIT_NZCV if (w & 15) < 14 else 0
        return reads, 0, nxt + br(imm)
    if (w & 0x7E000000) == 0x34000000:                          # CBZ / CBNZ
        imm = (w >> 5) & 0x7FFFF
        if imm & 0x40000:
            imm -= 0x80000
        return _rmask(w & 31), 0, nxt + br(imm)
    if (w & 0x7E000000) == 0x36000000:                          # TBZ / TBNZ
        imm = (w >> 5) & 0x3FFF
        if imm & 0x2000:
            imm -= 0x4000
        return _rmask(w & 31), 0, nxt + br(imm)
    if w == 0xD503201F or (w & 0xFFFFFF3F) == 0xD503241F:       # NOP / BTI
        return 0, 0, nxt
    if (w & 0x1F000000) == 0x10000000:                          # ADR / ADRP
        return 0, _rmask(w & 31), nxt
    if (w & 0x1F800000) == 0x12800000:                          # MOVN / MOVZ / MOVK
        opc, sf, hw = (w >> 29) & 3, (w >> 31) & 1, (w >> 21) & 3
        if opc != 1 and (sf == 1 or hw < 2):
            rd = w & 31
            return (_rmask(rd) if opc == 3 else 0), _rmask(rd), nxt
    if (w & 0x1F800000) == 0x11000000 and ((w >> 22) & 3) < 2:  # ADD/ADDS/SUB/SUBS imm
        s = (w >> 29) & 1
        return _rmask((w >> 5) & 31), _rmask(w & 31) | (BIT_NZCV if s else 0), nxt
    if (w & 0x1F200000) == 0x0B000000 and ((w >> 22) & 3) != 3: # ADD/SUB shifted reg
        sf, s, imm6 = (w >> 31) & 1, (w >> 29) & 1, (w >> 10) & 63
        if sf == 1 or imm6 < 32:
            return _rmask((w >> 5) & 31) | _rmask((w >> 16) & 31), _rmask(w & 31) | (BIT_NZCV if s else 0), nxt
    if (w & 0x1FE00000) == 0x0B200000 and ((w >> 10) & 7) <= 4: # ADD/SUB ext reg (incl CMP)
        s = (w >> 29) & 1
        return _rmask((w >> 5) & 31) | _rmask((w >> 16) & 31), _rmask(w & 31) | (BIT_NZCV if s else 0), nxt
    if (w & 0x1F800000) == 0x12000000:                          # AND/ORR/EOR/ANDS imm
        sf, opc, nbit = (w >> 31) & 1, (w >> 29) & 3, (w >> 22) & 1
        if sf == 1 or nbit == 0:
            return _rmask((w >> 5) & 31), _rmask(w & 31) | (BIT_NZCV if opc == 3 else 0), nxt
    if (w & 0x1F000000) == 0x0A000000:                          # AND/ORR/EOR/ANDS shifted reg
        sf, opc, imm6 = (w >> 31) & 1, (w >> 29) & 3, (w >> 10) & 63
        if sf == 1 or imm6 < 32:
            return _rmask((w >> 5) & 31) | _rmask((w >> 16) & 31), _rmask(w & 31) | (BIT_NZCV if opc == 3 else 0), nxt
    if (w & 0x1F800000) == 0x13000000:                          # SBFM / BFM / UBFM
        sf, opc, nbit = (w >> 31) & 1, (w >> 29) & 3, (w >> 22) & 1
        immr, imms = (w >> 16) & 63, (w >> 10) & 63
        if opc != 3 and nbit == sf and (sf == 1 or (immr < 32 and imms < 32)):
            rd = w & 31
            return _rmask((w >> 5) & 31) | (_rmask(rd) if opc == 1 else 0), _rmask(rd), nxt
    if (w & 0x3FE00800) == 0x1A800000:                          # CSEL / CSINC / CSINV / CSNEG
        return BIT_NZCV | _rmask((w >> 5) & 31) | _rmask((w >> 16) & 31), _rmask(w & 31), nxt
    if (w & 0x3F000000) == 0x39000000:                          # LDR / STR unsigned offset (V=0)
        sz, opc = (w >> 30) & 3, (w >> 22) & 3
        rn, rt = (w >> 5) & 31, w & 31
        if opc == 0:
            return _rmask(rt) | _rmask(rn), 0, nxt
        if opc == 1 or (opc in (2, 3) and sz < 2) or (opc == 2 and sz == 2):
            return _rmask(rn), _rmask(rt), nxt
    if (w & 0x3F800000) == 0x29000000:                          # LDP / STP signed offset (V=0)
        opc, ld = (w >> 30) & 3, (w >> 22) & 1
        if opc < 3 and not (opc == 1 and ld == 0):
            rn, rt, rt2 = (w >> 5) & 31, w & 31, (w >> 10) & 31
            if ld:
                return _rmask(rn), _rmask(rt) | _rmask(rt2), nxt
            return _rmask(rn) | _rmask(rt) | _rmask(rt2), 0, nxt
    if (w & 0x3F000000) == 0x18000000 and ((w >> 30) & 3) < 3:  # LDR literal (V=0)
        return 0, _rmask(w & 31), nxt
    return ALL_LIVE, 0, ()


def site_liveness(get_word, site, max_insns=24):
    """Prove from site+4 onward whether NZCV and/or scratch GPRs are written before read on all paths."""
    if get_word is None:
        return False, ()
    nodes = [_decode_live(get_word(site + 4 + 4 * k), k, max_insns) for k in range(max_insns)]
    live = [ALL_LIVE] * (max_insns + 1)
    for idx in range(max_insns - 1, -1, -1):
        reads, writes, succs = nodes[idx]
        if not succs:
            live[idx] = ALL_LIVE
        else:
            out = 0
            for s in succs:
                out |= live[s] if 0 <= s < max_insns else ALL_LIVE
            live[idx] = reads | (out & ~writes)
    l0 = live[0]
    return not bool(l0 & BIT_NZCV), tuple(r for r in SCRATCH if not (l0 & (1 << r)))


def _need_scratch(w, kind):
    rt, rs = w & 31, (w >> 16) & 31
    rn = (w >> 5) & 31
    if kind == 'cas':
        return lambda nzcv_dead: 1 if (rs == 31 or nzcv_dead) else 2
    if kind == 'casp':
        return lambda nzcv_dead: 3
    if kind == 'swp':
        direct = rt != 31 and rt not in (rs, rn)
        return lambda nzcv_dead: 1 if (rt == 31 or direct) else 2
    opc = (w >> 12) & 7
    direct = rt != 31 and rt not in (rs, rn)
    def _ldop(nzcv_dead):
        n = 2 if opc < 4 else (2 if nzcv_dead else 3)
        if rt != 31 and not direct:
            n += 1
        return n
    return _ldop


def stub_words(w, redzone=128, sp_extra=0, ret=False, dual=False, nzcv_dead=False, dead_regs=()):
    """LL/SC replacement for LSE word w, without the final branch back; None if not handled."""
    kind = lse_kind(w)
    if kind in (None, 'ldapr'):
        return None
    rt, rn, rs = w & 31, (w >> 5) & 31, (w >> 16) & 31
    if kind == 'casp':
        if rs & 1 or rt & 1 or rs == 30 or rt == 30:
            return None
        names = {rs, rs + 1, rt, rt + 1, rn}
    else:
        names = {rs, rt, rn}
    if ret and 30 in names:
        return None
    dead = set(dead_regs)
    free = [r for r in SCRATCH if r not in names and r in dead] + \
           [r for r in SCRATCH if r not in names and r not in dead]
    body_need = _need_scratch(w, kind)(nzcv_dead)
    if len(free) < body_need:
        return None
    sv_body = free[:body_need]
    stack_regs = [r for r in sv_body if r not in dead]
    need_base = (rn == 31 and (bool(stack_regs) or sp_extra > 0))
    if need_base:
        if len(free) < body_need + 1:
            return None
        base = free[body_need]
        sv_all = sv_body + [base]
        stack_regs = [r for r in sv_all if r not in dead]
    else:
        base = rn
        sv_all = sv_body
    nsave = len(stack_regs)
    frame = (redzone + 8 * ((nsave + 1) & ~1)) if nsave else 0
    pro = [0xD1000000 | frame << 10 | 31 << 5 | 31] if frame else []
    epi = []
    for i in range(0, nsave, 2):
        if i + 1 < nsave:
            pro.append(0xA9000000 | (i & 0x7F) << 15 | stack_regs[i + 1] << 10 | 31 << 5 | stack_regs[i])
            epi.append(0xA9400000 | (i & 0x7F) << 15 | stack_regs[i + 1] << 10 | 31 << 5 | stack_regs[i])
        else:
            pro.append(0xF9000000 | i << 10 | 31 << 5 | stack_regs[i])
            epi.append(0xF9400000 | i << 10 | 31 << 5 | stack_regs[i])
    if frame:
        epi.append(0x91000000 | frame << 10 | 31 << 5 | 31)
    if need_base:
        pro.append(add_sp(base, frame + sp_extra))

    sv = sv_body
    if kind == 'cas':
        size = w >> 30
        sf = 1 if size == 3 else 0
        acq, rel = bool(w & (1 << 22)), bool(w & (1 << 15))
        tail = [DMB_ISH] if (acq and rel) else []
        if rs == 31:
            t = sv[0]
            body = [ldxr(size, t, base, acq), cbnz(sf, t, 4 * (3 + len(tail))),
                    stxr(size, t, rt, base, rel), cbnz(0, t, -12)] + tail
        elif nzcv_dead:
            t = sv[0]
            cmpi = cmp_ext(t, rs, size) if size < 2 else cmp_reg(sf, t, rs)
            fail_skip = 1 if size == 3 else 2
            body = [ldxr(size, t, base, acq), cmpi, b_cond(NE, 4 * (3 + len(tail) + fail_skip)),
                    stxr(size, t, rt, base, rel), cbnz(0, t, -16)] + tail
            if size < 2:
                body += [uxt(rs, rs, size == 1), b(8), mov(0, rs, t)]
            elif size == 2:
                body += [mov(0, rs, rs), b(8), mov(0, rs, t)]
            else:
                body += [b(8), mov(1, rs, t)]
        else:
            t, s = sv[0], sv[1]
            cmpw = sub_ext(s, t, rs, size) if size < 2 else alu('sub', sf, s, t, rs)
            body = [ldxr(size, t, base, acq), cmpw, cbnz(sf, s, 4 * (3 + len(tail))),
                    stxr(size, s, rt, base, rel), cbnz(0, s, -16)] + tail + [mov(sf, rs, t)]
    elif kind == 'casp':
        sz = (w >> 30) & 1
        acq, rel = bool(w & (1 << 22)), bool(w & (1 << 15))
        t0, t1, s = sv[0], sv[1], sv[2]
        tail = [DMB_ISH] if (acq and rel) else []
        fail = 8 + len(tail)
        body = [ldxp(sz, t0, t1, base, acq),
                alu('eor', sz, s, t0, rs), cbnz(sz, s, 4 * (fail - 2)),
                alu('eor', sz, s, t1, rs + 1), cbnz(sz, s, 4 * (fail - 4)),
                stxp(sz, s, rt, rt + 1, base, rel), cbnz(0, s, -24)] + tail + [
                b(12),
                stxp(sz, s, t0, t1, base, False), cbnz(0, s, -4 * (fail + 1)),
                mov(sz, rs, t0), mov(sz, rs + 1, t1)]
    else:
        size = w >> 30
        sf = 1 if size == 3 else 0
        acq, rel = bool(w & (1 << 23)), bool(w & (1 << 22))
        tail = [DMB_ISH] if (acq and rel) else []
        direct = rt != 31 and rt not in (rs, rn)
        if kind == 'swp':
            if rt == 31:
                t = sv[0]
                body = [ldxr(size, t, base, acq), stxr(size, t, rs, base, rel), cbnz(0, t, -8)] + tail
            elif direct:
                s = sv[0]
                body = [ldxr(size, rt, base, acq), stxr(size, s, rs, base, rel), cbnz(0, s, -8)] + tail
            else:
                t, s = sv[0], sv[1]
                body = [ldxr(size, t, base, acq), stxr(size, s, rs, base, rel), cbnz(0, s, -8)] + tail + [mov(sf, rt, t)]
        else:
            opc = (w >> 12) & 7
            t = rt if direct else sv[0]
            u = sv[0] if direct else sv[1]
            s = t if rt == 31 else (sv[1] if direct else sv[2])
            if opc < 4:
                op = ('add', 'bic', 'eor', 'orr')[opc]
                loop = [ldxr(size, t, base, acq), alu(op, sf, u, t, rs)]
                pre, post = [], []
            else:
                signed = opc in (4, 5)
                cond = {4: GT, 5: LT, 6: HI, 7: LO}[opc]
                loop = [ldxr(size, t, base, acq)]
                if size < 2:
                    if signed:
                        loop += [sxt(u, t, size == 1), cmp_ext(u, rs, 4 + size)]
                    else:
                        loop += [cmp_ext(t, rs, size)]
                else:
                    loop += [cmp_reg(sf, t, rs)]
                loop += [csel(sf, u, t, rs, cond)]
                if nzcv_dead:
                    pre, post = [], []
                else:
                    f = sv[-1]
                    pre, post = [mrs_nzcv(f)], [msr_nzcv(f)]
            body = pre + loop + [stxr(size, s, u, base, rel), cbnz(0, s, -4 * (len(loop) + 1))] + tail + post
            if rt != 31 and not direct:
                body.append(mov(sf, rt, t))

    if dual:
        nat = word_with_rn(w, base)
        pro += [0xD53BD040 | sv_all[0],
                tbz_bit(2, sv_all[0], 4 * (len(body) + 2))]
        body += [b(8), nat]
    return pro + body + epi + ([0xD65F03C0] if ret else [])


def text_sections(lc, ncmds):
    off = 0
    for _ in range(ncmds):
        cmd, csz = struct.unpack_from('<II', lc, off)
        if cmd == 0x19:
            nsect = struct.unpack_from('<I', lc, off + 64)[0]
            for j in range(nsect):
                so = off + 72 + 80 * j
                sn = lc[so:so + 16].split(b'\0')[0].decode()
                seg = lc[so + 16:so + 32].split(b'\0')[0].decode()
                addr, size, fo, _, _, _, _, flags = struct.unpack_from('<QQIIIIII', lc, so + 32)
                if seg == '__TEXT' and ((flags & 0x80000400) or sn == '__text'):
                    yield addr, size, fo
        off += csz


def text_seg(lc, ncmds):
    off = 0
    for _ in range(ncmds):
        cmd, csz = struct.unpack_from('<II', lc, off)
        if cmd == 0x19 and lc[off + 8:off + 15] == b'__TEXT\0':
            va, vs = struct.unpack_from('<QQ', lc, off + 24)
            nsect = struct.unpack_from('<I', lc, off + 64)[0]
            end = va
            for j in range(nsect):
                so = off + 72 + 80 * j
                sa, ss = struct.unpack_from('<QQ', lc, so + 32)
                end = max(end, sa + ss)
            return va, end, va + vs
        off += csz
    return None


class Cache:
    def __init__(self, main, dry):
        self.maps, self.files = [], {}
        for p in sorted(glob.glob(main + '*')):
            if p.endswith(('.map', '.atlas', '.a2s')):
                continue
            with open(p, 'rb') as f:
                h = f.read(0x200)
            if not h.startswith(b'dyld_v1'):
                continue
            mo, mc = struct.unpack_from('<II', h, 0x10)
            with open(p, 'rb') as f:
                f.seek(mo)
                for _ in range(mc):
                    a, s, o, _, initp = struct.unpack('<QQQII', f.read(32))
                    self.maps.append((a, s, p, o, initp))
            self.files[p] = np.memmap(p, dtype=np.uint8, mode='r' if dry else 'r+')
        self.main = main
        self.maps.sort()
        self._starts = [m[0] for m in self.maps]
        h = open(main, 'rb').read(0x200)
        io, ic = struct.unpack_from('<II', h, 0x1C0)
        if not ic:
            io, ic = struct.unpack_from('<II', h, 0x18)
        with open(main, 'rb') as f:
            f.seek(io)
            self.imgs = [struct.unpack('<QQQII', f.read(32)) for _ in range(ic)]
            self.paths = []
            for im in self.imgs:
                f.seek(im[3])
                self.paths.append(f.read(512).split(b'\0')[0].decode())

    def add_virtual(self, addr, size, name, prot=5):
        self.files[name] = np.zeros(size, dtype=np.uint8)
        i = bisect.bisect_right(self._starts, addr)
        self.maps.insert(i, (addr, size, name, 0, prot))
        self._starts.insert(i, addr)

    def loc(self, addr):
        i = bisect.bisect_right(self._starts, addr) - 1
        if i >= 0:
            a, s, p, o, prot = self.maps[i]
            if addr < a + s:
                return p, o + addr - a, prot, a + s
        return None, None, None, None

    def view(self, addr, n):
        p, o, _, _ = self.loc(addr)
        return None if p is None else self.files[p][o:o + n]

    def images(self, only=(), skip=()):
        for im, path in zip(self.imgs, self.paths):
            if only and not any(x in path for x in only):
                continue
            if any(x in path for x in skip):
                continue
            mh = self.view(im[0], 32)
            if mh is None or struct.unpack_from('<I', bytes(mh))[0] != 0xFEEDFACF:
                continue
            ncmds, sz = struct.unpack_from('<II', bytes(mh), 16)
            lc = bytes(self.view(im[0] + 32, sz))
            yield path, im[0], lc, ncmds


class Pool:
    """Free code space within direct-branch range, allocating the closest fit first."""

    def __init__(self, regions):
        self.regions = sorted(regions)
        self.cur = [r[0] for r in self.regions]
        self.starts = [r[0] for r in self.regions]
        self.alive = list(range(len(self.regions)))
        self.alive_starts = list(self.starts)

    def free_last(self, a, nbytes):
        for j, c in enumerate(self.cur):
            if c == a + nbytes:
                self.cur[j] = a
                return

    def _try(self, k, near, nbytes, align, lim):
        j = self.alive[k]
        s, e = self.regions[j]
        a = (self.cur[j] + align - 1) & ~(align - 1)
        if a + nbytes <= e and abs(a - near) < lim and abs(a + nbytes - near) < lim:
            self.cur[j] = a + nbytes
            if e - self.cur[j] < 16:
                del self.alive[k]
                del self.alive_starts[k]
            return a
        return None

    def alloc(self, near, nbytes, align=4):
        lim = (1 << 27) - 0x10000
        alive = self.alive
        i = bisect.bisect_right(self.alive_starts, near)
        lo, hi = i - 1, i
        while lo >= 0 or hi < len(alive):
            if lo >= 0 and near - self.regions[alive[lo]][1] > lim:
                lo = -1
            if hi < len(alive) and self.regions[alive[hi]][0] - near > lim:
                hi = len(alive)
            if lo < 0 and hi >= len(alive):
                break
            d_lo = abs(self.cur[alive[lo]] - near) if lo >= 0 else 1 << 60
            d_hi = abs(self.cur[alive[hi]] - near) if hi < len(alive) else 1 << 60
            k = lo if d_lo <= d_hi else hi
            a = self._try(k, near, nbytes, align, lim)
            if a is not None:
                return a
            if k == lo:
                lo -= 1
            else:
                hi += 1
        return None

    def alloc_far(self, near, nbytes, align=16):
        lim = (1 << 27) - 0x10000
        alive = self.alive
        lo = bisect.bisect_left(self.alive_starts, near - lim)
        hi = bisect.bisect_right(self.alive_starts, near + lim) - 1
        while lo <= hi:
            far_lo = near - self.alive_starts[lo] >= self.alive_starts[hi] - near
            for k in ((lo, hi) if far_lo else (hi, lo)):
                a = self._try(k, near, nbytes, align, lim)
                if a is not None:
                    return a
            if far_lo:
                lo += 1
            else:
                hi -= 1
        return None

    def left(self):
        return sum(e - c for (s, e), c in zip(self.regions, self.cur))


def cache_pool(c, skip=(), extra=()):
    texts = []
    for path, _, lc, ncmds in c.images():
        t = text_seg(lc, ncmds)
        if t:
            texts.append(t + (any(x in path for x in skip),))
    texts.sort()
    regions = list(extra)
    for i, (start, end, segend, skipped) in enumerate(texts):
        if skipped:
            continue
        nxt = texts[i + 1][0] if i + 1 < len(texts) else segend
        lim = min(nxt, (segend + 0x3FFF) & ~0x3FFF)
        s = (end + 63) & ~63
        p, _, prot, mend = c.loc(s)
        if p is None or not (prot & 4):
            continue
        lim = min(lim, mend)
        if lim - s < 64:
            continue
        v = np.asarray(c.view(s, lim - s))
        nz = np.flatnonzero(v)
        if len(nz):
            s = (s + int(nz[-1]) + 64) & ~63
        if lim - s >= 64:
            regions.append([s, lim])
    return Pool(regions)


def thunk_words(thunk, body, site):
    return [0xF8000C00 | ((-THUNK_SP) & 0x1FF) << 12 | 31 << 5 | 30,
            0x94000000 | (((body - (thunk + 4)) // 4) & 0x3FFFFFF),
            0xF8400400 | (THUNK_SP & 0x1FF) << 12 | 31 << 5 | 30,
            b(site + 4 - (thunk + 12))]


class Bodies:
    def __init__(self, pool, gen=None, dual=False):
        self.pool = pool
        self.gen = gen or (lambda w: stub_words(w, redzone=0, sp_extra=THUNK_SP, ret=True, dual=dual))
        self.placed = {}

    def get(self, w, near):
        for a in self.placed.get(w, ()):
            if abs(a - near) < (1 << 27) - 0x100:
                return a, 0
        words = self.gen(w)
        if words is None:
            return None, 0
        a = self.pool.alloc(near, 4 * len(words), align=16)
        if a is None:
            return None, 0
        self.placed.setdefault(w, []).append(a)
        return a, words


_TD = None


def textdata_idx(addr, n):
    global _TD
    if _TD is None:
        p = os.environ.get('TEXTDATA_SKIP')
        _TD = np.load(p) if p else False
    if _TD is False:
        return None
    lo, hi = np.searchsorted(_TD, np.uint64(addr)), np.searchsorted(_TD, np.uint64(addr + 4 * n))
    return ((_TD[lo:hi] - np.uint64(addr)) // np.uint64(4)).astype(np.int64)


def make_sec_reader(words, addr):
    n = len(words)
    def read_w(a):
        off = a - addr
        if off < 0 or (off & 3) or off >= 4 * n:
            return None
        return int(words[off >> 2])
    return read_w


def rewrite_section(words, addr, pool, write_at, stats, log, dry, bodies=None, far=False, keep=None,
                    read_word=None, dual=False, mask_fn=None, inpl=None, kind_fn=None, lse_only_fn=None):
    """Rewrite matching instructions in uint32 section view at addr."""
    w = words
    m = mask_fn(w) if mask_fn is not None else lse_mask(w)
    inp = np.isin(w, np.array(sorted(inpl), dtype='<u4')) if inpl else np.zeros(len(w), bool)
    if keep is not None and len(keep):
        for i in keep[m[keep] | inp[keep]]:
            word = int(w[i])
            if inpl is None and stub_words(word) is None and \
                    stub_words(word, redzone=0, sp_extra=THUNK_SP, ret=True, dual=dual) is None:
                continue
            m[i] = False
            if len(inp):
                inp[i] = False
            stats['data_left'] = stats.get('data_left', 0) + 1
            if log:
                log.write(f'{addr + 4 * int(i):#x} {word:08x} D\n')
    if inpl:
        for i in np.flatnonzero(inp):
            word = int(w[i])
            site = addr + 4 * int(i)
            nw = inpl[word]
            if not dry:
                w[i] = nw
            stats['inplace'] = stats.get('inplace', 0) + 1
            if log:
                log.write(f'{site:#x} {word:08x} I {nw:08x}\n')
    gw = read_word or make_sec_reader(w, addr)
    for i in np.flatnonzero(m):
        word = int(w[i])
        site = addr + 4 * int(i)
        kind = kind_fn(word) if kind_fn else lse_kind(word)
        done = False
        if bodies is not None:
            th = pool.alloc_far(site, 16, align=4) if far else pool.alloc(site, 16, align=4)
            if th is not None:
                body, bw = bodies.get(word, th)
                if body is not None:
                    tw = thunk_words(th, body, site)
                    if not dry:
                        if bw:
                            write_at(body, struct.pack(f'<{len(bw)}I', *bw))
                        write_at(th, struct.pack('<4I', *tw))
                        w[i] = b(th - site)
                    if bw:
                        stats['body_bytes'] = stats.get('body_bytes', 0) + 4 * len(bw)
                    stats['thunk_bytes'] = stats.get('thunk_bytes', 0) + 16
                    done = True
                    if log:
                        log.write(f'{site:#x} {word:08x} T {th:#x} {body:#x}\n')
                else:
                    pool.free_last(th, 16)
        if not done:
            can_s = (lse_kind(word) not in (None, 'ldapr')) if lse_only_fn is None else lse_only_fn(word)
            nzcv_dead, dead_regs = site_liveness(gw, site) if can_s else (False, ())
            st = stub_words(word, dual=dual, nzcv_dead=nzcv_dead, dead_regs=dead_regs) if can_s else None
            if st is None:
                stats['left_' + str(kind)] = stats.get('left_' + str(kind), 0) + 1
                continue
            nbytes = 4 * (len(st) + 1)
            at = pool.alloc(site, nbytes, align=4)
            if at is None:
                stats['no_room'] = stats.get('no_room', 0) + 1
                continue
            st.append(b(site + 4 - (at + 4 * len(st))))
            if not dry:
                write_at(at, struct.pack(f'<{len(st)}I', *st))
                w[i] = b(at - site)
            stats['stub_bytes'] = stats.get('stub_bytes', 0) + nbytes
            if log:
                log.write(f'{site:#x} {word:08x} S {at:#x} {len(st)}\n')
        stats[kind] = stats.get(kind, 0) + 1
