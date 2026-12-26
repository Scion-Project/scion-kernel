# iOS 27 on the S9: the full root and the one-script build (`tools/ios27/fullroot/`)

`build-full-root.sh` turns the device's own decrypted iOS 27.0.1 (24A446, N104AP) OS / SystemOS / AppOS images into a flashable raw
HFSX root for the Galaxy S9's USERDATA (volume at byte 0, sparse file, 32 GiB by default; ~20 GiB used). Nothing Apple is in this
repository: the script reads the builder's own images and writes only to the builder's disk.

    sudo tools/ios27/fullroot/build-full-root.sh build          # IPSW images -> out/root-full.img
    sudo tools/ios27/fullroot/build-full-root.sh verify IMG     # fsck + read-only attach + offline checks
    tools/ios27/fullroot/build-full-root.sh flash SERIAL IMG [BOOT]   # TWRP; the serial is required and pinned in every adb call
    tools/ios27/fullroot/verify-boot.sh SERIAL BOOT LABEL [MIN] # one verification boot, timestamped console capture, boot-metrics.py

## "Full" means
Every file of the OS image and of the SystemOS + AppOS cryptexes. The earlier ("trimmed") builds left out, to fit 16-24 GiB:
`/System/Library/{LinguisticData,PreinstalledAssetsV2,NanoTimeKit,Health,OnBoardingBundles,Audio,Assistant}`, all non-English
`*.lproj`, `*.espresso.*`, `*.mlmodelc`, the TTS/CVNLP model directories and 39 of the 50 stock apps (kept in
`/private/var/staged_system_apps`). That is ~4.3 GiB; the full root puts all of it back and installs every stock app into
`/Applications`. Still left out: the two `dyld_shared_cache_arm64e.symbols` files (1.2 GB, debug symbols only).
No asset catalog, icon or `.icns` was in the trimmed set (checked file by file against the images), so the trim is not what makes
some Settings rows lack icons.

