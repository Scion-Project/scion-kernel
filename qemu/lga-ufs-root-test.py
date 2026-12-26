#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""The root on the Pixel 10's UFS, mounted read-write, in QEMU: rd=ufsroot0 on a partition the write guard allows.

usage: qemu/lga-ufs-root-test.py
env:   KERNEL, QEMU_CPU, QEMU_MEM (qemu/lga_ufs.py), OUT (out-lga-ufs-root), SECS (300, for one start), INIT (a built
       userland/src/ufsroot.c; made with xnu-env.sh's compiler otherwise)
needs: mkfs.hfsplus and fsck.hfsplus (hfsprogs)

The disk is the made-up phone of lga-ufs-write-test.py, with a partition ios_root that holds an empty, journaled HFS Plus volume.
Nothing makes, moves or resizes a partition. The kernel starts over the one disk again and again, process 1 (userland/src/ufsroot.c)
off a RAM disk the first time and off ios_root from then on:

  fill      ios_root mounted from the RAM disk's process 1, and made a root
  rootrw    rootrw=1, the root read-write from the start; files written by eight processes; reboot(2)
  update    the root read only, then `mount -uw /` by the device's path, as iOS's mount_hfs does in mount-phase-1; files
            written; the machine ended as it stands
  replay    rootrw=1 over the volume nobody unmounted: every file of the two before is there; more written; reboot(2)
  readonly  ufs_native_ro=1 beside the list: the root is read only and stays so
  nolist    no list: the same
  refused   rootrw=1 beside ufs_native_ro=1: no root, and the kernel says so and stops; never a root whose writes are lost
  unlisted  rootrw=1 with no list: the same

After every start: each byte of the disk outside ios_root is what it was (SHA-256), and QEMU's own trace has no write outside it,
none at all in the last four. After each reboot(2) the volume is marked as unmounted, and after it and at the end fsck.hfsplus
finds nothing wrong. A machine ended as it stands has lost no write QEMU's disk had taken: this is no test of a power loss.
"""
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

from lga_ufs import BLOCK, FLUSH, READS, TOP, WRITES, Case, astray, build_init, commands, digest, make_unit, refusals, run

OUT = Path(os.environ.get("OUT", TOP / "out-lga-ufs-root")).resolve()
SECS = int(os.environ.get("SECS", "300"))
ROOT, ROOT_MB = "ios_root", 128          # (a smaller one gets a 512 KB journal from mkfs.hfsplus, which XNU refuses at 4 KB sectors)
UNIT0 = [("userdata", 8), ("super", 6), (ROOT, ROOT_MB), ("spare", 2)]
UNIT1 = [("other", 4)]
LIST = "ufs_native_allow=" + ROOT
FROM = ["rd=ufsroot0", "ufs_root=" + ROOT]
UNMOUNTED = 1 << 8                      # kHFSVolumeUnmountedBit of the volume header's attributes
# how a start ends: process 1 calls reboot(2), the machine is ended as it stands, the kernel stops by itself with no root
REBOOT, CUT, NO_ROOT = r"ufsroot: reboot: .*\n", r"ufsroot: DONE.*\n", r"UFS root ufsroot0 unavailable: 30"
# (name, arguments, writes expected, its end), in this order: each finds what the ones before left
STARTS = [
    ("fill", [LIST, "ufsroot_fill=1"], True, REBOOT),
    ("rootrw", FROM + [LIST, "rootrw=1"], True, REBOOT),
    ("update", FROM + [LIST, "ufsroot_have=1", "ufsroot_uw=1"], True, CUT),
    ("replay", FROM + [LIST, "rootrw=1", "ufsroot_have=2"], True, REBOOT),
    ("readonly", FROM + [LIST, "ufs_native_ro=1", "ufsroot_have=3", "ufsroot_ro=1"], False, REBOOT),
    ("nolist", FROM + ["ufsroot_have=3", "ufsroot_ro=1"], False, REBOOT),
    ("refused", FROM + [LIST, "ufs_native_ro=1", "rootrw=1"], False, NO_ROOT),
    ("unlisted", FROM + ["rootrw=1"], False, NO_ROOT),
]


def make_disk():
    """The two units, ios_root an empty volume; (paths, first byte of ios_root, its end)."""
    units = [OUT / "lu0.img", OUT / "lu1.img"]
    lo, hi = make_unit(units[0], UNIT0)[ROOT]
    make_unit(units[1], UNIT1)
    volume = OUT / "volume.img"
    with volume.open("wb") as f:
        f.truncate(hi - lo)
    subprocess.run(["mkfs.hfsplus", "-J", "-s", "-b", str(BLOCK), "-U", "0", "-G", "0", "-M", "755", "-v", "IOSROOT", str(volume)], check=True,
                   stdout=subprocess.DEVNULL)
    with units[0].open("r+b") as f:
        f.seek(lo)
        f.write(volume.read_bytes())
    return units, lo, hi


def make_ramdisk(init):
    """The root the first start has: /sbin/launchd, and the two directories process 1 mounts on."""
    tree = OUT / "ramdisk"
    shutil.rmtree(tree, ignore_errors=True)
    for name in ("dev", "mnt", "sbin"):
        (tree / name).mkdir(parents=True)
    shutil.copy(init, tree / "sbin/launchd")
    (tree / "sbin/launchd").chmod(0o755)
    image = OUT / "ramdisk.apfs"
    subprocess.run([sys.executable, str(TOP / "tools/apfs/mkapfs.py"), "-o", str(image), "Root=%s" % tree], check=True,
                   stdout=subprocess.DEVNULL)
    return image


def look_at_volume(c, volume):
    """The volume as this computer finds it, once it was unmounted."""
    c.check(int.from_bytes(volume[1024 + 4:1024 + 8], "big") & UNMOUNTED != 0, "the volume is marked as unmounted")
    path = OUT / "volume.img"
    path.write_bytes(volume)
    done = subprocess.run(["fsck.hfsplus", "-n", "-f", str(path)], capture_output=True, text=True)
    said = (done.stdout + done.stderr).strip().splitlines()
    c.check(done.returncode == 0, "fsck.hfsplus: %s" % (said[-1].strip("* ") if said else "nothing said"))


def one(name, args, writing, end, root, units, lo, hi):
    c = Case(name)
    out = OUT / name
    out.mkdir(parents=True, exist_ok=True)
    args = args + (["ufsroot_restart=1"] if end == REBOOT else [])
    print("%s: %s" % (name, " ".join(args)), flush=True)
    before = [u.read_bytes() for u in units]
    log, trace, took = run(out, root, units, args, SECS, until=end)
    after = [u.read_bytes() for u in units]
    counts, writes, queries = commands(trace)
    rules = refusals(log)

    if end == NO_ROOT:
        c.check("ufsroot: started" not in log, "no process 1 (%d s)" % took)
        c.has(log, "ufs: rootrw=1, and %s may not be written" % ROOT)
        c.has(log, "UFS root ufsroot0 unavailable: 30")
    else:
        c.check("ufsroot: DONE, nothing wrong" in log, "process 1 found nothing wrong (%d s)" % took)
    # (once each: the loader says the kernel's log again after a restart)
    for said in dict.fromkeys(re.findall(r"ufsroot: (?!DONE|started|kern)(.*\S)", log)):
        print("       %s" % said)
    outside = [image[0][:lo] + image[0][hi:] for image in (before, after)]
    print("  sha256 of unit 0 outside %s, before: %s" % (ROOT, digest(outside[0])))
    print("  sha256 of unit 0 outside %s, after:  %s" % (ROOT, digest(outside[1])))
    c.check(outside[0] == outside[1], "unit 0: every byte outside %s is what it was (%d bytes)" % (ROOT, len(outside[0])))
    c.check(before[1] == after[1], "unit 1: every byte is what it was (%d bytes)" % len(before[1]))
    c.check(counts.get(0x28, 0) + counts.get(0x88, 0) > 0, "QEMU's trace has commands in it: %s" %
            ", ".join("%02x: %d" % (op, n) for op, n in sorted(counts.items())))
    c.check(not astray(writes, lo, hi), "no write command outside %s's blocks" % ROOT)
    c.check(set(counts) <= READS | (WRITES | {FLUSH} if writing else set()),
            "no operation that changes anything%s" % (" but WRITE and SYNCHRONIZE CACHE" if writing else ""))
    c.check(all(q in (1, 3, 5) or (q == 6 and i < 8) for i, q in enumerate(queries)) and queries.count(6) <= 1,
            "no query that writes but the start's fDeviceInit (%d queries)" % len(queries))
    c.check(bool(writes) == writing, "%d write commands reached the device" % len(writes))
    if not writing:
        c.check(before[0] == after[0], "%s: every byte is what it was" % ROOT)
    if name != "fill" and end != NO_ROOT:
        c.has(log, "ufs: root on the partition %s: found (0)" % ROOT)
        c.has(log, "BSD root: ufsroot0")
    if name == "replay":
        c.has(log, "journal replay done")
    print("  refused, by rule: %s" % (", ".join("%s %d" % kv for kv in rules.items() if kv[1]) or "nothing"))
    if end != CUT:
        look_at_volume(c, after[0][lo:hi])
    for path in (out / "Image", out / "payload.bin"):
        path.unlink(missing_ok=True)
    return c.wrong


def main():
    if len(sys.argv) > 1:
        sys.exit(__doc__)
    missing = [tool for tool in ("mkfs.hfsplus", "fsck.hfsplus") if shutil.which(tool) is None]
    if missing:
        sys.exit("lga-ufs-root-test: %s not found (hfsprogs)" % " and ".join(missing))
    OUT.mkdir(parents=True, exist_ok=True)
    init = build_init("ufsroot", OUT)
    ramdisk = make_ramdisk(init)
    units, lo, hi = make_disk()
    bad = []
    for name, args, writing, end in STARTS:
        # (the loader wants a RAM disk whatever the root is; with rd=ufsroot0 the kernel leaves it alone)
        if one(name, args, writing, end, ramdisk, units, lo, hi):
            bad.append(name)
            break                       # the next ones start from what this one left
    if not bad and not os.environ.get("KEEP"):
        for path in units + [OUT / "volume.img"]:
            path.unlink(missing_ok=True)
    print("lga-ufs-root-test: %s" % ("FAILED at " + bad[0] if bad else "%d of %d starts passed" % (len(STARTS), len(STARTS))))
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
