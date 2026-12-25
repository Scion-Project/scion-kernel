#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""What a long run did to the system: reads the serial log with soakd's lines, and qemu/soak.py's marks.jsonl when there is one.

usage: soak-report.py LOG [MARKS] [--from MINUTES] [--rows N]
  --from   the minute from which growth is counted: everything grows while the system starts (default 30)
"""
import argparse
import collections
import json
import re
import statistics

EXIT = re.compile(r'SWEET EXIT: (.+?)\[\d+\] signal (\d+) exit (\d+) reason ns (-?\d+) code (0x[0-9a-f]+): (.*)')
NOTABLE = re.compile(r'panic|Debugger|watchdog|memorystatus|jetsam|overlay: |out of memory|exceeded|EXC_RESOURCE|corpse', re.I)
# said by every healthy start, and counted among the lines of the log all the same
ROUTINE = re.compile(r'triggered unnest|timed out stuck process|^SYS launchd|^exec |^layout: |SWEET WDT|lga_restart: ')
NUMBERS = re.compile(r'0x[0-9a-f]+|\d+')


class Reading:
    def __init__(self, words):
        up, wall, free, active, inactive, wired, compressor, zones, files, vnodes = words[:10]
        self.up, self.wall = up / 60, wall
        self.system = {'free MB': free, 'active MB': active, 'inactive MB': inactive, 'wired MB': wired, 'compressor MB': compressor,
                       'zones MB': zones, 'open files': files, 'vnodes': vnodes}
        self.processes, self.zones, self.wired, self.classes = {}, {}, {}, {}
        self.limits = {}                                        # pid: state and priority of the first thread, jetsam band, limit MB


def read(path):
    """The readings, and what the other lines count up to."""
    readings, now = [], None
    count = {k: collections.Counter() for k in ('exec', 'exit', 'crash', 'line')}
    notable = []
    for number, raw in enumerate(open(path, 'rb'), 1):
        line = raw.decode('utf-8', 'replace').rstrip()
        if line.startswith('SOAK '):
            words = line.split()
            try:
                if words[1] == 'T':
                    now = Reading([float(v) for v in words[2:12]])
                elif now is None:
                    continue
                elif words[1] == 'E':
                    readings.append(now)
                elif words[1] == 'P':
                    now.processes[int(words[2])] = (' '.join(words[13:]), [float(v) for v in words[4:9]])
                    now.limits[int(words[2])] = (words[9], int(words[10]), int(words[11]))
                elif words[1] == 'Z':
                    now.zones[' '.join(words[4:])] = (int(words[2]), int(words[3]))
                elif words[1] == 'W':
                    now.wired[' '.join(words[3:])] = int(words[2])
                elif words[1] == 'C':
                    now.classes[words[3]] = int(words[2])
                elif words[1] == 'S':
                    m = re.match(r'table (\d+) .*?objects (\d+), buffers (\d+) KB', line[7:])
                    if m:
                        now.system['IOSurfaces'], now.system['IOSurface MB'] = int(m[2]), int(m[3]) / 1024
                elif words[1] == 'O':
                    m = re.search(r', (\d+) KB of it written', line)
                    if m:
                        now.system['overlay MB'] = int(m[1]) / 1024
            except (ValueError, IndexError):
                pass                                            # two writers on one serial line
            continue
        count['line'][NUMBERS.sub('#', line)[:90]] += 1
        if line.startswith('exec '):
            count['exec'][line[5:]] += 1
        m = EXIT.search(line)
        if m and (m[2] != '0' or m[3] != '0'):
            count['exit']['%s: signal %s, exit %s, reason %s/%s %s' % (m[1], m[2], m[3], m[4], m[5], m[6])] += 1
        m = re.match(r'CRASH (\S+)\[\d+\] sig (\d+)', line)
        if m:
            count['crash']['%s signal %s' % (m[1], m[2])] += 1
        if NOTABLE.search(line) and not ROUTINE.search(line):
            notable.append((number, line[:200]))
    return readings, count, notable


def slope(points):
    """Growth in an hour, by the middle of the slopes between all pairs (one odd reading does not move it)."""
    pairs = [(b[1] - a[1]) / (b[0] - a[0]) * 60 for i, a in enumerate(points) for b in points[i + 1:] if b[0] - a[0] >= 5]
    return statistics.median(pairs) if pairs else 0.0


def growth(title, series, rows, unit=''):
    """A table of the series that grew most: name, first, middle, last, growth an hour."""
    found = []
    for name, points in series.items():
        if len(points) >= 3:
            found.append((slope(points), name, points))
    print('\n## %s\n%-46s %10s %10s %10s %10s' % (title, '', 'first', 'middle', 'last', 'an hour' + unit))
    for s, name, points in sorted(found, key=lambda f: -abs(f[0]))[:rows]:
        print('%-46s %10.0f %10.0f %10.0f %+10.1f' % (name[:46], points[0][1], points[len(points) // 2][1], points[-1][1], s))


def collect(readings, what):
    series = collections.defaultdict(list)
    for r in readings:
        for name, value in what(r).items():
            series[name].append((r.up, value))
    return series


def standing(readings):
    """Processes that hardly had the processor since they were started, three readings or more: stopped (S), starved (R) or waiting (W)."""
    seen = collections.defaultdict(list)
    for r in readings:
        for pid, (name, v) in r.processes.items():
            seen[pid, name].append((v[4], r.limits[pid][0]))
    print('\n## Under half a second of processor time in three readings or more: name, readings, seconds, state and priority each time')
    for (pid, name), points in seen.items():
        if len(points) >= 3 and points[-1][0] < 0.5:
            print('%-34s %4d %5.1f  %s' % ('%s[%d]' % (name, pid), len(points), points[-1][0], ' '.join(p[1] for p in points[:14])))


def starved(readings):
    """For each pair of readings: the processes whose first thread wanted the processor (R) and which had none of it in between."""
    found = []
    for a, b in zip(readings, readings[1:]):
        before = {pid: v[4] for pid, (_, v) in a.processes.items()}
        poor = [name for pid, (name, v) in b.processes.items()
                if b.limits[pid][0].startswith('R') and pid in before and v[4] - before[pid] < 0.05]
        used = sum(v[4] - before.get(pid, v[4]) for pid, (_, v) in b.processes.items())
        found.append((b.up, (b.up - a.up) * 60, used, sum(l[0].startswith('R') for l in b.limits.values()), poor))
    return found


def print_starved(readings):
    print('\n## Minute, seconds since the last reading, processor seconds used, processes that want it, how many of those had none and which')
    for up, wall, used, wanting, poor in starved(readings):
        print('%6.1f %4.0f %5.0f %4d %4d  %s' % (up, wall, used, wanting, len(poor), ' '.join(sorted(poor))[:200]))


def limits(readings, rows):
    """How near a process came to the size at which jetsam ends it."""
    worst = {}
    for r in readings:
        for pid, (name, v) in r.processes.items():
            state, band, limit = r.limits[pid]
            if limit > 0:
                worst[name] = max(worst.get(name, (0,)), (v[0] / 1024 / limit, v[0] / 1024, limit, band))
    print('\n## Nearest to their jetsam limit: MB, limit, band')
    for name, (_, size, limit, band) in sorted(worst.items(), key=lambda w: -w[1][0])[:rows]:
        print('%-34s %7.1f of %5d  band %d' % (name, size, limit, band))


def top(title, counter, rows):
    print('\n## ' + title)
    for name, n in counter.most_common(rows):
        print('%7d  %s' % (n, name))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('log')
    ap.add_argument('marks', nargs='?')
    ap.add_argument('--from', type=float, default=30, dest='start')
    ap.add_argument('--rows', type=int, default=20)
    a = ap.parse_args()
    readings, count, notable = read(a.log)
    late = [r for r in readings if r.up >= a.start] or readings
    if readings:
        print('%d readings, the last after %.0f minutes; growth from minute %.0f on' % (len(readings), readings[-1].up, late[0].up))
        drift = (readings[-1].wall - readings[0].wall) - (readings[-1].up - readings[0].up) * 60
        print('calendar against uptime over the run: %+.2f s' % drift)
        growth('The system', collect(late, lambda r: dict(r.system, processes=len(r.processes),
                                                          threads=sum(p[1][1] for p in r.processes.values()),
                                                          ports=sum(p[1][3] for p in r.processes.values()))), 30)
        for i, title in ((0, 'Processes: footprint, KB'), (1, 'Processes: threads'), (2, 'Processes: open files'), (3, 'Processes: ports')):
            growth(title, collect(late, lambda r: {'%s[%d]' % (n, pid): v[i] for pid, (n, v) in r.processes.items()}), a.rows)
        cpu = collections.Counter({'%s[%d]' % (n, pid): round(v[4]) for pid, (n, v) in readings[-1].processes.items()})
        top('Processor seconds since their start', cpu, a.rows)
        standing(readings)
        print_starved(readings)
        limits(readings, a.rows)
        growth('Kernel zones, KB', collect(late, lambda r: {n: v[1] for n, v in r.zones.items()}), a.rows)
        growth('Kernel zones, elements', collect(late, lambda r: {n: v[0] for n, v in r.zones.items()}), a.rows)
        growth('Wired memory by owner, KB', collect(late, lambda r: r.wired), a.rows)
        growth('IOKit objects', collect(late, lambda r: r.classes), a.rows)
    top('Programs started', count['exec'], a.rows)
    top('Ends that were not a plain exit 0', count['exit'], a.rows)
    top('Crashes', count['crash'], a.rows)
    top('Lines of the log', count['line'], a.rows)
    print('\n## Lines about memory, watchdogs and panics (%d)' % len(notable))
    for number, line in notable[:60]:
        print('%7d  %s' % (number, line))
    if a.marks:
        marks = [json.loads(line) for line in open(a.marks)]
        print('\n## Things done: how they ended, and seconds until the picture stood still (each round)')
        by = collections.defaultdict(list)
        for m in marks:
            by[m['name']].append('%s %s' % (m['end'], m.get('seconds', '-')))
        for name, ends in by.items():
            print('%-22s %s' % (name, ', '.join(ends)))
        clocks = [m['clock'] for m in marks if m.get('clock')]
        if len(clocks) > 1:
            host, wall = clocks[-1][0] - clocks[0][0], clocks[-1][2] - clocks[0][2]
            print('the calendar against the host: %+.1f s in %.0f s (a reading reaches the host up to one step late)' % (wall - host, host))


if __name__ == '__main__':
    main()
