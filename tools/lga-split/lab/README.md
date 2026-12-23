<!-- SPDX-License-Identifier: MIT-0 -->
# The split, tried with Android's own kernel and tools

A virtual machine starts the stock kernel of the phone's own factory build on a disk image laid out as the Pixel 10's LUN 0, and
Android's own `make_f2fs` and `fsck.f2fs` work on `/data` as Android makes it: f2fs with Android's options, under a
`default-key` mapping (with a made-up key in software; the phone's keys are wrapped by its hardware). No phone takes part.

Nothing of Google's is in this directory. You bring, from your own copy of the factory image:

- `Image`: the kernel out of `boot.img` (it has the drivers for QEMU's UFS and NVMe devices built in);
- `android.cpio`: the recovery ramdisk out of `vendor_boot.img` (it holds these tools, Android's shell and toybox, and the libraries they need);
- `userdata_exp.ai.img` out of the factory image's inner zip, if the AI partition shall hold what the phone's does (6.4 GB on the disk);
- `root/`: a small Linux root with Python 3, `dmsetup` and `losetup` (Alpine's minirootfs with those packages).

| step | what it does |
|---|---|
| `make-disk.py OUT GIB [AI]` | the disk image: Google's table (`layout.py`); `full` for a 128 GB phone's, to the block, else userdata of GIB GiB and the biggest others made small. AI: Google's `userdata_exp.ai.img`, unpacked into its partition; without it the tests make a volume there |
| `vm.sh TEST DISK [LOG] [SECOND]` | starts one test; with LOG every write to DISK is recorded (QEMU's `blklogwrites`). `BUS=ufs`: a UFS device as in the phone, DISK its unit 0, SECOND its unit 1; else NVMe |
| test `first` | `BUS=ufs`, a `full` disk, SECOND any other: the first split as the owner does it. `split.py` as it is, with `adb` standing for the cable and Android's own shell and toybox running `phone-write.sh`, while Google's `/data` of two partitions is mounted: save, rehearsal, split, refused a second time and on another unit, back, again; the table read again by the kernel; `userdata` erased as fastbootd does it, a new key, `make_f2fs` as vold calls it, files, a restart, Android's check; marks in iOS's partition untouched; all the way back. The AI partition is compared with what it was at the start after split and `restore`, after Android's first start and at the end: one MB in 32, of it and of each of its files (all of it takes too long here; `untouched.py` answers for the rest). `first:1`: the same with `--drop-ai` |
| `untouched.py OVERLAY` | on the computer, after a test on an overlay whose blocks are 4096 bytes: of all that was ever written or discarded, not one block may lie in the AI partition |
| test `kept` | a small disk, split with the AI partition kept: `/data` filled to the end, half deleted, trimmed, cleaned; a later shrink and growing refused; what the kernel does if it is asked all the same; the AI file deleted, as Android does when it gives the packages up |
| tests `android`, `still` | `BUS=ufs`, a `full` disk split and Android started on it once; and that disk's Android looked at again after another system has run from `ios` |
| test `order` | DISK as before, SECOND the record of `first`: every block of the table was on the medium before the next was written |
| test `firstcuts` | `BUS=ufs`, a `full` disk: the table as each write of the split and of the way back left it, given to the kernel as at a start; then on, and back |
| test `prepare` | for a later change, after `--drop-ai` as all that follow: a small disk split, `/data` made, checksummed files, some at the very end |
| test `take` | space taken from the running volume: the kernel's ioctl, settled and checked, then the table |
| test `whole` | on a `full` disk, without cuts: after the first split 16 GiB more taken (`whole:8`: 8) and given back |
| test `give` | space given back: the table, then `f2fs.py`'s `grow` |
| test `cuts` | DISK as it was before a recorded run, SECOND its record: the state after each write, and again with a random half of the writes since the last flush lost; `cuts:110:123` tries only those operations; each is started as Android does it (its check, then the mount), every file is compared, and then the space is taken for iOS, or given back to Android (both, where a write stands alone); at the end Android's check without a change has to find nothing |

**On macOS use qcow2 for DISK and LOG** (`qemu-img convert`, and an empty one of 900 GB for the record): QEMU writes a guest's "all zeros" out in full into a plain
file there, 109 GB for one `make_f2fs` on a `full` disk. As qcow2 the whole of `first` takes 1.4 GB.

What it takes from Android: `fs_mgr` runs `fsck.f2fs -a -c 10000 --debug-cache` before each mount (AOSP
`system/core/fs_mgr/fs_mgr.cpp`, `check_fs`).

## The one moment that needs help

`F2FS_IOC_RESIZE_FS` writes both superblocks with the new size and then a checkpoint. Cut between the two, the volume does not mount
(`Wrong user_block_count`), and Android's check (`-a`) and `-p` give up on it; only `fsck.f2fs -f` mends it, which Android never runs by
itself. The checkpoint is still the old one, so the old superblocks make the volume whole again. They are the first two blocks of
`userdata`, and they can be saved and written back as they lie on the medium, encrypted: the same key and block number give the
same bytes, and nobody needs the key. They only fit the old table; the new one is written after the checkpoint is whole. So: **save those two blocks just before the ioctl.** The test does it that way.
