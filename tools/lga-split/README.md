<!-- SPDX-License-Identifier: MIT-0 -->
# Dividing the Pixel 10's storage between Android and iOS

Status: **works on disk images; never used on a phone.** The design is in scion-frankel's `docs/dual-boot.md`, what the owner types in its
`docs/dual-boot-order.md`. Nobody but him runs this on his phone.

| file | what it is |
|---|---|
| `split.py` | the command, on the computer: `save`, `rehearse`, `split`, `restore`. Shows the change and its number; writes only with `--yes` and that number |
| `phone.py` | the phone behind it, over adb with root (or a disk image, `--image`): every check of model, build, battery, unit and size |
| `phone-write.sh` | what runs on the phone: one block at a time, each on the medium and read back before the next. A pulled cable does not stop it |
| `gpt.py` | the partition table: every check, and a change after each write of which the primary table is whole, old or new |
| `layout.py` | Google's table to the block, ours, and the only changes there are |
| `f2fs.py` | the f2fs volume of `/data`, for a later change without a wipe: `stale` (does a checkpoint name a segment that is gone) and `grow` |
| `lab/` | all of it with Android's own kernel, shell and tools in a virtual machine |

`tools/lga-split-test.sh` runs everything on made-up disks and against a made-up phone, with every cut, and then with one mistake in each copy.

## The layout

    Google's:  ... userdata_exp.ai (8 GiB) | userdata ...............................
    ours:      ... userdata_exp.ai (8 GiB) | userdata ........ | ios (32 GiB)

Google's AI partition stays: same place, same entry, and nothing here ever writes a block of it. Only the end of `userdata` moves. iOS gets one partition, because its kernel mounts one HFS volume with the root and all of its data (`ufs_root=ios ufs_native_allow=ios`).

Android's `/data` is one f2fs volume over *two* partitions: `userdata`, and `userdata_exp.ai` as a file in it (f2fs calls it device
aliasing). So the split comes with a wipe of Android, and is done on an empty phone: no shrink, the table is written and Android makes a new
`/data` over the AI partition and the smaller `userdata`.

**What the wipe does to the AI partition: nothing.** It holds an f2fs volume of its own, unencrypted, which Android mounts by the partition's name.
Google's `make_f2fs` skips it when it empties the devices ("Skip Discarding as aliased") and only marks its room as used. In the lab, with
Google's own image in the partition, not one block of it was written or discarded through all of it (`lab/untouched.py`).

**What it costs: every later change of the size is a wipe of Android too.** A volume of two partitions gives nothing up. Asked for more than
the AI partition holds, the kernel refuses (EINVAL); asked for less, it stops the whole filesystem (EIO; the files were right after a restart).
`f2fs.py` refuses such a volume before anything is asked of the kernel (`one_device`), `grow` too, and `split.py` refuses a table that is already
split another way. The way to another size is `restore`, then `split` with the new one.

`--drop-ai` is the other choice: the partition's entry goes, its contents are lost, Android makes `/data` of `userdata` alone, and
then its end can move without a wipe. The chapters on shrinking and growing below are about that case only.

## The order of the writes

The backup table at the end of the disk first, while the primary one still counts; then the primary one, in steps that keep it whole: the header says 64
entries instead of 128, the new entries are written beside the old ones, one write of the header points at them, and the same way back to the usual
place. Linux does not look at the backup when the primary is broken (`block/partitions/efi.c`, without `gpt` on its command line), so the primary may not be broken for a moment.
A change started again looks at what is there and goes on; `restore` gives back the saved table to the byte from any of these moments.

## What a shrink has to do after the kernel's (only after `--drop-ai`)

`F2FS_IOC_RESIZE_FS` moves what lies past the new end and writes the smaller size. Android's 6.12.81 can leave the volume so that it
does not mount again: the last checkpoint still names a segment that no longer exists (`Wrong journal entry on segno`, error -117).
To see it: a few files at the very end, the ioctl, an unmount. Android's own check at the next start
(`fsck.f2fs -a`) mended every such volume here, but that is not to be relied on. So after the ioctl: enough small writes that the
kernel empties that list, then `stale` reads both checkpoints, and only when neither names such a segment is the table changed.

And one moment of the ioctl itself has no protection: between its superblocks and its checkpoint a cut leaves a volume that does not mount
and that Android's check does not mend. The way back is the volume's first two blocks, saved right before (`lab/README.md`).

## Why grow() and not resize.f2fs

The kernel only shrinks. `resize.f2fs` grows, by rewriting the volume's own tables in place: a cut in the middle has no way back. A
volume made at its full size and then shrunk by the kernel still has tables for the full size, so growing it back is two
superblocks and one new checkpoint, and the old checkpoint counts until the new one is whole. A volume made small, as by the first split, can
grow only as far as its tables reach (`most`); `grow` refuses more.

`grow` needs the volume unmounted but its encryption mapped. How to get there on the phone is not settled (scion-frankel's page).
