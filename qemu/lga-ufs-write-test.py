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
import hashlib
import os
from pathlib import Path
import re
import signal
import subprocess
import sys
import time
import zlib

TOP = Path(__file__).resolve().parents[1]
OUT = Path(os.environ.get("OUT", TOP / "out-lga-ufs-write")).resolve()
SECS = int(os.environ.get("SECS", "600"))
BLOCK = 4096
MIB = 1 << 20
UNIT0 = [("userdata", 8), ("super", 6), ("metadata", 1), ("scion", 12), ("spare", 2)]
UNIT1 = [("other", 4)]
BOOT = ["cpus=8", "bootcpu=2", "ufs_native=4", "ufs_native_soc=lga-qemu", "ufs_native_step=5"]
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
# SCSI operations that change nothing (a unit's own start, and reads), and the three that may change something
READS = {0x00, 0x03, 0x12, 0x1b, 0x25, 0x28, 0x88, 0x9e, 0xa0}
WRITES = {0x2A, 0x8A}
FLUSH = 0x35


def digest(data):
    return hashlib.sha256(data).hexdigest()


def made_up(seed, size):
    return hashlib.shake_256(seed.encode()).digest(size)


def make_unit(path, parts):
    """The unit's image; {name: (first byte, end)}."""
    subprocess.run([sys.executable, str(TOP / "tools/mkgpt.py"), str(path)] + ["%s:%d" % p for p in parts], check=True,
                   stdout=subprocess.DEVNULL)
    image = bytearray(path.read_bytes())
    first, last = (int.from_bytes(image[BLOCK + at:BLOCK + at + 8], "little") for at in (40, 48))
    image[first * BLOCK:(last + 1) * BLOCK] = made_up(path.name, (last + 1 - first) * BLOCK)
    path.write_bytes(image)
    where, table = {}, int.from_bytes(image[BLOCK + 72:BLOCK + 80], "little") * BLOCK
    for i in range(128):
        entry = image[table + 128 * i:table + 128 * (i + 1)]
        if any(entry[:16]):
            name = entry[56:128].decode("utf-16le").rstrip("\0")
            where[name] = tuple((int.from_bytes(entry[at:at + 8], "little") + (at == 40)) * BLOCK for at in (32, 40))
    return where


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


def build_init():
    given = os.environ.get("INIT")
    if given:
        return Path(given)
    init = OUT / "ufswrite"
    subprocess.run(["bash", "-c", ". ./xnu-env.sh && xnu-clang -arch arm64 -Os -static -nostdlib -ffreestanding "
                    "-fno-stack-protector -fno-builtin -Wl,-e,_start -Wl,-pagezero_size,0x100000000 -o \"$1\" "
                    "userland/src/ufswrite.c", "sh", str(init)], cwd=TOP, check=True)
    return init


def stop(top):
    """End the script and what it started: `timeout` puts QEMU into a process group of its own."""
    children = {}
    for line in subprocess.run(["ps", "-A", "-o", "pid=,ppid="], capture_output=True, text=True).stdout.splitlines():
        pid, parent = (int(n) for n in line.split())
        children.setdefault(parent, []).append(pid)
    tree = [top.pid]
    for pid in tree:
        tree += children.get(pid, [])
    for how in (signal.SIGTERM, signal.SIGKILL):
        for pid in reversed(tree):
            try:
                os.kill(pid, how)
            except ProcessLookupError:
                pass
        try:
            top.wait(20)
            return
        except subprocess.TimeoutExpired:
            pass


