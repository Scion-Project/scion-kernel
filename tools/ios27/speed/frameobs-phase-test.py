#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""frameobs-phase.py on a synthetic capture (no phone, any host): 60 ticks 16.667 ms apart, a swap and a shown frame after
each but one; the client's frame work at T+12..T+14 ms, and once a span from T+12 across the next tick. The FO and FBT clocks
start one second apart, so a wrong timebase misplaces every span. Expected: the spans start 12 ms after the tick, the one
empty tick is put down to the client busy across it, within 16.7 ms. Then frameobs-phase.py with one rule broken on purpose:
every broken copy must fail."""
import os, re, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(HERE, 'frameobs-phase.py')
NS = 500.0 / 13
TICK_US = 16667


def capture(d):
    fbt_base = 26_000_000 * 100              # mach ticks: 100 s
    fo_base = fbt_base - 26_000_000          # one second earlier on the same clock
    fo_off_us = -1_000_000
    ev, fo = [], []
    for k in range(60):
        t = k * TICK_US
        ev.append('%dT0' % t)
        if k != 30:
            ev.append('%dS0' % (t + 3000))
            ev.append('%dP0' % (t + 4000))
        if k == 29:
            fo += ['%dW' % (t + 12000 - fo_off_us), '%dC' % (t + TICK_US + 5000 - fo_off_us)]
        elif k != 30:
            fo += ['%dW' % (t + 12000 - fo_off_us), '%dC' % (t + 14000 - fo_off_us)]
    fo = [x for x in fo if int(x[:-1]) >= 0]
    log = os.path.join(d, 'con.log')
    with open(log, 'w') as f:
        f.write('12:00:01 FBT: first event at mach_absolute_time %d\n' % fbt_base)
        for i in range(0, len(ev), 20):
            f.write('12:00:01 FBT: ' + ' '.join(' ' + e for e in ev[i:i + 20]) + '\n')
        f.write('12:00:02 FBT: done\n')
        f.write('12:00:02 FO[12 SpringBoard]: %d %s\n' % (fo_base, ' '.join(fo)))
    marks = os.path.join(d, 'marks.txt')
    open(marks, 'w').write('log %s\n12:00:01 flicks-r1 start\n12:00:02 flicks-r1 end\n' % log)
    return marks


def run(tool, marks):
    r = subprocess.run([sys.executable, '-I', tool, marks, 'flicks-r1', 'SpringBoard'], capture_output=True, text=True)
    return r.returncode, r.stdout + r.stderr


def check(out):
    bad = []
    m = re.search(r'span start after T \(ms\), (\d+) spans of 0.8 ms or more: (.*)', out)
    if not m or not m.group(2).strip().startswith('12:'):
        bad.append('spans do not start 12 ms after the tick')
    if not re.search(r'empty ticks in motion, by the client at the tick before \(1\)', out):
        bad.append('not exactly one empty tick')
    if 'client busy across the tick, span within 16.7 ms' not in out:
        bad.append('the empty tick not put down to the client busy across it')
    return bad


def main():
    with tempfile.TemporaryDirectory() as d:
        marks = capture(d)
        rc, out = run(TOOL, marks)
        bad = check(out) if rc == 0 else ['exit %d' % rc]
        if bad:
            print('frameobs-phase-test: FAIL: ' + '; '.join(bad) + '\n' + out)
            return 1
        src = open(TOOL).read()
        broken = {
            'a 24 MHz clock': ('NS = 500.0 / 13', 'NS = 125.0 / 3'),
            'busy across not seen': ('if x < t < y]', 'if x < t < y and False]'),
        }
        for name, (a, b) in broken.items():
            if a not in src:
                print('frameobs-phase-test: broken variant %r changed nothing' % name)
                return 1
            p = os.path.join(d, 'broken.py')
            open(p, 'w').write(src.replace(a, b))
            rc, out = run(p, marks)
            if rc == 0 and not check(out):
                print('frameobs-phase-test: broken variant %r passed' % name)
                return 1
        print('frameobs-phase-test: passed; %d broken variants, each failed as it must' % len(broken))
        return 0


if __name__ == '__main__':
    sys.exit(main())
