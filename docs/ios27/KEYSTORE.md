# iOS 27 on the Galaxy S9: the key store and data protection (9 November 2026)

**Since 22 December 2026 the key store is UniXNU's AppleKeyStoreState with Scion's answers in front of it: [the last section](#22-december-2026-unixnus-applekeystorestate) says
what changed, what is on by default and what it protects.** The sections before it describe the stand-in of November; its answers for a phone without a passcode are still the ones given.

What iOS 27.0.1 (24A446) asks of AppleKeyStore and of the data volume's protection classes, what this kernel answers, and what it does
not do. The kernel side is two files of the fork's ios-27 layer: `iokit/Kernel/arm/SweetKeyStore.cpp` (the stand-in for Apple's
AppleKeyStore) and `bsd/sweet_hfs/sweet_hfs_pclass.c` (protection classes on the built-in HFS Plus). The changes of this page are behind bits
of the boot-argument `sweetspeed=<mask>` and are **off by default**:

| Bit | Change | Where |
|---|---|---|
| `0x100000` (1048576) | the built-in HFS Plus keeps, reports and inherits data-protection classes, as labels; what has no class reads back as D | `bsd/sweet_hfs/sweet_hfs_pclass.c`, hooks in `core/hfs_vnops.c`, `hfs_attrlist.c`, `hfs_readwrite.c` |
| `0x200000` (2097152) | with the bit above: the mount says `MNT_CPROTECT` (what `MKBDeviceFormattedForContentProtection()` and SQLite read), and an update mount keeps it | `core/hfs_vfsutils.c`, `bsd/vfs/vfs_syscalls.c` |
| `0x400000` (4194304) | **no effect since 22 December 2026**: the key store always answers as a device with **no passcode** does, in full (below) | `iokit/Kernel/arm/SweetKeyStore.cpp` |
| `0x1000000` (16777216) | APFS's purgeable-file and directory-statistics `fsctl()`s are accepted (and forgotten) by the built-in HFS Plus | `core/hfs_readwrite.c` |
| `0x2000000` (33554432) | sandbox extensions are issued and consumed by the sandbox stand-in: tokens that grant nothing, there being no sandbox | `bsd/kern/sweet_amfi.c` |
| `0x4000000` (67108864) | **no effect in the main line, and replaced by `aks-keybag=1`**: a passcode that gates the screen, answered to Apple's keybagd (the fork's old branch `wip/ios27-keystore-passcode`) | `iokit/Kernel/arm/SweetKeyStorePasscode.cpp`, in that branch only |

**In short: nothing here encrypts anything.** There is no Secure Enclave, no passcode, no key that lives outside the kernel. A protection
class is a label that programs can set and read back; a file marked A is as readable from the flash, and while the screen is locked, as one
marked D. The keychain's "wrapped" keys are the keys behind an 8-byte tag (see the head of `SweetKeyStore.cpp`). Scion's iOS 16.5 kernel has a
real key bag for the keychain (`docs/keystore.md`, `docs/passcode.md`); it is not on this tree yet, and the last section says what bringing it
over takes.

## What was wrong

Found on a Galaxy S9 running 24A446 (the kernel's own log of key store calls, and the programs' logs), then read from the binaries:

