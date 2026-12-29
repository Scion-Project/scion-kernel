# Galaxy S9: files and applications over the USB cable (development branch)

December 2026, one SM-G960F (starlte), iOS 16.5, Windows 11 on the other side. Off unless `usb_msc=1` is in the boot line.

Plug the phone into a computer and it asks, as an Android phone does: **Charge only** or **Transfer files**. With the second
the computer gets an ordinary disk, HAKIOS (FAT32, no driver to install). What is put there appears in the Files app under
*On My iPhone > HAKIOS*, and an `.ipa` that has arrived is offered for installation.

| | seen on the phone |
|---|---|
| the question on plugging in, also over the lock screen (English, Polish) | works |
| copying to the disk, and reading it back | works, about 10 MB/s, same SHA-256 |
| the same files in the Files app | works |
| files already in the folder, on the disk at the next connection | works |
| a file deleted on the computer | goes from the phone too |
| Eject in Windows | works |
| an `.ipa` of 38 KB and one of 63 MB: offered, installed, icon on the Home Screen | works |
| an `.ipa` that wants a newer iOS | refused, with the reason |
| Remove App on a sideloaded application: delete, only off the Home Screen, cancel; again after installing it anew, also at once | works |
| the cable pulled out and put back during a transfer | not tried on the phone (a cut-off copy: tested on a computer) |
| removing an application from the App Library | not tried |
| macOS, Linux | not tried |

## How it works

```
computer <-USB-> kernel (usb_msc: a disk in RAM) <-sysctl-> usbdropd (root) <-> the HAKIOS folder (Files)
                                                               |-> the questions (system alerts)
                                                               `-> applications: /var/jb/Applications, uicache
```

- **Kernel**, `drivers/usb/function/hakios.usb_msc.{c,h}`: USB mass storage (Bulk-Only, SCSI) as a third interface beside the
  console. The volume is in RAM; the phone's own storage is never given to the computer as a block device.
  DWC3 wants an OUT transfer to be a multiple of the packet: the 31-byte command wrapper is received into 512 bytes.
- **`usbdropd`**, `userland/src/usbdropd.c`: asks, lays the folder out on the volume (`usbdrop_share.h`), and after 2 s without a
  write brings the changes back (`fatdrop.h` reads FAT32, `ipazip.h` checks and unpacks an `.ipa`). SpringBoard cancels its
  alerts at once if it is not signed with `usbdropd.entitlements` (`ldid`, or `codesign`).
- **Files**, `xnu/patches/s9-dev/var-apfs-name.patch`: `/private/var` is HFS+, and iOS's file provider takes only APFS. The
  volume's type is given as "apfs" to the process `fileproviderd` alone, and HFS answers "none" to APFS's two questions about sync roots
  (ioctls J 72 and J 74); an error there leaves "On My iPhone" empty. `var_apfs=0` turns the name off.
- **Remove App**, `userland/src/inject_sb.c`: applications in `/var/jb/Applications` have no installer behind them, so iOS offered
  only to take the icon away. The library asks its own question and does the deletion (`uicache -u`, then the files).
  Only bundles in that directory that SpringBoard may write to: one that belongs to root is the package manager's to remove. Nothing is
  hooked when one of the six methods is not where Darwin userland 16.5 (20F66) has it.

## Building

```sh
xnu/apply.sh
git -C "$(python3 tools/os-profile.py get src)" apply "$PWD/xnu/patches/s9-dev/xnu-core.patch"
git -C "$(python3 tools/os-profile.py get src)" apply "$PWD/xnu/patches/s9-dev/var-apfs-name.patch"
git -C "$(python3 tools/os-profile.py get src)" apply "$PWD/xnu/patches/s9-dev/finger-unlock.patch"   # the fingerprint and ext4: this branch does not link without it
make kernel
```

Then the boot arguments `usb_msc=1 usb_msc_mb=512` (the disk's size in MB of RAM, taken when files are written to it).
Without the package manager's prefix (`/var/jb`) files are transferred, but applications are not installed.

`tools/usb-msc-test.sh` checks the descriptors, the SCSI answers and the volume's layout on a computer.
`tools/fatdrop_test.c`, `tools/usbdrop_share_test.c` and `tools/ipazip_test.c` are the front ends for the three headers' tests.

## Limits

- The disk is 512 MB; at most half of it (256 MB) is filled with what is already on the phone, the rest is left out.
- A file added on the phone while connected is on the disk at the next connection.
- A file cut off while being copied is left out, the others arrive, and the phone says so when the disk closes.
- A file of the phone's that is not on the disk is never written over: the computer's of the same name becomes `name 2.ext`.
- Encrypted App Store applications can't be installed.
- The question can be answered on the lock screen without the passcode: whoever holds the phone can read and change the HAKIOS
  folder (nothing else).
