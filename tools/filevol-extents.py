#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""Export a dense FIEMAP map for the Frankel system image file.

Run only while the userdata filesystem is offline (for example from a RAM boot):
  tools/filevol-extents.py SYSTEM_FILE --partition-start-lba LBA --partition-blocks COUNT

The output JSON uses absolute UFS LU LBAs. It is metadata for the boot payload, not a
writer: this program never opens the block device and never changes the image file.
"""
import argparse
import fcntl
import hashlib
import json
import os
import stat
import struct
import sys

FIEMAP_IOCTL = 0xC020660B       # _IOWR('f', 11, struct fiemap), Linux UAPI
FIEMAP_EXTENT_LAST = 0x00000001
FIEMAP_EXTENT_UNWRITTEN = 0x00000800
FIEMAP_HEADER = struct.Struct("=QQIIII")
FIEMAP_EXTENT = struct.Struct("=QQQQQIIII")
MAX_EXTENTS_PER_CALL = 128
MAX_EXTENTS = 65536
U64_MAX = (1 << 64) - 1


class MapError(ValueError):
    pass


def _fiemap(fd, start, length, count=MAX_EXTENTS_PER_CALL):
    """Return one bounded FIEMAP batch; separated for deterministic ioctl tests."""
    buf = bytearray(FIEMAP_HEADER.size + count * FIEMAP_EXTENT.size)
    # Do not request FIEMAP_FLAG_SYNC: the exporter is metadata-only and must not trigger
    # writeback on the filesystem it is inspecting.
    FIEMAP_HEADER.pack_into(buf, 0, start, length, 0, 0, count, 0)
    fcntl.ioctl(fd, FIEMAP_IOCTL, buf, True)
    _, _, _, mapped, _, _ = FIEMAP_HEADER.unpack_from(buf)
    if mapped > count:
        raise MapError("kernel returned more FIEMAP extents than the buffer holds")
    result = []
    off = FIEMAP_HEADER.size
    for _ in range(mapped):
        logical, physical, extent_len, _, _, flags, r0, r1, r2 = FIEMAP_EXTENT.unpack_from(buf, off)
        off += FIEMAP_EXTENT.size
        if r0 or r1 or r2:
            raise MapError("FIEMAP extent has nonzero reserved fields")
        result.append((logical, physical, extent_len, flags))
    return result


def build_map(fd, file_size, partition_start_lba, partition_blocks, lba_size=4096,
              partition_name="userdata"):
    """Build and validate a dense byte-for-byte mapping of the file to UFS LBAs."""
    if partition_name != "userdata":
        raise MapError("the Frankel system file must be inside the userdata partition")
    if lba_size <= 0 or file_size <= 0 or file_size % lba_size:
        raise MapError("file size must be nonzero and aligned to the UFS logical block size")
    if partition_start_lba < 0 or partition_blocks <= 0:
        raise MapError("partition start and size must be supplied as valid positive values")
    part_end = partition_start_lba + partition_blocks
    if part_end > U64_MAX:
        raise MapError("partition LBA range overflows uint64")

    raw = []
    logical_next = 0
    query_start = 0
    while True:
        batch = _fiemap(fd, query_start, U64_MAX - query_start)
        if not batch:
            break
        saw_last = False
        for logical, physical, length, flags in batch:
            if length == 0 or logical > U64_MAX - length or physical > U64_MAX - length:
                raise MapError("FIEMAP returned an empty or overflowing extent")
            end = logical + length
            if end <= logical_next:
                raise MapError("FIEMAP extents are duplicated or out of order")
            if logical != logical_next:
                raise MapError("FIEMAP map has a hole or does not begin at file offset zero")
            allowed = FIEMAP_EXTENT_LAST | FIEMAP_EXTENT_UNWRITTEN
            if flags & ~allowed:
                raise MapError("FIEMAP extent has unsafe/unsupported flags 0x%x" % flags)
            if logical % lba_size or physical % lba_size or length % lba_size:
                raise MapError("FIEMAP extent is not aligned to the UFS logical block size")
            # Trim a final filesystem allocation that extends past st_size.
            used_end = min(end, file_size)
            used_len = used_end - logical
            if used_len:
                lba = partition_start_lba + physical // lba_size
                blocks = used_len // lba_size
                if lba < partition_start_lba or lba + blocks > part_end:
                    raise MapError("mapped file extent falls outside the declared userdata partition")
                raw.append([logical // lba_size, lba, blocks])
                logical_next = used_end
            if flags & FIEMAP_EXTENT_LAST:
                saw_last = True
                break
            query_start = end
        if logical_next >= file_size:
            break
        if saw_last:
            break
        if not batch or query_start <= batch[-1][0]:
            raise MapError("FIEMAP did not advance while mapping the file")
        if len(raw) > MAX_EXTENTS:
            raise MapError("file has too many extents for the supported payload format")
    if logical_next != file_size:
        raise MapError("FIEMAP does not cover the complete logical file size")

    # Merge adjacent blocks, then reject aliases. A duplicated physical range would let writes
    # to one part of the virtual disk overwrite another part of the file.
    extents = []
    for logical, lba, blocks in raw:
        if extents and extents[-1][0] + extents[-1][2] == logical and extents[-1][1] + extents[-1][2] == lba:
            extents[-1][2] += blocks
        else:
            extents.append([logical, lba, blocks])
    physical_ranges = sorted((lba, lba + blocks) for _, lba, blocks in extents)
    if any(physical_ranges[i][0] < physical_ranges[i - 1][1] for i in range(1, len(physical_ranges))):
        raise MapError("FIEMAP physical extents overlap each other")

    manifest = {
        "format": "scion-filevol-extents-v1",
        "partition_name": partition_name,
        "lba_size": lba_size,
        "file_size": file_size,
        "partition_start_lba": partition_start_lba,
        "partition_blocks": partition_blocks,
        "extents": [{"file_lba": logical, "lba": lba, "blocks": blocks}
                    for logical, lba, blocks in extents],
    }
    canonical = json.dumps(manifest, sort_keys=True, separators=(",", ":")).encode("ascii")
    manifest["sha256"] = hashlib.sha256(canonical).hexdigest()
    return manifest


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("file", help="preallocated system image file (userdata must be unmounted)")
    ap.add_argument("--partition-start-lba", required=True, type=int,
                    help="userdata partition's first LBA on the UFS logical unit")
    ap.add_argument("--partition-blocks", required=True, type=int,
                    help="userdata partition length in UFS logical blocks")
    ap.add_argument("--partition-name", default="userdata",
                    help="must be userdata (default: userdata; other partitions are refused)")
    ap.add_argument("--lba-size", type=int, default=4096, help="UFS logical block size (default: 4096)")
    ap.add_argument("-o", "--output", help="write JSON here; default is stdout")
    args = ap.parse_args(argv)
    try:
        with open(args.file, "rb", buffering=0) as source:
            st = os.fstat(source.fileno())
            if not stat.S_ISREG(st.st_mode):
                raise MapError("input must be a regular file")
            result = build_map(source.fileno(), st.st_size, args.partition_start_lba,
                               args.partition_blocks, args.lba_size, args.partition_name)
        rendered = json.dumps(result, indent=2, sort_keys=True) + "\n"
        if args.output:
            if os.path.exists(args.output) and os.path.samefile(args.file, args.output):
                raise MapError("output path refers to the input system image")
            if os.path.realpath(args.output) == os.path.realpath(args.file):
                raise MapError("output path resolves to the input system image")
            with open(args.output, "w", encoding="utf-8") as out:
                out.write(rendered)
        else:
            sys.stdout.write(rendered)
    except (OSError, MapError) as exc:
        ap.error(str(exc))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
