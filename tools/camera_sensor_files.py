#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""For tools/camera-sensor-test.sh: a DNG of nothing but tags for each row of userland/src/camera_sensor.h's table, and the tuning
file tools/camtuning-dng.py makes of it. The table's numbers are read from the header's text, so the two programs share only them.
usage: camera_sensor_files.py HEADER FOLDER"""
import re
import struct
import subprocess
import sys


def dng(lamp, day, order, swapped, unit):
    """swapped: daylight first; unit: a camera whose own calibration takes back what is wrong in its matrices"""
    first, second = (day, lamp) if swapped else (lamp, day)
    blocks = [first, second]
    if unit:
        blocks = [[x / k for x, k in zip(m, (2, 2, 2, 1, 1, 1, 4, 4, 4))] for m in blocks] + [[2, 0, 0, 0, 1, 0, 0, 0, 4]] * 2
    tags = [(50721 + i, 10, 9, None) for i in range(len(blocks))]
    tags += [(50778, 3, 1, 21 if swapped else 17), (50779, 3, 1, 17 if swapped else 21)]
    head = 8 + 2 + 12 * len(tags) + 4
    out = (b'II' if order == '<' else b'MM') + struct.pack(order + 'HIH', 42, 8, len(tags))
    for i, (tag, kind, count, value) in enumerate(tags):
        out += struct.pack(order + 'HHI', tag, kind, count)
        out += struct.pack(order + 'I', head + 72 * i) if value is None else struct.pack(order + 'HH', value, 0)
    out += bytes(4)
    for m in blocks:
        for x in m:
            out += struct.pack(order + 'ii', round(x * 1000000), 1000000)
    return out


header, folder = sys.argv[1:]
rows = re.findall(r'\{ 0x[0-9a-f]+, \d, "([\w-]+)",[^{]*\{([^}]*)\},\s*\{([^}]*)\} \}', open(header).read())
if len(rows) != 4:
    sys.exit('camera_sensor_files: %d rows in the table, not 4' % len(rows))
for n, (name, lamp, day) in enumerate(rows):
    lamp, day = ([float(x.strip(' f\n\t')) for x in m.split(',')] for m in (lamp, day))
    with open('%s/%s.dng' % (folder, name), 'wb') as f:
        f.write(dng(lamp, day, '<>'[n & 1], n in (1, 2), n == 3))
    subprocess.run([sys.executable, 'tools/camtuning-dng.py', '%s/%s.dng' % (folder, name), '%s/camera-%s.isp' % (folder, name)],
                   check=True, stdout=subprocess.DEVNULL)
