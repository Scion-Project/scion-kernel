#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""Boot a read-only APFS system image stored in one bounded userdata extent on synthetic QEMU UFS, with writes asked for
(ufs_native_ro=0): the write guard of the Pixel 10's flash refuses them (USERDATA is never written), and the image is read."""
import hashlib
import json
import os
from pathlib import Path
import re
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
ROOT_IMG = OUT / "root.apfs"
MANIFEST = OUT / "system-extents.json"
LOG = OUT / "filevol-qemu.log"
QEMU_LOG = LOG
BLOCK = 4096
DISK_BLOCKS = (64 * 1024 * 1024) // BLOCK
PART_START = 2048
PART_BLOCKS = 8192
FILE_BLOCKS = 0


def header(current, backup, entries_lba, first, last, disk_guid, entries_crc):
    data = bytearray(BLOCK)
    struct.pack_into("<8sIIIIQQQQ16sQIII", data, 0, b"EFI PART", 0x10000, 92, 0, 0,
                     current, backup, first, last, disk_guid, entries_lba, 128, 128, entries_crc)
    struct.pack_into("<I", data, 16, zlib.crc32(data[:92]) & 0xffffffff)
    return data


def write_manifest(file_size):
    if file_size <= 0 or file_size % BLOCK:
        raise SystemExit("filevol-write-test: APFS image size must be a positive multiple of 4096")
    blocks = file_size // BLOCK
    manifest = {
        "format": "scion-filevol-extents-v1",
        "partition_name": "userdata",
        "lba_size": BLOCK,
        "file_size": file_size,
        "partition_start_lba": PART_START,
        "partition_blocks": PART_BLOCKS,
        "extents": [{"file_lba": 0, "lba": PART_START, "blocks": blocks}],
    }
    canonical = json.dumps(manifest, sort_keys=True, separators=(",", ":")).encode("ascii")
    manifest["sha256"] = hashlib.sha256(canonical).hexdigest()
    payload = json.dumps(manifest, indent=2, sort_keys=True).encode("ascii") + b"\n"
    if len(payload) > BLOCK:
        raise SystemExit("filevol-write-test: extent manifest does not fit its fixed 4 KiB slot")
    MANIFEST.write_bytes(payload + b" " * (BLOCK - len(payload)))


