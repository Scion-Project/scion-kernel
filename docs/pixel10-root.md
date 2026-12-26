# Pixel 10: where iOS's root is, while the phone's storage is Android's

**Nothing here has run on a phone.** What was tried, and where, is at the end.

iOS 27 wants a root it can write: its `launchd` stops at `mount-phase-1` without one. The Pixel's flash holds its owner's Android, and
until he makes room for iOS himself ([scion-frankel's dual-boot.md](https://github.com/Scion-Project/scion-frankel/blob/main/docs/dual-boot.md)),
nothing on it may be written. So the root is **only read**, and what iOS writes is kept in memory and gone at the next start.

| `ufs_root=` | The root is | What it writes to the phone | For |
|---|---|---|---|
| `usb`, with `usb_disk=1` | an image on a computer, over the USB cable | nothing; the flash need not even be started | the first SpringBoard, before the storage is split |
| `ram:NAME` | the partition `NAME`, read | nothing; with `ufs_native_ro=1` the driver refuses every write as well | a second look at an iOS partition without changing it; the "safe" start |
| `loop:NAME` | the partition `NAME`, asked for in the USB route's own words inside the kernel | nothing | tests in QEMU, which has no such USB controller |
| `NAME`, with `ufs_native_allow=NAME` | a partition of iOS's own | that partition alone (the write guard, [pixel10-bringup.md](pixel10-bringup.md)) | daily use, once the storage is split |

All with `rd=ufsroot0 rootrw=1`. `mkimage.sh -R usb`, `-R ram:NAME` and `-R own:NAME` of scion-frankel write these lines and check them.

## The writes in memory

[`drivers/storage/overlay/`](../drivers/storage/overlay/) (`CONFIG_HAKIOS_RAM_ROOT`), `/dev/overlay0`. A read takes each 16 KB piece from
memory if it was ever written, and from below if not; a write goes to memory, with the rest of its piece read from below first.
`cow_mb=N` is how much memory that may take: a quarter of the machine's by default, and never more than a third. HFS+ asks for the room
that is left (`DKIOCGETROOM`), so iOS sees a disk with that much free, and a full one gives a new file ENOSPC. An eighth is kept back for the
journal and the catalogue. Without that question (an older fork) a write to a new place fails at the limit, the journal's too, and the
volume takes no more changes. `sysctl kern.hakios.overlay` says how much is used.
What the file system frees (deleted files, HFS+'s trim) is memory for new writes, once all four 4 KB blocks of a piece are free. So the
limit counts what iOS has on the disk at a time, not all it ever wrote; the memory itself stays with the overlay.
There is no way from this code to the disk below: it is given a function that reads, and none that writes.

## The image over the cable

[`drivers/usb/function/hakios.usb_disk.h`](../drivers/usb/function/hakios.usb_disk.h) (`CONFIG_HAKIOS_USB_DISK`). With `usb_disk=1` the phone's
USB device has a third interface beside the serial port with the log. On the computer:

```
python3 tools/usb-disk.py root-frankel.img      # Mac: brew install libusb. Leave it running for the whole of the run
```

The phone asks for a piece, the computer answers, each with a sum of its bytes; a wrong or late answer is asked for again. The start
waits five minutes for the computer (`usb_disk_wait=N`). Once the root is mounted it waits without end, so a pulled cable is a pause. The
image is opened for reading, its identity is asked again after every pause, and an image that has changed is refused. The words have no
question that writes.

USB 2.0 carries at most about 40 MB a second, and one question is under way at a time: expect a start several times slower than from
the flash. The image has 21 GB of files, of which a start reads a small part.

## Building the root

[`tools/ios27/pixel/build-root.sh`](../tools/ios27/pixel/build-root.sh), on a Mac, as an ordinary user; [ios27/PIXEL10.md](ios27/PIXEL10.md), "The iOS 27
root for the Pixel", has its steps, what is left out, and why. The image is made from its builder's own IPSW and is never to be published.

## Tried

In QEMU's `lga` machine, on the mini, with the FRANKEL kernel, 8 cores under TCG and the finished 32 GB root. Nothing here has run on
a phone. On a new root the first registration of the applications takes about 40 minutes in this emulator; the first two runs ended before
that, and "SpringBoard" there means that the process was started and stayed.

| Run | Result |
|---|---|
| `ufs_native_ro=1 ufs_root=ram:ios` | root on `/dev/overlay0`, launchd, backboardd, SpringBoard, 184 processes started, no panic. Afterwards the partition is byte for byte the image it was made from, and so are the partition table and the partitions that stand for Android's |
| `usb_disk=1 ufs_root=loop:ios` | the same over the USB disk's own protocol, both ends in the kernel and no cable: 184 processes started in 230 s, no panic. The first 2 GB of the image compared afterwards: unchanged |
| the partition of iOS's own, written | 189 processes started, no panic; `sysstatuscheck` ended with 1, `prng_seedctl` with 13 and one `xpcproxy` with 78, not looked into |
| the same, for 54 minutes | iOS's boot picture after 30, the **Lock Screen** after 48, drawn by the CPU: date, running clock, battery, "Swipe up to open". The wallpaper is black. No panic |
| that root afterwards, `ram:ios`, with scion-frankel's safe profile: **2 cores**, `lga_thermal=2`, `ufs_native_ro=1` | the Lock Screen after about 4 minutes, a swipe to the Home Screen, a tap to Search; most icons still grey, two widgets white. No panic in 10 minutes; the first 4 GB of the image compared afterwards: unchanged. The Pixel's drivers find no CPM there and stay off; the thermal driver, with no temperature to read, keeps its level 2 |

The registration need not be done at every start: the last row is an image that was let run once and kept (scion-frankel's
`SECOND-TEST.md` says how).

**Not tried:** the cable. QEMU has no DWC3 the driver knows, so the endpoints of the third interface have only been compiled, and the words
and the server have been tried on a computer (`tools/usb-disk-test.sh`, against the server that is used) and in QEMU (`loop:`). The size of
the controller's buffer for the third endpoint is as the chip starts with it; nobody has read it on a Tensor. If it is too small, the log
shows questions that are never answered.
