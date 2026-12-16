# Settings on iOS 27.2.1 (24B156): the abort in MusicLibrary

Phone 1 moved from iOS 27.0.1 (24A446) to 27.2.1 (24B156) on 18 November 2026. That afternoon Settings (`Preferences`)
aborted with signal 6 in three boots, each time with the same ten frames: boot images c272m at 14:43 and 15:39 (camera test
arguments) and s0 at 15:48 (no camera arguments), about 9 to 40 seconds after Settings was opened. No boot on 24A446 (197
console logs) shows a Settings abort.

## The exception

The console's `CRASH Preferences` lines, symbolicated against 24B156's shared cache (names and logic only; the slide is the
`slide` of the `CRASH` line):

| frame | symbol |
|---|---|
| pc | `__pthread_kill` + 8 (libsystem_kernel) |
| 0 | `abort` + 148 (libsystem_c) |
| 1-2, 4 | libc++abi's terminate path (`__terminate`; x4 holds `"terminating due to %s exception of type %s"`) |
| 3 | `_objc_terminate` + 156 (libobjc) |
| 5-6 | `objc_exception_rethrow` + 44 (libobjc) |
| 7 | `-[ML3MusicLibrary databaseConnectionAllowingWrites:withBlock:]` + 160 (MusicLibrary) |
| 8 | `-[ML3MusicLibrary valueForDatabaseProperty:]` + 192 |
| 9 | `-[ML3MusicLibrary libraryUID]` + 60 |

x22 holds `CLNGC++\0`: an Objective-C exception, uncaught, rethrown by the `@finally` of
`databaseConnectionAllowingWrites:withBlock:` (which checks the connection back in and rethrows). The console keeps ten
frames only, so the Settings code that asks for `libraryUID` is not in the log.

What MusicLibrary raises there (24B156's MusicLibrary, read from its code): when a connection cannot be opened,
`-[ML3DatabaseConnection _raiseConnectionClosedException]` first calls `ML3DatabaseConnectionCheckDatabasePathAndRaiseIfNecessary`,
which checks, in order, the media container (`/var/mobile/Media`), the user-hash container, `iTunes_Control`
(`ML3DatabaseConnectionCheckPathiTunesControl`: it must exist, have attributes, not be owned by root and be owned by the caller's
user), `iTunes_Control/iTunes`, then the database file, and raises for the first that fails
(`ML3ExceptioniTunesControlDoesNotExist`: an `NSException` whose reason is built from `"%@ does not exist."` with the path).

`/private/var/mobile/Media/iTunes_Control` does not exist on the 24B156 root on phone 1 (root v9) nor on the last 24A446 root
(c30), both checked read-only. A restore makes it on an iPhone; this port never restores, so no iOS 27 root has had it.
`medialibraryd` is also not in the root's launchd jobs (`tools/ios27/speed/trim-s1.list`, one of the 86 speed trims).

The same ten frames are `atc`'s (AirTrafficControl) abort, 8 to 17 times a boot on 24A446 and on 24B156: the cause noted on
13-14 November in `UI-NIGHT-1114.md`, whose fix (`tools/ios27/ui/70-ui-stability.sh`) was never part of the full-root build.

Not yet captured on the phone: the exception's name and reason as printed (the console has no line for it in Preferences).
The order of MusicLibrary's checks and the root's contents make `iTunes_Control ... does not exist.` the one that fires; the
test boot below settles it.

Reproduced on the owner image (o272, no camera arguments, root v9) at 16:07 on 18 November: Settings opened and scrolled
without fault; **tapping General > About aborted it one second later** with the same ten frames. About lists the number of
songs and videos, which is where Settings asks MusicLibrary. Reopened, Settings ran on for over a minute. In the same boot,
atc aborted 14 times. On that boot Settings > Bluetooth drew its header and the Bluetooth switch (on), but no Devices section.

## What changed between 24A446 and 24B156

The root side did not change: the directory was missing and `medialibraryd` trimmed on both. The set of images that link
MusicLibrary is the same in both caches (`ipsw dyld imports`), and MusicLibrary's checks are the same. So the difference is in
when 24B156's Settings reaches `-[ML3MusicLibrary libraryUID]` (24A446's Settings evidently did not, in the panes used); which
pane or start-up path asks for it is not known (the backtrace is cut at ten frames). On 24B156 the abort came 9 to 40 seconds
after Settings opened, with or without taps in between, and once 7 seconds after a home swipe.