def run(name, init, units, change):
    """The kernel's log. change(): called when process 1 asks for the table to be changed."""
    out = OUT / name
    trace = out / "qemu.trace"
    trace.unlink(missing_ok=True)
    events = out / "events"
    events.write_text("scsi_req_parsed\nscsi_req_parsed_lba\nufs_exec_query_cmd\n")
    extra = "-trace events=%s -D %s -device ufs,id=ufs0" % (events, trace)
    for lun, path in enumerate(units):
        extra += " -drive file=%s,if=none,id=lu%d,format=raw -device ufs-lu,drive=lu%d,bus=ufs0,lun=%d" % (path, lun, lun, lun)
    env = dict(os.environ, OUT=str(out), ROOT_IMG=str(init), QEMU_CPU=os.environ.get("QEMU_CPU", "max"),
               QEMU_MEM=os.environ.get("QEMU_MEM", "4G"), QEMU_EXTRA=extra)
    env.setdefault("KERNEL", str(TOP / "hakios-kernel"))
    log = out / "kernel.log"
    with log.open("wb") as f:
        p = subprocess.Popen(["bash", str(TOP / "socs/lga/shim/qemu-test.sh"), str(SECS), "-v"] + BOOT + CASES[name], cwd=TOP,
                             env=env, stdout=f, stderr=subprocess.STDOUT)
        started = time.time()
        try:
            while p.poll() is None and time.time() - started < SECS + 60:
                text = log.read_text(errors="replace")
                if change is not None and "ufswrite: change the tables now" in text:
                    change()
                    change = None
                if re.search(r"ufswrite: DONE.*\n", text) or "Panicked task" in text or "panic(cpu" in text:
                    time.sleep(1)
                    break
                time.sleep(0.5)
        finally:
            if p.poll() is None:
                stop(p)
    return log.read_text(errors="replace"), trace.read_text(errors="replace") if trace.exists() else "", time.time() - started


def commands(trace):
    """What QEMU's units were given: ({operation: how many}, [(lun, operation, first block, bytes)] of the writes, [query opcodes])."""
    counts, writes, queries, sizes = {}, [], [], {}
    for line in trace.splitlines():
        m = re.search(r"scsi_req_parsed target \d+ lun (\d+) tag (\d+) command (\d+) dir \d+ length (\d+)", line)
        if m:
            lun, tag, op, length = (int(g) for g in m.groups())
            counts[op] = counts.get(op, 0) + 1
            sizes[lun, tag] = length
            continue
        m = re.search(r"scsi_req_parsed_lba target \d+ lun (\d+) tag (\d+) command (\d+) lba (\d+)", line)
        if m:
            lun, tag, op, lba = (int(g) for g in m.groups())
            if op in WRITES:
                writes.append((lun, op, lba, sizes[lun, tag]))
            continue
        m = re.search(r"ufs_exec_query_cmd slot \d+, opcode (?:0x)?([0-9a-f]+)", line)
        if m:
            queries.append(int(m.group(1), 16))
    return counts, writes, queries


def refusals(log):
    """The last word of the guard's own report, by rule."""
    lines = re.findall(r"ufswrite: kern\.hakios\.ufs_guard=(.*)", log)
    return {k: int(v) for k, v in re.findall(r"([a-z-]+) (\d+)", lines[-1].split(" refused ", 1)[-1])} if lines else {}


class Case:
    def __init__(self, name):
        self.name, self.wrong = name, 0

    def check(self, ok, what):
        self.wrong += not ok
        print("  %s %s" % ("ok  " if ok else "FAIL", what), flush=True)

    def has(self, log, text):
        self.check(text in log, "the log: " + text)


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

    log, trace, took = run(name, init, units, change if name == "changed" else None)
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
    astray = [w for w in writes if w[0] != 0 or w[2] * BLOCK < lo or w[2] * BLOCK + w[3] > hi]
    c.check(not astray, "no write command outside scion's blocks%s" % ("" if not astray else ": %r" % astray[:5]))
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
    init = build_init()
    wrong = {n: one(n, init) for n in names}
    bad = [n for n in names if wrong[n]]
    print("lga-ufs-write-test: %d of %d cases passed%s" % (len(names) - len(bad), len(names), ": FAILED " + " ".join(bad) if bad else ""))
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
