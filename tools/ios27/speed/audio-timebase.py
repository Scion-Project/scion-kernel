#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""audio-timebase.py CACHEDIR [--numer N --denom D] [--dry-run] : make the audio stack's host clock the S9's 26 MHz counter.

CoreAudio, AudioToolbox, AVFAudio and the frameworks around them convert host time (mach_absolute_time ticks) to and from
nanoseconds and seconds with Apple's 24 MHz built in, not with mach_timebase_info: AudioGetHostClockFrequency() returns
24000000.0, AudioConvertHostTimeToNanos is ticks * 125 / 3, AudioConvertNanosToHostTime is ns * 3 / 125, and AVAudioTime,
the HAL's ticks-per-frame, timeouts and scheduled-playback times use the doubles 24e6 and 1/24e6. The S9's counter runs at
26 MHz (timebase 500/13), so all of these are 8.33 % off (docs/ios27/TIMEBASE.md, "The audio host clock").

This rewrites, in the arm64e dyld shared cache in CACHEDIR, only what has been read and classified as a host-clock conversion:
  A. the 128-bit "ticks * 125 / 3" sequence (mov wR,#125; mul; umulh x1; mov w2,#3; mov x3,#0; bl) -> * NUMER / DENOM;
  B. the 128-bit "ns * 3 / 125" sequence (mov wR,#3; umulh x1; add x0,xS,xS,lsl #1; mov w2,#125; mov x3,#0; bl)
     -> * DENOM / NUMER (the add becomes a mul by wR);
     both only in the audio images of CODE below (elsewhere 125 and 3 mean other things);
  C. the literal doubles 24e6 and 1/24e6 in the images of LITERALS below, each a single constant whose every load was read
     (tick <-> second conversions, ticks per frame, timeouts; two are no-op round trips), -> 1e9*DENOM/NUMER and its inverse;
     an image where the constant is not found exactly once is refused (left alone and said);
  D. CoreAudio's "one second in ticks" window (mov wR,#24000000 in two words; add xA,xA,xR) -> 26000000.
Found by instruction shape and value, so no address list is needed and another iOS build is found the same way.
Idempotent: a cache already patched for this timebase is said and left alone; one patched for another timebase, a half-patched
one and one where CoreAudio's own sites are not all found in one state are refused, and nothing is written.
Every changed word is printed with its old value (the undo).
"""
import glob, math, struct, sys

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
g = math.gcd(NUMER, DENOM); NUMER //= g; DENOM //= g          # mach_timebase_info is reduced too
if (NUMER, DENOM) == (125, 3):
    sys.exit('audio-timebase: 125/3 is the 24 MHz timebase the stock cache already assumes; nothing to do')
if not (0 < NUMER < 0x10000 and 0 < DENOM < 0x10000 and 1e9 * DENOM / NUMER < 2 ** 32):
    sys.exit(f'audio-timebase: timebase {NUMER}/{DENOM} does not fit the 16-bit immediates / 32-bit tick constant')
d = args[0]
FREQ = 1e9 * DENOM / NUMER
TICKS_1S = round(FREQ)

CODE = {'CoreAudio', 'AudioToolbox', 'AudioToolboxCore', 'AVFAudio', 'CoreMIDI', 'PHASE', 'AudioSession', 'AudioSessionServer',
        'AudioDSPGraph', 'CoreAudioKit', 'SpatialAudioServices', 'libEmbeddedSystemAUs.dylib'}
F, I = 'freq', 'period'          # 24e6 / 1/24e6
LITERALS = {'CoreAudio': (F, I), 'AVFAudio': (F, I), 'AudioToolbox': (F, I), 'AudioToolboxCore': (F, I), 'CoreHaptics': (I,),
            'caulk': (F,), 'PHASE': (F, I), 'VoiceProcessor': (F, I), 'libAudioDSP.dylib': (I,), 'libAudioDSPCore.dylib': (I,),
            'libEmbeddedSystemAUs.dylib': (F,), 'AudioDSPGraph': (F,), 'CoreMIDI': (I,), 'GameControllerServer': (I,)}
STOCK = {F: struct.pack('<d', 24e6), I: struct.pack('<d', 1 / 24e6)}
NEW = {F: struct.pack('<d', FREQ), I: struct.pack('<d', 1 / FREQ)}

def movz_w(rd, imm, hw=0): return 0x52800000 | (hw << 21) | (imm << 5) | rd
def movk_w(rd, imm, hw): return 0x72800000 | (hw << 21) | (imm << 5) | rd
def mul_x(rd, rn, rm): return 0x9B007C00 | (rm << 16) | (rn << 5) | rd
def umulh_x(rd, rn, rm): return 0x9BC07C00 | (rm << 16) | (rn << 5) | rd
def add_lsl(rd, rn, rm, amt): return 0x8B000000 | (rm << 16) | (amt << 10) | (rn << 5) | rd
MOV_X0_X8 = 0xAA0803E0          # orr x0, xzr, x8
MOV_X3_0 = 0xD2800003           # movz x3, #0
def is_bl(w): return (w & 0xFC000000) == 0x94000000
def movz_imm(w): return (w >> 5) & 0xFFFF if (w & 0xFFE00000) == 0x52800000 else None    # movz wR, #imm (hw 0)

files = {}
for p in sorted(glob.glob(d + '/dyld_shared_cache_arm64e*')):
    if p.endswith(('.map', '.atlas', '.symbols')):
        continue
    f = open(p, 'rb'); h = f.read(0x400)
    if h.startswith(b'dyld_v1'):
        mo, mc = struct.unpack_from('<II', h, 0x10); f.seek(mo)
        files[p] = (f, [struct.unpack('<QQQII', f.read(32))[:3] for _ in range(mc)])
if not files:
    sys.exit(f'audio-timebase: no dyld_shared_cache_arm64e* in {d}')
def where(va):
    for p, (f, maps) in files.items():
        for a, s, o in maps:
            if a <= va < a + s:
                return p, o + va - a
    return None, None
def rd(va, n):
    p, o = where(va)
    if not p:
        return None
    f = files[p][0]; f.seek(o); return f.read(n)

mf = files[min(files)][0]; mf.seek(0); main = mf.read(0x200)
io, ic = struct.unpack_from('<II', main, 0x1C0)
mf.seek(io); itab = mf.read(32 * ic)
images = {}
for k in range(ic):
    addr, _, _, poff, _ = struct.unpack_from('<QQQII', itab, 32 * k)
    mf.seek(poff); name = mf.read(400).split(b'\0')[0].decode().split('/')[-1]
    if name not in CODE and name not in LITERALS:
        continue
    ncmds, sz = struct.unpack_from('<II', rd(addr, 32), 16)
    lc = rd(addr + 32, sz); off = 0; text = None; code = []
    for _ in range(ncmds):
        cmd, cs = struct.unpack_from('<II', lc, off)
        if cmd == 0x19 and lc[off + 8:off + 24].split(b'\0')[0] == b'__TEXT':
            vma, vms = struct.unpack_from('<QQ', lc, off + 24); text = (vma, vms)
            for j in range(struct.unpack_from('<I', lc, off + 64)[0]):
                so = off + 72 + 80 * j
                if struct.unpack_from('<I', lc, so + 64)[0] & 0x80000400:      # S_ATTR_PURE_INSTRUCTIONS | SOME_INSTRUCTIONS
                    code.append(struct.unpack_from('<QQ', lc, so + 32))
        off += cs
    images[name] = (text, code)
def in_code(name, va): return any(a <= va < a + n for a, n in images[name][1])

edits = []      # (va, old bytes, new bytes, what)
states = {'stock': 0, 'patched': 0, 'other': 0}
seen = {'stock': set(), 'patched': set(), 'other': set()}    # which image/form had a site in each state
report = []

# A and B: code shapes, in the audio images only
for name in sorted(CODE & set(images)):
    na = nb = 0
    for ta, tsz in images[name][1]:
        n = tsz // 4; W = struct.unpack_from(f'<{n}I', rd(ta, tsz))
        for i in range(n - 8):
            w0 = W[i]
            if (w0 & 0xFFE00000) != 0x52800000:
                continue
            imm = movz_imm(w0); r = w0 & 31
            # A: mov wR,#125|#NUMER ; mul xD, xS, xR ; umulh x1, xS, xR ; [mov x0, x8] ; mov w2,#3|#DENOM ; mov x3,#0 ; bl
            if imm in (125, NUMER):
                m, u = W[i + 1], W[i + 2]
                if (m & 0xFFE0FC00) != 0x9B007C00 or (m >> 16) & 31 != r or (u & 0xFFE0FC1F) != 0x9BC07C01 or (u >> 16) & 31 != r:
                    continue
                s_ = (m >> 5) & 31
                if (u >> 5) & 31 != s_ or (m & 31) not in (0, 8):
                    continue
                j = i + 3
                if m & 31 == 8:
                    if W[j] != MOV_X0_X8: continue
                    j += 1
                dv = movz_imm(W[j])
                if (W[j] & 31) != 2 or dv not in (3, DENOM) or W[j + 1] != MOV_X3_0 or not is_bl(W[j + 2]):
                    continue
                st = 'stock' if (imm, dv) == (125, 3) else 'patched' if (imm, dv) == (NUMER, DENOM) else 'other'
                states[st] += 1; na += 1; seen[st].add(f'{name} A')
                if st == 'stock':
                    edits += [(ta + 4 * i, w0, movz_w(r, NUMER), f'{name} A'), (ta + 4 * j, W[j], movz_w(2, DENOM), f'{name} A')]
            # B: mov wR,#3|#DENOM ; umulh x1, xS, xR ; add x0,xS,xS,lsl #1 | mul x0,xS,xR ; mov w2,#125|#NUMER ; mov x3,#0 ; bl
            elif imm in (3, DENOM):
                u, a, dvw = W[i + 1], W[i + 2], W[i + 3]
                if (u & 0xFFE0FC1F) != 0x9BC07C01 or (u >> 16) & 31 != r:
                    continue
                s_ = (u >> 5) & 31
                dv = movz_imm(dvw)
                if (dvw & 31) != 2 or dv not in (125, NUMER) or W[i + 4] != MOV_X3_0 or not is_bl(W[i + 5]):
                    continue
                if imm == 3 and a == add_lsl(0, s_, s_, 1) and dv == 125: st = 'stock'
                elif imm == DENOM and a == mul_x(0, s_, r) and dv == NUMER: st = 'patched'
                else: st = 'other'
                states[st] += 1; nb += 1; seen[st].add(f'{name} B')
                if st == 'stock':
                    edits += [(ta + 4 * i, w0, movz_w(r, DENOM), f'{name} B'), (ta + 4 * i + 8, a, mul_x(0, s_, r), f'{name} B'),
                              (ta + 4 * i + 12, dvw, movz_w(2, NUMER), f'{name} B')]
    report.append(f'{name}: {na} ticks->ns, {nb} ns->ticks')

# D: CoreAudio's one-second window: mov wR,#lo ; movk wR,#hi,lsl #16 ; add xA, xA, xR
if 'CoreAudio' in images:
    nd = 0
    for ta, tsz in images['CoreAudio'][1]:
        n = tsz // 4; W = struct.unpack_from(f'<{n}I', rd(ta, tsz))
        for i in range(n - 2):
            w0, w1, w2 = W[i], W[i + 1], W[i + 2]
            if (w0 & 0xFFE00000) != 0x52800000 or (w1 & 0xFFE00000) != 0x72A00000 or (w1 & 31) != (w0 & 31):
                continue
            r = w0 & 31; v = movz_imm(w0) | (((w1 >> 5) & 0xFFFF) << 16)
            if v not in (24000000, TICKS_1S) or (w2 & 0xFFE0FC00) != 0x8B000000 or (w2 >> 16) & 31 != r or (w2 & 31) != (w2 >> 5) & 31:
                continue
            nd += 1
            st = 'stock' if v == 24000000 else 'patched'
            states[st] += 1; seen[st].add('CoreAudio D')
            if st == 'stock':
                edits += [(ta + 4 * i, w0, movz_w(r, TICKS_1S & 0xFFFF), 'CoreAudio D'), (ta + 4 * i + 4, w1, movk_w(r, TICKS_1S >> 16, 1), 'CoreAudio D')]
    report.append(f'CoreAudio: {nd} one-second windows')

# C: literals, in __TEXT outside its instruction sections
refused = []
for name in sorted(LITERALS):
    if name not in images:
        refused.append(f'{name} (not in this cache)'); continue
    (tv, tl), _ = images[name]
    seg = rd(tv, tl)
    for kind in LITERALS[name]:
        hits = {}
        for lab, pat in (('stock', STOCK[kind]), ('patched', NEW[kind])):
            o = seg.find(pat); hits[lab] = []
            while o >= 0:
                va = tv + o
                if o % 8 == 0 and not in_code(name, va):
                    hits[lab].append(va)
                o = seg.find(pat, o + 1)
        ns_, np_ = len(hits['stock']), len(hits['patched'])
        if ns_ + np_ != 1:
            refused.append(f'{name} {kind} ({ns_} stock, {np_} patched copies; need exactly one)'); continue
        if ns_:
            states['stock'] += 1; seen['stock'].add(f'{name} {kind}'); va = hits['stock'][0]
            edits.append((va, STOCK[kind], NEW[kind], f'{name} {kind}'))
        else:
            states['patched'] += 1; seen['patched'].add(f'{name} {kind}')

print(f'audio-timebase: timebase {NUMER}/{DENOM} = {FREQ / 1e6:g} MHz; ' + '; '.join(report))
print(f'  sites: {states["stock"]} stock, {states["patched"]} patched, {states["other"]} patched for another timebase')
if refused:
    print('  left alone: ' + '; '.join(refused))
if states['other']:
    print('patched for another timebase: put the stock cache back first; nothing changed'); sys.exit(1)
# CoreAudio's own converters (AudioConvertHostTimeToNanos / NanosToHostTime), its one-second window and its two constants
# must all be found, all in one state: that is what says which cache this is.
CORE = {'CoreAudio A', 'CoreAudio B', 'CoreAudio D', 'CoreAudio freq', 'CoreAudio period'}
if states['stock'] and states['patched']:
    print('half patched (some sites stock, some patched): unknown state; nothing changed'); sys.exit(1)
if not states['stock']:
    if states['patched'] and CORE <= seen['patched']:
        print('already patched for this timebase'); sys.exit(0)
    print('CoreAudio\'s host-clock sites not found in the stock form or in this timebase\'s form: unknown cache '
          '(or patched for another timebase); nothing changed'); sys.exit(1)
if not CORE <= seen['stock']:
    print('CoreAudio\'s converters, its one-second window or its 24e6 / 1/24e6 constants not found: unknown cache; '
          'nothing changed'); sys.exit(1)

touched = set()
for va, old, new, what in edits:
    p, o = where(va)
    ob = struct.pack('<I', old) if isinstance(old, int) else old
    nb = struct.pack('<I', new) if isinstance(new, int) else new
    if rd(va, len(ob)) != ob:
        sys.exit(f'audio-timebase: {what} at {va:#x} changed under us; nothing written')
    print(f'  {what:34} {va:#x} {p.split("/")[-1]}+{o:#x}: {ob.hex()} -> {nb.hex()}' + (' (dry run)' if DRY else ''))
    touched.add(p)
if DRY:
    print(f'dry run: {len(edits)} edits, nothing written'); sys.exit(0)
for p in sorted(touched):
    with open(p, 'r+b') as f:
        for va, old, new, what in edits:
            q, o = where(va)
            if q == p:
                f.seek(o); f.write(struct.pack('<I', new) if isinstance(new, int) else new)
print(f'AUDIO-TIMEBASE-DONE ({len(edits)} edits in {len(touched)} files)')
