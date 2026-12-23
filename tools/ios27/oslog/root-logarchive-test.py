#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
# root-logarchive-test.py : root-logarchive.py on a made-up root (no Apple files; that `log show` reads the result was seen on a Mac)
import os, plistlib, struct, subprocess, sys, tempfile, uuid
H = os.path.dirname(os.path.abspath(__file__)); T = tempfile.TemporaryDirectory(); t = T.name
def ok(c, what):
    print(('ok   ' if c else 'FAIL ') + what)
    if not c: sys.exit(1)
def put(p, b):
    os.makedirs(os.path.dirname(p), exist_ok=True); open(p, 'wb').write(b)
run = lambda *a: subprocess.run([sys.executable, '-I', H + '/root-logarchive.py', *a], capture_output=True, text=True).returncode
sync = lambda u, wall, sig=0xbbb0: struct.pack('<HHI16sIIqII', sig, 48, 0, u.bytes, 125, 3, wall, 0, 0)
R = t + '/r'; D = R + '/private/var/db/'; a, b = uuid.uuid4(), uuid.uuid4()
put(D + 'uuidtext/AB/CDEF', b'strings'); put(D + 'diagnostics/Persist/0001.tracev3', b'log')
ok(run(R, t + '/none') != 0, 'a root without a time file is refused')
put(D + 'diagnostics/timesync/0000000000000001.timesync', sync(a, 5)); put(D + 'diagnostics/timesync/0000000000000002.timesync', sync(a, 6) + struct.pack('<HHIQQQ', 0x7354, 32, 0, 1, 7, 0) + sync(b, 77))
ok(run(R, t + '/o') == 0, 'an archive is made'); p = plistlib.load(open(t + '/o/Info.plist', 'rb'))
ok(p['EndTimeRef']['UUID'] == str(b).upper() and p['LiveMetadata']['OldestTimeRef']['WallTime'] == 77, 'its boot is the last one of the newest file')
ok(os.path.exists(t + '/o/AB/CDEF') and os.path.exists(t + '/o/Persist/0001.tracev3'), 'log and strings are in it')
ok(run(R, t + '/o') != 0, 'an archive that is there is not written over')
put(D + 'diagnostics/timesync/0000000000000003.timesync', sync(b, 77, 0x1234)); ok(run(R, t + '/bad') != 0, 'a time file with another signature is refused')
print('root-logarchive-test: all passed')
