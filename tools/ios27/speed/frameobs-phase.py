#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""frameobs-phase.py MARKS CAPTURE PROCESS [MIN_SPAN_MS]: one capture's client main-run-loop timing (frameobs, the
"FO[pid name]:" console lines of tools/ios27/metal/frameobs.m) on the framebuffer's tick timeline (the kernel's FBT
ring, "FBT:" lines). MARKS is a gate suite/fps.sh marks file: its first line "log PATH" (the console log), then
"HH:MM:SS CAPTURE start" / "HH:MM:SS CAPTURE end" lines.

Prints, for the ticks in motion (at least 4 of the 7 ticks around shown a new frame):
  - the start phase after the tick (T) of the client's frame-work spans (W..C at least MIN_SPAN_MS, default 0.8),
  - start, end against the next tick, and length of the spans that fed a shown frame and of those that fed an empty one
    (a span feeds the server's swap after the first tick after it ends),
  - every empty tick by what the client was doing at the tick before it (the server's latch): busy across it, done
    some time before it, or nothing.
Clocks: FO times are mach_absolute_time ticks of the S9's 26 MHz counter (500/13 ns), FBT times are microseconds after the
ring's first event, whose mach time the "FBT: first event at mach_absolute_time N" line gives.
"""
import bisect
import collections
import re
import sys

NS = 500.0 / 13


def secs(hms):
    h, m, s = hms.split(':')
    return int(h) * 3600 + int(m) * 60 + int(s)


def load(marks, cap):
    rows = [l.split(' ', 1) for l in open(marks).read().splitlines() if l.strip()]
    log = rows[0][1].strip()
    a = b = None
    for t, name in rows[1:]:
        if name.strip() == cap + ' start':
            a = secs(t)
        if name.strip() == cap + ' end':
            b = secs(t)
    if a is None or b is None:
        sys.exit('no %s start/end in %s' % (cap, marks))
    return log, a, b


def fbt(lines, a, b):
    for i, l in enumerate(lines):
        m = re.search(r'FBT: first event at mach_absolute_time (\d+)', l)
        if m and a - 1 <= secs(l[:8]) <= b + 40:
            base = int(m.group(1)) * NS / 1e6
            ev = []
            for x in lines[i + 1:]:
                if 'FBT: done' in x:
                    break
                if 'FBT:' in x:
                    for e in re.finditer(r' (\d+)([A-Za-z])(\d+)', x.split('FBT:', 1)[1]):
                        ev.append((base + int(e.group(1)) / 1000.0, e.group(2)))
            return ev
    sys.exit('no FBT ring for the capture')


def frameobs(lines, proc, t0, t1):
    fo = []
    for l in lines:
        m = re.search(r'FO\[\d+ (\S+)\]: (\d+)((?: \d+[WCZ])+)', l)
        if m and m.group(1) == proc:
            base = int(m.group(2)) * NS / 1e6
            for e in re.finditer(r' (\d+)([WCZ])', m.group(3)):
                t = base + int(e.group(1)) / 1000.0
                if t0 - 50 <= t <= t1 + 50:
                    fo.append((t, e.group(2)))
    return sorted(fo)


def q(xs):
    if not xs:
        return 'n=0'
    xs = sorted(xs)
    f = lambda p: xs[min(len(xs) - 1, int(p * len(xs)))]
    return 'n=%d p10 %.1f p50 %.1f p90 %.1f p99 %.1f' % (len(xs), f(.1), f(.5), f(.9), f(.99))


def main():
    if len(sys.argv) < 4:
        sys.exit(__doc__)
    marks, cap, proc = sys.argv[1:4]
    minspan = float(sys.argv[4]) if len(sys.argv) > 4 else 0.8
    log, a, b = load(marks, cap)
    lines = open(log, errors='replace').read().splitlines()
    ev = fbt(lines, a, b)
    T = [t for t, w in ev if w == 'T']
    P = [t for t, w in ev if w == 'P']
    S = [t for t, w in ev if w == 'S']
    fo = frameobs(lines, proc, ev[0][0], ev[-1][0])
    spans = [(ta, tb) for (ta, wa), (tb, wb) in zip(fo, fo[1:]) if wa == 'W' and wb == 'C']
    shown = [bool(P[bisect.bisect_right(P, T[k]):bisect.bisect_left(P, T[k + 1]) if k + 1 < len(T) else len(P)])
             for k in range(len(T))]
    motion = [sum(shown[max(0, k - 3):k + 4]) >= 4 for k in range(len(T))]
    swapped = lambda j: any(T[j] < s <= T[j + 1] for s in S)
    print('%s %s: %d FO events, %d ticks (%d in motion)' % (cap, proc, len(fo), len(T), sum(motion)))
    start, feed = [], {'shown': ([], [], []), 'empty': ([], [], [])}
    for x, y in spans:
        if y - x < minspan:
            continue
        k = bisect.bisect_right(T, x) - 1
        if k < 1 or k + 3 >= len(T) or not motion[k]:
            continue
        start.append(x - T[k])
        j = k + 1 if y <= T[k + 1] else k + 2
        f = feed['shown' if swapped(j) else 'empty']
        f[0].append(x - T[k])
        f[1].append(y - T[j])
        f[2].append(y - x)
    hist = collections.Counter(int(v) for v in start)
    print('  span start after T (ms), %d spans of %.1f ms or more: %s' % (
        len(start), minspan, ' '.join('%d:%d' % (k, hist[k]) for k in sorted(hist))))
    for lab in ('shown', 'empty'):
        f = feed[lab]
        print('  feeding a %s frame: start %s | end against the next tick %s | length %s' % (lab, q(f[0]), q(f[1]), q(f[2])))
    why = collections.Counter()
    for j in range(2, len(T) - 1):
        if not motion[j] or swapped(j):
            continue
        t = T[j]
        cover = [(x, y) for x, y in spans if x < t < y]
        if cover:
            why['client busy across the tick, span %s 16.7 ms' % ('over' if cover[0][1] - cover[0][0] > 16.7 else 'within')] += 1
            continue
        before = [(x, y) for x, y in spans if t - 16.7 < y <= t and y - x >= 0.3]
        if not before:
            why['no client work in the period before'] += 1
            continue
        lead = t - before[-1][1]
        why['client done %s before the tick' % ('<1 ms' if lead < 1 else '1-3 ms' if lead < 3 else '3 ms or more')] += 1
    print('  empty ticks in motion, by the client at the tick before (%d):' % sum(why.values()))
    for k, n in why.most_common():
        print('    %3d  %s' % (n, k))


if __name__ == '__main__':
    main()
