#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""swift-timebase.py and audio-timebase.py against synthetic dyld shared caches: a stock cache is patched to the words expected,
a patched one is said and left alone, and an unknown or half-patched one is refused with nothing written; a dry run writes
nothing. The instruction words here are assembled from their encodings, not copied from a cache. Runs on any host, no network."""
import hashlib
import os
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
BASE = 0x180000000
NOP = 0xD503201F
failed = []


def expect(what, got, want):
    if got != want:
        failed.append(f"{what}: got {got!r}, expected {want!r}")


def run(tool, cache, *extra):
    r = subprocess.run([sys.executable, "-I", os.path.join(HERE, tool), cache, *extra], capture_output=True, text=True)
    return r.returncode, r.stdout + r.stderr


def digest(path):
    return hashlib.sha256(open(path, "rb").read()).hexdigest()


def cache_file(directory, body, images=()):
    """A one-mapping cache (unslid BASE at file offset 0) of `body` bytes, with header, mapping and image table filled in."""
    data = bytearray(body)
    data[0:16] = b"dyld_v1  arm64e\0"
    struct.pack_into("<II", data, 0x10, 0x200, 1)
    struct.pack_into("<QQQII", data, 0x200, BASE, len(data), 0, 5, 5)
    struct.pack_into("<II", data, 0x1C0, 0x240, len(images))
    for k, (addr, path_off) in enumerate(images):
        struct.pack_into("<QQQII", data, 0x240 + 32 * k, addr, 0, 0, path_off, 0)
    p = os.path.join(directory, "dyld_shared_cache_arm64e")
    open(p, "wb").write(data)
    return p


def words_at(path, off, n):
    with open(path, "rb") as f:
        f.seek(off)
        return list(struct.unpack(f"<{n}I", f.read(4 * n)))


def put_words(path, off, words):
    with open(path, "r+b") as f:
        f.seek(off)
        f.write(struct.pack(f"<{len(words)}I", *words))


# ---- swift-timebase.py -------------------------------------------------------------------------------------------------
def movz_x(rd, imm, hw): return 0xD2800000 | (hw << 21) | (imm << 5) | rd
def movk_x(rd, imm, hw): return 0xF2800000 | (hw << 21) | (imm << 5) | rd
def umulh(rd, rn, rm): return 0x9BC07C00 | (rm << 16) | (rn << 5) | rd
def b(src, dst): return 0x14000000 | (((dst - src) >> 2) & 0x3FFFFFF)
def b_lo(src, dst): return 0x54000003 | ((((dst - src) >> 2) & 0x7FFFF) << 5)


def swift_cache(directory):
    """mov x9,#0x5555555555555555 ; cmp x8,x9 ; b.lo SMALL ; (BACK) ... SMALL: ns*3/125 into x21 (9 words) ; b BACK."""
    split, small = 0x1000, 0x1100
    data = bytearray(struct.pack("<I", NOP) * 0x800)
    div125 = -(-2**71 // 125) - 2**64
    small_words = [0x8B080508,                                                   # add x8, x8, x8, lsl #1
                   movz_x(9, div125 & 0xFFFF, 0)] + [movk_x(9, (div125 >> 16 * k) & 0xFFFF, k) for k in (1, 2, 3)] + \
                  [umulh(9, 8, 9), 0xCB090108, 0x8B480528, 0xD346FD15]           # sub x8,x8,x9 ; add x8,x9,x8,lsr #1 ; lsr x21,x8,#6
    struct.pack_into("<3I", data, split, 0xB200F3E9, 0xEB09011F, b_lo(BASE + split + 8, BASE + small))
    struct.pack_into("<10I", data, small, *small_words, b(BASE + small + 36, BASE + split + 12))
    return cache_file(directory, data), split, small


def swift_tests():
    with tempfile.TemporaryDirectory() as d:
        path, split, small = swift_cache(d)
        stock = digest(path)
        rc, out = run("swift-timebase.py", d, "--dry-run")
        expect("swift dry run", (rc, "state stock" in out, digest(path)), (0, True, stock))
        rc, out = run("swift-timebase.py", d)
        expect("swift stock", (rc, "SWIFT-TIMEBASE-DONE" in out), (0, True))
        m = -(-13 * 2**64 // 500)
        want = [movz_x(9, m & 0xFFFF, 0), movk_x(9, (m >> 16) & 0xFFFF, 1), movk_x(9, (m >> 32) & 0xFFFF, 2),
                movk_x(9, (m >> 48) & 0xFFFF, 3), umulh(21, 8, 9), b(BASE + small + 20, BASE + split + 12)]
        expect("swift words", words_at(path, small, 6), want)
        expect("swift split", words_at(path, split + 8, 1), [b(BASE + split + 8, BASE + small)])
        for ns in (0, 1, 38, 500, 10**9, 123456789012345, 2**63 + 12345, 2**64 - 1):
            ticks = (ns * m) >> 64                                        # what umulh x21, x8, x9 gives
            expect(f"swift ticks({ns})", ns * 13 // 500 <= ticks <= ns * 13 // 500 + 1, True)   # not before ns * 13 / 500, <= 1 late
        patched = digest(path)
        rc, out = run("swift-timebase.py", d)
        expect("swift again", (rc, "already patched" in out, digest(path)), (0, True, patched))
        rc, out = run("swift-timebase.py", d, "--numer", "125", "--denom", "4")
        expect("swift other timebase", (rc, "another timebase" in out, digest(path)), (1, True, patched))
    with tempfile.TemporaryDirectory() as d:                              # one word of the conversion unknown: no site
        path, split, small = swift_cache(d)
        put_words(path, small + 4, [movz_x(9, 0x1234, 0)])
        before = digest(path)
        rc, out = run("swift-timebase.py", d)
        expect("swift unknown", (rc, "0 matching sites" in out, digest(path)), (1, True, before))


# ---- audio-timebase.py -------------------------------------------------------------------------------------------------
def movz_w(rd, imm, hw=0): return 0x52800000 | (hw << 21) | (imm << 5) | rd
def movk_w(rd, imm, hw): return 0x72800000 | (hw << 21) | (imm << 5) | rd
def mul_x(rd, rn, rm): return 0x9B007C00 | (rm << 16) | (rn << 5) | rd
def add_lsl(rd, rn, rm, amt): return 0x8B000000 | (rm << 16) | (amt << 10) | (rn << 5) | rd
MOV_X3_0 = 0xD2800003
BL = 0x94000100
IMAGE, CODE, CONST = 0x1000, 0x1400, 0x1800          # CoreAudio's header, its __text and its __const


def audio_cache(directory):
    data = bytearray(0x3000)
    data[0x300:0x300 + 60] = b"/System/Library/Frameworks/CoreAudio.framework/CoreAudio\0".ljust(60, b"\0")
    sects = [(b"__text", CODE, 0x200, 0x80000400), (b"__const", CONST, 0x100, 0)]
    lc = struct.pack("<II16sQQQQIIII", 0x19, 72 + 80 * len(sects), b"__TEXT", BASE + IMAGE, 0x1000, IMAGE, 0x1000, 5, 5,
                     len(sects), 0)
    for name, off, size, flags in sects:
        lc += struct.pack("<16s16sQQIIIIIIII", name, b"__TEXT", BASE + off, size, off, 3, 0, 0, flags, 0, 0, 0)
    struct.pack_into("<IiiIIIII", data, IMAGE, 0xFEEDFACF, 0x0100000C, 2, 6, 1, len(lc), 0, 0)
    data[IMAGE + 32:IMAGE + 32 + len(lc)] = lc
    code = [NOP] * 4
    code += [movz_w(9, 125), mul_x(0, 19, 9), 0x9BC97E61, movz_w(2, 3), MOV_X3_0, BL]         # A: umulh x1, x19, x9
    code += [NOP] * 2
    code += [movz_w(10, 3), 0x9BCA7E81, add_lsl(0, 20, 20, 1), movz_w(2, 125), MOV_X3_0, BL]  # B: umulh x1, x20, x10
    code += [NOP] * 2
    code += [movz_w(11, 24000000 & 0xFFFF), movk_w(11, 24000000 >> 16, 1), add_lsl(12, 12, 11, 0)]   # D
    code += [NOP] * (0x200 // 4 - len(code))
    struct.pack_into(f"<{len(code)}I", data, CODE, *code)
    struct.pack_into("<dd", data, CONST, 24e6, 1 / 24e6)
    return cache_file(directory, data, [(BASE + IMAGE, 0x300)])


def audio_tests():
    a, bb, dd = CODE + 16, CODE + 16 + 32, CODE + 16 + 64
    with tempfile.TemporaryDirectory() as d:
        path = audio_cache(d)
        stock = digest(path)
        rc, out = run("audio-timebase.py", d, "--dry-run")
        expect("audio dry run", (rc, "dry run: 9 edits" in out, digest(path)), (0, True, stock))
        rc, out = run("audio-timebase.py", d)
        expect("audio stock", (rc, "AUDIO-TIMEBASE-DONE (9 edits in 1 files)" in out), (0, True))
        expect("audio A", words_at(path, a, 4), [movz_w(9, 500), mul_x(0, 19, 9), 0x9BC97E61, movz_w(2, 13)])
        expect("audio B", words_at(path, bb, 4), [movz_w(10, 13), 0x9BCA7E81, mul_x(0, 20, 10), movz_w(2, 500)])
        expect("audio D", words_at(path, dd, 2), [movz_w(11, 26000000 & 0xFFFF), movk_w(11, 26000000 >> 16, 1)])
        with open(path, "rb") as f:
            f.seek(CONST)
            expect("audio constants", struct.unpack("<dd", f.read(16)), (26e6, 1 / 26e6))
        patched = digest(path)
        rc, out = run("audio-timebase.py", d)
        expect("audio again", (rc, "already patched" in out, digest(path)), (0, True, patched))
        put_words(path, a, [movz_w(9, 125)])                                  # A back to stock, the rest patched
        put_words(path, a + 12, [movz_w(2, 3)])
        half = digest(path)
        rc, out = run("audio-timebase.py", d)
        expect("audio half patched", (rc, "half patched" in out, digest(path)), (1, True, half))
    with tempfile.TemporaryDirectory() as d:                              # CoreAudio's 1/24e6 is not there: unknown cache
        path = audio_cache(d)
        with open(path, "r+b") as f:
            f.seek(CONST + 8)
            f.write(struct.pack("<d", 1 / 25e6))
        before = digest(path)
        rc, out = run("audio-timebase.py", d)
        expect("audio unknown", (rc, "unknown cache" in out, digest(path)), (1, True, before))
    with tempfile.TemporaryDirectory() as d:
        path = audio_cache(d)
        rc, out = run("audio-timebase.py", d, "--numer", "125", "--denom", "3")
        expect("audio 24 MHz", (rc != 0, "nothing to do" in out), (True, True))


swift_tests()
audio_tests()
for f in failed:
    print("FAIL", f)
print("timebase-test: %s" % ("FAILED" if failed else "ok"))
sys.exit(1 if failed else 0)
