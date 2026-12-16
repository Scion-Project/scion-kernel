#!/usr/bin/env python3
"""Check the Android APFS task core's census against the manifest mkapfs.py used.

usage: compare-census.py MANIFEST CENSUS SOURCE-DIR

MANIFEST is what mkapfs.py was given (mode in octal with the type bits, uid, gid,
path relative to the volume root, [link target]); it only overrides, so every
other entry is checked against SOURCE-DIR's own stat. CENSUS is what
apfs_tasks_census wrote (path, d_type, mode in octal, uid, gid, size, [target]),
paths absolute.
"""
import os
import stat
import sys


def parse_manifest(path):
    out = {}
    with open(path) as f:
        for line in f:
            line = line.rstrip('\n')
            if not line:
                continue
            parts = line.split('\t')
            if len(parts) < 4:
                raise SystemExit(f'bad manifest line: {line!r}')
            mode = int(parts[0], 8)
            uid, gid = int(parts[1]), int(parts[2])
            rel = parts[3]
            target = parts[4] if len(parts) > 4 else None
            out[rel] = (mode, uid, gid, target)
    return out


def main():
    manifest, census_path, src = sys.argv[1:4]
    overrides = parse_manifest(manifest)

    census = {}
    with open(census_path) as f:
        for line in f:
            line = line.rstrip('\n')
            if not line:
                continue
            parts = line.split('\t')
            if len(parts) < 6:
                raise SystemExit(f'bad census line: {line!r}')
            census[parts[0]] = parts[1:]

    # every source entry is in the census
    missing = []
    for root, dirs, files in os.walk(src):
        for name in dirs + files:
            full = os.path.join(root, name)
            rel = os.path.relpath(full, src)
            if ('/' + rel) not in census:
                missing.append(rel)
    if missing:
        raise SystemExit('census is missing: ' + ', '.join(sorted(missing)[:8]))

    # every manifest override holds in the census
    for rel, (mode, uid, gid, target) in sorted(overrides.items()):
        entry = census.get('/' + rel)
        if entry is None:
            raise SystemExit(f'census lacks {rel}')
        d_type, c_mode, c_uid, c_gid, size = entry[0], entry[1], entry[2], entry[3], entry[4]
        c_target = entry[5] if len(entry) > 5 else None
        if int(c_mode, 8) != mode:
            raise SystemExit(f'{rel}: census mode {c_mode}, manifest {mode:o}')
        if int(c_uid) != uid or int(c_gid) != gid:
            raise SystemExit(f'{rel}: census owner {c_uid}:{c_gid}, manifest {uid}:{gid}')
        if target is not None and c_target != target:
            raise SystemExit(f'{rel}: census target {c_target!r}, manifest {target!r}')
        # the type the manifest's mode bits carry is the type the census reports
        fmt = mode & stat.S_IFMT
        want_dt = {stat.S_IFDIR: 4, stat.S_IFREG: 8, stat.S_IFLNK: 10}.get(fmt)
        if want_dt is not None and int(d_type) != want_dt:
            raise SystemExit(f'{rel}: census d_type {d_type}, manifest type {fmt:o}')

    # the sizes agree with the source tree (census sizes are the uncompressed sizes)
    for root, dirs, files in os.walk(src):
        for name in files:
            full = os.path.join(root, name)
            rel = os.path.relpath(full, src)
            entry = census.get('/' + rel)
            if entry is None:
                raise SystemExit(f'census lacks {rel}')
            if int(entry[4]) != os.path.getsize(full):
                raise SystemExit(f'{rel}: census size {entry[4]}, source {os.path.getsize(full)}')

    print(f'compare-census: {len(census)} census entries, all checks passed')


if __name__ == '__main__':
    main()
