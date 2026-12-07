<!-- SPDX-License-Identifier: MIT-0 -->
# File-backed system volume

The no-wipe design places a preallocated APFS container file in Android's
`userdata` filesystem. The kernel reads its FIEMAP manifest from the RAM boot image,
binds the manifest to the live GPT `userdata` entry, and exposes the file as
`/dev/filevol`. It does not mount Android or access the raw partition through the
filesystem while XNU is running.

## Current implementation

- `tools/filevol-extents.py` emits a canonical, SHA-256 protected manifest of aligned
  FIEMAP extents. It only accepts `userdata`; the kernel checks dense logical coverage,
  file size, GPT geometry, partition bounds and physical overlap before exposing the
  device.
- `FILEVOL_EXTENTS=FILE` embeds the manifest at `/share/system-extents.json` in the
  boot RAM APFS image.
- `/dev/filevol` reads are mapped through the validated extent list. `system_apfs=filevol`
  selects it as the system image; userland mounts it read-only by default.
- The in-progress write path opens a UFS whitelist for those physical extents only.
  Enabling it requires `system_apfs=filevol` and an explicitly present
  `ufs_native_ro=0`, on `lga` or `lga-qemu`. Generic `/dev/ufs_*` and `/dev/rufs_*`
  writes remain disabled. Every write is aligned, split at extent boundaries, flushed,
  and compared with a controller read-back. Errors latch the controller read-only.
- Userland mounts the file-backed APFS system read-write only when it receives that
  explicit zero value. All other system image mounts stay read-only.

## Validation status (2026-12-07, QEMU run #201)

The current evidence is limited to synthetic QEMU:

- The Frankel UFS path reaches GPT discovery.
- The bounded file-volume block test passes an in-range write/read-back/restore and refuses an unmapped LBA before issuing the request.
- The APFS image mounts read-write and the VFS root pivot completes with error 0.
- The APFS userland test reaches its create attempt. Run #201 logs APFS_TEST:CREATE_OPEN_FAIL, followed by APFS_TEST:READ_FAIL; the other filesystem checks continue and the final summary is 12 checks, 1 failed.
- The test and progress helper were targeting /share, while the trace's directory walk shows the RAM boot image's share directory at /redwood/share. After the root pivot, that is not the same path as /share on the APFS root. The test path is being moved to an existing /etc directory on the new root, and the open errno is being logged.
- The host diagnostic aggregator previously searched the disk image for progress strings but not the QEMU console log. It now checks both sources, so the next report can identify the last userland stage even if a temporary progress file is removed.

The APFS-root write/read/unlink test has NOT passed. Do not describe the file-backed APFS root as writable/validated, and do not run physical-device write tests. The QEMU result is not evidence for the Pixel's physical UFS controller. A passing run must show the APFS marker, a zero-failure check summary, and changed bytes confined entirely to the mapped APFS file extent.


The extent manifest must be reacquired after Android relocates the file, and the file
must be preallocated before mapping. The APFS file size remains its hard upper bound;
APFS must not grow beyond it. The FIEMAP must be produced while `userdata` is unmounted;
the exporter never writes the file or opens the raw block device.

The APFS file size is the volume's hard upper bound. APFS must not grow beyond that size.
The FIEMAP must be produced while `userdata` is unmounted; the exporter never writes the
file or opens the raw block device.