Ruled out: the camera work (the s0 boot had no camera arguments and the camera library is inserted only into cameracaptured and
Camera); a memory fault (signal 6 from `abort()`, `far` 0); MobileGestalt, IOKit, Bluetooth, Wi-Fi or a sandbox refusal (nothing
on the path asks for them; the raise is MusicLibrary's own path check).

## The change

`tools/ios27/fullroot/steps.d/45-media-library.sh` makes `iTunes_Control`, `iTunes_Control/iTunes` and `iTunes_Control/Music`,
mode 0755, owned by mobile (501), in every full-root build. It is on by default because it corrects a directory every iPhone
has; `ENABLE_MEDIA_LIBRARY_DIRS=0` turns it off, and `45-media-library.sh ROOT undo` takes the directories away when they are
empty. A writer connection (atc, for one) then creates the database itself (`-[ML3DatabaseConnection
_createDatabaseDirectoryIfNonexistent]`, `_createDatabaseFileIfNonexistent`). `check-root.sh` says whether the directory is
there. For a root already on the phone, the step can be run on its mounted image.

**Not run on a phone yet.** The test: the same root with the step, owner image o272, Settings opened, scrolled, **General >
About** (the tap that aborts it), Bluetooth, a home swipe and Settings again; expected 0 `CRASH Preferences` and 0 `CRASH atc`, and
`iTunes_Control/iTunes/MediaLibrary.sqlitedb` made by the phone. If Settings still aborts with the same frames, the next check
in the order above (the database file, which only `medialibraryd` or a writer makes) is the one to look at, and putting
`com.apple.medialibraryd` back (`edit-launchd.py --keep`) is the next test.

## 9 December 2026: the same abort on a root built before the fix

Phone 1, BOOT L1 (scion-kernel c71c9d15), a fresh `root-24B156.img` built on 17 Nov from fa6bdda and grown by #437 to 55.7 GB:
General > About aborted Settings twice (17:05:53, 17:06:35), the same ten frames, frames 7-9 in MusicLibrary (unslid
`0x1d1c091b4`, `0x1d1c11800`, `0x1d1c11a14`, read against that root's own cache). That root predates `45-media-library.sh`
(999206c4, 18 Nov) and the medialibraryd keep (19f1b9ba, 18 Nov): read-only, it has no `iTunes_Control` and
`com.apple.medialibraryd` sits in `launchd-disabled.plist`; the owner's root (About opens) has both. The grown size and the
injected `s.dylib` (17 Nov vs 24 Nov) are not the cause. `check-root.sh` now fails such a root (both were soft before). Fix for a
root of that age: rebuild it from current main, or run `45-media-library.sh` and `edit-launchd.py --keep com.apple.medialibraryd`
on its mounted image.

## Also seen on 24B156, separate

- About 30 to 70 app-extension aborts a boot (SettingsImportExtension, the Spotlight index extensions of Music, TV, Books,
  Home, Tips, SupportFlow, Contacts, Notes, Phone, Podcasts, Voice Memos): `-[PKService checkEnvironment:]` (PlugInKit) puts
  "?" in a 1 KiB buffer, calls `sandbox_container_path_for_pid(getpid())` and raises NSInternalInconsistencyException (with
  errno) unless the call succeeds with a path longer than one byte (+344 is the return from the raise). The kernel's Sandbox
  stand-in (`bsd/kern/sweet_amfi.c`) answered ENOENT to every operation 4. Fixed in the kernel (Scion-Project/xnu,
  `agent/crash-sweep/sbx-container`): operation 4 answers the `CFFIXED_USER_HOME` that pkd/RunningBoard put in the process's
  environment (the container containermanagerd gave them), ENOENT without it as before.
- `com.apple.medialibraryd` is no longer trimmed (`lists/daemons-bp.keys`, `speed/trim-s1.list`): with it back and
  `45-media-library.sh`, Settings > General > About no longer aborts and atc went from 15 aborts a boot to 0 (phone 1, root S2,
  18 Nov).
- Settings > Bluetooth opens as a blank white page on 24B156 (it drew on 24A446). No Settings abort came with it (boot o272,
  13:35). Not investigated.

## About > Capacity "0 KB" (18 November)

Seen on the 24B156 port: Settings > General > About shows **Capacity: 0 KB** (iPhone Storage asks the same question).

Where the number comes from (24B156's `AboutSettings.bundle`, `-[PSGAboutDataSource _loadValues]`, a single-user device):
`MGCopyAnswer("DiskUsage")[kMGQDiskUsageTotalDiskCapacity]`, rounded to whole GB and formatted decimal. The root image being HFSX
instead of APFS is not the cause: Available comes from `NSURLVolumeAvailableCapacityForImportantUsageKey` (statfs), and
`APFSVolumeGetSpaceInfo` is only called for a multi-user iPad.

libMobileGestalt's `NANDSize()` (strings "`SInt64 NANDSize(void)`", "`IOServiceGetMatchingService() for disk0 failed!`",
"`kIOMediaSizeKey`") takes TotalDiskCapacity from the IORegistry, not from the file system:

    IOServiceGetMatchingService(kIOMasterPortDefault, IOBSDNameMatching(kIOMasterPortDefault, 0, "disk0"))
    IORegistryEntryCreateCFProperty(entry, CFSTR("Size"), kCFAllocatorDefault, 0)      -> CFNumber SInt64

The kernel has no IOStorageFamily, so no IOMedia and no `disk0` (`XNU-MICROSD.md` section 10): the lookup fails, NANDSize is -1, the answer
is 0. (`TotalDataCapacity` and the rest of `DiskUsage` are `statfs("/private/var")` and were not the problem. The MobileGestalt cache
that `94-camera` removes is not involved either: it only holds what the first boot computed.)

The change is in the kernel, `Scion-Project/xnu` pull request 64: `bsd/dev/herolte_ufs.c` records the LUN's size (the GPT's backup header
LBA + 1) when it finds the root partition and calls `sweet_media_publish()` (`iokit/Kernel/arm/SweetMedia.cpp`), which attaches a plain
IOService named `disk0` under the platform expert with `BSD Name` = `disk0`, `Size`, `Whole`, `Writable`, `Removable`. It is not an IOMedia
(DiskArbitration and IOStorage matching do not see it). A 64 GB S9 should show **64 GB**. The boot log has
`SWEET MEDIA: disk0 registered, Size <bytes>`. No root step is needed. Built, not yet run on a phone.

## iPhone Storage spins forever (10 December)

Settings > General > iPhone Storage never fills in on phone 1 (9 and 10 Dec 2026, root built before 18 Nov): Preferences at 95-97%
CPU and launchd at about 55% for as long as the page is open, and storagedatad, storagekitd and spaceattributiond never started
(no `exec` line for any of them in the console logs of 10 Dec).

Proved, from the owner root's own `launchd.log` (28-30 Nov): launchd refuses **com.apple.spaceattributiond** at every boot,
`Failed to bootstrap path: path = /System/Library/LaunchDaemons/com.apple.spaceattributiond.plist, error = 138: Service cannot be
loaded on this hardware`, and its clients then get `failed lookup: name = com.apple.spaceattributiond ... error = 3` (mobileassetd,
milod, fileproviderd). The job carries `_LimitLoadToDeviceTree` = `filesystems:e-apfs`; the S9's ADT has no `/filesystems` node with
`e-apfs` (none in phone 1's boot image of 10 Dec either). storagedatad, storagekitd and com.apple.cache_delete are enabled, demand-launched
jobs on that root, and no root list (`fullroot/lists/`) disables any of them.

Hypothesis, not yet shown on a phone: the missing spaceattributiond is what iPhone Storage waits on. The pattern is the one Settings > Wi-Fi
had while wifid was refused the same way (WIFI.md: Preferences and launchd at 95% and 58%). Note that Preferences runs near 100% with launchd
at 25-50% in the first ten seconds after every Settings launch of 10 Dec, whatever page was opened; that part is not explained here
(`sbprof=Preferences` samples it).

The change: `fullroot/steps.d/47-storage.sh` (default on, `ENABLE_STORAGE_JOBS=0` off, `undo` puts the key back) takes the
`filesystems:e-apfs` limit off the job, as `wifi/62-wifid-loadable.sh` does for wifid; the job is otherwise Apple's. The device tree is not
changed (the root is HFS+, so claiming APFS would be false). `check-root.sh` fails a root where storagedatad, storagekitd,
spaceattributiond or com.apple.cache_delete is not an enabled job, or where spaceattributiond still has a device-tree limit. Tested on a
synthetic root (`fullroot/storage-step-test.sh`, in CI); NOT RUN ON A PHONE.

Phone 1, 12 Dec 2026 (notes fileindexerd-1212, boot FT2, the step's change made on the running root): the step is now **default off**.
Loaded on the HFS+ root, spaceattributiond checks /private/var and /private/var/mobile for `VOL_CAP_FMT_CLONE_MAPPING` (full clone
tracking, an APFS feature that sweet_hfs does not claim: its clonefile is a copy), logs "Space Attribution Framework is NOT supported"
and exits 0; launchd starts it again every 10 s from boot +23 s for as long as the phone is up (21 starts in 3.5 min; the loop
went on with fileindexerd stopped). Beyond that check the framework's work is APFS-private fsctls (six 'J' commands), which HFS+
answers with ENOTTY, so loading the job cannot make iPhone Storage work on this root. `ENABLE_STORAGE_JOBS=1` still applies the step;
`check-root.sh` requires the limit to be gone only then. Whether iPhone Storage still spins with the job left limited is not measured.