def build_root():
    env = os.environ.copy()
    env.update({
        "ALONE": "1",
        "RC": "rc.alone",
        "FILEVOL_EXTENTS": str(MANIFEST),
    })
    # Build init from the current source, not a possibly stale prebuilt binary.
    env.pop("PREBUILT", None)
    result = subprocess.run(["bash", "build.sh"], cwd=TOP / "userland", env=env, check=True,
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    sys.stdout.write(result.stdout)
    if "not compiling, using the programs in prebuilt/userland" in result.stdout:
        raise SystemExit("filevol-write-test: refusing to test a stale prebuilt init; the current XNU toolchain must build userland/src/init.c")
    source = TOP / "userland" / "root.apfs"
    if not source.is_file():
        raise SystemExit("filevol-write-test: userland/build.sh did not produce root.apfs")
    shutil.copyfile(source, ROOT_IMG)


def build_self_referential_root():
    # The extent manifest is a fixed-size, uncompressed 4 KiB file in share/. That keeps the
    # APFS container size stable while its manifest is updated to describe the container itself.
    size = BLOCK
    for _ in range(3):
        write_manifest(size)
        build_root()
        actual = ROOT_IMG.stat().st_size
        if actual == size:
            return
        size = actual
    raise SystemExit("filevol-write-test: APFS image size did not stabilize after updating its extent manifest")


def make_disk():
    global FILE_BLOCKS
    size = ROOT_IMG.stat().st_size
    if size % BLOCK:
        raise SystemExit("filevol-write-test: mkapfs output is not block aligned")
    FILE_BLOCKS = size // BLOCK
    if FILE_BLOCKS == 0 or FILE_BLOCKS >= PART_BLOCKS:
        raise SystemExit("filevol-write-test: APFS image does not fit the synthetic userdata partition")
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
        f.seek(PART_START * BLOCK)
        f.write(ROOT_IMG.read_bytes())
    shutil.copyfile(DISK, BASELINE)


def run_qemu():
    env = os.environ.copy()
    env.update({
        "OUT": str(OUT / "run"),
        "ROOT_IMG": str(ROOT_IMG),
        "KERNEL": str(TOP / "hakios-kernel"),
        "QEMU_CPU": "max",
        "QEMU_MEM": "7G",
        "QEMU_EXTRA": "-drive file=%s,if=none,id=lu0,format=raw -device ufs,id=ufs0 -device ufs-lu,drive=lu0,bus=ufs0,lun=0" % DISK,
    })
    cmd = ["bash", str(TOP / "socs" / "lga" / "shim" / "qemu-test.sh"), "60", "-v",
           "cpus=8", "bootcpu=7", "core0=2", "small_cores_after=0", "ufs_native=4", "ufs_native_soc=lga-qemu",
           "ufs_native_ro=0", "ufs_native_step=5", "system_apfs=filevol", "filevol_qemu_test=1",
           ]
    with LOG.open("wb") as out:
        subprocess.run(cmd, cwd=TOP, env=env, stdout=out, stderr=subprocess.STDOUT, check=True)
    log_path = QEMU_LOG if QEMU_LOG.is_file() else LOG
    log = log_path.read_text(errors="replace")
    required = (
        "ufs: own: lga-qemu: step 5 of 5",
        "ufs: guard: no file volume in USERDATA is written",
        "filevol: ufs_native_ro=0 asked for writes and the controller's driver refused them: read only",
        "filevol: /dev/filevol is read only",
        "[ ok ] mount the file-backed system image read-only",
        "[ ok ] the system image is the root, this image on /redwood",
        "FILEVOL-APFS-TEST: PASS read-only APFS root refuses create with EROFS",
        "kernel returned: log at",
    )
    missing = [marker for marker in required if marker not in log]
    if missing or not re.search(r"=== \d+ checks, 0 failed ===", log):
        print("filevol-write-test: missing required kernel evidence: " + repr(missing), file=sys.stderr)
        print("filevol-write-test: QEMU guest log (last 260 lines):", file=sys.stderr)
        for line in log.splitlines()[-260:]:
            print(line, file=sys.stderr)
    if "Panicked task" in log:
        print("filevol-write-test: XNU panicked before the loader returned", file=sys.stderr)
    return missing


def verify_disk(missing):
    before, after = BASELINE.read_bytes(), DISK.read_bytes()
    start, end = PART_START * BLOCK, (PART_START + FILE_BLOCKS) * BLOCK
    changed = 0
    outside = 0
    first = last = None
    for i, (a, b) in enumerate(zip(before, after)):
        if a != b:
            changed += 1
            first = i if first is None else first
            last = i
            if not start <= i < end:
                outside += 1
    progress_names = [
        "INIT:ROOT_READY", "INIT:TEST_FILES_BEGIN", "TEST_FILES:BEGIN",
        "TEST_FILES:LIST_DONE", "TEST_FILES:DYLD_STAT_DONE",
        "TEST_FILES:APFS_READONLY_BEGIN", "APFS_TEST:BEGIN",
        "APFS_TEST:READONLY_REFUSAL", "APFS_TEST:UNEXPECTED_ERRNO",
        "APFS_TEST:WRITE_WAS_ALLOWED", "TEST_FILES:APFS_READONLY_DONE",
        "TEST_FILES:PATTERN_READ_DONE", "TEST_FILES:MMAP_DONE",
        "INIT:TEST_FILES_DONE", "INIT:BEFORE_RC", "INIT:AFTER_RC",
    ]
    log = LOG.read_text(errors="replace") if LOG.exists() else ""
    evidence = after + log.encode("utf-8", errors="replace")
    found = [name for name in progress_names if name.encode("ascii") in evidence]
    report = {
        "missing_required_markers": missing,
        "final_check_summary_present": bool(re.search(r"=== \d+ checks, 0 failed ===", log)),
        "disk_size": len(after),
        "changed_bytes": changed,
        "disk_unchanged": changed == 0,
        "changed_first_offset": first,
        "changed_last_offset": last,
        "mapped_extent_start": start,
        "mapped_extent_end_exclusive": end,
        "changed_bytes_outside_extent": outside,
        "userland_progress_markers_found": found,
        "root_apfs_size": ROOT_IMG.stat().st_size if ROOT_IMG.exists() else None,
    }
    (OUT / "filevol-diagnostics.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print("filevol-write-test: diagnostic evidence: " + json.dumps(report, sort_keys=True))
    if outside:
        raise SystemExit("filevol-write-test: changed disk bytes fall outside the mapped APFS file extent")
    if changed:
        raise SystemExit("filevol-write-test: something changed the synthetic disk image")
    if missing or not report["final_check_summary_present"]:
        raise SystemExit("filevol-write-test: read-only APFS root integration did not pass; see " + str(LOG))
    print("filevol-write-test: synthetic QEMU UFS unchanged with writes asked for and refused, and read-only APFS test")


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    build_self_referential_root()
    make_disk()
    missing = run_qemu()
    verify_disk(missing)


if __name__ == "__main__":
    main()
