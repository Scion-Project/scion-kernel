#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""Make a camera's colour tuning (userland/src/camera_isp.c, isp_load_tuning) out of a DNG file the same phone took under
Android: the colour matrices of that very camera, in place of the published ones of its model (userland/src/camera_sensor.h).

usage: camtuning-dng.py PICTURE.dng OUT.isp        OUT.isp - says what is there only
       camtuning-dng.py --matrices "18 numbers" OUT.isp     XYZ to camera under CIE A and then under D65, by rows

It goes to /private/var/hakios/camera on the phone, named camera-gn8.isp (main), camera-imx712.isp (ultra-wide),
camera-3j1-tele.isp or camera-3j1-front.isp. What is read of the DNG is ColorMatrix1 and 2, CameraCalibration1 and 2 and
the two illuminants, which have to be CIE A and D65 in either order; nothing else, so no place, time or serial number is taken.

The arithmetic is the DNG specification's and is written here a second time, in doubles, so that
tools/camera-sensor-test.sh can hold the library's to it. The file is laid out as camtuning.py says, with no lens shading.
"""
import struct
import sys

LAMP, DAY = 2856.0, 6504.0
LIGHTS = (12000, 9000, 7500, 6504, 5500, 5000, 4500, 4000, 3400, 2856, 2300)
MATRICES = (2856, 3400, 4000, 5000, 6504, 7500)
SRGB = ((0.4123908, 0.3575843, 0.1804808), (0.2126390, 0.7151687, 0.0721923), (0.0193308, 0.1191948, 0.9505322))
CONES = ((0.8951, 0.2664, -0.1614), (-0.7502, 1.7135, 0.0367), (0.0389, -0.0685, 1.0296))


def product(a, b):
    return [[sum(x * y for x, y in zip(row, col)) for col in zip(*b)] for row in a]


def diagonal(v):
    return [[v[i] if i == j else 0.0 for j in range(3)] for i in range(3)]


def seen(m, v):
    return [sum(x * y for x, y in zip(row, v)) for row in m]


def inverse(m):
    a = [list(map(float, row)) + [float(i == j) for j in range(3)] for i, row in enumerate(m)]
    for c in range(3):
        best = max(range(c, 3), key=lambda r: abs(a[r][c]))
        a[c], a[best] = a[best], a[c]
        a[c] = [x / a[c][c] for x in a[c]]
        for r in range(3):
            if r != c:
                a[r] = [x - a[r][c] * y for x, y in zip(a[r], a[c])]
    return [row[3:] for row in a]


def lamp_xy(t):
    if t <= 4000:
        x = -0.2661239e9 / t**3 - 0.2343589e6 / t**2 + 0.8776956e3 / t + 0.179910
    else:
        x = -3.0258469e9 / t**3 + 2.1070379e6 / t**2 + 0.2226347e3 / t + 0.240390
    if t <= 2222:
        return x, -1.1063814 * x**3 - 1.34811020 * x**2 + 2.18555832 * x - 0.20219683
    if t <= 4000:
        return x, -0.9549476 * x**3 - 1.37418593 * x**2 + 2.09137015 * x - 0.16748867
    return x, 3.0817580 * x**3 - 5.87338670 * x**2 + 3.75112997 * x - 0.37001483


def day_xy(t):
    if t <= 7000:
        x = -4.6070e9 / t**3 + 2.9678e6 / t**2 + 0.09911e3 / t + 0.244063
    else:
        x = -2.0064e9 / t**3 + 1.9018e6 / t**2 + 0.24748e3 / t + 0.237040
    return x, -3.000 * x * x + 2.870 * x - 0.275


def light(t):
    part = min(1.0, max(0.0, (t - 4000.0) / 1000.0))
    x, y = (a + part * (b - a) for a, b in zip(lamp_xy(t), day_xy(t)))
    return [x / y, 1.0, (1 - x - y) / y]


def to_camera(lamp, day, t):
    part = min(1.0, max(0.0, (1 / t - 1 / DAY) / (1 / LAMP - 1 / DAY)))
    return [[part * a + (1 - part) * b for a, b in zip(r, s)] for r, s in zip(lamp, day)]


def colours(lamp, day, t):
    cam, white = to_camera(lamp, day, t), light(t)
    grey = seen(cam, white)
    if min(grey) <= 0:
        sys.exit('camtuning-dng: the matrices give no grey at %d K: not XYZ to camera?' % t)
    eye = [a / b for a, b in zip(seen(CONES, seen(SRGB, (1, 1, 1))), seen(CONES, white))]
    adapt = product(inverse(CONES), product(diagonal(eye), CONES))
    return product(inverse(SRGB), product(adapt, product(inverse(cam), diagonal(grey))))


def tuning(lamp, day):
    out = [b'RWCISP02', struct.pack('<IffI', 1, 0, 1000, len(MATRICES))]
    for t in MATRICES:
        out.append(struct.pack('<11f', t, t, *(x for row in colours(lamp, day, t) for x in row)))
    out.append(struct.pack('<II', 0, len(LIGHTS)))
    for t in LIGHTS:
        r, g, b = seen(to_camera(lamp, day, t), light(t))
        out.append(struct.pack('<3f', r / g, b / g, t))
    return b''.join(out)


def dng(data):
    """(lamp, day) of a DNG: TIFF 6.0's first directory, the tags by DNG 1.7's numbers"""
    order = {b'II': '<', b'MM': '>'}.get(data[:2])
    if order is None or struct.unpack_from(order + 'H', data, 2)[0] != 42:
        sys.exit('camtuning-dng: not a DNG file')
    at = struct.unpack_from(order + 'I', data, 4)[0]
    tags = {}
    for i in range(struct.unpack_from(order + 'H', data, at)[0]):
        tag, kind, count = struct.unpack_from(order + 'HHI', data, at + 2 + 12 * i)
        value = at + 2 + 12 * i + 8
        if tag in (50721, 50722, 50723, 50724) and kind == 10 and count == 9:
            pairs = struct.unpack_from(order + '18i', data, struct.unpack_from(order + 'I', data, value)[0])
            flat = [n / d if d else 0.0 for n, d in zip(pairs[::2], pairs[1::2])]
            tags[tag] = [flat[0:3], flat[3:6], flat[6:9]]
        elif tag in (50778, 50779) and kind == 3:
            tags[tag] = struct.unpack_from(order + 'H', data, value)[0]
    lights = {}
    for which in (0, 1):
        if 50721 + which in tags:
            unit = tags.get(50723 + which, diagonal((1.0, 1.0, 1.0)))
            lights[tags.get(50778 + which)] = product(unit, tags[50721 + which])
    if sorted(k or 0 for k in lights) != [17, 21]:
        sys.exit('camtuning-dng: it has colour matrices for the lights %s, not for CIE A (17) and D65 (21)' % sorted(k or 0 for k in lights))
    return lights[17], lights[21]


def main():
    if len(sys.argv) == 4 and sys.argv[1] == '--matrices':
        v = [float(x) for x in sys.argv[2].replace(',', ' ').split()]
        if len(v) != 18:
            sys.exit('camtuning-dng: 18 numbers, not %d' % len(v))
        lamp, day = ([v[at + i:at + i + 3] for i in (0, 3, 6)] for at in (0, 9))
    elif len(sys.argv) == 3 and not sys.argv[1].startswith('-'):
        with open(sys.argv[1], 'rb') as f:
            lamp, day = dng(f.read())
    else:
        sys.exit(__doc__)
    if sys.argv[-1] != '-':
        with open(sys.argv[-1], 'wb') as f:
            f.write(tuning(lamp, day))
    for name, m in (('CIE A', lamp), ('D65', day)):
        print('%-5s %s' % (name, ', '.join('%.4f' % x for row in m for x in row)))


if __name__ == '__main__':
    main()
