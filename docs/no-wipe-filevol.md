<!-- SPDX-License-Identifier: MIT-0 -->
# File-backed iOS system volume (no-wipe design)

User decision (2026-12-05, TODO-FRANKEL.md "No-wipe system source"): the iOS 16.5 system
is a regular file inside Android's `userdata`; XNU mounts it like a disk, read-write,
without flashing or erasing any partition. This note is the implementation brief.

## Existing assets in this repository (verified)

- `drivers/storage/hakios.image.c`: an APFS container can be opened against any block
  source through `struct apfs_dev` pluggable `read`/`read_data` callbacks
  (`apfs_nx_open`, `apfs_path_lookup`, `apfs_read_file`). The file-backed volume reuses
  this glue and extends it with a write callback.
- `drivers/storage/ufs/hakios.ufshc.c` (Tensor G5): UUPI whitelist; a confined write mode
  already exists (`ufs_native_write=` names a partition and a block range, "and never
  anything else"). The file volume replaces the partition/range confinement with an
  extent-list confinement.
- `drivers/storage/ufs/hakios.ufs.c` (S9 reference path): the `ufs_write=1` confined write
  of one partition with read-back verification; the loader re-reads every write. Keep this
  verification pattern for the file volume.
- `drivers/storage/hakios.ext4.c`: a kernel-side ext4 reader of Android-mounted
  partitions (`hakios_ext4_open` with pluggable read/alloc). Long-term alternative to
  the extent list: locate the system file by path in Android's userdata. Pixel userdata
  is F2FS, so the near term uses an extent list instead; a clean-room F2FS reader is the
  long-term path (TODO-FRANKEL.md).

## New components

1. `drivers/storage/hakios.filevol.c`: a read-write block volume backed by an extent map.
   - Boot arguments: `system_extents=<lba,count>[:<lba,count>...]`,
     `system_file_size=<bytes>` (logical size), `system_file_lba_size=<4k|512>`,
     `system_file_write=1` (writes enabled at all; absent: read-only).
   - Exposes an `apfs_dev` whose `read`/`read_data`/`write` map byte offsets to the
     extents; any offset outside the mapped extents returns EROFS and is logged once.
   - Writes go through the UFS host's existing confined-write machinery; the whitelist
     gains an extent-list source (`ufshc_permitted` rejects WRITE10/WRITE16 outside the
     mapped LBAs). One request at a time, read-back verification, as `hakios.ufs.c` does.
2. Safety: the mapped extents cover only the system file; F2FS GC cannot move blocks while
   XNU runs (Android is not running); the extent map is re-acquired at every boot, so
   relocation between boots is picked up. The file must be preallocated larger than its
   content so APFS grows inside the mapped extents only.
3. Audits: `devices/frankel/audit-image.py` and `tools/frankel-audit-test.py` gain cases:
   write outside mapped extents fails; `system_file_write=1` without `ufs_native_ro=0`
   context fails; mapped extents overlapping another partition fails; a preallocated size
   smaller than `system_file_size` fails.
4. Host tool `tools/filevol-extents.py`: FIEMAP the system file while `userdata` is
   unmounted (for example from a RAM-booted recovery environment), emit absolute UFS LU
   LBAs plus a SHA-256 of the canonical map. It refuses to map any partition except
   `userdata`. At boot, the kernel will compare the recorded partition bounds against
   the live GPT before reading extents. Linux documents that using FIEMAP locations
   to access a file while its filesystem is mounted is undefined. The exporter only reads
   FIEMAP metadata; it never opens the raw block device. `FILEVOL_EXTENTS=FILE
   userland/build.sh` embeds the JSON as `/share/system-extents.json` in `root.apfs`, which
   the loader carries as the secondary RAM disk (`md1`). The existing `hakios_image_file()`
   reader can fetch this before root mount; the kernel-side schema parser and device
   initialization are still required.
5. QEMU validation first: `qemu/` gains a case that attaches a synthetic LU, passes a
   synthetic extent list, mounts the APFS container from the file volume read-write,
   writes inside it, verifies the write landed only within extents, and that an
   out-of-extent write is refused. No phone needed.
6. Root mount: wire the volume into the existing `system_apfs` mount selection so
   `system_apfs=filevol` mounts the APFS container from `hakios.filevol`; the iOS 27
   reference path stays intact.

## Order of work

a. `hakios.filevol.c` + extent-map boot args, read-only, QEMU test green.
b. Confined writes through `ufshc_permitted` + read-back, QEMU test green.
c. Audit cases green.
d. `tools/filevol-extents.py` + payload embedding.
e. Root-mount wiring; only then FIRST-TEST.md update and real-device testing.
