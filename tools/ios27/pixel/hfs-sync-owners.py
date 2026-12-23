#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""hfs-sync-owners.py ROOT.img OS_MNT SYS_MNT APP_MNT : the owners and modes of a root that an ordinary user made (build-root.sh), written
straight into the image's HFS+ catalogue. The image must be detached and cleanly unmounted. The three mounts are Apple's images with owners
on; OS_SHADOW=DIR, the OS image mounted without owners, lists what an ordinary user may not read there. BASE_IMG=IMG is the image this one
was cloned from: what iOS made there, and everything under /private/var, keeps its owner. What is in none of them is ours: root:wheel with
its own mode, except the table EXPLICIT below. Hard links are followed to their one file. Idempotent."""
import os, struct, sys, unicodedata

BS_OFF = 1024

class HFSVol:
    def __init__(self, img_path, write=True):
        self.f = open(img_path, 'r+b' if write else 'rb')
        self.f.seek(BS_OFF)
        h = self.f.read(512)
        if h[:2] not in (b'H+', b'HX'):
            raise RuntimeError(f'not an HFS+ volume: {img_path}')
        attrs = struct.unpack_from('>I', h, 4)[0]
        if write and not (attrs & (1 << 8)):
            raise RuntimeError('volume not cleanly unmounted; run fsck_hfs first')
        self.bs = struct.unpack_from('>I', h, 40)[0]
        self.ext = self._load_fork_extents(h, 272, 4, h[192:272])
        tot = struct.unpack_from('>I', h[272:352], 12)[0]
        got = sum(c for _, c in self.ext)
        if got != tot:
            raise RuntimeError(f'catalog extent mismatch: got {got} vs tot {tot}')
        hdr = self._read_raw(self.ext, 0, 512)
        self.nsize = struct.unpack_from('>H', hdr, 14 + 18)[0]
        self.first_leaf = struct.unpack_from('>I', hdr, 14 + 10)[0]

    def _ext_off(self, ext_list, pos):
        for s, c in ext_list:
            n = c * self.bs
            if pos < n:
                return s * self.bs + pos
            pos -= n
        raise RuntimeError(f'offset {pos} past fork end')

    def _read_raw(self, ext_list, off, size):
        self.f.seek(self._ext_off(ext_list, off))
        return self.f.read(size)

    def _load_fork_extents(self, h, fork_off, file_id, ext_fork_bytes):
        fork = h[fork_off:fork_off + 80]
        tot = struct.unpack_from('>I', fork, 12)[0]
        ext = [(s, c) for s, c in (struct.unpack_from('>II', fork, 16 + 8 * i) for i in range(8)) if c]
        if sum(c for _, c in ext) == tot:
            return ext
        # Read Extents Overflow B-tree for overflow extents of file_id
        ef_tot = struct.unpack_from('>I', ext_fork_bytes, 12)[0]
        ef_ext = [(s, c) for s, c in (struct.unpack_from('>II', ext_fork_bytes, 16 + 8 * i) for i in range(8)) if c]
        if sum(c for _, c in ef_ext) != ef_tot:
            raise RuntimeError('extents overflow file itself exceeds 8 extents')
        ehdr = self._read_raw(ef_ext, 0, 512)
        ensize = struct.unpack_from('>H', ehdr, 14 + 18)[0]
        n = struct.unpack_from('>I', ehdr, 14 + 10)[0]
        extra = []
        while n:
            d = self._read_raw(ef_ext, n * ensize, ensize)
            if d[8] == 0xFF:
                nrec = struct.unpack_from('>H', d, 10)[0]
                for i in range(nrec):
                    ro = struct.unpack_from('>H', d, ensize - 2 * (i + 1))[0]
                    klen, ftype, _pad, fid, sblk = struct.unpack_from('>HBBII', d, ro)
                    if ftype == 0 and fid == file_id:
                        rec = ro + 2 + klen
                        pairs = [struct.unpack_from('>II', d, rec + 8 * j) for j in range(8)]
                        extra.append((sblk, [(s, c) for s, c in pairs if c]))
            n = struct.unpack_from('>I', d, 0)[0]
        for _, pairs in sorted(extra):
            ext.extend(pairs)
        return ext

    def walk_catalog(self):
        """Yield (parent_id, name, rec_type, cnid, rec_abs_off, ft, fc, ino_num, cur_uid, cur_gid, cur_mode)."""
        n = self.first_leaf
        ns = self.nsize
        while n:
            base = self._ext_off(self.ext, n * ns)
            self.f.seek(base)
            d = self.f.read(ns)
            if d[8] == 0xFF:
                nrec = struct.unpack_from('>H', d, 10)[0]
                for i in range(nrec):
                    ro = struct.unpack_from('>H', d, ns - 2 * (i + 1))[0]
                    klen, parent, nlen = struct.unpack_from('>HIH', d, ro)
                    name = d[ro + 8:ro + 8 + 2 * nlen].decode('utf-16-be', 'replace')
                    rec = ro + 2 + klen
                    typ = struct.unpack_from('>h', d, rec)[0]
                    if typ in (1, 2):
                        cnid = struct.unpack_from('>I', d, rec + 8)[0]
                        uid, gid, af, of, mode = struct.unpack_from('>IIBBH', d, rec + 32)
                        if typ == 2:
                            ino_num = struct.unpack_from('>I', d, rec + 44)[0]
                            ft, fc = struct.unpack_from('>4s4s', d, rec + 48)
                        else:
                            ino_num = 0
                            ft, fc = b'', b''
                        yield (parent, name, typ, cnid, base + rec, ft, fc, ino_num, uid, gid, mode)
            n = struct.unpack_from('>I', d, 0)[0]

    def write_bsd(self, rec_abs_off, uid, gid, perm_bits):
        self.f.seek(rec_abs_off + 32)
        cur_uid, cur_gid, af, of, cur_mode = struct.unpack('>IIBBH', self.f.read(12))
        new_mode = (cur_mode & 0o170000) | (perm_bits & 0o7777)
        if cur_uid != uid or cur_gid != gid or cur_mode != new_mode:
            self.f.seek(rec_abs_off + 32)
            self.f.write(struct.pack('>IIBBH', uid, gid, af, of, new_mode))
            return True
        return False


def scan_tree(root_dir, prefix='', force_uid=None, force_gid=None, out=None, shadow=None):
    if out is None:
        out = {}
    root_dir = os.path.abspath(root_dir)
    stack = [(root_dir, prefix.strip('/'))]
    while stack:
        cur, rel_base = stack.pop()
        try:
            it = os.scandir(cur)
        except OSError:
            # unreadable on the owners-on mount: list it from the no-owners clone, owners inherited from this directory
            if shadow and force_uid is None:
                try:
                    pst = os.lstat(cur)
                    alt = os.path.join(shadow, rel_base) if rel_base else shadow
                    n0 = len(out)
                    scan_tree(alt, rel_base, pst.st_uid, pst.st_gid, out)
                    print(f'shadow: {rel_base}: {len(out) - n0} entries as {pst.st_uid}:{pst.st_gid}')
                except OSError:
                    pass
            continue
        with it:
            for ent in it:
                rel = f'{rel_base}/{ent.name}' if rel_base else ent.name
                try:
                    st = ent.stat(follow_symlinks=False)
                except OSError:
                    continue
                uid = st.st_uid if force_uid is None else force_uid
                gid = st.st_gid if force_gid is None else force_gid
                nfd_rel = unicodedata.normalize('NFD', rel)
                out[nfd_rel] = (uid, gid, st.st_mode & 0o7777)
                if ent.is_dir(follow_symlinks=False):
                    stack.append((ent.path, rel))
    return out


# our own files and directories whose owner is not root:wheel, or whose mode matters
EXPLICIT = {
    'private/var/db/diagnostics': (272, 272, 0o751),
    'private/var/db/uuidtext': (272, 272, 0o755),
    'private/var/db/diagnostics/timesync': (272, 272, 0o755),
    'private/var/db/diagnostics/.migrated': (272, 272, 0o644),
    'private/var/db/uuidtext/.migrated': (272, 272, 0o644),
    'private/var/db/diagnostics/timesync/.migrated': (272, 272, 0o644),
    'private/var/keybags': (0, 0, 0o700),
    'private/var/keybags/systembag.kb': (0, 0, 0o600),
    'private/var/db/gpsd': (267, 267, 0o755),
    'private/var/db/gpsd/Library': (267, 267, 0o755),
    'private/var/db/gpsd/Library/Preferences': (267, 267, 0o755),
    'private/var/db/gpsd/Library/Preferences/com.apple.coregps.plist': (267, 267, 0o600),
    'private/var/preferences': (0, 0, 0o755),
    'private/var/preferences/com.apple.coregps.plist': (0, 0, 0o644),
    'private/var/mobile': (501, 501, 0o755),
    'private/var/mobile/Library': (501, 501, 0o755),
    'private/var/mobile/Library/Preferences': (501, 501, 0o755),
    'private/var/mobile/Media': (501, 501, 0o755),
    'private/var/mobile/Media/iTunes_Control': (501, 501, 0o755),
    'private/var/mobile/Media/iTunes_Control/iTunes': (501, 501, 0o755),
    'private/var/mobile/Media/iTunes_Control/Music': (501, 501, 0o755),
    'private/var/mobile/Documents': (501, 501, 0o755),
    'private/var/local': (0, 0, 0o755),
    'private/var/local/oslog': (0, 0, 0o777),
    'private/var/local/mtl2.log': (0, 0, 0o666),
    'private/var/local/mtl2-native-refused': (501, 501, 0o777),
    'private/var/local/m2v-cache': (0, 0, 0o777),
    'private/var/local/m2v-cache/u501': (501, 501, 0o700),
    'private/var/local/m2v-cache/u501/mali-metal': (501, 501, 0o755),
    'private/var/tmp': (0, 0, 0o1777),
}


def named_records(vol):
    """[(path, record's place, uid, gid, mode)] of every file and directory; '' is the root, a hard link gives its one file's record."""
    dirs, records, inodes, private_data = {}, [], {}, None
    for parent, name, typ, cnid, off, ft, fc, ino_num, uid, gid, mode in vol.walk_catalog():
        if parent == 2 and name == '\x00\x00\x00\x00HFS+ Private Data':
            private_data = cnid
            continue
        if parent == 2 and name in ('.journal', '.journal_info_block', '.HFS+ Private Directory Data\r'):
            continue
        if private_data is not None and parent == private_data:
            inodes[name] = (off, uid, gid, mode)
            continue
        if typ == 1:
            dirs[cnid] = (parent, name)
        link = typ == 2 and ft == b'hlnk' and fc == b'hfs+'
        records.append((parent, name, cnid, f'iNode{ino_num}' if link else None, (off, uid, gid, mode)))

    path_cache = {2: ''}
    def dir_path(cnid):
        chain = []
        while cnid not in path_cache:
            if cnid not in dirs:
                return None
            chain.append(cnid)
            cnid = dirs[cnid][0]
        base = path_cache[cnid]
        for c in reversed(chain):
            base = f'{base}/{dirs[c][1]}' if base else dirs[c][1]
            path_cache[c] = base
        return base

    out = []
    for parent, name, cnid, inode, rec in records:
        if cnid == 2:
            out.append(('', *rec))
            continue
        pdir, rec = dir_path(parent), inodes.get(inode) if inode else rec
        if pdir is None or rec is None:
            continue
        out.append((unicodedata.normalize('NFD', f'{pdir}/{name}' if pdir else name), *rec))
    return out


def owner(rel, mode, meta, lived):
    """(priority, uid, gid, mode) for a path: a file with several names gets what the name of the highest priority asks for. `lived` is
    for a root that has run (BASE_IMG=...): it holds files the system made, with owners nothing else knows: mobile's, logd's, securityd's."""
    if rel in EXPLICIT:
        return (3, *EXPLICIT[rel])
    if rel in lived and (rel not in meta or rel.startswith('private/var/')):
        return (2, *lived[rel], mode)
    if rel.startswith(('private/var/mobile/Library/Preferences/', 'private/var/local/m2v-cache/u501/', 'jb/var/mobile/')):
        return 2, 501, 501, mode
    if rel.startswith('Applications/Sileo.app/'):
        return 2, 0, 0, 0o4755 if rel == 'Applications/Sileo.app/giveMeRoot' else mode & ~0o022
    if rel in meta:
        return (1, *meta[rel])
    if rel.startswith(('System/Library/Caches/com.apple.dyld/', 'private/preboot/Cryptexes/OS/System/Library/Caches/com.apple.dyld/')):
        return 1, 0, 0, 0o644     # the shared cache files we rewrote
    return 0, 0, 0, mode          # ours


def main():
    if len(sys.argv) < 5:
        print('usage: hfs-sync-owners.py ROOT.img OS_MNT SYS_MNT APP_MNT [JB_VAR_JB]', file=sys.stderr)
        sys.exit(2)
    img, os_mnt, sys_mnt, app_mnt = sys.argv[1:5]
    jb_src = sys.argv[5] if len(sys.argv) > 5 else None

    print('Scanning source mounts...')
    meta = {}
    scan_tree(os_mnt, '', None, None, meta, shadow=os.environ.get('OS_SHADOW'))
    # System apps copied from staged_system_apps to /Applications are owned by 0:0
    staged_apps = os.path.join(os_mnt, 'private/var/staged_system_apps')
    if os.path.isdir(staged_apps):
        for name in os.listdir(staged_apps):
            if name.endswith('.app'):
                p = os.path.join(staged_apps, name)
                st = os.lstat(p)
                meta[unicodedata.normalize('NFD', f'Applications/{name}')] = (0, 0, st.st_mode & 0o7777)
                scan_tree(p, f'Applications/{name}', 0, 0, meta)
    # SystemOS and AppOS cryptexes + root hardlinks
    scan_tree(sys_mnt, 'private/preboot/Cryptexes/OS', None, None, meta)
    scan_tree(sys_mnt, '', None, None, meta)
    scan_tree(app_mnt, 'private/preboot/Cryptexes/App', None, None, meta)
    scan_tree(app_mnt, '', None, None, meta)
    if jb_src and os.path.isdir(jb_src):
        st = os.lstat(jb_src)
        meta['jb'] = (0, 0, st.st_mode & 0o7777)
        scan_tree(jb_src, 'jb', 0, 0, meta)
        meta['jb/var/mobile'] = (501, 501, 0o755)
    print(f'Loaded {len(meta)} source path records')

    base = os.environ.get('BASE_IMG')
    lived = {rel: (uid, gid) for rel, _off, uid, gid, _mode in named_records(HFSVol(base, write=False))} if base else {}

    vol = HFSVol(img, write=True)
    pending = {}  # target_rec_off -> (priority, uid, gid, perm_bits)
    for nfd_rel, target_off, _uid, _gid, target_mode in named_records(vol):
        if not nfd_rel:
            pending[target_off] = (3, 0, 0, 0o755)
            continue
        prio, uid, gid, perm = owner(nfd_rel, target_mode & 0o7777, meta, lived)
        prev = pending.get(target_off)
        if prev is None or prio > prev[0]:
            pending[target_off] = (prio, uid, gid, perm)

    changed = 0
    for target_off, (_prio, uid, gid, perm) in pending.items():
        if vol.write_bsd(target_off, uid, gid, perm):
            changed += 1
    vol.f.flush()
    vol.f.close()
    print(f'Synced {len(pending)} catalog/inode records ({changed} updated, {len(lived)} owners known from the base)')

if __name__ == '__main__':
    main()
