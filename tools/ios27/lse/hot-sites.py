#!/usr/bin/env python3
"""hot-sites.py ROOT LOG... - which Mach-O files outside the shared cache the M3's LSE traps come from, from the phone's
console logs ("STARLTE LSE hot: PC:COUNT@PID ...", printed every 10 s by the STARLTE kernel, bsd/dev/starlte_smp.c).

A PC below the shared region (0x180000000) belongs to a file outside the cache, loaded at an ASLR slide the log does not
print. For the PCs of one process in one boot, the slide is found by matching: a candidate (file, slide) must be a
multiple of 16 KiB and put the PC on an LSE word of that file; the candidate that explains the most of the process's PCs
wins (two PCs or more, or a single PC that only one file can explain); the PCs it explains are taken out and the search
repeats. Output, hottest first: "RELPATH VMADDR TRAPS" (the file's own link-time address), the format of
macho-lse.py --hot, and a summary of the PCs that stayed unexplained (cache PCs, unslid with the boot's slide, are listed
separately: the cache is the pipeline's business).

  hot-sites.py ROOT LOG... [--out HOT.txt]        ROOT = the mounted root the phone runs (read-only is enough)
The output names offsets inside vendor binaries: keep it out of public repositories.
"""
import argparse, collections, importlib.util, os, re, sys
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
_s = importlib.util.spec_from_file_location('macho_lse', os.path.join(HERE, 'macho-lse.py'))
ML = importlib.util.module_from_spec(_s)
_s.loader.exec_module(ML)

SHARED = 0x180000000
PAGE = 0x4000


def site_index(root):
    """{page offset: [(rel, addr)]}, {rel: set(addr)} of every LSE word (kept data words too: they still trap)"""
    by_off, sets = collections.defaultdict(list), {}
    for p, rel in ML.walk(root):
        try:
            data = np.memmap(p, dtype=np.uint8, mode='r')
            for base in ML.slices(data):
                sl = ML.Slice(data, base)
                s = set()
                for addr, size, _ in sl.code:
                    w = sl.words(addr, size, False)
                    s.update(addr + 4 * int(i) for i in np.flatnonzero(ML.lse_mask(w)))
                if s:
                    key = rel if base == 0 else f'{rel}@{base}'
                    sets[key] = sets.get(key, set()) | s
                    for a in s:
                        by_off[a % PAGE].append((key, a))
        except Exception as e:
            print('ERR', rel, e, file=sys.stderr)
    return by_off, sets


def boots(paths):
    """yield (log, boot number, slide or None, [(pc, count, pid)]) per boot (a log may hold several boots, '=== ' headers)"""
    for path in paths:
        nb, slide, hits = 0, None, []
        for line in open(path, errors='replace'):
            if line.startswith('=== '):
                if hits:
                    yield path, nb, slide, hits
                nb, slide, hits = nb + 1, None, []
                continue
            if slide is None:
                m = re.search(r' slide (0x[0-9a-f]+) mh ', line)
                if m:
                    slide = int(m.group(1), 16)
            if 'STARLTE LSE hot:' in line:
                for m in re.finditer(r'([0-9a-f]{6,}):(\d+)@(-?\d+)', line.split('hot:', 1)[1]):
                    hits.append((int(m.group(1), 16), int(m.group(2)), int(m.group(3))))
        if hits:
            yield path, nb, slide, hits


def explain(pcs, by_off, sets):
    """pcs: {pc: traps} of one process in one boot -> ({(rel, addr): traps}, {pc: traps} unexplained)"""
    left = dict(pcs)
    out = {}
    while left:
        pc0 = max(left, key=left.get)
        best = None
        for key, a in by_off.get(pc0 % PAGE, ()):
            slide = pc0 - a
            if slide % PAGE:
                continue
            hit = [pc for pc in left if (pc - slide) in sets[key]]
            if best is None or len(hit) > len(best[2]):
                best, nbest = (key, slide, hit), 1
            elif len(hit) == len(best[2]):
                nbest += 1
        if best is None or (len(best[2]) < 2 and nbest > 1):
            break                                   # nothing, or one PC that several files could explain
        key, slide, hit = best
        for pc in hit:
            out[(key, pc - slide)] = out.get((key, pc - slide), 0) + left.pop(pc)
    return out, left


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('root')
    ap.add_argument('logs', nargs='+')
    ap.add_argument('--out')
    a = ap.parse_args()
    by_off, sets = site_index(a.root)
    tot, unexpl, cache, alltraps = collections.Counter(), collections.Counter(), collections.Counter(), 0
    for path, nb, slide, hits in boots(a.logs):
        per = collections.defaultdict(collections.Counter)
        for pc, n, pid in hits:
            alltraps += n
            if pc >= SHARED:
                cache[(pc - slide) if slide is not None else pc] += n
            else:
                per[pid][pc] += n
        for pid, pcs in per.items():
            got, left = explain(pcs, by_off, sets)
            tot.update(got)
            unexpl.update({(path, nb, pid, pc): n for pc, n in left.items()})
    lines = [f'{key} {addr:#x} {n}' for (key, addr), n in tot.most_common()]
    if a.out:
        open(a.out, 'w').write('\n'.join(lines) + '\n')
    s_files = collections.Counter()
    for (key, _), n in tot.items():
        s_files[key] += n
    print(f'{alltraps} traps listed; outside the cache, explained {sum(tot.values())} at {len(tot)} sites in {len(s_files)} files, '
          f'unexplained {sum(unexpl.values())}; cache {sum(cache.values())} at {len(cache)} sites')
    for key, n in s_files.most_common(15):
        print(f'  {n:9} {key}')
    for (va, n) in cache.most_common(5):
        print(f'  cache (unslid) {va:#x} {n}')
    for (path, nb, pid, pc), n in unexpl.most_common(5):
        print(f'  unexplained {os.path.basename(path)} boot {nb} pid {pid} {pc:#x} {n}')


if __name__ == '__main__':
    main()
