#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""What the Metal compiler makes of ask.metal, as text that any LLVM from 18 on takes, without what nobody reads: attributes,
notes for an optimiser, where it was compiled.
usage: pvr-metal/ask/tidy.py FROM TO"""
import re
import struct
import sys

HEAD = '''; SPDX-License-Identifier: MIT-0
; ask.metal, compiled: made by mk-ask-air.sh on a Mac, not by hand.
source_filename = "ask.metal"
'''
NOTES = ("air.kernel", "air.vertex", "air.fragment", "air.sampler_states", "air.version", "air.language_version")


def older(line):
    """numbers as LLVM 18 writes them"""
    line = re.sub(r"\bf0x([0-9A-F]{8})\b", lambda m: "0x" + struct.pack(">d", struct.unpack(">f", bytes.fromhex(m[1]))[0]).hex().upper(), line)
    return re.sub(r"\bf0x([0-9A-F]{4})\b", r"0xH\1", line)


def tidy(text):
    lines, notes, named = [], {}, []
    for line in text.splitlines():
        note = re.match(r"!(\d+) = (?:distinct )?(.*)$", line)
        name = re.match(r"!([a-z._]+) = (.*)$", line)
        if note:
            notes[int(note[1])] = note[2]
        elif name:
            if name[1] in NOTES:
                named.append(line)
        elif not re.search(r"^; |^source_filename|^attributes #|@llvm\.lifetime", line):
            line = re.sub(r"(?:, !(?:tbaa|alias\.scope|noalias|range|srcloc|llvm\.loop) !\d+)+", "", line)
            line = re.sub(r" captures\(\w+\)| #\d+| local_unnamed_addr| mustprogress", "", line)
            lines.append(older(line))
    # only what a function's interface says is kept, and numbered again
    kept, open_ = [], [int(n) for line in named for n in re.findall(r"!(\d+)", line)]
    while open_:
        n = open_.pop(0)
        if n not in kept:
            kept.append(n)
            open_ += [int(m) for m in re.findall(r"!(\d+)", notes[n])]
    new = {n: i for i, n in enumerate(sorted(kept))}

    def again(line):
        return re.sub(r"!(\d+)", lambda m: "!%d" % new[int(m[1])], line)
    lines += [again(line) for line in named] + ["!%d = %s" % (new[n], again(notes[n])) for n in sorted(kept)]
    return HEAD + re.sub(r"\n\n+", "\n\n", "\n".join(lines)) + "\n"


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    with open(sys.argv[1]) as f:
        made = tidy(f.read())
    with open(sys.argv[2], "w") as f:
        f.write(made)
