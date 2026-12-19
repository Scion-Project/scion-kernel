#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""Rewrite ARMv8.1 LSE atomics to ARMv8.0 LL/SC in a dyld_shared_cache or thin Mach-O binary."""
import argparse
import os
import struct
import sys
import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import lse_stubs as _ls
from lse_stubs import (
    M_CAS, M_CASP, M_ATOM, lse_kind, census_words, stub_words, site_liveness,
    word_with_rn, b, text_sections, text_seg, Cache, Pool, cache_pool,
    THUNK_SP, HOT, thunk_words, Bodies, textdata_idx, rewrite_section, make_sec_reader,
)

DUAL = False


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('mode', choices=['census', 'cache', 'macho', 'verify', 'restore'])
    ap.add_argument('path')
    ap.add_argument('--only', nargs='*', default=[])
    ap.add_argument('--skip', nargs='*', default=['libcorecrypto'])
    ap.add_argument('--dry-run', action='store_true')
    ap.add_argument('--log')
    ap.add_argument('--pool-sym')
    ap.add_argument('--per-image', action='store_true')
    ap.add_argument('--no-thunks', action='store_true', help='self-contained per-site stubs only')
    ap.add_argument('--thunks-hot', action='store_true', help='use shared thunks even for hot images')
    ap.add_argument('--dual', action='store_true', help='A55 native / M3 LL/SC TPIDR_EL0 dispatch')
    ap.add_argument('--no-dual', action='store_true', help='LL/SC on every core (default)')
    a = ap.parse_args()
    log = open(a.log, 'w') if a.log and a.mode in ('cache', 'macho') else None
    global DUAL
    DUAL = bool(a.dual and not a.no_dual)

    if a.mode == 'census':
        c = Cache(a.path, True)
        tot, nimg, ninsn, per = {}, 0, 0, []
        for path, base, lc, ncmds in c.images(a.only, ()):
            ci = {}
            for addr, size, _ in text_sections(lc, ncmds):
                v = c.view(addr, size & ~3)
                if v is None:
                    continue
                w = np.asarray(v).view(np.uint32)
                ninsn += len(w)
                census_words(w, ci)
            for k, v in ci.items():
                tot[k] = tot.get(k, 0) + v
            lse = sum(v for k, v in ci.items() if k in ('lse_cas', 'lse_casp', 'lse_swp') or
                      (k.startswith('lse_ld') and '(' not in k))
            per.append((lse, path))
            nimg += 1
        print(f'{nimg} images, {ninsn} instructions')
        for k in sorted(tot):
            print(f'  {k:32s} {tot[k]:10d}  ({1000.0 * tot[k] / max(ninsn, 1):.3f}/1000)')
        if a.per_image:
            for n, p in sorted(per, reverse=True)[:40]:
                print(f'  {n:8d} {p}')
        return

    if a.mode in ('verify', 'restore'):
        c = Cache(a.path, a.mode == 'verify' or a.dry_run)
        bad = ok = 0
        rd = lambda ad, n: struct.unpack(f'<{n}I', bytes(c.view(ad, 4 * n)))
        def rd1(ad):
            v = c.view(ad, 4)
            return None if v is None else struct.unpack('<I', bytes(v))[0]
        for line in open(a.log):
            if line.startswith('#'):
                continue
            f = line.split()
            if len(f) == 3 and f[2] == 'D':
                continue
            site, word, typ, at = int(f[0], 16), int(f[1], 16), f[2], int(f[3], 16)
            cur = rd(site, 1)[0]
            if a.mode == 'restore':
                if cur == b(at - site):
                    if not a.dry_run:
                        c.view(site, 4)[:] = np.frombuffer(struct.pack('<I', word), dtype=np.uint8)
                    ok += 1
                else:
                    bad += 1
                continue
            good = cur == b(at - site)
            if typ == 'T':
                body = int(f[4], 16)
                good = good and list(rd(at, 4)) == thunk_words(at, body, site)
                bw = stub_words(word, redzone=0, sp_extra=THUNK_SP, ret=True, dual=DUAL)
                good = good and bw is not None and list(rd(body, len(bw))) == bw
            else:
                nz, dead = site_liveness(rd1, site)
                sw = stub_words(word, dual=DUAL, nzcv_dead=nz, dead_regs=dead)
                good = good and sw is not None and list(rd(at, len(sw))) == sw and \
                    rd(at + 4 * len(sw), 1)[0] == b(site + 4 - (at + 4 * len(sw)))
            ok += good
            bad += not good
            if not good and bad < 10:
                print('MISMATCH', line.strip())
        if a.mode == 'restore' and not a.dry_run:
            for mm in c.files.values():
                mm.flush()
        print(f'{a.mode}: {ok} ok, {bad} bad')
        sys.exit(1 if bad else 0)

    if a.mode == 'cache':
        c = Cache(a.path, a.dry_run)
        pool = cache_pool(c, a.skip)
        print(f'pool: {len(pool.regions)} regions, {pool.left()} bytes')

        def write_at(addr, data):
            v = c.view(addr, len(data))
            v[:] = np.frombuffer(data, dtype=np.uint8)
        bodies = None if a.no_thunks else Bodies(pool, dual=DUAL)
        stats, nimg = {}, 0
        imgs = list(c.images(a.only, a.skip))

        def lse_count(lc, ncmds):
            n = 0
            for addr, size, _ in text_sections(lc, ncmds):
                v = c.view(addr, size & ~3)
                if v is None:
                    continue
                w = np.asarray(v).view(np.uint32)
                n += int((((w & M_CAS[0]) == M_CAS[1]) | ((w & M_ATOM[0]) == M_ATOM[1])).sum())
            return n

        def prio(path):
            for k, h in enumerate(HOT):
                if h in path:
                    return k
            return len(HOT)
        order = sorted(imgs, key=lambda x: (prio(x[0]), lse_count(x[2], x[3]) if prio(x[0]) == len(HOT) else 0))
        for path, _, lc, ncmds in order:
            before = dict(stats)
            is_hot = prio(path) < len(HOT)
            use_bodies = bodies if (a.thunks_hot or not is_hot) else None
            for addr, size, _ in text_sections(lc, ncmds):
                v = c.view(addr, size & ~3)
                if v is None:
                    continue
                w = v.view(np.uint32) if not a.dry_run else np.array(v).view(np.uint32)
                rewrite_section(w, addr, pool, write_at, stats, log, a.dry_run, use_bodies,
                                keep=textdata_idx(addr, len(w)), dual=DUAL)
            nimg += 1
            if log:
                miss = stats.get('no_room', 0) - before.get('no_room', 0)
                log.write(f'# {path} no_room {miss}\n')
        if not a.dry_run:
            for mm in c.files.values():
                mm.flush()
        print(f'{nimg} images', stats, f'pool left {pool.left()}')
        if os.environ.get('TEXTDATA_SKIP'):
            print(f'textdata: {stats.get("data_left", 0)} words left alone')
        return

    data = np.memmap(a.path, dtype=np.uint8, mode='r' if a.dry_run else 'r+')
    raw = bytes(data[:65536])
    assert struct.unpack_from('<I', raw)[0] == 0xFEEDFACF
    ncmds, sz = struct.unpack_from('<II', raw, 16)
    lc = raw[32:32 + sz]
    segs = []
    off = symoff = nsyms = stroff = 0
    for _ in range(ncmds):
        cmd, csz = struct.unpack_from('<II', lc, off)
        if cmd == 0x19:
            vmaddr, vmsize, fileoff = struct.unpack_from('<QQQ', lc, off + 24)
            segs.append((vmaddr, vmsize, fileoff))
        if cmd == 0x2:
            symoff, nsyms, stroff = struct.unpack_from('<III', lc, off + 8)
        off += csz

    def foff(addr):
        for va, vs, fo in segs:
            if va <= addr < va + vs:
                return fo + addr - va
        raise ValueError(hex(addr))
    pool_addr = pool_size = None
    if a.pool_sym:
        syms = []
        for i in range(nsyms):
            strx, _, _, _, nval = struct.unpack_from('<IBBHQ', bytes(data[symoff + 16 * i:symoff + 16 * i + 16]))
            name = bytes(data[stroff + strx:stroff + strx + 128]).split(b'\0')[0].decode()
            syms.append((nval, name))
        syms.sort()
        for k, (val, name) in enumerate(syms):
            if name == a.pool_sym:
                pool_addr = val
                pool_size = syms[k + 1][0] - val if k + 1 < len(syms) else 0x1000
        assert pool_addr, 'pool symbol not found'
    else:
        t = text_seg(lc, ncmds)
        assert t, 'no __TEXT'
        _, end, segend = t
        s0 = (end + 63) & ~63
        fo = foff(s0)
        v = np.asarray(data[fo:fo + max(0, segend - s0)])
        nz = np.flatnonzero(v)
        if len(nz):
            s0 = (s0 + int(nz[-1]) + 64) & ~63
        pool_addr, pool_size = s0, max(0, segend - s0)
        print(f'pool {pool_addr:#x} +{pool_size:#x}')
        if pool_size < 256:
            print(a.path, 'no room in __TEXT')
            return
    pool = Pool([[pool_addr, pool_addr + pool_size]])
    bodies = None if a.no_thunks else Bodies(pool, dual=DUAL)

    def write_at(addr, d):
        o = foff(addr)
        data[o:o + len(d)] = np.frombuffer(d, dtype=np.uint8)
    stats = {}
    for addr, size, fo in text_sections(lc, ncmds):
        lo, hi = addr, addr + size
        w = data[fo:fo + (size & ~3)].view(np.uint32) if not a.dry_run else np.array(data[fo:fo + (size & ~3)]).view(np.uint32)
        if lo <= pool_addr < hi:
            k0 = (pool_addr - addr) // 4
            k1 = min(len(w), (pool_addr + pool_size - addr) // 4)
            rewrite_section(w[:k0], addr, pool, write_at, stats, log, a.dry_run, bodies, dual=DUAL)
            rewrite_section(w[k1:], addr + 4 * k1, pool, write_at, stats, log, a.dry_run, bodies, dual=DUAL)
        else:
            rewrite_section(w, addr, pool, write_at, stats, log, a.dry_run, bodies, dual=DUAL)
    if not a.dry_run:
        data.flush()
    print(a.path, stats)


if __name__ == '__main__':
    main()
