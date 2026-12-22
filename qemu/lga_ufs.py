# SPDX-License-Identifier: MIT-0
"""What the tests of the Pixel 10's UFS writes share (lga-ufs-write-test.py, lga-ufs-root-test.py): a made-up phone's disk, one start
of the kernel over it in QEMU as on the phone (socs/lga/shim/qemu-test.sh), and what QEMU's own trace says the disk was told.

env:   KERNEL (hakios-kernel at the top: make frankel_ufs_defconfig, then tools/make-kernel.sh), QEMU_CPU (max), QEMU_MEM (4G)
"""
import hashlib
import os
from pathlib import Path
import re
import signal
import subprocess
import sys
import time

TOP = Path(__file__).resolve().parents[1]
BLOCK = 4096
BOOT = ["cpus=8", "bootcpu=2", "ufs_native=4", "ufs_native_soc=lga-qemu", "ufs_native_step=5"]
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


def build_init(name, out):
    """userland/src/NAME.c as a static process 1 (xnu-env.sh's compiler), or INIT if it was given."""
    given = os.environ.get("INIT")
    if given:
        return Path(given)
    init = out / name
    subprocess.run(["bash", "-c", ". ./xnu-env.sh && xnu-clang -arch arm64 -Os -static -nostdlib -ffreestanding "
                    "-fno-stack-protector -fno-builtin -Wl,-e,_start -Wl,-pagezero_size,0x100000000 -o \"$1\" "
                    "\"userland/src/$2.c\"", "sh", str(init), name], cwd=TOP, check=True)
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


def run(out, root, units, args, secs, on=None, until=r": DONE.*\n"):
    """One start: (the kernel's log, QEMU's trace, its seconds). The machine is ended once process 1 says `until`, or goes by
    itself (until=None: it has to). on=(text, do): do() once, when the log has the text."""
    trace = out / "qemu.trace"
    trace.unlink(missing_ok=True)
    events = out / "events"
    events.write_text("scsi_req_parsed\nscsi_req_parsed_lba\nufs_exec_query_cmd\n")
    extra = "-trace events=%s -D %s -device ufs,id=ufs0" % (events, trace)
    for lun, path in enumerate(units):
        extra += " -drive file=%s,if=none,id=lu%d,format=raw -device ufs-lu,drive=lu%d,bus=ufs0,lun=%d" % (path, lun, lun, lun)
    env = dict(os.environ, OUT=str(out), ROOT_IMG=str(root), QEMU_CPU=os.environ.get("QEMU_CPU", "max"),
               QEMU_MEM=os.environ.get("QEMU_MEM", "4G"), QEMU_EXTRA=extra)
    env.setdefault("KERNEL", str(TOP / "hakios-kernel"))
    log = out / "kernel.log"
    with log.open("wb") as f:
        p = subprocess.Popen(["bash", str(TOP / "socs/lga/shim/qemu-test.sh"), str(secs), "-v"] + BOOT + args, cwd=TOP,
                             env=env, stdout=f, stderr=subprocess.STDOUT)
        started = time.time()
        try:
            while p.poll() is None and time.time() - started < secs + 60:
                text = log.read_text(errors="replace")
                if on is not None and on[0] in text:
                    on[1]()
                    on = None
                if until is not None and re.search(until, text) or "Panicked task" in text or "panic(cpu" in text:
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


def astray(writes, lo, hi):
    """The writes that are not, whole, in bytes [lo, hi) of unit 0."""
    return [w for w in writes if w[0] != 0 or w[2] * BLOCK < lo or w[2] * BLOCK + w[3] > hi]


def refusals(log):
    """The last word of the guard's own report, by rule."""
    lines = re.findall(r": kern\.hakios\.ufs_guard=(.*)", log)
    return {k: int(v) for k, v in re.findall(r"([a-z-]+) (\d+)", lines[-1].split(" refused ", 1)[-1])} if lines else {}


class Case:
    """What one case is to show, said as it goes."""

    def __init__(self, name):
        self.name, self.wrong = name, 0

    def check(self, ok, what):
        self.wrong += not ok
        print("  %s %s" % ("ok  " if ok else "FAIL", what), flush=True)

    def has(self, log, text):
        self.check(text in log, "the log: " + text)
