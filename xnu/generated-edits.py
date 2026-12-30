#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""In a kernel tree (the current directory): put the tracked files that every build writes into (tools/make-kernel.sh) back to
the commit's text, if what the build wrote is the only difference. A file with any other edit is left alone.
Run by xnu/update-tree.sh before it moves the tree to another commit; the next build writes the same again."""
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
BEGIN = "# HakiOS drivers: made by tools/hakios-config.py kernel"
END = "# end of the HakiOS drivers"
FRAMEBUFFER = "iokit/Kernel/MiniIOMobileFramebuffer.cpp"
TEXT = {"encoding": "utf-8", "errors": "surrogateescape", "newline": ""}


def committed(path):
    p = subprocess.run(["git", "show", "HEAD:" + path], capture_output=True)
    return p.stdout.decode("utf-8", "surrogateescape") if p.returncode == 0 else None


def outside(text):
    """a conf/files without the block tools/hakios-config.py writes; None if it has no whole block"""
    lines = text.split("\n")
    start = [i for i, line in enumerate(lines) if line.startswith(BEGIN)]
    end = [i for i, line in enumerate(lines) if line == END]
    if len(start) != 1 or len(end) != 1 or start[0] > end[0]:
        return None
    return lines[:start[0]] + lines[end[0]:]


def handoff(text):
    """the framebuffer's source as xnu/patches/display-handoff/apply.py leaves it; None if that does not apply"""
    with tempfile.TemporaryDirectory() as d:
        path = os.path.join(d, FRAMEBUFFER)
        os.makedirs(os.path.dirname(path))
        with open(path, "w", **TEXT) as f:
            f.write(text)
        tool = os.path.join(HERE, "patches", "display-handoff", "apply.py")
        if subprocess.run([sys.executable, tool, d], capture_output=True).returncode != 0:
            return None
        with open(path, **TEXT) as f:
            return f.read()


for name in ("bsd/conf/files", "iokit/conf/files", FRAMEBUFFER):
    was = committed(name)
    if was is None or not os.path.isfile(name):
        continue
    with open(name, **TEXT) as f:
        now = f.read()
    if now == was:
        continue
    if name == FRAMEBUFFER:
        generated = now == handoff(was)
    else:
        generated = outside(now) is not None and outside(now) == outside(was)
    if generated:
        subprocess.run(["git", "checkout", "-q", "HEAD", "--", name], check=True)
