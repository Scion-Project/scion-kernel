#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
# cache-words-step-test.py : steps.d/48-cache-words.sh and speed/samecode.py on two made-up shared caches (no Apple files)
import os, plistlib, struct, subprocess, sys, tempfile
H = os.path.dirname(os.path.abspath(__file__)); T = tempfile.TemporaryDirectory(); t = T.name
ADRP, BL, NOP = 0x90000000, 0x94000000, 0xd503201f
def code(k, call):       # 60 instructions: a page address and a call that differ between the two, the rest the same
    return [0xd2800000 | (i << 5) | k for i in range(30)] + [call] + [ADRP | (call & 0xff) << 5] + [0x8b000000 | (i << 16) | k for i in range(28)]
def cache(d, base, words):
    os.makedirs(d, exist_ok=True)
    head = bytearray(0x4000); head[:8] = b'dyld_v1 '; struct.pack_into('<II', head, 0x10, 0x100, 1)
    struct.pack_into('<QQQII', head, 0x100, base, 0x4000, 0x4000, 5, 5)
    open(d + '/dyld_shared_cache_arm64e', 'wb').write(bytes(head) + struct.pack('<%dI' % len(words), *words).ljust(0x4000, b'\0'))
def run(*a, **e): return subprocess.run(a, capture_output=True, text=True, env={**os.environ, 'PY': sys.executable, **e})
def ok(c, what):
    print(('ok   ' if c else 'FAIL ') + what)
    if not c: sys.exit(1)
R = t + '/root'; C = R + '/System/Library/Caches/com.apple.dyld'
old = [NOP] * 40 + code(1, BL | 5) + [NOP] * 40; new = [NOP] * 90 + code(1, BL | 9) + code(2, BL | 9) + [NOP] * 40
cache(t + '/old', 0x180000000, old); cache(C, 0x190000000, new)
same = lambda a: run(sys.executable, '-I', H + '/../speed/samecode.py', t + '/old', C, a)
r = same(hex(0x180000000 + 4 * 70)); va = 0x190000000 + 4 * 120
ok(r.returncode == 0 and '%#x (94000009)' % va in r.stdout, 'samecode: the call found in the other cache, once')
cache(C, 0x190000000, new + code(1, BL | 7) + [NOP] * 40); ok(same(hex(0x180000000 + 4 * 70)).returncode == 1, 'samecode: found twice is an error')
cache(C, 0x190000000, [NOP] * 200); ok(same(hex(0x180000000 + 4 * 70)).returncode == 1, 'samecode: not there is an error')
cache(C, 0x190000000, new)
os.makedirs(R + '/System/Library/CoreServices'); plistlib.dump({'ProductBuildVersion': '99Z9'}, open(R + '/System/Library/CoreServices/SystemVersion.plist', 'wb'))
step = lambda **e: run('bash', H + '/steps.d/48-cache-words.sh', R, **{'DEVICE': 'frankel', **e})
word = lambda a: struct.unpack('<I', open(C + '/dyld_shared_cache_arm64e', 'rb').read()[0x4000 + a - 0x190000000:][:4])[0]
L = t + '/list'; open(L, 'w').write('# a note\n%#x 94000009 1400000e the call\n%#x d503201f d65f03c0 the first\n' % (va, 0x190000000))
ok(step().returncode == 1, 'no list for this iOS: the step stops')
ok(step(DEVICE='starlte', CACHE_WORDS=L).returncode == 0 and word(va) == BL | 9, 'the S9: nothing changed')
ok(step(CACHE_WORDS=L).returncode == 0 and (word(va), word(0x190000000)) == (0x1400000e, 0xd65f03c0), 'both words written')
ok(step(CACHE_WORDS=L).returncode == 0 and word(va) == 0x1400000e, 'again: the same')
cache(C, 0x190000000, new); open(L, 'a').write('%#x 12345678 1400000e another cache\n' % (0x190000004))
ok(step(CACHE_WORDS=L).returncode == 1 and word(va) == BL | 9, 'one word is not the expected one: nothing is written')
cache(C, 0x190000000, new); open(L, 'w').write('%#x 94000009 1400000e cpu: the call\n%#x d503201f d65f03c0 the first\n' % (va, 0x190000000))
ok(step(CACHE_WORDS=L).returncode == 0 and word(va) == 0x1400000e, 'a cpu: word is written while the CPU draws')
ok(step(CACHE_WORDS=L, ENABLE_PVR_METAL='1').returncode == 0 and (word(va), word(0x190000000)) == (BL | 9, 0xd65f03c0), 'with the GPU it is put back, the other stays')
ok(step(CACHE_WORDS=L, CA_SOFTWARE='0').returncode == 0 and word(va) == BL | 9, 'again, by the other switch: the same')
ok(step(CACHE_WORDS=L, ENABLE_PVR_METAL='1', CA_SOFTWARE='1').returncode == 0 and word(va) == 0x1400000e, 'CA_SOFTWARE=1 beats ENABLE_PVR_METAL')
print('cache-words-step-test: all passed')