- **The lock state said "a passcode is set, and the device is unlocked".** MobileKeyBag's `MKBGetDeviceLockState` returns the `sls` value of
  the device state (selector 17 or 35); ManagedConfiguration's "is a passcode set" is `MKBGetDeviceLockState() != 3`. The stand-in answered
  `sls` 0 and state flags 4 (unlocked since boot). A device with no passcode answers `sls` 3 ("disabled") and flags 6 (no passcode, unlocked
  since boot). With 0, SpringBoard asked the key store to lock at every screen-off (selectors 8 and 32, which failed, 199 and 38 times in one
  day's log), and Settings and `profiled` took the passcode as set.
- **The configuration was unanswered.** `profiled` asked for it (selector 31, `MKBGetDeviceConfigurations`) 267 times in the same log, the
  passcode settings 16 times, each answered "unsupported".
- **Files had no protection class.** `fcntl(F_GETPROTECTIONCLASS)` on the HFS Plus root answered `ENOTSUP`, and setting a class was accepted
  and forgotten. InstallCoordination's `-[IXGlobalConfiguration createDirectories]` makes its data directory with class D
  (`-[IXFileManager createDirectoryAtURL:withIntermediateDirectories:mode:class:error:]`: `open`, `fcntl(F_GETPROTECTIONCLASS)`,
  `fcntl(F_SETPROTECTIONCLASS)`), and on any error logs "Failed to create data directory" and ends the process with `os_crash`: so
  `installcoordinationd` could not start. PosterBoard calls its data store unusable when a directory it has just marked
  `NSFileProtectionNone` does not read back as None (`NSURLFileProtectionKey`, through `getattrlist(ATTR_CMN_DATA_PROTECT_FLAGS)`).

The selector numbers were not the problem: every `aks_*` function of 24A446 still calls the number it called on iOS 16 (table below); iOS 27
only adds to the list.

**What is verified, and how.** One Galaxy S9, the fork's commit 2adf535 (iOS-target STARLTE kernel), `sweetspeed` bits `0x100000` and `0x400000`, and the test of the last section (`dptest`, as root and as `mobile`), one boot: classes set by `fcntl`, `setattrlist`, `open_dprotected_np` and `NSFileManager` read back by `fcntl`, `getattrlist` and `NSURL`, also after reopening; a file made in a directory of class C came out C; what had no class read D. `MKBGetDeviceLockState` 3, `MKBDeviceUnlockedSinceBoot` 1, `MKBGetDeviceConfigurations` a dictionary (grace period 0, 10 attempts); selectors 7, 14, 17, 23, 31, 35, 40, 103, 107 as the table below says. A keychain item added, read back and deleted for each of "after first unlock", "when unlocked" and "always, this device only". `installcoordinationd` logged "Created .../InstallCoordination" and ".../Removability" and stayed up (it ended in `os_crash` before). The boot before that one found a panic: the configuration is asked for with a 32 KB buffer, which arrives as a memory descriptor, and the stand-in wrote to it unprepared ("IOGMD: not wired"); fixed in 2adf535. **`0x1000000` (the purgeable calls) and `0x2000000` (sandbox extensions):** on the second S9, one boot of ten minutes on the full root with all four bits (and the GPU side's memory cap): PosterBoard's log had none of the 111 purgeable errors and none of the 16 sandbox-extension errors of the boots before. Before that, a boot with the purgeable calls on an older GPU line left the USB bus at 66 s with nothing on the console (no panic log); it did not come back with the newer kernel, and what it was is not known. **The wallpaper picker is not there yet:** Settings' Wallpaper pane draws and "Add New Wallpaper" opens its sheet, which stays on a spinner; entering the pane, PosterBoard aborted twice right after `-[PRSServer fetchPosterSnapshotsWithRequest:]`, "CoreVideo: Failed to read HardwarePlatform, MG query returned NULL" and CMPhoto starting: the poster snapshot path, which is beyond this page. Settings' Passcode pane shows the state of a device without one ("Turn Passcode On"). **Not run on a phone yet:** `0x200000` (`MNT_CPROTECT`).

## What the key store answers

`AppleKeyStore` is published under `IOResources` with the user client `AppleKeyStoreUserClient`, type 0; libaks opens it and calls selector 0
once. Scalars in and out are 64 bit; passcodes and their lengths travel as scalars (an address in the caller and a length), larger answers in the
output structure. The device state and the configuration are DER: a SET of SEQUENCE { UTF8String key, INTEGER value }.

