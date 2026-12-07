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

## Validation status (2026-12-07, QEMU run #202)

The current evidence is limited to synthetic QEMU:

- The Frankel UFS path reaches GPT discovery.
- The bounded file-volume block test passes an in-range write/read-back/restore and refuses an unmapped LBA before issuing the request.
- The APFS image mounts successfully and the VFS root pivot completes with error 0.
- The APFS VFS in this XNU fork deliberately mounts every APFS volume read-only: apfs_vfsops.c sets MNT_RDONLY | MNT_LOCAL, and the vnode operation table has no write/create/unlink implementation. apfs_write.c contains an in-place helper that is not connected to VFS; the mount's device write callback is NULL, and that helper cannot create or unlink files.
- Run #202 returned EROFS for a create request on the APFS root. This is the intended current behavior, not a UFS/filevol failure. The earlier test incorrectly expected APFS create/write/read/unlink to work.
- The corrected QEMU test verifies the EROFS refusal and requires the complete synthetic disk image to be byte-for-byte unchanged after the bounded UFS write/read-back/restore test.

Do not describe APFS file creation, modification or unlink as implemented. The file-volume block device can write only within its manifest-validated extents when explicitly enabled; the APFS filesystem layered on it remains read-only. No physical-device write test has been run. A writable APFS implementation would need a VFS write operation, a device write callback, cache invalidation and, for create/unlink, a complete transactional metadata writer including the space manager and checkpoint map. Persistent runtime state remains on the separately audited bounded var_store path until then.


The extent manifest must be reacquired after Android relocates the file, and the file
must be preallocated before mapping. The APFS file size remains its hard upper bound;
APFS must not grow beyond it. The FIEMAP must be produced while `userdata` is unmounted;
the exporter never writes the file or opens the raw block device.

The APFS file size is the volume's hard upper bound. APFS must not grow beyond that size.
The FIEMAP must be produced while `userdata` is unmounted; the exporter never writes the
file or opens the raw block device.
