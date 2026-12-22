#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""The Pixel 10's UFS write path and its write guard, on QEMU's UFS device: what is written, and that nothing else is.

usage: qemu/lga-ufs-write-test.py [CASE ...]        (no case: all of them)
env:   KERNEL (hakios-kernel at the top: make frankel_ufs_defconfig, then tools/make-kernel.sh), OUT (out-lga-ufs-write),
       SECS (600, for one case), INIT (a built userland/src/ufswrite.c; made with xnu-env.sh's compiler otherwise)

The disk is a made-up phone: two logical units, both with a GPT (tools/mkgpt.py), unit 0 with partitions named userdata, super,
metadata, spare and scion, every byte outside the tables a made-up one, the gaps' too. The kernel starts as on the phone
(socs/lga/shim/qemu-test.sh) with ufs_native_soc=lga-qemu, whose guard is the phone's own (hakios.ufs_guard_frankel.h).
Process 1 (userland/src/ufswrite.c) writes `scion` through its devices, eight processes at once, tries the rest, and leaves a
pattern in all of scion. Then, from here:

  - every byte of both units outside scion is what it was (SHA-256 before and after), and every byte of scion the pattern;
  - every command QEMU's units were given is read from QEMU's own trace: no write outside scion, and no operation that
    changes anything but WRITE(10), WRITE(16) and SYNCHRONIZE CACHE, no query that writes but the start's fDeviceInit;
  - the guard counted its refusals, by rule.

Cases: allowed (ufs_native_allow=scion), none (no allow list), readonly (ufs_native_ro=1 beside the list), denied (a list with
userdata in it: refused whole), badtable (the backup GPT's header broken before the start), changed (the backup table changed
under the running kernel), noengine (scion is to be encrypted, and QEMU's host cannot: closed, never clear text), recorded
(scion holds the record of a key, and nothing asks for encryption: closed). Only in allowed and changed may a write command
reach the device.
"""
import os
from pathlib import Path
import re
import sys
import zlib

from lga_ufs import (BLOCK, FLUSH, READS, TOP, WRITES, Case, astray, build_init, commands, digest, made_up, make_unit, refusals,
                     run)

OUT = Path(os.environ.get("OUT", TOP / "out-lga-ufs-write")).resolve()
SECS = int(os.environ.get("SECS", "600"))
UNIT0 = [("userdata", 8), ("super", 6), ("metadata", 1), ("scion", 12), ("spare", 2)]
UNIT1 = [("other", 4)]
CASES = {
    "allowed": ["ufs_native_allow=scion", "ufs_native_test=1"],
    "none": ["ufs_native_test=1"],
    "readonly": ["ufs_native_allow=scion", "ufs_native_ro=1", "ufs_native_test=1"],
    "denied": ["ufs_native_allow=scion,userdata", "ufs_native_test=1"],
    "badtable": ["ufs_native_allow=scion", "ufs_native_test=1"],
    "changed": ["ufs_native_allow=scion", "ufs_change=1"],
    "noengine": ["ufs_native_allow=scion", "ufs_native_encrypt=4", "ufs_native_test=1"],
    "recorded": ["ufs_native_allow=scion", "ufs_native_test=1"],
}


def key_record(blocks):
    """The record of a key as drivers/storage/ufs/crypto/hakios.ufs_encrypt_open.h has it, the key a made-up one."""
    key = made_up("key", 96)
    words = b"SCIONKEY" + b"".join(v.to_bytes(n, "little") for v, n in ((1, 4), (BLOCK, 4), (blocks, 8), (len(key), 4)))
    record = bytearray((words + bytes(36) + key).ljust(BLOCK, b"\0"))
    record[28:32] = zlib.crc32(record).to_bytes(4, "little")
    return bytes(record)


def pattern(size):
    """userland/src/ufswrite.c's word_at(), all of it."""
    out = bytearray()
    for i in range(1, size // 8 + 1):
        v = i * 0x9E3779B97F4A7C15 & 0xFFFFFFFFFFFFFFFF
        out += (v ^ v >> 29).to_bytes(8, "little")
    return bytes(out)


def one(name, init):
    c = Case(name)
    out = OUT / name
    out.mkdir(parents=True, exist_ok=True)
    units = [out / "lu0.img", out / "lu1.img"]
    where = make_unit(units[0], UNIT0)
    make_unit(units[1], UNIT1)
    lo, hi = where["scion"]
    if name == "badtable":
        with units[0].open("r+b") as f:
            f.seek(-BLOCK + 48, 2)              # the backup header's last usable block, its CRC left as it was
            f.write(b"\x01")
    if name == "recorded":
        with units[0].open("r+b") as f:
            f.seek(hi - 2 * BLOCK)
            f.write(2 * key_record((hi - lo) // BLOCK))
    before = [u.read_bytes() for u in units]
    print("%s: %s" % (name, " ".join(CASES[name])), flush=True)

    def change():
        at = len(before[0]) - 5 * BLOCK + 56            # the backup table's first entry: a letter of its name
        with units[0].open("r+b") as f:
            f.seek(at)
            f.write(b"U")
        before[0] = before[0][:at] + b"U" + before[0][at + 1:]

    log, trace, took = run(out, init, units, CASES[name], SECS,
                           on=("ufswrite: change the tables now", change) if name == "changed" else None)
    after = [u.read_bytes() for u in units]
    counts, writes, queries = commands(trace)
    rules = refusals(log)
    writes_expected = name in ("allowed", "changed")

    c.check(re.search(r"ufswrite: DONE, nothing wrong", log) is not None, "process 1 found nothing wrong (%d s)" % took)
    outside = [before[0][:lo] + before[0][hi:], after[0][:lo] + after[0][hi:]]
    print("  sha256 of unit 0 outside scion, before: %s" % digest(outside[0]))
    print("  sha256 of unit 0 outside scion, after:  %s" % digest(outside[1]))
    print("  sha256 of unit 1, before: %s\n  sha256 of unit 1, after:  %s" % (digest(before[1]), digest(after[1])))
    c.check(outside[0] == outside[1], "unit 0: every byte outside scion is what it was (%d bytes)" % len(outside[0]))
    c.check(before[1] == after[1], "unit 1: every byte is what it was (%d bytes)" % len(before[1]))
    c.check(after[0][lo:hi] == (pattern(hi - lo) if writes_expected else before[0][lo:hi]),
            "scion: every byte is %s (%d bytes)" % ("the pattern" if writes_expected else "what it was", hi - lo))
    c.check(counts.get(0x28, 0) + counts.get(0x88, 0) > 0, "QEMU's trace has commands in it: %s" %
            ", ".join("%02x: %d" % (op, n) for op, n in sorted(counts.items())))
    out_of_it = astray(writes, lo, hi)
    c.check(not out_of_it, "no write command outside scion's blocks%s" % ("" if not out_of_it else ": %r" % out_of_it[:5]))
    c.check(set(counts) <= READS | (WRITES | {FLUSH} if writes_expected else set()),
            "no operation that changes anything%s" % (" but WRITE and SYNCHRONIZE CACHE" if writes_expected else ""))
    c.check(all(q in (1, 3, 5) or (q == 6 and i < 8) for i, q in enumerate(queries)) and queries.count(6) <= 1,
            "no query that writes but the start's fDeviceInit (%d queries)" % len(queries))
    c.check(bool(writes) == writes_expected, "%d write commands reached the device" % len(writes))
    print("  refused, by rule: %s" % ", ".join("%s %d" % kv for kv in rules.items() if kv[1]))
    if name != "changed":
        c.check(re.search(r"ufs: guard test PASSED: (\d+) of \1 refused, each handed to the slots", log) is not None,
                "the guard's own test: every forbidden command handed to the slots was refused there")
    if name == "allowed":
        c.has(log, "ufs: guard: scion may be written: LUN 0, blocks %d..%d," % (lo // BLOCK, hi // BLOCK - 1))
        c.has(log, "ufs: own test PASSED")
        c.check(all(rules.get(r, 0) > 0 for r in ("never-sent-command", "well-known-unit", "other-unit", "partition-table",
                                                  "denied-partition", "outside-the-partition")), "every one of those rules was counted")
    elif name == "changed":
        c.has(log, "ufs: guard: STOPPED")
        c.has(log, "ufswrite: changed: opened for writing -30, written through the descriptor open before -30")
        c.check(rules.get("stopped", 0) > 0, "the write after the change was counted")
    elif name in ("noengine", "recorded"):
        why = {"noengine": "the host has no inline encryption",
               "recorded": "it has the record of a key, and ufs_native_encrypt=4 is not given"}[name]
        c.has(log, "ufs: guard: scion may be written: LUN 0, blocks %d..%d," % (lo // BLOCK, hi // BLOCK - 1))
        c.has(log, "ufs: encrypt: CLOSED: " + why)
        c.has(log, "ufswrite: kern.hakios.ufs_encrypt=closed: " + why)
        c.check(re.search(r"ufswrite: /dev/rufs_scion opened for writing: -\d+", log) is not None, "scion is not opened for writing")
        c.check(re.search(r"ufswrite: a read of scion: -\d+", log) is not None, "nor read")
    else:
        rule = "read-only" if name == "readonly" else "default-deny"
        c.check(rules.get(rule, 0) > 0, "the refused writes were counted: %s" % rule)
        c.check(re.search(r"ufswrite: /dev/rufs_scion opened for writing: -\d+", log) is not None, "scion is not opened for writing")
        if name in ("denied", "badtable", "readonly"):
            c.check(re.search(r"ufs: guard: ufs_native_allow=\S+ REFUSED", log) is not None, "the list was refused, and said so")
    if c.wrong == 0 and not os.environ.get("KEEP"):
        for path in units + [out / "Image", out / "payload.bin"]:
            path.unlink(missing_ok=True)
    return c.wrong


def main():
    names = sys.argv[1:] or list(CASES)
    unknown = [n for n in names if n not in CASES]
    if unknown:
        sys.exit("lga-ufs-write-test: no such case: %s (%s)" % (" ".join(unknown), " ".join(CASES)))
    OUT.mkdir(parents=True, exist_ok=True)
    init = build_init("ufswrite", OUT)
    wrong = {n: one(n, init) for n in names}
    bad = [n for n in names if wrong[n]]
    print("lga-ufs-write-test: %d of %d cases passed%s" % (len(names) - len(bad), len(names), ": FAILED " + " ".join(bad) if bad else ""))
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
