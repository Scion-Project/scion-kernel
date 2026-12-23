<!-- SPDX-License-Identifier: MIT-0 -->
# Dividing the Pixel 10's storage between Android and iOS

Status: **works on disk images; never used on a phone.** Nothing here writes to a phone: `split.py` refuses everything but plain
files. The design, and what the owner does, is in scion-frankel's `docs/dual-boot.md`.

| file | what it is |
|---|---|
| `split.py` | the command: `plan` (reads only: the exact change, the order, what to save first), `apply` and `back` (on a disk image) |
| `gpt.py` | the partition table: every check, and a change after each write of which the primary table is whole, old or new |
| `layout.py` | what the end of the Pixel 10's LUN 0 looks like, and the only changes there are |
| `f2fs.py` | the f2fs volume of `/data`: `stale` (does a checkpoint name a segment that is gone) and `grow` |
| `lab/` | the same change with Android's own kernel and tools in a virtual machine, cut after every write |

`tools/lga-split-test.sh` runs the first three on made-up disks, with every cut, and then with one mistake in each copy.

## The layout

    Google's:  ... userdata_exp.ai (8 GiB) | userdata .........................
    ours:      ... ios_system      (8 GiB) | userdata ............. | ios_data

Android's `/data` is one f2fs volume over *two* partitions: `userdata`, and `userdata_exp.ai` as a file in it (f2fs calls it device
aliasing). A volume like that gives nothing up: the kernel's shrink stops the whole filesystem (EIO), or, with the file deleted,
takes at most a little under 8 GiB, at the AI partition's side. Without a partition of that name Android makes `/data` of
`userdata` alone, and then its end can move. So `--claim` renames the entry, once, together with a wipe of Android.

## What a shrink has to do after the kernel's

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
superblocks and one new checkpoint, and the old checkpoint counts until the new one is whole. This is why Android is to make
`/data` at the full size first, and give up space after that. A volume made small can grow only as far as its tables reach
(`most`); `grow` refuses more.

`grow` needs the volume unmounted but its encryption mapped. How to get there on the phone is not settled (scion-frankel's page).
