#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""Exercise the explicit filevol writer against a synthetic QEMU UFS disk only."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import uuid
import zlib

TOP = Path(__file__).resolve().parents[1]
OUT = Path(os.environ.get("OUT", TOP / "out-frankel-filevol-qemu")).resolve()
DISK = OUT / "ufs-lun0.img"
BASELINE = OUT / "ufs-lun0.before.img"
ROOT = OUT / "ram-root"
ROOT_IMG = OUT / "root.apfs"
LOG = OUT / "filevol-qemu.log"
BLOCK = 4096
DISK_BLOCKS = (64 * 1024 * 1024) // BLOCK
PART_START = 2048
PART_BLOCKS = 8
FILE_BLOCKS = 1


def header(current, backup, entries_lba, first, last, disk_guid, entries_crc):
    data = bytearray(BLOCK)
    struct.pack_into("<8sIIIIQQQQ16sQIII", data, 0, b"EFI PART", 0x10000, 92, 0, 0,
                     current, backup, first, last, disk_guid, entries_lba, 128, 128, entries_crc)
    struct.pack_into("<I", data, 16, zlib.crc32(data[:92]) & 0xffffffff)
    return data


def make_disk():
    OUT.mkdir(parents=True, exist_ok=True)
    with DISK.open("wb") as f:
        f.truncate(DISK_BLOCKS * BLOCK)
    disk_guid = uuid.uuid4().bytes_le
    entries = bytearray(128 * 128)
    type_guid = uuid.UUID("ebd0a0a2-b9e5-4433-87c0-68b6b72699c7").bytes_le
    unique_guid = uuid.uuid4().bytes_le
    name = "userdata".encode("utf-16le").ljust(72, b"\0")
    struct.pack_into("<16s16sQQQ72s", entries, 0, type_guid, unique_guid, PART_START,
                     PART_START + PART_BLOCKS - 1, 0, name)
    table_crc = zlib.crc32(entries) & 0xffffffff
    backup_table_lba = DISK_BLOCKS - 5
    first_usable, last_usable = 6, DISK_BLOCKS - 6
    with DISK.open("r+b") as f:
        mbr = bytearray(BLOCK)
        mbr[446 + 4] = 0xee
        struct.pack_into("<II", mbr, 446 + 8, 1, min(DISK_BLOCKS - 1, 0xffffffff))
        mbr[510:512] = b"\x55\xaa"
        f.seek(0); f.write(mbr)
        f.seek(2 * BLOCK); f.write(entries)
        f.seek(backup_table_lba * BLOCK); f.write(entries)
        f.seek(BLOCK); f.write(header(1, DISK_BLOCKS - 1, 2, first_usable, last_usable, disk_guid, table_crc))
        f.seek((DISK_BLOCKS - 1) * BLOCK)
        f.write(header(DISK_BLOCKS - 1, 1, backup_table_lba, first_usable, last_usable, disk_guid, table_crc))
    shutil.copyfile(DISK, BASELINE)


def make_payload():
    manifest = {
        "format": "scion-filevol-extents-v1",
        "partition_name": "userdata",
        "lba_size": BLOCK,
        "file_size": FILE_BLOCKS * BLOCK,
        "partition_start_lba": PART_START,
        "partition_blocks": PART_BLOCKS,
        "extents": [{"file_lba": 0, "lba": PART_START, "blocks": FILE_BLOCKS}],
    }
    canonical = json.dumps(manifest, sort_keys=True, separators=(",", ":")).encode("ascii")
    manifest["sha256"] = hashlib.sha256(canonical).hexdigest()
    ROOT.mkdir(parents=True, exist_ok=True)
    (ROOT / "share").mkdir(exist_ok=True)
    (ROOT / "sbin").mkdir(exist_ok=True)
    (ROOT / "share" / "system-extents.json").write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n")
    launchd = TOP / "userland" / "hello"
    if not launchd.is_file():
        raise SystemExit("filevol-write-test: userland/hello is missing; build it first")
    shutil.copyfile(launchd, ROOT / "sbin" / "launchd")
    os.chmod(ROOT / "sbin" / "launchd", 0o755)
    subprocess.run([sys.executable, str(TOP / "tools" / "apfs" / "mkapfs.py"), "-o", str(ROOT_IMG),
                    "redwood=" + str(ROOT)], check=True)


def run_qemu():
    env = os.environ.copy()
    env.update({
        "OUT": str(OUT / "run"),
        "ROOT_IMG": str(ROOT_IMG),
        "KERNEL": str(TOP / "hakios-kernel"),
        "QEMU_EXTRA": "-drive file=%s,if=none,id=lu0,format=raw -device ufs,id=ufs0 -device ufs-lu,drive=lu0,bus=ufs0,lun=0" % DISK,
    })
    cmd = ["bash", str(TOP / "socs" / "lga" / "shim" / "qemu-test.sh"), "30",
           "cpus=8", "bootcpu=2", "hello_wait=90", "ufs_native=4", "ufs_native_soc=lga-qemu",
           "ufs_native_ro=0", "ufs_native_step=5", "system_apfs=filevol", "filevol_qemu_test=1"]
    with LOG.open("wb") as out:
        subprocess.run(cmd, cwd=TOP, env=env, stdout=out, stderr=subprocess.STDOUT, check=True)
    log = LOG.read_text(errors="replace")
    required = (
        "ufs: own: lga-qemu: step 5 of 5",
        "filevol: /dev/filevol is writable within mapped extents",
        "FILEVOL-QEMU-TEST: PASS in-range write/read-back and unmapped LBA ",
    )
    missing = [marker for marker in required if marker not in log]
    if missing or "no usable userdata GPT partition" in log:
        print("filevol-write-test: missing required kernel evidence: " + repr(missing), file=sys.stderr)
        print("filevol-write-test: QEMU guest log (last 240 lines):", file=sys.stderr)
        for line in log.splitlines()[-240:]:
            print(line, file=sys.stderr)
        raise SystemExit("filevol-write-test: full GPT-backed writable filevol validation did not pass; see " + str(LOG))


def verify_disk():
    before, after = BASELINE.read_bytes(), DISK.read_bytes()
    start, end = PART_START * BLOCK, (PART_START + FILE_BLOCKS) * BLOCK
    changed = False
    for i, (a, b) in enumerate(zip(before, after)):
        if a != b:
            if not start <= i < end:
                raise SystemExit("filevol-write-test: changed disk bytes fall outside the mapped file extent")
            changed = True
    if not changed:
        raise SystemExit("filevol-write-test: no bytes changed in the mapped file extent")
    expected = bytearray((i * 7 + 3) & 0xff for i in range(BLOCK))
    expected[:23] = b"SCION-FILEVOL-QEMU-TEST"
    if after[start:end] != expected:
        raise SystemExit("filevol-write-test: QEMU disk does not contain the expected read-back payload")
    print("filevol-write-test: synthetic QEMU UFS changed only the one mapped 4 KiB file extent")


def main():
    make_disk()
    make_payload()
    run_qemu()
    verify_disk()


if __name__ == "__main__":
    main()
