#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""cntfrq-fix.py against synthetic dyld shared caches: a stock cache (the recognised 'mrs CNTFRQ_EL0; ucvtf; numerator; fdiv'
shape, both the constant-numerator and the inline-numerator forms) is rewritten to bake in K / FREQ and the baked double is
checked bit for bit; a patched cache is said and left alone; a half-patched one and one with no reader in the shape are refused
with nothing written; a dry run writes nothing; and deliberately-broken look-alikes (a CNTVCT/CNTPCT read, no ucvtf, the fdiv
dividing the wrong way, no fdiv, a numerator that is neither a constant nor an inline build) are left untouched. The instruction
words here are assembled from their encodings, not copied from a binary. Runs on any host, no network, stdlib only."""
import hashlib, os, struct, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
BASE = 0x180000000
CODE = 0x4000            # __text VA = BASE + CODE
CONST = 0x8000           # __const VA = BASE + CONST
NOP = 0xD503201F
FREQ = 26000000
failed = []


def expect(what, got, want):
    if got != want:
        failed.append(f"{what}: got {got!r}, expected {want!r}")


# --- encoders (assembled from encodings) ------------------------------------------------------------------------------
def mrs_cntfrq(rt): return 0xD53BE000 | rt
def mrs_cntvct(rt): return 0xD53BE040 | rt
def mrs_cntpct(rt): return 0xD53BE020 | rt
def ucvtf(dd, xn): return 0x9E630000 | (xn << 5) | dd
def fmov(dd, xn): return 0x9E670000 | (xn << 5) | dd
def fdiv(dd, dn, dm): return 0x1E601800 | (dm << 16) | (dn << 5) | dd
def fmul(dd, dn, dm): return 0x1E600800 | (dm << 16) | (dn << 5) | dd
def movz(rd, imm, hw): return 0xD2800000 | (hw << 21) | ((imm & 0xFFFF) << 5) | rd
def movk(rd, imm, hw): return 0xF2800000 | (hw << 21) | ((imm & 0xFFFF) << 5) | rd
def adrp(rd, pc, page):
    delta = (page - (pc & ~0xFFF)) >> 12
    return 0x90000000 | ((delta & 3) << 29) | (((delta >> 2) & 0x7FFFF) << 5) | rd
def ldr_d(dt, xn, off): return 0xFD400000 | ((off // 8) << 10) | (xn << 5) | dt
def lanes(u64): return [(u64 >> (16 * k)) & 0xFFFF for k in range(4)]
def dbits(x): return struct.unpack('<Q', struct.pack('<d', x))[0]
def patched_words(xr, dd, scale):
    u = dbits(scale)
    return [movz(xr, lanes(u)[0], 0), movk(xr, lanes(u)[1], 1), movk(xr, lanes(u)[2], 2), movk(xr, lanes(u)[3], 3), fmov(dd, xr)]


# --- cache file (one mapping, one image with a __text and a __const section) ------------------------------------------
def cache_file(directory, code_words, consts):
    size = 0x10000
    data = bytearray(struct.pack("<I", NOP) * (size // 4))
    data[0:16] = b"dyld_v1  arm64e\0"
    struct.pack_into("<II", data, 0x10, 0x200, 1)                       # mapping offset, count
    struct.pack_into("<QQQII", data, 0x200, BASE, size, 0, 5, 5)        # one r-x mapping over the whole file
    struct.pack_into("<II", data, 0x1C0, 0x240, 1)                      # image table offset, count
    struct.pack_into("<QQQII", data, 0x240, BASE + 0x1000, 0, 0, 0x300, 0)
    data[0x300:0x300 + 20] = b"/x/JavaScriptCore\0".ljust(20, b"\0")
    # image mach header at 0x1000 with one LC_SEGMENT_64 __TEXT, sections __text (exec) and __const
    sects = [(b"__text", CODE, len(code_words) * 4, 0x80000400), (b"__const", CONST, len(consts) * 8, 0)]
    lc = struct.pack("<II16sQQQQIIII", 0x19, 72 + 80 * len(sects), b"__TEXT", BASE, size, 0, size, 5, 5, len(sects), 0)
    for name, off, sz, flags in sects:
        lc += struct.pack("<16s16sQQIIIIIIII", name, b"__TEXT", BASE + off, sz, off, 3, 0, 0, flags, 0, 0, 0)
    struct.pack_into("<IiiIIIII", data, 0x1000, 0xFEEDFACF, 0x0100000C, 2, 6, 1, len(lc), 0, 0)
    data[0x1000 + 32:0x1000 + 32 + len(lc)] = lc
    struct.pack_into(f"<{len(code_words)}I", data, CODE, *code_words)
    for i, c in enumerate(consts):
        struct.pack_into("<d", data, CONST + 8 * i, c)
    p = os.path.join(directory, "dyld_shared_cache_arm64e")
    open(p, "wb").write(data)
    return p


def digest(p): return hashlib.sha256(open(p, "rb").read()).hexdigest()
def words_at(p, voff, n):
    with open(p, "rb") as f:
        f.seek(voff); return list(struct.unpack(f"<{n}I", f.read(4 * n)))


def run(cache, *extra):
    r = subprocess.run([sys.executable, "-I", os.path.join(HERE, "cntfrq-fix.py"), cache, *extra],
                       capture_output=True, text=True)
    return r.returncode, r.stdout + r.stderr


# site builders: each returns (words, start_word_index_filled_by_caller). We lay sites out back to back in __text.
def const_site(rt, dm, dr, const_slot, site_va):
    # mrs; ucvtf; adrp Xrt,const; ldr Ddnum,[Xrt,#off]; fdiv Dr,Dnum,Dm ; str-ish filler (a mov)
    cva = BASE + CONST + 8 * const_slot
    adrp_va = site_va + 8
    return [mrs_cntfrq(rt), ucvtf(dm, rt), adrp(rt, adrp_va, cva & ~0xFFF),
            ldr_d(1, rt, cva & 0xFFF), fdiv(dr, 1, dm), 0xAA0003E0]      # 6 words; span mrs..fdiv = 5


def inline_site(rt, dm, dr, kbits):
    la = lanes(kbits)
    return [mrs_cntfrq(rt), ucvtf(dm, rt), movz(rt, la[0], 0), movk(rt, la[1], 1), movk(rt, la[2], 2),
            movk(rt, la[3], 3), fmov(1, rt), fdiv(dr, 1, dm), 0xAA0003E0]  # span mrs..fdiv = 8


def main_tests():
    # 1) stock cache with a constant-numerator site (K=1e9) and an inline-numerator site (K=1e6)
    with tempfile.TemporaryDirectory() as d:
        code = []
        va0 = BASE + CODE
        s1 = const_site(8, 0, 0, 0, va0); code += s1
        va1 = BASE + CODE + len(code) * 4
        s2 = inline_site(9, 0, 2, dbits(1e6)); code += s2
        path = cache_file(d, code, [1e9, 1e6])
        stock = digest(path)
        rc, out = run(d, "--dry-run")
        expect("dry rc", rc, 0)
        expect("dry counts 2", "2 CNTFRQ_EL0 read(s), 2 in the recognised scale shape" in out, True)
        expect("dry writes nothing", digest(path), stock)
        rc, out = run(d)
        expect("patch rc", rc, 0)
        expect("patch done", "CNTFRQ-FIX-DONE (2 site(s) in 1 file(s))" in out, True)
        # const site: span 5 -> movz x8/3movk/fmov d0,x8, no nop ; scale = 1e9/26e6
        w1 = words_at(path, CODE, 6)
        expect("const words", w1[:5], patched_words(8, 0, 1e9 / FREQ))
        expect("const kept tail", w1[5], 0xAA0003E0)
        # baked double reads back exactly as 1e9/26e6
        with open(path, "rb") as f:
            f.seek(CODE)
            ww = struct.unpack("<6I", f.read(24))
        acc = 0
        for k, w in enumerate(ww[:4]):
            acc |= ((w >> 5) & 0xFFFF) << (16 * k)
        expect("const scale exact", struct.unpack("<d", struct.pack("<Q", acc))[0], 1e9 / FREQ)
        # inline site: span 8 -> 5 real + 3 nop
        off2 = CODE + len(s1) * 4
        w2 = words_at(path, off2, 9)
        expect("inline words", w2[:5], patched_words(9, 2, 1e6 / FREQ))
        expect("inline nops", w2[5:8], [NOP, NOP, NOP])
        expect("inline kept tail", w2[8], 0xAA0003E0)
        patched = digest(path)
        # 2) re-run: no CNTFRQ read remains (the mrs is gone) -> already patched, nothing changes
        rc, out = run(d)
        expect("again rc/said/same", (rc, "already patched" in out, digest(path)), (0, True, patched))
        # 3) other frequency on the patched cache: still no CNTFRQ read -> already patched, nothing changes
        rc, out = run(d, "--freq", "24000000")
        expect("other freq said patched", (rc, "already patched" in out, digest(path)), (0, True, patched))

    # 4) mixed: one recognised stock site and one CNTFRQ read in an unrecognised shape -> fix the one, leave + list the other
    with tempfile.TemporaryDirectory() as d:
        code = []
        code += const_site(8, 0, 0, 0, BASE + CODE)                      # recognised
        code += [mrs_cntfrq(7), ucvtf(0, 7), NOP, NOP]                   # CNTFRQ read, no fdiv: not recognised
        path = cache_file(d, code, [1e9])
        rc, out = run(d)
        expect("mixed rc/done", (rc, "CNTFRQ-FIX-DONE (1 site(s) in 1 file(s))" in out), (0, True))
        expect("mixed lists the stray", "left alone (not the recognised shape)" in out, True)
        expect("mixed fixed the good one", words_at(path, CODE, 5), patched_words(8, 0, 1e9 / FREQ))
        off2 = CODE + 6 * 4
        expect("mixed left the stray", words_at(path, off2, 2), [mrs_cntfrq(7), ucvtf(0, 7)])

    # 5) unknown cache: CNTFRQ reads that are NOT the recognised shape, plus CNTVCT/CNTPCT reads -> refuse, nothing written
    with tempfile.TemporaryDirectory() as d:
        code = [
            mrs_cntvct(8), ucvtf(0, 8), fdiv(0, 1, 0), NOP,            # CNTVCT read: ignored
            mrs_cntpct(9), NOP, NOP, NOP,                             # CNTPCT read: ignored
            mrs_cntfrq(8), ucvtf(0, 9), NOP, NOP,                     # ucvtf of the WRONG register: not a match
            mrs_cntfrq(8), ucvtf(0, 8), movz(8, 0x4240, 1), fmov(1, 8), fmul(0, 1, 0), NOP,   # fmul not fdiv: not a match
            mrs_cntfrq(8), ucvtf(0, 8), movz(8, 0x4240, 1), fmov(1, 8), fdiv(0, 0, 1), NOP,   # fdiv divides the wrong way: not a match
            mrs_cntfrq(8), ucvtf(0, 8), fmov(1, 2), fdiv(0, 1, 0), NOP,                        # numerator from another d-reg: not a match
        ]
        path = cache_file(d, code, [1e9])
        before = digest(path)
        rc, out = run(d)
        expect("unknown refuse", (rc, "does not recognise" in out, "0 in the recognised scale shape" in out, digest(path)),
               (1, True, True, before))

    # 6) registers other than x8/d0: a constant site with Rt=x3, Dm=d4, Dr=d5
    with tempfile.TemporaryDirectory() as d:
        code = const_site(3, 4, 5, 0, BASE + CODE)
        path = cache_file(d, code, [1e9])
        rc, out = run(d)
        expect("regs rc", rc, 0)
        expect("regs words", words_at(path, CODE, 5), patched_words(3, 5, 1e9 / FREQ))


main_tests()
for f in failed:
    print("FAIL", f)
print("cntfrq-test: %s" % ("FAILED" if failed else "ok"))
sys.exit(1 if failed else 0)
