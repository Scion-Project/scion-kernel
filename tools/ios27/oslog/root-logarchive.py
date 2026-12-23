#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
# root-logarchive.py ROOT OUT.logarchive : the unified log a root wrote for itself (logd on: the Pixel 10's root), as an archive that a
# Mac's `log show --archive OUT.logarchive` reads. ROOT is a clone of the image after the run, mounted with -owners off (the files
# are private to root otherwise) and writable (a read-only attach fails while the volume's journal waits for its replay).
# The tracev3, uuidtext and timesync files are copied as they are; `log show` also wants an Info.plist, which `log collect` would
# write on the phone: the newest boot's UUID and start time are read from the newest timesync file. That file is a row of records
# with their size at byte 2: a boot ("\xb0\xbb", size, a word, UUID, timebase numerator and denominator, wall clock in ns, time zone,
# daylight saving), then its clock settings ("Ts"), then perhaps the next boot.
import glob, os, plistlib, shutil, struct, sys, uuid

DAY = 86400 * 10**9

def boot(b):
    last, o = None, 0
    while o + 4 <= len(b):
        sig, size = struct.unpack_from('<HH', b, o)
        if sig == 0xbbb0 and 48 <= size <= len(b) - o:
            u, _, _, wall = struct.unpack_from('<16sIIq', b, o + 8)
            last = str(uuid.UUID(bytes=u)).upper(), wall
        elif b[o:o + 2] != b'Ts' or not size:
            raise ValueError('not a timesync file')
        o += size
    if not last:
        raise ValueError('not a timesync file')
    return last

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
    plistlib.dump(info(*boot(open(sync[-1], 'rb').read())), open(out + '/Info.plist', 'wb'))
    print('log show --archive %s --info --debug' % out)

if __name__ == '__main__':
    if len(sys.argv) != 3 or os.path.exists(sys.argv[2]):
        sys.exit('usage: root-logarchive.py ROOT OUT.logarchive (OUT must not be there)')
    main(*sys.argv[1:])