| Selector | With `sweetspeed&0x400000` | Without it (as before) |
|---|---|---|
| 0 open, 4 unload bag, 5 set system, 9 unlock device, 12 unlock bag, 13 lock bag, 26/27 assertion hold/drop, 55 unload session bags, 101 assertion consume | success, nothing to do | the same |
| 7 lock state | flags 6: no passcode, unlocked since boot | flags 4: unlocked since boot |
| 8, 32 lock device | success, nothing to lock | unsupported |
| 10, 11 wrap, unwrap key | the key behind an 8-byte tag: **not protected at rest** | the same |
| 14 system bag | handle 0 (keybagd then loads no bag file) | the same |
| 17, 35 device state | `ss` 6, `sls` 3 (disabled), `sb` `sfa` `sgs` `sas` `sgpe` `srcd` 0 | `ss` 4, `sls` 0 |
| 23 bag UUID | 16 fixed bytes | unsupported |
| 30 set configuration | the grace period `gp` is kept for this boot (it applies to nothing) | unsupported |
| 31 configuration | `bd` 0, `gp`, `mua` 10 | unsupported |
| 40 generation | 0 | unsupported |
| 42 verify password | success: there is nothing to compare with | unsupported |
| 100 assertion promote, 115 prewarm, 160 enable cache flow | success | unsupported |
| 102, 103 "the first-unlock notification was posted" | remembered | accepted, and "not posted" for ever |
| 107 "SE support in restore mode is set" | 0 | unsupported |
| `IOConnectSetNotificationPort` (`aks_register_for_notifications`) | success; nothing is ever sent, the state cannot change | unsupported |
| everything else (57 remote peers, 135 beacon keys, 43 `aks_ref_key_*`, escrow and backup bags, the SE and memento calls, 15 change secret) | `kIOReturnUnsupported` | the same |

