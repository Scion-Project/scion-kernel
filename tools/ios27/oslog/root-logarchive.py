#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
# root-logarchive.py ROOT OUT.logarchive : the unified log a root wrote for itself (logd on: the Pixel 10's root), as an archive that a
# Mac's `log show --archive OUT.logarchive` reads. ROOT is the image, attached with -owners off -readonly after the run (the files are
# private to root otherwise). The tracev3, uuidtext and timesync files are copied as they are; `log show` also wants an Info.plist,
# which `log collect` would write on the phone: its boot and start time are read from the newest timesync file (a 48-byte header:
# "\xb0\xbb", header size, a word, the boot's UUID, timebase numerator and denominator, wall clock in ns, time zone, daylight saving).
import glob, os, plistlib, shutil, struct, sys, uuid

DAY = 86400 * 10**9

def boot(b):
    sig, size, _, u, _, _, wall, _, _ = struct.unpack_from('<HHI16sIIqII', b)
    if sig != 0xbbb0 or size < 48:
        raise ValueError('not a timesync file')
    return str(uuid.UUID(bytes=u)).upper(), wall

def info(u, wall):
    ref = lambda ticks, ns: {'ContinuousTime': ticks, 'UUID': u, 'WallTime': ns}
    part = lambda: {'OldestTimeRef': ref(0, wall)}
    d = {'OSArchiveVersion': 5, 'OSLoggingSupportVersion': '1', 'ArchiveIdentifier': str(uuid.uuid4()).upper(),
         'SourceIdentifier': str(uuid.uuid4()).upper(), 'EndTimeRef': ref(9 * 10**12, wall + DAY)}
    for k in ('Live', 'Persist', 'HighVolume', 'Signpost', 'Special'):
        d[k + 'Metadata'] = part()
    d['SpecialMetadata']['TTL'] = {str(n): ref(0, wall) for n in (1, 3, 7, 14, 30)}
    return d

def main(root, out):
    db = root + '/private/var/db/'
    shutil.copytree(db + 'diagnostics', out); shutil.copytree(db + 'uuidtext', out, dirs_exist_ok=True)
    sync = sorted(glob.glob(out + '/timesync/*.timesync'))
    if not sync:
        sys.exit('root-logarchive: no timesync file in %sdiagnostics: this root wrote no log' % db)
    plistlib.dump(info(*boot(open(sync[-1], 'rb').read(48))), open(out + '/Info.plist', 'wb'))
    print('log show --archive %s --info --debug' % out)

if __name__ == '__main__':
    if len(sys.argv) != 3 or os.path.exists(sys.argv[2]):
        sys.exit('usage: root-logarchive.py ROOT OUT.logarchive (OUT must not be there)')
    main(*sys.argv[1:])
