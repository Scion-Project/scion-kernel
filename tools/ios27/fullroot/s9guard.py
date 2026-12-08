#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""s9guard.py: what the iOS 27 install tools may write on a Galaxy S9 in TWRP, decided from the phone's whole partition table.

flash.sh (BOOT, USERDATA) and fastflash-root.py (USERDATA) used to write to /dev/block/by-name/NAME as the link pointed. A
by-name link that points somewhere else (two links swapped, EFS's device under the name USERDATA, a link to a link) would have
sent the write there. Now every write goes to a device resolved and checked here first, and the partitions that hold the
phone's identity, its modem and its way back are hashed before and after.

    s9guard.py ADB resolve NAME         print the block device NAME resolves to, or refuse (exit 1) when:
                                          NAME is not BOOT or USERDATA; it is missing; it does not resolve under /dev/block/;
                                          any other name resolves to the same device; the device's own partition name (the
                                          GPT's, PARTNAME in /sys/class/block/DEV/uevent) is not NAME, or EFS's, RADIO's or
                                          RECOVERY's is not theirs (links swapped); EFS, RADIO or RECOVERY is missing (not
                                          an S9's table); its size is outside BOOT 4..256 MiB, USERDATA 8 GiB..512 GiB
    s9guard.py ADB hashes               "NAME SHA256" for each protected partition the phone has (PROTECTED, below)

ADB is the adb to run, already pinned to one phone (flash.sh's wrapper). tools/ios27/s9/flash-guard-test.py runs both, and
flash.sh and fastflash-root.py with them, against a pretend phone whose links are bent in every way it knows.
"""
import subprocess
import sys

BYNAME = '/dev/block/by-name'
WRITABLE = {'BOOT': (4 << 20, 256 << 20), 'USERDATA': (8 << 30, 512 << 30)}
REQUIRED = ('EFS', 'RADIO', 'RECOVERY')
# Never written by anything of Scion's; hashed around every write. (RPMB is not a partition: it is its own unit, never named.)
PROTECTED = ('EFS', 'SEC_EFS', 'CPEFS', 'RADIO', 'CP_DEBUG', 'RECOVERY', 'PARAM', 'UP_PARAM', 'PERSISTENT', 'STEADY',
             'BOTA0', 'BOTA1', 'DTB', 'DTBO', 'KEYSTORAGE', 'NAD_REFER')


class Refused(Exception):
    pass


def shell(adb, cmd):
    p = subprocess.run([adb, 'shell', cmd], capture_output=True, text=True)
    if p.returncode:
        raise Refused('adb shell failed: %s' % (p.stderr.strip()[:300] or cmd[:80]))
    return p.stdout.replace('\r', '')


def table(adb, partnames=None):
    """{name: resolved device} for every by-name entry; with a dict PARTNAMES, also {name: the kernel's own name for that
    device} (PARTNAME in /sys/class/block/DEV/uevent, read from the GPT entry, not from the link)."""
    out = shell(adb, 'for f in %s/*; do d=$(readlink -f "$f"); printf "%%s|%%s|%%s\\n" "${f##*/}" "$d" '
                '"$(grep -s "^PARTNAME=" "/sys/class/block/${d##*/}/uevent" | cut -d= -f2)"; done' % BYNAME)
    t = {}
    for line in out.splitlines():
        parts = line.split('|')
        if len(parts) != 3 or not parts[0] or parts[0] == '*':
            continue
        if parts[0] in t:
            raise Refused('the name %s is in the table twice' % parts[0])
        t[parts[0]] = parts[1].strip()
        if partnames is not None:
            partnames[parts[0]] = parts[2].strip()
    return t


def resolve(adb, name):
    if name not in WRITABLE:
        raise Refused('%s is not a partition the install tools write (BOOT and USERDATA only)' % name)
    pn = {}
    t = table(adb, pn)
    missing = [n for n in REQUIRED if n not in t]
    if missing:
        raise Refused('no %s in %s: this is not a Galaxy S9 partition table' % (', '.join(missing), BYNAME))
    dev = t.get(name, '')
    if not dev:
        raise Refused('no %s in %s' % (name, BYNAME))
    if not dev.startswith('/dev/block/') or dev.startswith(BYNAME + '/') or ' ' in dev:
        raise Refused('%s resolves to %r, not a block device under /dev/block/' % (name, dev))
    others = sorted(n for n, d in t.items() if d == dev and n != name)
    if others:
        raise Refused('%s resolves to %s, which %s also resolve%s to: the table is not what it seems' % (
            name, dev, ', '.join(others), 's' if len(others) == 1 else ''))
    if pn.get(name) != name:
        raise Refused('%s resolves to %s, whose own partition name (GPT, /sys/class/block) is %r: the link is bent' % (
            name, dev, pn.get(name) or 'unknown'))
    bent = sorted(n for n in REQUIRED if pn.get(n) != n)
    if bent:
        raise Refused('the link%s %s lead%s to a partition of another name: the table is not what it seems' % (
            's' if len(bent) > 1 else '', ', '.join(bent), '' if len(bent) > 1 else 's'))
    size = shell(adb, 'blockdev --getsize64 %s' % dev).strip()
    if not size.isdigit():
        raise Refused('cannot read the size of %s (%s)' % (dev, name))
    lo, hi = WRITABLE[name]
    if not lo <= int(size) <= hi:
        raise Refused('%s (%s) is %s bytes, outside %d..%d: it is probably not %s' % (name, dev, size, lo, hi, name))
    return dev


def hashes(adb):
    t = table(adb)
    names = [n for n in PROTECTED if n in t]
    cmd = '; '.join('printf "%s "; sha256sum %s | cut -c1-64' % (n, t[n]) for n in names)
    out = shell(adb, cmd) if cmd else ''
    got = [line.split() for line in out.splitlines() if line.strip()]
    if [g[0] for g in got] != names or any(len(g) != 2 or len(g[1]) != 64 for g in got):
        raise Refused('could not hash the protected partitions (%s)' % out.strip()[:200])
    return '\n'.join('%s %s' % (n, h) for n, h in got)


def main(argv):
    try:
        if len(argv) == 4 and argv[2] == 'resolve':
            print(resolve(argv[1], argv[3]))
        elif len(argv) == 3 and argv[2] == 'hashes':
            print(hashes(argv[1]))
        else:
            sys.stderr.write(__doc__)
            return 2
        return 0
    except Refused as e:
        sys.stderr.write('s9guard: refused: %s. Nothing was written.\n' % e)
        return 1


if __name__ == '__main__':
    sys.exit(main(sys.argv))