## Pipeline
1. `pipeline/cache-pipeline.sh` (unprivileged): copy the stock shared cache, `a64e-rewrite` (arm64e -> arm64), `stubscan --fix`
   (stub islands outside image `__TEXT`), `lse-rewrite` (hot LSE atomics -> LL/SC thunks), `a64e-rewrite2` (PACGA / LDRA writeback),
   the builder's own single-word cache patches (`$IOS27_PRIVATE/patches.txt`, not in the repo), then the full AOT rewrite
   (`aot/rewrite-grow.py`: every remaining non-ARMv8.0 instruction class, stubs in grown TEXT mappings) -> `fix-cs.py` ->
   `grow-check.py` (replay of the kernel's shared-region mapping rules; must print `FAILS 0`). The AOT pass needs an instruction
   "oracle" table generated from the builder's own cache (`$IOS27_PRIVATE`/`aot/oracle/`, not in the repo).
2. `pipeline/root/stage-full-root.sh` (from `tools/ios27/stage-ios-root.sh`): the full copy, the rewritten cache hard-linked into
   `/System/Library/Caches`, every stock app installed.
3. `steps.d/NN-name.sh ROOT` in name order, each idempotent, `ROOT` = the mounted volume with owners on, run as root. A fix from
   another branch is one more file in that directory:
   `10 macho-a64e` (PAC rewrite of every arm64e Mach-O outside the caches) | `20 launchd` (hardware + crash-loop daemons only,
   `_PanicOnCrash` dropped; `lists/`; `DISABLE_HOGS=1` adds the opt-in CPU-hog list) | `30 overlay` (builder's userland shims,
   manifest-checked) | `40 prefs` (Reduce Motion / Reduce Transparency OFF, CA compression off, watchdogs off) |
   `50 xpc-disable` (MessagesBlastDoorService) |
   `60 sileo` (the package manager: the Procursus bootstrap with Zebra, Sileo or both as `/jb`, seeded to `/var/jb` at the first
   boot, kept and flushed; default on, `ENABLE_SILEO=0` turns it off; needs `tools/ios27/sileo/prepare.sh` first, whose
   `PACKAGE_MANAGER=zebra|sileo|both` (default `zebra`) says which; [SILEO.md](SILEO.md)) | `61 zebra` (Zebra's copy in
   `/Applications`, when the prefix has Zebra) |
   `70 lsd-extkit` (ExtensionKit FeatureFlag off + LaunchServices store rebuild: the kernel has no AMFI trust cache, so the signed
   extension-point cache was rejected and no framework-declared extension point registered; `ENABLE_LSD_EXTKIT=0` turns it off) |
   `99 var-temp` (last: empties a booted root's leftover temp, keeping each directory with its owner and mode:
   `/private/var/dirs_cleaner/*`, the per-user `DARWIN_USER_TEMP_DIR`/`CACHE_DIR` trees iOS has set aside to delete,
   `/private/var/folders/*/*/T/*` and `/private/var/tmp/*`; the caches in `folders/*/*/C` are kept; logs entries and KiB per
   directory; `CLEAN_VAR_TEMP=0` skips it). A root built here from the IPSW images has none of it (24B156's OS image has no
   `dirs_cleaner` and an empty `tmp`), so here it removes nothing; `gate/channel/mkroot.sh` runs it on every channel root,
   which is a clone of a base pulled from a phone: the Dec 2026 base carried 7.3 GB in `dirs_cleaner` (278 directories from
   its boots, 10-13 Dec), about 7 GB more free on a 32 GiB root that had ~1 GB. `apply-step.sh IMG steps.d/99-var-temp.sh`
   does the same to any image.
4. `check-root.sh`: required files, cache hard links, patched words, launchd plist sanity, prefs, Mach-O rewrite complete.

## Daemon policy
**Since 18 November 2026: trims are not the approach.** The owner's rule: "keep iOS as intact and clean as possible, we want to fix
services, not remove them." Both sets (`DAEMON_SET=bp`, the default, and `DAEMON_SET=min`) now move out ONLY the jobs for hardware the
S9 does not have (`lists/daemons-hw.list`, `lists/daemons-bp.keys`, each entry with its reason): CommCenter x4 (Apple baseband),
fairplayd.H2 and fairplaydeviceidentityd (SEP FairPlay), security.cryptexd and securityresearchdeviceinit (SEP / Apple SoC), aned (no
ANE), nearbyd (UWB), appledepthd (depth camera), watchdogd (Apple's hardware watchdog), wifip2pd and replicatord (AWDL), prngseedd (`seputil --daemonize-reseed` fetches entropy from
the SEP every half hour; without one it fails and launchd starts it again every 10 s, for good: 26 Dec 2026, seen after 41 min in QEMU.
The kernel's generator keeps reseeding itself from interrupt timing, as before), lskdd (a DRM daemon whose
keys are the SEP's as well: an hour after the start its daily timer comes due, it ends at once and launchd starts it again every 1.5 s, for good); bluetoothd is
moved out too and put back by `92-audio-bt` as the hakios-inject one. `lists/daemons-crashloop.list` is empty and `com.apple.rapportd` is
no longer overridden off. Everything else of iOS 27 runs: Siri, Spotlight, the intelligence/ML daemons, analytics, Photos analysis,
Music, News, Weather, Health, Home, Game Center, iCloud, Find My, logd, ReportCrash, sharingd, PerfPower*, suggestd, routined, triald...
A daemon that crashes or burns CPU gets a fix (kernel or root step) or a precise task, never a trim; it is re-trimmed only if it makes the
phone unusable (boot loop, frozen UI), alone, with a TODO here under "Stop-gaps (tracked)" below (none are left). `lists/daemons-hogs.list` (`DISABLE_HOGS=1`) stays an opt-in measuring aid.
`CC_CONTROLS=1`, `CRASH_REPORTS=1` and `KEEP_JOBS` still work but are no-ops for the jobs they name (all on by default now).

A job that is on needs the jobs it talks to: `lists/job-needs.list` names, per job, a provider and the Mach service it must vend, and
`job-needs.py` (run by `check-root.sh`) fails a root where the job is on and the provider is off, overridden off, limited to a device
tree the S9 lacks, or not vending the service. Each line is a failure seen on a phone that made no noise: homed with rapportd off grew
until it was killed; fileindexerd with dasd off stays up at ~2 MB and never scans, because its indexing task is refused. A job that is
off is not checked. Add a line when a job is found waiting on a service nobody vends.

## Stop-gaps (tracked)
`lists/daemons-stopgap.list` keeps no daemon in `launchd-disabled.plist` by default now (it is the place for one in both sets, and `speed/edit-s1.py`). Stop-gaps are not
policy: with all ten on (searchpartyd, axassetsd, parsecd and dasd included; all four are back on since 12 Dec), phone 2's root (11 Dec 2026) sat at 240-520 % CPU on the Home Screen with ~130 daemons jetsammed and respawned
for 2.7 h; with them off, 12-19 % and no jetsam over a 50-min soak with two Settings visits (phone 1 the same day: see the list's
header). Each line of the list says what it cost and what iOS loses while it is off. `STOPGAP=0` (20-launchd.sh) builds without any of
them, `KEEP_JOBS=<label>` / `edit-s1.py --keep <label>` turns one back on for a test. A line goes, in its own PR, once the fix is
verified on a phone. Tracking, one task per cause:

| job(s) | cause (status) | fix / next step |
|---|---|---|
| searchpartyd | VERIFIED 11 Dec: its NVRAM state monitor gets no answer (this kernel publishes no IODTNVRAM `options` node: `nvram -p` says "not supported"), retries with "NVRAM retry sleep 15/30/60 s", and those sleeps returned at once (Swift concurrency sleeps were broken: TIMEBASE.md), so it piled up pending reads (~1300 work items/s, 25 -> 156 MB in 50 s, killed at its 120 MB limit and relaunched, 10 runs in 5 min) and kept findmydeviced at 100 % (`fetchOfflineFindingInfo`). With `speed/swift-timebase.py` (phone 1, same day): 4 min started by hand, 7.3 MB flat, no log traffic, no kill, phone at 13-15 % | DONE: back on by default (its line is gone from the list). Phone 1, 12 Dec, MF4dsh + 24B156 root with the fix, started with the root's own job plist (launchctl bootstrap + kickstart) on a phone up 2.2 h: 25 min Home idle with one Settings visit, all-CPU mean 14.4 % (median 13 %, 150 of 155 ten-second samples at or under 20 %), one searchpartyd instance for the whole run at 7.3-7.7 MB, no relaunch, no memory-limit kill, no crash, findmydeviced never in the top list. The IODTNVRAM stand-in is not needed for it: with sleeps that wait, the unanswered NVRAM read is retried every 15-60 s at no measurable cost |
| homed | VERIFIED 12 Dec (phone 1): rapportd was off. A launchctl override in the root's `/private/var/db/com.apple.xpc.launchd/disabled.plist` (written 17 Nov, before rapportd left the disabled lists on 18 Nov) kept it disabled, and `check-root.sh` still demanded it off. homed's ConfiguringStateController activates an RPClient (Rapport, `com.apple.CompanionLink`); the lookup failed (error 3), and each failure scheduled two retries, so its log doubled every ~128 s (243 -> 131692 lines in 40 min). The footprint stayed ~10 MB for 25 min, then went 13 -> 36 -> 100 -> 154 MB (+26 to +39 min). A spindump at 106 -> 240 MB in 10 s showed the hot thread in libxpc/NSXPCConnection under Rapport under HomeKitDaemon. homed hit JETSAM_REASON_MEMORY_PERPROCESSLIMIT, then the jetsam storm. Not the timebase, not Settings (visits made no difference) | DONE: back on by default (its line is gone from the list). rapportd is on: `edit-s1.py` now writes `lists/launchd-override-disabled.list` into the launchctl overrides as the full-root step does, and `check-root.sh` fails a root where rapportd is off. Phone 1, 12 Dec, XCLONETdsh (xnu 98146001) + root-d4 with the timebase fix and rapportd enabled, homed started with joblog: 45 min (08:38-09:24Z) with two Settings visits, one homed instance (launchd runs = 1) at 11-12 MB the whole time, log flat at 216 lines with 0 CompanionLink errors, in the ten-second top list once (30 % in the boot's first-unlock minute), no kill, no crash report; all-CPU from boot +11 min: mean 15.2 %, median 15 %, 246 of 258 samples at or under 20 %. rapportd: one instance from boot at 5.3-5.5 MB, never in the top list |
| parsecd, spotlightknowledged.updater (CPU) | victims of the jetsam storm (relaunch loops). The updater's own 87-89 % with Settings open was the Settings poll with a broken sleep (TIMEBASE.md): fixed, ~0 % | DONE for parsecd: back on by default (its line is gone from the list); the updater has no line (its own CPU was the broken sleep). Phone 1, 12 Dec, MF4dsh + 24B156 root with the fix, root's own job plist: 26 min alone with one Settings visit, one parsecd instance at 4.9 MB flat, in the ten-second top list 2 of 154 times (max 11 %), all-CPU mean 17.8 % (median 15 %), no kill, no crash. With searchpartyd, axassetsd and homed also on (41 min, two Settings visits): 3.8-4.0 MB, never in the top list; its one relaunch came in the storm homed started |
| axassetsd | 133-143 % CPU from minute 4 of every boot. With the timebase fix, started by hand: 4.8 MB, idle for 4 min; the boot-time trigger (first unlock / asset notifications) was not reproduced that way | DONE: back on by default (its line is gone from the list). Phone 1, 12 Dec, MF4dsh + 24B156 root with the fix, started with the root's own job plist 80 s after SpringBoard came up and before the first unlock (the boot-time trigger), 26 min with the first unlock and one Settings visit inside: one axassetsd instance for the whole run (no relaunch) at 5.1-5.2 MB, in the ten-second top list once at 0 %, all-CPU mean 17.9 % (median 15 %, 136 of 151 samples at or under 20 %; the boot's first half hour), no memory-limit kill, no crash |
| dasd | crash loop (former daemons-crashloop.list entry), never re-measured on the 12377 kernel | DONE: back on by default (its line is gone from the list). Phone 1, 12 Dec, MF4dsh + 24B156 root with the timebase fix, root's own job plist: no crash loop. 9 min (05:25-05:35Z) and then 25 min with one Settings visit (06:33-06:59Z), one dasd instance each time (launchd runs = 1, never exited) at 3.8-4.1 MB, in the ten-second top list 6 of 155 times (max 1 %), all-CPU mean 16.7 % (median 15 %, 145 of 155 samples at or under 20 %), no crash report, no kill |
| fileindexerd | VERIFIED 12 Dec (phone 1): the "Failed to init after preparing dependencies" error is NSPOSIXErrorDomain Code=19 (ENODEV) from FileProvider, which refuses a volume without VOL_CAP_INT_CLONE; our root is HFS+ and sweet_hfs had no clonefile, so it did not report the capability (its os_log at launch, through `joblog`, LOGS.md) | DONE: back on by default (its line is gone from the list). xnu #104 (pinned by #604) implements clonefile(2) on HFS as a full copy (files and symlinks; a directory still returns ENOTSUP) and reports VOL_CAP_INT_CLONE. Phone 1, 12 Dec, that kernel + 24B156 root with the timebase fix, started 1.5 min after boot through `joblog`: 45 min with two Settings visits, one fileindexerd instance (launchd runs = 1) at 1.9-2.1 MB, no Code=19 or fatal error in its log, no crash report, no kill. From boot (F1, 3 boots, #609 comment 7659445434): it scans and completes without spaceattributiond (#701). Before: ~16 crashes per 10 min at every boot |
| imagent | its crash loop was MessagesBlastDoorService (spawned through imagent), not imagent | DONE: back on by default (its line is gone from the list; check-root.sh no longer fails a root with it on and instead requires MessagesBlastDoorService.xpc renamed by `50-xpc-disable.sh`, whose QuartzCore SIGTRAP is a separate task). Phone 1, 12 Dec, root-d4 with imagent moved into launchd.plist: started by launchd at boot on four boots (RA, XP, X1C, XPU; kernels x105106, xclone, X116C, combo) with one exec each and no crash report; on XPU, 48 min with several Settings visits (wallpaper work), one instance at 17 MB with 3.7 s of CPU in total, MessagesBlastDoorService never spawned |
| terminusd, familycircled, appplaceholdersyncd | crash loops (SIGTRAP at boot / SIGABRT), not seen on the 12377 kernel with the timebase fix | DONE: back on by default (their lines are gone from the list; check-root.sh no longer fails a root with terminusd on). Phone 1, 12 Dec, boot SOK (root-d4 with all three moved into launchd.plist, together with imagent and homed, rapportd on; kernel out/combo): 36 min from boot with one Settings visit, one instance each from boot to the end (launchd runs = 1), no crash report, 0.0 % CPU in all 41 samples, RSS flat (terminusd 1.7 MB, familycircled 2.3-2.5 MB, appplaceholdersyncd 1.9 MB; homed 11-12 MB, imagent 6.9 MB), no jetsam line. Earlier the same day each also ran 8 min started by hand |

## Verification boot (what the tools are for)
`verify-boot.sh SERIAL BOOT LABEL [MIN]` flashes BOOT (read-back checked), starts `console-capture.sh` for the phone's USB port *before* the
reboot (the console moves from one /dev/cu.usbmodem to another about a minute after boot; the port's IOKit location identifies the phone),
and prints `boot-metrics.py`: first frame, SpringBoard/backboardd restarts, crash and exit table, CPU in windows after the first frame, memory.
`scripted-ui.py` writes console commands (`swipe`) at fixed times; the kernel's `touch` / `button` console commands are stubs on the
12377 kernel, so a swipe from the bottom edge (unlock) needs a kernel change first.
First numbers on the RC root (bp kernel and command line, GL compositor): cold first boot (fresh /var) first frame +104 s, warm boot +39 s,
idle 2.4-2.6% of the 8 cores from minute 3, SpringBoard/backboardd never restarted.
