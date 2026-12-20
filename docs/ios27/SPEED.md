# iOS 27 on the Galaxy S9: boot time and trap cost (9 November 2026)

What was measured on one S9, between midnight and 03:00 UTC on 9 November 2026, to make the iOS 27 boot shorter and the UI less starved, which of it
is kernel and which is root, and what is still slow. The kernel changes are in this repository behind a boot-argument; the root edits are tools you
run on your own root image; nothing of the builder's images, caches or logs is here.

**What is verified, and how.** The numbers below were taken on a phone with a kernel (`kernel-speed3`) that had the changes on unconditionally, and a root
edited as described. That kernel was Starbite's merged kernel from `main` after #255 plus a 14 KB diff. This repository carries the same diff in two parts,
`scion/xnu-12377-starlte:osfmk/arm64/sweet_a64e.c` and `bsd/dev/starlte_smp.c` (new files of the port) and `commit 0426 of scion/xnu-12377-starlte`, with one change: each
behaviour is behind a bit of the boot-argument `sweetspeed=<mask>` (default 0, nothing changes), as this repository ships behaviour changes. The applied tree
was compared with the speed3 sources file by file: they differ only by those switches. With `sweetspeed=31` the code is the code that ran. **The gated
kernel itself was built (the iOS-target STARLTE kernel, as for #255) and not booted**; `tools/ios27/cmdline/starlte-fast.txt` is the command line of the best
boot below with `sweetspeed=31` added (it now has `sweetspeed=2047`, with the night run's bits of `NIGHT.md`, and `sweettrace=0`, the default, is out for room) (and `a5fb_noconsole=1` taken out: the STARLTE framebuffer driver reads `sweetfb_noconsole` only, and the line is limited
to 607 bytes).

> **20 December 2026: "it takes ages to load icons" is the first boot of a root, not the boot.** See
> [The first boot of a root](#the-first-boot-of-a-root-20-december-2026) at the end.

> **18 November 2026: the daemon trim below is withdrawn.** Trimming daemons is no longer the approach ("keep iOS as intact and clean as
> possible, we want to fix services, not remove them"). `trim-s1.list` now holds only the three hardware-less jobs it had (aned, watchdogd,
> securityresearchdeviceinit); the full root's policy is in [FULLROOT.md](FULLROOT.md#daemon-policy). Speed comes from fixing what a daemon
> trips over (A64E/PAC traps, crash loops, missing hardware answers), not from removing it. The s1w row is kept as history.

## The boots

One change set each, one root each. "Display" is the time from the reboot command to the first frame.

| Boot | Kernel | Root | Result |
|---|---|---|---|
| m3c (before) | #255's, all eight cores | the GPU track's | 4-13 fps; Spotlight alone 600 thousand PAC traps a second; `backboardd` 59 s of CPU compiling Metal shaders; display 72 s |
| s1w | same | 86 daemons off (`trim-s1.list`), `backboardd` out of the Metal clients, wallpaper from a static image | 6-23 fps; wired memory 330 MB against 780 |
| s2 | same | the Metal track's new plug-in | stable; showed a 29 s gap in the kernel's boot |
| s3 | s3 kernel: the soft M3 pins (0425) and the diagnostics (pin and A64E hot-spot lines, `SBBOOT` stage times) | same | found the 30 s IORTC wait, PACGA at 800 thousand traps a second, and the FP16 instructions that pin threads |
| s4 | s3 plus no IORTC wait, FP16 FMOV/FCMP emulated on the M3s, PACGA as AND | the shared cache's PACGA and `LDRAA/LDRAB` rewritten ahead of time (`edit-s4.sh`) | display 33 s after the reboot command (s3: 72 s); PAC traps about zero at idle |
| s5-s6 | s3 plus a sampler (not here) | s4 plus the Settings patch (`edit-s6.sh`) | found and fixed the Settings freeze |
| s7 | the s4 kernel | s6's root | the best boot: display on 35 s after the command, idle CPU 3-5 % at 80 s |

## What each change does

All of the kernel's are in `sweetspeed=<mask>`; `scion/xnu-12377-starlte:osfmk/arm64/sweet_a64e.c` has the table.

| Bit | Change | What it bought |
|---|---|---|
| 1 | `IOKitInitializeTime` does not wait 30 s for the `IORTC` resource (`iokit/Kernel/IOStartIOKit.cpp`; no driver on this port publishes it) | 30 s of every boot |
| 2 | on a Mongoose M3: `FMOV Hd,#imm`, `FMOV` between H and W/X, `FCMP/FCMPE` H are emulated (moves and compares: exact) instead of pinning the thread to an A55 | the FP16 pins of iOS 27's UI code, which was the reason threads did not stay on the big cores |
| 4 | `PACGA` gives `Xn & 0xffffffff00000000`, so that the trapped ones agree with the cache's rewritten ones | with the rewrite, PACGA stops trapping |
| 8 | `SBBOOT <ms> ms: <stage>` lines from `kernel_bootstrap`, `kernel_bootstrap_thread` and `bsd_init` | how the boot time was found |
| 16 | `STARLTE PIN: <program>[pid] ...` for each of the first 64 thread pins, then one every 10 s at most | which program, and which instruction, pins |

Always on, as diagnostics that do not change what runs: a table of the 512 hottest non-LSE emulated user PCs with their instruction words, printed by the
`startop=1` report as `STARLTE A64E hot:`.

**Order matters for bit 4.** The root rewrite (`edit-s4.sh`, the `PACGA` to `AND` rewrite of the cache) and the kernel's bit 4 must be on together: a
rewritten site and a trapped one would otherwise give different values for the same input. To go back to a kernel without bit 4, put the original cache
files back first (copy the subcaches before you rewrite: the script prints which ones it changes).

## The root

All of it is on your own root, with tools that read nothing of Apple's except the root you give them. `tools/ios27/speed/`:

| Tool | What |
|---|---|
| `a64e-rewrite2.py` | `tools/ios27/a64e/a64e-rewrite.py` plus the `PACGA` and `LDRAA/LDRAB` with writeback rewrites. It leaves libcorecrypto alone (the default of `--skip`) |
| `edit-s4.sh` | attaches a raw root image and runs it over the cache |
| `trim-s1.list`, `edit-s1.py`, `edit-s1.sh` | was: the 86 launchd jobs the s1w boot did without (Siri, Spotlight, intelligence, Photos analysis, Music, Health, iCloud...); now declarative: the hardware-less jobs, `daemons-bp.keys` and the stop-gaps of `fullroot/lists/daemons-stopgap.list` (FULLROOT.md, "Stop-gaps (tracked)") are in `launchd-disabled.plist`, everything else is put back; `backboardd` taken out of `mtl2-clients` |
| `cachepatch.py`, `edit-s6.sh` | patches one word of the cache at an address, only if it is the expected one: the Settings freeze patch |
| `swift-timebase.py` | makes libswift_Concurrency's deadline conversion use the S9's 26 MHz timebase (TIMEBASE.md); cache-pipeline step 5c runs it |
| `audio-timebase.py` | makes the audio stack's host clock (CoreAudio's host-time converters, AVAudioTime, the 24e6 / 1/24e6 constants of the audio images) use the S9's 26 MHz timebase (TIMEBASE.md, "The audio host clock"); cache-pipeline step 5d runs it |

**The Settings freeze.** Preferences' main thread blocks in `SCNetworkInterfaceCopyAll`, in `__wait_for_IOKit_to_quiesce`, in `SCDynamicStoreNotifyWait`:
configd's InterfaceNamer never reports IOKit quiet on this kernel. SystemConfiguration's `____wait_for_IOKit_to_quiesce_block_invoke` starts with
`pacibsp` (unslid address `0x1ab5bc514` in the iOS 27.0.1 cache the work used); changing that word to `ret` ends the wait. The real fix is the IOService that
keeps IOKit busy; it was not found.

**Superseded on 18 November 2026** by `tools/ios27/a64e/fips-seal.py`, which recomputes the self-test's seal for the rewritten code (`docs/ios27/CORECRYPTO.md`).
**Not published.** An earlier step rewrote libcorecrypto too, which makes its FIPS self-test fail, and the work ran for a while with a locally made stand-in
for the test's helper. That is a local, optional step the builder took on their own root: this repository has no stand-in, no way to make one and no tool that
needs one (`a64e-rewrite2.py` skips libcorecrypto unless told not to), and `docs/ios27/EIGHT-CORES.md`'s rewrite skips it too. Root images, the originals of
every cache file the tools change, the work's logs and the boot images are not here either: they carry the builder's own IPSW and identity.

## What was found and is not fixed

- **A boot dance** (every boot but s1w; found and fixed afterwards, `NIGHT.md`: launchd's kqworkloop limits killed the daemons, `sweetspeed&256`): SpringBoard is relaunched every 5 s four times (`ThrottleInterval`), and `backboardd` is killed twice at about 10 s
  while still in dyld (fixing up the non-cache dylibs `s.dylib`, `libsbgl`, `libOSMesa`, 16 MB, on a cold boot); the third `backboardd` reaches the display
  1.3 s after exec. It costs about 20 s. Who kills it is unknown (no crash, no launchd message). Ideas: warm those libraries into the page cache before
  `backboardd` starts; find the 10 s killer.
- **GPU submits are synchronous** (`NIGHT.md` has asynchronous ones behind `sweetspeed&64`, submit 48 us against 165-192 us, frame rates unchanged): StarbiteMali's `SBM_SUBMIT` runs the job chain to completion, polling; 2-3 thousand submits a second while
  scrolling, 27-37 % of `backboardd`'s time. The present copy is 2.3-2.6 ms a frame (under 3 % at 10 fps) and is not the bottleneck; zero-copy scan-out
  to the DPU was not tried.
- **Crash loops** left in the best boot (`NIGHT.md`: `imagent` and `terminusd` disabled, the `kbd` crash patched out of the cache): `MessagesBlastDoorService` every 10 s (imagent), `terminusd` at boot, and `kbd` on the first use of the keyboard
  (a null dereference in SafariCore's `WBSSetUpAccessToAppDataContainerWithIdentifier`, reached through the one-time-code autofill provider: Safari's app
  data container is missing).
- `sweettrace=0` alone does not stop the pid 1 system call trace of this kernel; the command line keeps `sweettracename=none` too.

## Reproducing it

    # the kernel: the ios-27 profile's tree (docs/ios27-starlte.md), then the build of tools/ios27/build-xnu-12377-ios.sh
    # the boot arguments:  tools/ios27/mkpayload-ios26.sh NAME tools/ios27/cmdline/starlte-fast.txt
    # the root:            tools/ios27/speed/edit-s1.sh ROOT.img ; tools/ios27/speed/edit-s4.sh ROOT.img ; tools/ios27/speed/edit-s6.sh ROOT.img

The command line is `starlte-8core.txt`'s neighbour: the eight-core set with `cpufreq_gov=1 cpufreq_gov_big_min=1794000` (the governor of `starlte/0421`),
`sweetm3unpin=100` (the soft pins, `0425`), `sweettrace=0 sweettracename=none`, the Metal client list of `docs/ios27/METAL.md` and `sweetspeed=31`.
The unpin and the governor were on in the later boots above; their effect alone was not separated from the rest.

The next run, with a profiler, is in `OPTIMISE.md`.

## The first boot of a root (20 December 2026)

Read from the gate's console captures of 19 and 20 December with `tools/ios27/fullroot/boot-timeline.py` (eleven
boots of iOS 27.3 roots on one S9, eight of iOS 27.2 roots on two); nothing here was measured by rebooting a phone.
Every boot in those captures is the first boot after an install, so "warm" below means a root whose base image had
booted before, not a second boot of the same root. **No capture holds a second boot of an iOS 27.3 root: that is the
measurement still to take** (a plain reboot once the CPU has settled, then `boot-timeline.py` on its log).

| seconds from the kernel's first line | iOS 27.3, cold root | iOS 27.2, warm base |
|---|---|---|
| kernel `bsd_init` done | 5.8-6.0 | 1.5 |
| backboardd's GPU device | 32-40 | 11-22 |
| first presented frames | 43-49 | 19-29 |
| lsd builds the LaunchServices database | 44-53 to 115-127 | no such work |
| SpringBoard's GPU device (it can draw the Home Screen) | 121-147 | 29-42 |
| all eight cores busy until | 16-24 min | 2-4 min |

All rows are log lines except the last, which is `cpufreq_gov`'s load (big cluster at 400 %, little at 100 %).

**The cause is the base image, not the OS version.** `tools/ios27/fullroot/root-warmth.sh` on the two bases the
channel roots are cloned from: the 27.3 base has no LaunchServices database, 0 data containers and empty caches (it
was built from the OS images and never booted); the 27.2 base has the database, 248 application, 956 extension and 18
daemon containers and 194 MB of caches (it was pulled from a phone). So every install of a 27.3 channel root makes
iOS do all of its first-boot work again:

1. **About 75 s before the Home Screen: the LaunchServices database.** SpringBoard starts at 6 s, says nothing from
   9 s to about 120 s, and gets its GPU device 2-6 s after lsd's last line. lsd writes the same 1263 "denied attempt to
   escape CPU monitor" lines in every one of these boots and none on a 27.2 boot. Not a
   timeout: the big cluster is at 200-350 % for the whole span.
2. **Minutes 2 to 16-24: the wallpaper gallery.** PosterBoard runs all thirteen wallpaper extensions (80-130 starts
   a boot against one extension, the wallpaper in use, on a warm base), each compiling its pipelines with no cached
   binary ("a binary archive miss"). The eight cores stay at 100 % while their lines run and fall to 20-50 % of the
   big cluster two to four minutes after the last one; widget renderers and about 200 processes a warm base
   never starts run in the same window. The one 27.3 boot in which no wallpaper extension drew settled by minute 8.
3. **4.4 s in the kernel**: `vfs_mountroot` to `VFS_ROOT`, 4478 ms on the 27.3 roots, under 300 ms on the 27.2 ones.
   Not looked into further (the 27.3 volume is the larger one).

Loops that do not end and are not first-boot work are small beside this: a crash-looping daemon costs a crash report
every ten seconds, and the phone still settles at about one core or less with one running.

**What to do.** Boot a 27.3 root once, leave it until the load falls (`boot-timeline.py` shows the minute), pull the
root from the phone and use that image as the base for channel roots, as the 27.2 base was made. `gate/channel/mkroot.sh`
now prints `COLD-BASE` when the base it is given has never booted. Which processes hold the cores cannot be read from
a plain capture (it has no CPU per process); the kernel's `STARLTE TOP` report gives it: boot-argument `startop=1`, or
on a running phone the USB console's `sysctl kern.hakios.sweetprof=1000`, which also turns the sampling profiler on.

### Done, and measured (20 December 2026, later the same day)

A 27.3 root was left to boot on one S9, the phone was put in TWRP and its root pulled (read only), and the next
channel root was cloned from that image with `gate/channel/mkroot.sh` (`root-warmth.sh`: warm). The same phone, the
first boot after each install, read with `boot-timeline.py`:

| | cold base (19:32 boot) | warm base (20:33 boot) |
|---|---|---|
| kernel `bsd_init` done | 5.9 s | 1.5 s |
| lsd builds the LaunchServices database | 48-138 s | no such work |
| SpringBoard's GPU device (Home Screen) | 148 s | 39 s |
| DHCP | 349 s | 28 s |
| big cluster under 50 % from | not by minute 14 (400 %) | minute 8 (19 %), minute 10 (0 %) |
| crashes (reason lines) in the first 10 minutes | about 45 | 2 |

Two things a base pulled from a phone carries that a root must not keep, both handled by `mkroot.sh` now: the
phone's per-boot temp (`99-var-temp.sh`, 0.62 GiB here) and its native-Metal refusal markers
(`/private/var/local/mtl2-native-refused`: four processes had one). The image holds the phone's own data, so it
stays on the builder's machine.

**Most of "the crash loops" were lines, not crashes.** A crash prints about twenty `CRASH` lines; the cold boot's
speech extensions (`extension check-in timeout`) died 5-8 times each in two minutes of starvation and then stopped,
and do not die at all on the warm base. What did loop was ours: the store library's `connect()` hook
(`tools/ios27/appstore/src/inject_store.c`, `my_connect`) called itself (the App Store app at 160-177 % of a core, three daemons overflowing
their stacks), fixed in #958, and `IDSBlastDoorService`, which asserts "BlastDoor cannot run unsandboxed." at every
start and is renamed by `steps.d/50-xpc-disable.sh`.


## The storage is flash, and the kernel now knows (20 December 2026)

The S9's storage drivers left `DKIOCISSOLIDSTATE` unanswered, so the boot log said `spec_open : … isssd is (0)` and XNU
ran the root as a rotating disk: the low-priority I/O throttle used its disk periods (40/85/200 ms a turn for tiers 1 to
3, against 5/15/25 ms), and the mount had no `MNTK_SSD`. A standard daemon's threads are tier 1 or 2, so every page-in
they took while the boot's tier 0 I/O ran waited in those steps: `sapd-ios` took nine minutes to page in 8.7 MB. From the
fork commit `1d68d4d4` (Scion-Project/xnu#190) the drivers answer 1.

`sysctl debug.sweet_throttle` on the USB console is the measure: the throttle's sleeps and milliseconds slept by tier,
then the twelve processes that slept longest (`name[pid] sleeps/ms`). Phone 2 (27.2), one boot each of the same root
and boot line:

| | `isssd is (0)` | `isssd is (1)` |
|---|---|---|
| Thread-seconds slept in the throttle, 2 min after SpringBoard (tiers 1 / 2 / 3) | 2224 / 13837 / 109 | 903 / 5133 / 11 |
| The same, 10 min after | 2226 / 14515 / 111 | 904 / 5965 / 12 |
| PerfPowerServices, searchd, duetexpertd slept (s, at 10 min) | 1850, 732, 607 | 669, 223, 239 |
| Kernel start to the first 5 s window at 50 frames a second or more | 119 s | 99 s |
| Ten console swipes at 5 min: frames two refreshes apart / three or more, in the first 10 s | 127 / 20 | 7 / 0 |
| The same at 10 min | 133 / 22 | 5 / 0 |
| Longest gap between the compositor's commits in those windows | 67 ms, 61 ms | 33 ms, 32 ms |

Still there: about 6,000 thread-seconds of throttle sleep in the first two minutes. The throttle's windows (25/100/500 ms
after the last higher-tier I/O) do not depend on the answer; nothing here changes them.

Not the default, and why: `sweetucache` (the kernel does EL0's cache maintenance on the M3 cores, which cures stale
run-time code there) was tried as the default on every core in the same session. `SCTLR_EL1.UCI` traps `DC CIVAC` with
`IC IVAU`, and the Metal driver cleans every buffer it hands the GPU with `DC CIVAC`: the compositor's cache sync went
from 1.2 ms a frame to 43-49 ms and the screen from 60 frames a second to 19 (86 million traps in four minutes, about
0.65 µs a line; `kern.sweet_ucache_abs` counts the time). It needs to follow the thread of a process that writes code,
not a core.
