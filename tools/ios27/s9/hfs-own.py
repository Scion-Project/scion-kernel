#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""hfs-own.py: read and set the owner, group and mode of files on the iOS 27 root image (an HFS Plus / HFSX volume, the
whole file), offline, without root and without mounting it.

    hfs-own.py IMG --get PATH...                    print uid gid mode for each PATH (paths on the volume, from /)
    hfs-own.py IMG --set UID:GID:MODE PATH...       set them (MODE in octal, the permission bits only; the file type
                                                    bits are kept)
    hfs-own.py IMG --check-root PATH...             exit 1 unless every PATH is uid 0, gid 0 and not group- or
                                                    world-writable (what launchd and a root daemon need)

Why: a root built without sudo (mkroot.sh, an `hdiutil attach -owners off` mount on the Mac) writes every new file with
the builder's uid (501, which is mobile on the phone). A program launchd runs as root must be root's and not writable by
mobile; feature_put only chowns under sudo. This changes the catalog records in place, as TN1150 lays them out:
the HFSPlusBSDInfo of a file or folder record (ownerID, groupID, fileMode at offset 32 of the record). Nothing else is
written; the volume must be cleanly unmounted (checked) and should be fsck'd afterwards.
"""
import os, struct, sys

BS_OFF = 1024


def die(msg):
    print('hfs-own: ' + msg, file=sys.stderr); sys.exit(2)


class Vol:
    def __init__(self, path, write):
        self.f = open(path, 'r+b' if write else 'rb')
        self.f.seek(BS_OFF); h = self.f.read(512)
        if h[:2] not in (b'H+', b'HX'): die('not an HFS Plus volume')
        attrs = struct.unpack_from('>I', h, 4)[0]
        if write and not attrs & (1 << 8): die('the volume was not cleanly unmounted: fsck it first')
        self.bs = struct.unpack_from('>I', h, 40)[0]
        fork = h[272:352]
        self.ext = [struct.unpack_from('>II', fork, 16 + 8 * i) for i in range(8)]
        tot = struct.unpack_from('>I', fork, 12)[0]
        if sum(c for _, c in self.ext) != tot: die('the catalog has overflow extents (not handled)')
        hdr = self.read_node_raw(0, 512)
        self.nsize = struct.unpack_from('>H', hdr, 14 + 18)[0]
        self.first_leaf = struct.unpack_from('>I', hdr, 14 + 10)[0]

    def off(self, pos):  # byte position in the catalog file -> byte position in the image
        for start, cnt in self.ext:
            n = cnt * self.bs
            if pos < n: return start * self.bs + pos
            pos -= n
        die('position past the catalog')

    def read_node_raw(self, num, size):
        self.f.seek(self.off(num * size)); return self.f.read(size)

    def leaves(self):
        n = self.first_leaf
        while n:
            d = self.read_node_raw(n, self.nsize)
            yield n, d
            n = struct.unpack_from('>I', d, 0)[0]

    def scan(self, names):
        """(parentID, name) -> (type, id, abs offset of the record) for records whose name is in names"""
        out = {}
        for n, d in self.leaves():
            if d[8] != 0xFF: continue
            nrec = struct.unpack_from('>H', d, 10)[0]
            for i in range(nrec):
                ro = struct.unpack_from('>H', d, self.nsize - 2 * (i + 1))[0]
                klen, parent, nlen = struct.unpack_from('>HIH', d, ro)
                name = d[ro + 8:ro + 8 + 2 * nlen].decode('utf-16-be', 'replace')
                if name not in names: continue
                rec = ro + 2 + klen
                typ = struct.unpack_from('>h', d, rec)[0]
                if typ not in (1, 2): continue
                cnid = struct.unpack_from('>I', d, rec + 8)[0]
                out[(parent, name)] = (typ, cnid, self.off(n * self.nsize) + rec)
        return out


def resolve(vol, paths):
    names = {c for p in paths for c in p.strip('/').split('/')}
    recs = vol.scan(names)
    res = {}
    for p in paths:
        parent, hit = 2, None
        for c in p.strip('/').split('/'):
            hit = recs.get((parent, c))
            if hit is None: break
            parent = hit[1]
        res[p] = hit
    return res


def main(a):
    if len(a) < 3: die(__doc__.split('\n\n')[1])
    img, op = a[0], a[1]
    if op == '--set':
        uid, gid, mode = a[2].split(':'); uid, gid, mode = int(uid), int(gid), int(mode, 8); paths = a[3:]
    else:
        paths = a[2:]
    vol = Vol(img, op == '--set')
    res = resolve(vol, paths)
    bad = 0
    for p in paths:
        r = res[p]
        if r is None: print(f'MISSING {p}'); bad += 1; continue
        vol.f.seek(r[2] + 32); u, g, _, _, m = struct.unpack('>IIBBH', vol.f.read(12))
        if op == '--set':
            nm = (m & 0o170000) | (mode & 0o7777)
            vol.f.seek(r[2] + 32); vol.f.write(struct.pack('>II', uid, gid))
            vol.f.seek(r[2] + 42); vol.f.write(struct.pack('>H', nm))
            print(f'{p}: {u}:{g} {m & 0o7777:o} -> {uid}:{gid} {nm & 0o7777:o}')
        else:
            ok = u == 0 and g == 0 and not m & 0o022
            if op == '--check-root' and not ok: bad += 1
            print(f'{"" if op == "--get" else ("OK " if ok else "NOT-ROOT ")}{p}: {u}:{g} {m & 0o7777:o}')
    if op == '--set': vol.f.flush(); os.fsync(vol.f.fileno())
    sys.exit(1 if bad else 0)


if __name__ == '__main__':
    main(sys.argv[1:])
