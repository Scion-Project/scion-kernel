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

## Required validation before use

The UFS whitelist and filevol write path are not yet validated by a native kernel build,
the filevol QEMU write test, or a full audit that permits the narrowly scoped
`ufs_native_ro=0` mode. The normal read-only QEMU test does not cover them. No physical
device write test has been run. Keep physical storage tests out of scope until the
synthetic QEMU test proves in-range write/read-back, refusal outside every extent, and
unchanged bytes around the file. The extent manifest must be reacquired after Android
relocates the file, and the file must be preallocated before mapping.

The APFS file size is the volume's hard upper bound. APFS must not grow beyond that size.
The FIEMAP must be produced while `userdata` is unmounted; the exporter never writes the
file or opens the raw block device.
