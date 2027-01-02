#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""The system under QEMU as qemu/soak.py sees and touches it: fingers and buttons through QMP, the picture from the framebuffer in memory,
the state of the display from the serial log. Not a program of its own."""
import os
import struct
import sys
import time
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import touch                                                        # noqa: E402

BASE, W, H, STRIDE = 0x80000000, 1080, 2424, 4320                   # scion.fb= of the lga scripts, XRGB8888
CORNER = 0.03, 0.012                                                # the status bar's left end: a tap there does nothing
TICK = 9                                                            # seconds between two taps that keep the display on


class Phone:
    def __init__(self, run, slow=1):
        self.run, self.slow = run, slow                         # slow: how many seconds here are one of the system's (README.md)
        self.idle = CORNER                                      # where a wait taps
        os.environ['QEMU_QMP'] = os.path.join(run, 'qmp')
        self.qmp = touch.Qmp()
        self.log = open(os.path.join(run, 'log'), 'rb')
        self.lines, self.power, self.clock = 0, None, None      # power: None until CoreAnimation has spoken of it
        self.touched = 0                                        # when a finger was last on the screen
        self.programs, self.crashed = [], []                    # started, and ended by themselves, since somebody emptied them

    def follow(self):
        """Read on in the serial log: how many lines, whether the display is on, the sampler's last clock."""
        for line in self.log:
            self.lines += 1
            if b'CA power' in line:
                self.power = None if b'CA power ?' in line else b'CA power OFF' not in line
            elif line.startswith(b'exec ') and line != b'exec xpcproxy\n':
                self.programs.append(line[5:].decode('utf-8', 'replace').strip())
            elif line.startswith(b'CRASH ') and b'] sig ' in line:              # its name has at most 16 letters
                self.crashed.append(line[6:line.index(b'[')].decode('utf-8', 'replace'))
            elif line.startswith(b'SOAK T '):
                self.clock = [round(time.time(), 1)] + [float(v) for v in line.split()[2:4]]

    def tap(self, x, y, ms=70):
        self.qmp.pointer(x, y)
        self.qmp.pointer(x, y, True)
        time.sleep(ms * self.slow / 1000)
        self.qmp.pointer(x, y, False)
        self.touched = time.time()

    def swipe(self, x0, y0, x1, y1, ms=350):
        steps = ms * self.slow // 16
        self.qmp.pointer(x0, y0)
        self.qmp.pointer(x0, y0, True)
        for i in range(1, steps + 1):
            time.sleep(0.016)
            self.qmp.pointer(x0 + (x1 - x0) * i / steps, y0 + (y1 - y0) * i / steps)
        self.qmp.pointer(x1, y1, False)
        self.touched = time.time()

    def button(self, name):
        self.qmp.key(touch.KEYS[name], True)
        time.sleep(0.1 * self.slow)
        self.qmp.key(touch.KEYS[name], False)

    def wait(self, seconds, awake=True):
        end = time.time() + seconds
        while time.time() < end:
            time.sleep(min(1, max(0.1, end - time.time())))
            if awake and time.time() - self.touched > TICK * self.slow:
                self.tap(*self.idle)
        self.follow()

    def frame(self):
        """The framebuffer as QEMU has it now."""
        raw = os.path.join(self.run, 'soak-frame.raw')
        self.qmp.command('pmemsave', val=BASE, size=STRIDE * H, filename=raw)
        data = open(raw, 'rb').read()
        os.unlink(raw)
        return data


def pixel(frame, x, y):
    at = int(y * (H - 1)) * STRIDE + int(x * (W - 1)) * 4
    return frame[at + 2], frame[at + 1], frame[at]


def green(c):
    return c[1] > 150 and c[1] > c[0] + 60 and c[1] > c[2] + 40


def is_home(frame):
    """The dock is there: Phone's and Messages' green corners with the dock's white between Safari and Messages."""
    return all(green(pixel(frame, x, 0.898)) for x in (0.10, 0.20, 0.56, 0.67)) and min(pixel(frame, 0.50, 0.93)) > 180


def first_page(frame):
    """The Home Screen's first page: FaceTime's green corner."""
    return green(pixel(frame, 0.065, 0.345))


def alert(frame):
    """Where to answer a question that lies over everything, or None: the right one of its lowest buttons (Allow, Cancel, OK)."""
    blue = [(y / 300, x / 200) for y in range(90, 250) for x in range(28, 172)
            if (lambda r, g, b: r < 40 and 90 < g < 150 and b > 235)(*pixel(frame, x / 200, y / 300))]
    line = [at for at in blue if at[0] > max(blue)[0] - 0.02]
    if len(line) < 6:
        return None
    y = sum(at[0] for at in line) / len(line)
    # a white box as wide as this, letters only in its middle, and what is beside it dimmed
    if any(min(pixel(frame, x, y)) < 235 for x in (0.15, 0.18, 0.82, 0.85)) or any(max(pixel(frame, x, y)) > 215 for x in (0.06, 0.94)):
        return None
    right = [at[1] for at in line if at[1] > 0.5] or [at[1] for at in line]
    return sum(right) / len(right), y


def colours(frame):
    """How much of the picture under the status bar is its most frequent colour, and that colour."""
    seen = {}
    for y in range(8, 96):
        for x in range(2, 58):
            c = tuple(v >> 3 for v in pixel(frame, x / 60, y / 100))
            seen[c] = seen.get(c, 0) + 1
    top = max(seen, key=seen.get)
    return seen[top] / sum(seen.values()), tuple(v << 3 for v in top)


def drawn(frame):
    """More than text, a logo or one colour: iOS has a picture up (the Lock Screen over black has a dozen shades, the logo five)."""
    return len({tuple(v >> 4 for v in pixel(frame, x / 60, y / 100)) for y in range(8, 96) for x in range(2, 58)}) > 8


def change(a, b):
    """The part of the picture that is another colour than before."""
    n = sum(1 for y in range(5, 98) for x in range(1, 60)
            if max(abs(p - q) for p, q in zip(pixel(a, x / 60, y / 100), pixel(b, x / 60, y / 100))) > 24)
    return n / (93 * 59)


def png(frame, path):
    rows = []
    for y in range(0, H, 2):
        line, out = frame[y * STRIDE:y * STRIDE + W * 4], bytearray(W // 2 * 3)
        out[0::3], out[1::3], out[2::3] = line[2::8], line[1::8], line[0::8]
        rows.append(b'\0' + bytes(out))

    def chunk(kind, body):
        return struct.pack('>I', len(body)) + kind + body + struct.pack('>I', zlib.crc32(kind + body))
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', W // 2, H // 2, 8, 2, 0, 0, 0)) +
                chunk(b'IDAT', zlib.compress(b''.join(rows), 6)) + chunk(b'IEND', b''))
