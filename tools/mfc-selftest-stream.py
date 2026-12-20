#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""tools/mfc-selftest-stream.py CODEC [FILE]: the Exynos video codec block's self-test streams
(drivers/media/mfc/hakios.mfc_selftest.h), made or checked.

  h264 | hevc           encode ffmpeg's own test pattern (testsrc2, 176 x 144, six frames, no B pictures) with x264 or
                        x265, and print the stream as the bytes of a C array, its access units' offsets and each frame's
                        CRC-32 as ffmpeg decodes it (the rows of luma, then the rows of interleaved chroma: what the
                        drivers compute over a decoded frame).
  h264 | hevc FILE      the same numbers for an existing byte list (drivers/media/mfc/hakios.exynos_mfc_test.h,
                        hakios.mfc_hevc_test.h): what tools/mfc-stream-test.sh compares the header's tables with.

Needs ffmpeg with libx264 and libx265. An encoder's output changes with its version: the lists in the tree are what
the drivers and their recorded CRCs go by, and are not made again without reason.
"""
import re
import subprocess
import sys
import tempfile
import zlib

W, H, FRAMES = 176, 144, 6


def units(data, codec):
    """offsets of the access units: the first is 0; each later one starts at its slice's start code"""
    starts = [m.start() for m in re.finditer(b"\x00\x00\x01", data)]
    out = []
    for at in starts:
        first = data[at + 3]
        slice_ = (first & 0x1F) in (1, 5) if codec == "h264" else ((first >> 1) & 0x3F) < 32
        if slice_:
            out.append(at - 1 if at > 0 and data[at - 1] == 0 else at)
    return [0] + out[1:]


def crcs(path, codec):
    raw = subprocess.run(["ffmpeg", "-v", "error", "-f", codec, "-i", path, "-f", "rawvideo", "-pix_fmt", "nv12", "-"],
                         capture_output=True, check=True).stdout
    n = W * H * 3 // 2
    return [zlib.crc32(raw[i * n:(i + 1) * n]) for i in range(len(raw) // n)]


def main():
    if len(sys.argv) < 2 or sys.argv[1] not in ("h264", "hevc"):
        sys.exit(__doc__)
    codec = sys.argv[1]
    with tempfile.TemporaryDirectory() as tmp:
        path = f"{tmp}/t.{codec}"
        if len(sys.argv) > 2:
            data = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]{2})", open(sys.argv[2]).read()))
            open(path, "wb").write(data)
        else:
            enc = (["-c:v", "libx264", "-profile:v", "baseline", "-x264-params", "keyint=6:bframes=0:ref=1"] if codec == "h264" else
                   ["-c:v", "libx265", "-x265-params", "log-level=error:info=0:keyint=6:bframes=0:ref=1:ctu=16:min-cu-size=8:wpp=0:sao=1"])
            subprocess.run(["ffmpeg", "-v", "error", "-f", "lavfi", "-i", f"testsrc2=s={W}x{H}:r=30", "-frames:v", str(FRAMES),
                            "-pix_fmt", "yuv420p", *enc, "-f", codec, path], check=True)
            data = open(path, "rb").read()
            for i in range(0, len(data), 16):
                print(" ".join(f"0x{b:02x}," for b in data[i:i + 16]))
        print("bytes", len(data), file=sys.stderr)
        print("units", ", ".join(str(u) for u in units(data, codec)), file=sys.stderr)
        print("crc", ", ".join(f"0x{c:08x}" for c in crcs(path, codec)), file=sys.stderr)


main()
