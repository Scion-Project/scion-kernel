<!-- SPDX-License-Identifier: MIT-0 -->
# The split, tried with Android's own kernel and tools

A virtual machine starts the stock kernel of the phone's own factory build on a disk image laid out as the Pixel 10's LUN 0, and
Android's own `make_f2fs`, `fsck.f2fs` and `resize.f2fs` work on `/data` as Android makes it: f2fs with Android's options, under a
`default-key` mapping (with a made-up key in software; the phone's keys are wrapped by its hardware). No phone takes part.

Nothing of Google's is in this directory. You bring, from your own copy of the factory image:

- `Image`: the kernel out of `boot.img` (it has the NVMe driver built in, so the image can be a disk);
- `android.cpio`: the recovery ramdisk out of `vendor_boot.img` (it holds the three tools and the libraries they need);
- `root/`: a small Linux root with Python 3, `dmsetup` and `losetup` (Alpine's minirootfs with those packages);
- `table.txt`: one line for each partition of LUN 0, in order: name and size in bytes.

| step | what it does |
|---|---|
| `make-disk.py OUT GIB table.txt` | the disk image: the table with every name; `full` for the size of a 128 GB phone, else userdata of GIB GiB and the biggest others made small |
| `vm.sh TEST DISK [LOG] [SECOND]` | starts one test; with LOG every write to DISK is recorded (QEMU's `blklogwrites`) |
| test `prepare` | the AI partition claimed for iOS, `/data` made, checksummed files, some at the very end |
| test `take` | space taken from the running volume: the kernel's ioctl, settled and checked, then the table |
| test `whole` | on a `full` disk, without cuts: 32 GiB taken (`whole:24`: 24) and given back |
| test `give` | space given back: the table, then `f2fs.py`'s `grow` |
| test `cuts` | DISK as it was before a recorded run, SECOND its record: the state after each write, and again with a random half of the writes since the last flush lost; `cuts:110:123` tries only those operations; each is started as Android does it (its check, then the mount), every file is compared, and then the space is taken for iOS, or given back to Android (both, where a write stands alone); at the end Android's check without a change has to find nothing |

What it takes from Android: `fs_mgr` runs `fsck.f2fs -a -c 10000 --debug-cache` before each mount (AOSP
`system/core/fs_mgr/fs_mgr.cpp`, `check_fs`).

## The one moment that needs help

`F2FS_IOC_RESIZE_FS` writes both superblocks with the new size and then a checkpoint. Cut between the two, the volume does not mount
(`Wrong user_block_count`), and Android's check (`-a`) and `-p` give up on it; only `fsck.f2fs -f` mends it, which Android never runs by
itself. The checkpoint is still the old one, so the old superblocks make the volume whole again. They are the first two blocks of
`userdata`, and they can be saved and written back as they lie on the medium, encrypted: the same key and block number give the
same bytes, and nobody needs the key. They only fit the old table; the new one is written after the checkpoint is whole. So: **save those two blocks just before the ioctl.** The test does it that way.