So with the bit: SpringBoard and ManagedConfiguration see a device with no passcode; keychain items work as before and are not protected;
access-controlled keychain items (`SecAccessControl`, selector 43) cannot be made; **a passcode cannot be set** (selector 15 answers
unsupported, so keybagd's change fails and the state stays "no passcode").

## Protection classes on the data volume

The root of an S9 is one HFS Plus volume on USERDATA, `/private/var` included. Apple's HFS keeps a file's class in its content-protection
attribute next to the file's wrapped key, on a volume formatted for it, and the storage driver encrypts with that key; this port builds HFS
without that (`CONFIG_PROTECT` off in `bsd/sweet_hfs/sweet_hfs_compat.h`): no key hierarchy for files, no inline encryption. With
`sweetspeed&0x100000` the bookkeeping half exists:

- **Set:** `fcntl(F_SETPROTECTIONCLASS)`, `setattrlist(ATTR_CMN_DATA_PROTECT_FLAGS)`, `open_dprotected_np`, a create that names a class.
  Files take A, B, C, D or CX; directories "none", A, B, C or D; F only at creation (as in Apple's HFS). Anything else is `EINVAL`; a vnode
  that is neither a file nor a directory `EBADF`.
- **Kept:** in the extended attribute `com.apple.system.scion.pclass` (4 bytes: version 1, the class), a "system" attribute that the xattr
  calls of user space neither list nor reach. A cnode remembers it once read.
- **Inherited:** a new file or directory takes the class its directory was given, as on iOS; one extra attribute write per create in such a
  directory.
- **Read:** `fcntl(F_GETPROTECTIONCLASS)`, `getattrlist`, `getattrlistbulk` (for items in core), `NSURLFileProtectionKey`. What was never
  given a class reads back as **D** (`NSFileProtectionNone`), which is the truth here. `F_GETPROTECTIONLEVEL` answers 5,
  `F_GETDEFAULTPROTLEVEL` D.
- `sweetspeed&0x200000` adds `MNT_CPROTECT` to the mount's flags. That is a separate bit because it changes what user space does, not what
  the kernel answers: `MKBDeviceFormattedForContentProtection()` is that flag on `/var`, and SQLite strips its file-protection open flags
  without it ("volume does not support data protection").

**Purgeable files (`sweetspeed&0x1000000`).** PosterFoundation marks every directory of the wallpaper store purgeable
(`-[NSURL pf_setPurgable:afterDate:error:]`) with APFS's `fsctl()`s, whatever the volume is: group `'J'`, 3 (is this directory counted, 24
bytes out), 113 (count it, 272 bytes), 111 (mark purgeable, 48 bytes), and 109 to ask (48 bytes out). On HFS they were `ENOTTY`: "Error
marking ... as purgable" 115 times a boot, and no poster store. This volume keeps no such accounting and nothing here purges files, so with
the bit the calls succeed and are forgotten; the questions answer zeroes ("not counted", "not purgeable").

Since 12 December 2026 this bit is on in the S9's default line (`tools/ios27/cmdline/starlte-rc.txt`, `sweetspeed=459114495`), because
without it PosterBoard has no wallpaper store at all:

- PosterBoard's `-[NSURL pbf_setPurgable:error:]` calls `ffsctl(fd, 0xc0084a44, ...)` ('J' 68, mark purgeable). When that fails it
  returns an error (`com.apple.PosterBoard.generalErrorDomain` 0, `errno = -1`), and `_accessQueue_correctPermissionsForInternalDirectories`
  passes the error up.
- So `+[PBFPosterModelStoreCoordinator createNewStoreCoordinatorWithPath:error:]` fails for every poster extension's static descriptors,
  and PosterBoard logs "initialPosters is nil; unable to create default poster(s)".
- Settings' Wallpaper pane then shows "NEW" with two empty cards, and there is no poster behind the home or lock screen.

Measured on phone 1 (merger's combo kernel, the line above plus this bit), after Settings > Wallpaper:

| PosterBoard.log | without the bit | with the bit |
|---|---|---|
| "storeCoordinator … errno=-1" | 75 | 0 |
| "initialPosters is nil" | yes | 0 |
| "Error marking … as purgable" | many | 0 |

With the bit, the lock and home screens show the default poster, and the pane shows "CURRENT" with "Customize" and
"Add New Wallpaper". The phone ran 25 minutes with no console stall. The 66 s USB stall noted above was not seen.
Drawing the previews is a separate step: PosterBoard must be a Metal client (`/var/local/mtl2-clients`).

An image of the volume attached on a Mac shows nothing of this (the attribute is hidden there too); a kernel without the bit ignores the
attributes and answers as before.

## Sandbox extensions (`sweetspeed&0x2000000`)

This kernel runs without a sandbox: the stand-in policy named "Sandbox" (`bsd/kern/sweet_amfi.c`) allows every check. A sandbox extension is
how one process hands another the right to a file: `sandbox_extension_issue_*` makes a token (`__mac_syscall("Sandbox", 5, ...)`), the other
side's `sandbox_extension_consume` (6) turns it into a handle, `release` (7) gives it back. The stand-in failed 5 and 6 with `ENOENT`, and
the programs check: PosterKit logs "failed to issue sandbox extension to PID ..." for every poster path it sends to a poster extension. With
the bit, issue answers a token (a fixed prefix, then the class and the path, readable) and consume answers a handle (a counter); nothing is
recorded and nothing is checked, because there is nothing to grant. The argument layouts are libsystem_sandbox's of iOS 27.0.1: issue takes
seven 8-byte fields (class, type, data, flags, the token buffer of 0x3ff0 bytes, pid, more flags), consume three (token, its length, where
the handle goes). **Built, not run on a phone yet.**

## The user client as 24A446 calls it

Read from `AppleKeyStore.framework` (libaks is a dylib of the shared cache on iOS 27), MobileKeyBag and keybagd: each `aks_*` function ends in
one `IOConnectCallMethod` with a constant selector. The numbers below are the ones this page needs; they are the numbers of iOS 16 (the
16.5 map is in `docs/keystore.md` and `docs/passcode.md`).

| Selector | libaks function | Shape |
|---|---|---|
| 0 | (open) | none |
| 2 | `aks_create_bag` | 7 scalars in |
| 3 | `aks_save_bag` | handle in; the bag out, as a structure |
| 4 | `aks_unload_bag` | handle |
| 5 | `aks_set_system` (`_with_passcode`, `_with_opts`) | 5 scalars in |
| 6 | `aks_load_bag` | the bag in, as a structure; handle out |
| 7 | `aks_get_lock_state` | handle in; flags out |
| 8, 32 | `aks_lock_device` (32: now) | handle |
| 9 | `aks_unlock_device` | 4 scalars in: handle, the passcode's address, its length, 0 |
| 10, 11 | `aks_wrap_key`, `aks_unwrap_key` | handle, class; key in; key out (10 also returns the class) |
| 12, 13 | `aks_unlock_bag`, `aks_lock_bag` | 5 scalars; handle |
| 14 | `aks_get_system` | handle out |
| 15 | `aks_change_secret` (`_opts`, `_with_kek`) | 12 scalars in: [0] handle, [1] the generation option (keybagd: 4 "make a new bag", 0 for a bag kept in xART), [3] and [4] the old passcode's address and length, [5] and [6] the new one's, [7] to [9] an ACM blob and a parameter, [11] flags; 1 scalar out: the handle of the bag that holds the new secret |
| 17, 35 | `aks_get_device_state`, `aks_get_extended_device_state` | handle in; DER out |
| 23 | `aks_get_bag_uuid` | 16 bytes out |
| 26, 27, 100, 101 | `aks_assert_hold`, `_drop`, `_promote`, `_consume` | 3, 2, 2, 1 scalars |
| 30, 31 | `aks_set_configuration`, `aks_get_configuration` | DER in; DER out (a 32 KB buffer) |
| 40 | `aks_generation` | 2 scalars in, 1 out |
| 42 | `aks_verify_password` | a packed list in, the passcode first |
| 43 | `aks_ref_key_*` (`_aks_operation`) | DER both ways |
| 55 | `aks_unload_session_bags` | 1 scalar |
| 57 | `aks_remote_peer_get_state` | |
| 102, 103 | (MobileKeyBag: the first-unlock notification was posted; was it) | 1 scalar out for 103 |
| 105 | `aks_change_secret_epilogue` | 4 scalars |
| 107 | `aks_se_support_in_rm_is_set` | 1 scalar out |
| 115 | `aks_prewarm_sps` | none |
| 135 | `aks_bak_get_beacon`, `aks_bak_get_swizzler` | 2 scalars; 16 KB out |
| 139 | `aks_memento_get_state` | 4 KB out |
| 160 | `aks_enable_cache_flow` | 1 scalar |

Who was seen calling what on the phone (the kernel logs the first call of each selector with its caller): keybagd 0, 7, 14, 107; securityd
10, 11; SpringBoard 8, 26, 27, 32, 135; `profiled` and the passcode settings 31; containermanagerd, backboardd 17; powerd, sleepd,
cameracaptured, backboardd 35; sharingd 57.

## What is not there, and what a passcode would take

- **A passcode** is not in `wip/ios27-keystore`; it is the branch `wip/ios27-keystore-passcode` on top of it (`sweetspeed&0x4000000`), which ran once on a phone: set, lock, a wrong and the right passcode, and removal, by raw calls and through `MKBKeyBagChangeSystemSecret`, `MKBLockDevice` and `MKBUnlockDevice`, that is through Apple's keybagd, each with the lock state it should give (`dptest passcode`). It is a screen lock: a PBKDF2 verifier and the wrong-attempt delays of Scion's 16.5 key store in `/private/var/keybags/scion-passcode`, no encryption. Not seen yet: the lock screen's keypad by hand, a restart with a passcode set, Settings' own panes. How it meets keybagd: Settings changes the passcode through `profiled` and keybagd's XPC service. keybagd's path for a device without a Secure Enclave
  ("KBChangeSystemNonSeSecret" in its log) is: `aks_change_secret_opts` (15), which answers the handle of the bag that holds the new secret;
  "KBSaveSystemBagHandle": `aks_save_bag` (3) on that handle and the answer written, with the opaque data that says what kind of passcode it
  is, to `/private/var/keybags/systembag.kb`; `aks_set_system_with_opts` (5) when the handle is a new one; `aks_change_secret_epilogue` (105).
  Before it, `aks_get_lock_state`, `aks_memento_get_state` (139), the configuration's user and group UUIDs, and MobileGestalt answers decide
  between this path and the Secure Enclave ones. The lock screen then uses 9 (unlock), 8 and 32 (lock), 42 (verify), the state (7, 17, 35)
  and IOKit's general-interest messages on the service. Without the passcode branch selector 15 answers "unsupported", so a
  change fails and the device stays without a passcode. Scion's iOS 16.5 kernel has the state machine, the verifier, the delays after wrong
  attempts and a real key bag for the keychain (`MiniAppleKeyStore.cpp`, `docs/passcode.md`, `docs/keystore.md`), behind its own daemon in
  place of keybagd's service; the work here is to bring that core to this tree and to answer Apple's keybagd as above. It needs keybagd's own
  log from a phone at each step.
- **Encryption of files.** Stage 4 of `docs/keystore.md` applies unchanged: a volume formatted for content protection, keys per file, and a
  storage driver that encrypts.
- **Access-controlled keychain items and LocalAuthentication** (`aks_ref_key_*`, AppleCredentialManager): no stand-in.
- **Effaceable storage, escrow and backup bags, anything of the Secure Enclave**: no, and for the last no plan.

## Testing

`tools/ios27/keystore/` has a test that runs on the phone: `dptest`, a launchd job (as root and as `mobile`) that waits a minute after boot and
writes `/private/var/local/oslog/dptest.log` and `dptest-mobile.log`: the mount's flags; classes on new files and directories by every way of
setting and reading them, and after reopening; the key bag state through MobileKeyBag; the read-only selectors of the user client; a keychain
item added, read back and deleted for three accessibility classes; MobileGestalt's passcode answers; a system container path. `build.sh`
builds it with your Xcode; `install-dptest.sh MOUNTPOINT` puts it and its two jobs in an attached root image (and in the root's launchd job
cache), `uninstall-dptest.sh` takes them out. It calls no selector that changes the key store's state. A third job, installed only with `DPTEST_PASSCODE=1 install-dptest.sh`, is the passcode test (`dptest passcode`, report `dptest-passcode.log`): it sets a passcode, locks, tries a wrong and the right passcode, and removes it again, first by raw calls and then through MobileKeyBag; a last step in a separate process removes the passcode whatever happened before. It needs the passcode branch's kernel; on any other it changes nothing.

## 22 December 2026: UniXNU's AppleKeyStoreState

`SweetKeyStore.cpp` was a table of answers for a phone without a passcode. The fork now has UniXNU's
[AppleKeyStoreState](https://github.com/UniXNU/AppleKeyStoreState) (commit `f08daaacce161c5eb462c5fc29fc3aded248e1a9`, BSD-2-Clause-Patent) as its key store, in files of its own beside it:
`iokit/Kernel/arm/NativeKeyStore*`. `SweetKeyStore.cpp` is what iOS 27 asks in its own shapes, asked before upstream's switch. `tools/aks/README.md` in the fork lists every line changed upstream.

**This is software protection, not hardware data protection.** There is no Secure Enclave. Whoever runs code in the kernel, or has the phone's hardware number and this source, has every key that no passcode
protects. Files are not encrypted at all.

**None of it has run on a phone yet.** It is compiled for the S9 and tested on a host.

### On by default, and behind an argument

| Boot argument | Default | |
|---|---|---|
| (none) | always on | The state of a device without a passcode, as the table above under `sweetspeed&0x400000`. That bit has no effect any more |
| `aks=` | 1 | Keys are wrapped with a key derived from the phone's hardware number. `0`: as before, a tag and the key in clear. Both kinds are read with either |
| `aks-refkey=` | 1 | Reference keys (selector 43), software only. They were unsupported before |
| `aks-keybag=` | **0** | `1`: a keybag with a passcode, in `/private/var/.unixnu-aks-keybag-v1` |
| `passcode-reset=` | 0 | `1`, with `aks-keybag=1`: empties that keybag at this boot. The phone is open and has no passcode; what the passcode protected is lost |

`aks-keybag=1` stays off although its tests pass, a write cut short and `passcode-reset=1` among them. The answers it gives to keybagd, the lock screen and Settings are read from the programs and have never met them. A mistake there
is a phone that does not open, and the way out is a boot argument that needs a computer. It should be turned on by whoever tests it first, on a phone whose data may be lost.

### What it answers, compared

"Before" is `SweetKeyStore.cpp` with `sweetspeed&0x400000`. "Upstream" is AppleKeyStoreState as published, which is written for macOS's callers first.

| Selector | Before | Upstream | Now |
|---|---|---|---|
| 0, 4, 12, 13, 27, 55 | success | success | upstream's |
| 5 set system bag | success | success | success; with a keybag, the handle that 15 gave becomes the system's |
| 7 lock state | 6 | 4 (unlocked since boot) | 6; with a keybag, the real flags |
| 8, 32 lock | success, nothing to lock | macOS's soft lock, or the keybag's | success without a passcode; else the keybag locks |
| 9 unlock | success | takes the passcode as a structure | iOS's address and length |
| 10, 11 wrap, unwrap | tag and key in clear | a hash stream with an 8-byte check, under the device key; `UXKW` (RFC 3394, class keys) with a passcode | upstream's; the old blobs are read, and written with `aks=0` or without a hardware number |
| 14 system bag | 0 | 0 | 0, or the handle of the last change |
| 15 change secret | unsupported | needs macOS's shape and class keys | unsupported without `aks-keybag=1`; with it, iOS's 12 scalars |
| 3 save bag | unsupported | the 4 KB record | with a keybag, 64 bytes for keybagd's file that hold no key |
| 17, 35 device state | `ss` 6, `sls` 3 | `ss` 4 or the keybag's; the attempts always 0 | `ss` 6, `sls` 3; with a keybag, its state, attempts and wait |
| 23 bag UUID | 16 fixed bytes | derived from the device key | the 16 fixed bytes, so that nothing sees another bag |
| 26, 100, 101 assertions | success | 26 and 101 success, 100 unsupported | success; not permitted while locked |
| 30, 31 configuration | grace period kept; `bd` `gp` `mua` | macOS's, 30 unsupported | as before |
| 40 generation | 0 | 0 | upstream's |
| 42 verify | success | unsupported, or macOS's 5 scalars | success without a passcode; else iOS's packed list |
| 43 reference keys | unsupported | symmetric keys with an access list; asymmetric, biometric and passcode-bound ones refused | upstream's |
| 102, 103, 105, 107, 115 | answered | 107 only, others unsupported | as before |
| 139 memento state | unsupported | answered with a keybag | unsupported: keybagd then takes its path for a device without a Secure Enclave |
| 34, 74, 76, 78, 84, 85, 88, 94, 142 | unsupported | macOS and FileVault, with a keybag | upstream's |
| 160 cache flow | success | success | upstream's |
| messages to clients | none | none | with a keybag: lock state changed, first unlock (`MKBEventsRegister`) |

Upstream alone would not do on iOS: its state 4 says that a passcode is set, and with a keybag its 9, 15 and 42 read other arguments than iOS sends, so a phone would lock and not open.

Left as they were: the protection classes of files (`sweet_hfs_pclass.c`, `sweetspeed&0x100000` and `&0x200000`), the purgeable calls and the sandbox extensions.

### The hardware number

The key that wraps comes from a number that is the same at every boot of one phone, differs between phones, and that the kernel can read:

- **Galaxy S9 (starlte):** the chip ID of the Exynos 9810 (the fork's `bsd/dev/starlte_chipid.c`), after the block's product ID says it is one.
- **Pixel 10 (frankel):** the serial number string of its UFS part, read once by `drivers/storage/ufs/disk/hakios.ufs_serial.c`, in the driver's own mode (`ufs_native=4`).
- **Any other board:** none. Keys are then wrapped as before, `aks-keybag=1` and `aks-refkey=1` do nothing, and one line in the log says so.

It is hashed with a label of ours. The number and the hash are never logged and are in no sysctl or registry property. It is not an Apple identity and is not used as one. It is also not a secret: the chip shows it to anyone who runs code
on the phone. So it stops someone who has only a copy of the storage, and nobody else.

### With `aks-keybag=1`

- The passcode goes through Argon2id (16 MiB, 2 passes; not timed on a phone) and the binding below to a key that wraps the master key, which wraps five class keys. A wrong passcode opens nothing; the attempts are counted in the file.
- Waits: 60 s after the 5th wrong passcode, then 300, 900, 900 and 3600 s. A restart starts the current wait again. Nothing is ever erased. A copy of the file is attacked with no limit at all.
- While locked, classes A, B and "when passcode set" are out of memory; "after first unlock" opens with the first unlock of a boot.
- Keys wrapped **before** a passcode was set are not wrapped again: they stay readable while the phone is locked, and to whoever has the hardware number.
- With both records damaged the phone stays locked and nothing is written over; `passcode-reset=1` is the way out.

### The keychain a phone already has, and going back

The kernel before this one kept no keybag file. What it left on a phone is the keychain, each key as `S9AKSW01` and the key itself. All of those open, with `aks` 0 or 1, with and without a hardware number, a keybag or a passcode.
4800 of them, made by the old source file (fork commit 0c97181) built beside the new one, were opened by the new one; `tools/aks/keystore_host_test.cpp` keeps the check. They are not wrapped again, so they stay as readable from the flash as they were.

securityd deletes an item when the key store answers "error" for its key, and keeps it when the answer is "not permitted" (Apple's `SecKeybagSupport.c`, `ks_crypt`). Upstream answers "error" when the device number or the keybag is missing. Ours says "not permitted", so a boot without the
UFS driver's number, or without `aks-keybag=1` on a phone that has a keybag, hides the items until the next good boot and loses none.

**Going back to an older kernel:** it cannot open what was wrapped with `aks=1`. It answers "bad argument", which securityd takes as "not available": those items are missing there and come back with the newer kernel. Boot with `aks=0` from the start on a phone that will change between the two; both read what it writes.
Keys wrapped under a passcode (`UXKW`) need `aks-keybag=1`, and are lost with `passcode-reset=1`.

### Binding to hardware

There is one place where a keybag is tied to the phone: `iokit/Kernel/arm/SweetKeyStoreBinding.h`. A back end has two functions: `prepare()` makes or finds its key and names it, `tangle()` turns 32 bytes into 32 others that need that key. The one there now is
software, and mixes in the hardware number. A driver can register another; `docs/keystore.md` has the proposal for the Pixel 10's KeyMint.

Each record of a keybag has the type, version and id of what it was made with. A record made with something this kernel does not have is not misread: the bag stays shut, nothing is written over it, and it is looked at again when a client opens, since a driver may come later.
A back end that does not answer, or refuses for now, does not count as a wrong passcode. A software bag moves to a registered back end when its passcode is next changed. Reference keys and keys wrapped without a passcode do not go through it.

### Files of classes A to D

AppleKeyStoreState gives nothing for files. It has the class keys a file key could be wrapped with, lock events and an engine that drops class keys when it locks. What is missing before `/private/var` could have protected files:

| Needed | Today |
|---|---|
| AKS's five calls that HFS asks for: new key, unwrap, rewrap, invalidate, backup (`cp_register_wraps` on the 16.5 kernel) | not there. This XNU has only their types in `bsd/sys/cprotect.h`, no function to register them |
| Class keys for files, apart from the keychain's | upstream maps file classes 1 to 4 and keychain classes to the same five keys. Files need their own |
| Class B: a file can be created while locked | missing: B needs a key pair (X25519); here it is a symmetric key that goes away at a lock |
| Class C as the default, D for what boot needs | missing: a list of what has to be D before the first unlock |
| `cp_key_store_action()` at lock and unlock | the function is there and calls every mount (`bsd/vfs/vfs_cprotect.c`); nobody calls it, and HFS's answer to it is compiled out |
| Keys per file in HFS Plus | `bsd/sweet_hfs/core/hfs_cprotect.c` is there and compiled out (`CONFIG_PROTECT`); the volume would have to be made again |
| Encryption on the way to the flash | missing on both phones: no driver takes a key with a buffer |

### Tests

- `sh tools/aks/run-tests.sh` in the fork, on any host with clang++ and python3, and in this repository's checks at the pinned commit: upstream's two test files, unchanged, and Scion's own. Scion's builds the kernel's sources and calls them with iOS's
  shapes, each boot a process: the phone without a passcode, the keychain of the older kernel, new blobs, a passcode from set to removal, the waits over a restart, power lost at ten places of every kind of write, damaged records, bindings that are missing, relabelled, silent or refusing, and `passcode-reset=1` on
  a phone that is locked, waiting or damaged.
- Compiled for the S9 by `tools/ios27/ksyntax.py`; both kernels (STARLTE and FRANKEL) link. In QEMU the Pixel 10's kernel registers the key store and starts process 1 (`qemu/frankel-ios27-gate.sh`), which asks nothing of it.
- **Not tested:** the file and thread code of `SweetKeyStoreBoard.cpp`, both hardware numbers, and everything on a phone. First things to look at there: that saved Wi-Fi passwords and accounts are still there after the update, the log line `SWEET AKS: AppleKeyStore registered`, and that no
  `no hardware number` line follows it. Then, on a phone whose data may be lost, `aks-keybag=1`: set a passcode in Settings, lock, unlock, restart, unlock.
