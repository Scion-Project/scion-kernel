#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""soak-report.py against a made-up log: a leak, a process started again and again, a slow clock and a starved process, and a steady
system is quiet."""
import importlib.util
import os
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location('soak_report', os.path.join(HERE, 'soak-report.py'))
report = importlib.util.module_from_spec(spec)
spec.loader.exec_module(report)


def log(leak):
    """Two hours, a reading every five minutes; `leak`: a zone that grows 600 KB an hour, a daemon that ends each time, a calendar 1% slow."""
    out = ['panic log at 0x1000', 'exec launchd']
    for i in range(25):
        up = i * 300
        out += ['SOAK T %d.0 %.1f 4000 100 20 %d 0 60.0 900 5000' % (up, 1e9 + up * (0.99 if leak else 1), 200 + (i % 2)),
                'SOAK S table 9 (users 9), objects 9, buffers 20480 KB, mfc',
                'SOAK P 1 0 5000 4 20 700 %d.0 W31 190 -1 5 launchd' % i,
                'SOAK P 77 1 %d 9 30 400 3.5 S4 30 12 5 Two Words' % (9000 + 1000 * (i == 12)),
                'SOAK P 78 1 100 1 3 9 %.1f R31 0 -1 5 Hungry' % (1.0 if leak else i), 'SOAK P 79 1 100 1 3 9 1.0 HR31 0 -1 5 Held',
                'SOAK Z %d %d some.zone' % (100 + 10 * i * leak, 50 + 50 * i * leak), 'SOAK E %d' % i]
        if leak:
            out += ['exec Poor', 'SWEET EXIT: Poor[%d] signal 9 exit 0 reason ns 7 code 0x3: extension check-in timeout' % (100 + i),
                    'CRASH Poor[%d] sig 9 code 0x0' % (100 + i)]
    return '\n'.join(out + ['SOAK P 5 1 torn li']) + '\n'


def main():
    for leak in (0, 1):
        with tempfile.NamedTemporaryFile('w', suffix='.log', delete=False) as f:
            f.write(log(leak))
        readings, count, notable = report.read(f.name)
        os.unlink(f.name)
        assert len(readings) == 25, len(readings)
        zone = report.collect(readings, lambda r: {n: v[1] for n, v in r.zones.items()})['some.zone']
        assert abs(report.slope(zone) - 600 * leak) < 1, report.slope(zone)
        wired = report.collect(readings, lambda r: r.system)['wired MB']
        assert abs(report.slope(wired)) < 0.6, 'a number that only goes up and down is no growth: %r' % report.slope(wired)
        name, values = readings[12].processes[77]
        assert (name, values) == ('Two Words', [10000, 9, 30, 400, 3.5]), (name, values)
        assert readings[12].limits[77] == ('S4', 30, 12), readings[12].limits[77]
        footprint = report.collect(readings, lambda r: {n: v[0] for n, v in r.processes.values()})['Two Words']
        assert report.slope(footprint) == 0, 'one odd reading moved the growth'
        poor = [p[4] for p in report.starved(readings)]
        assert poor == [['Hungry'] if leak else []] * 24, poor[0]
        assert readings[0].system['IOSurface MB'] == 20
        assert count['exec']['Poor'] == 25 * leak and count['crash']['Poor signal 9'] == 25 * leak
        assert sum(count['exit'].values()) == 25 * leak
        assert [n for n, _ in notable] == [1], notable
        drift = (readings[-1].wall - readings[0].wall) - (readings[-1].up - readings[0].up) * 60
        assert abs(drift + 72 * leak) < 0.2, drift
    print('soak-report-test: all found')


if __name__ == '__main__':
    sys.exit(main())
