# The clock at boot (Galaxy S9, iOS 27)

**State (20 December 2026): written, built and host-tested; nothing here has run on a phone.**

## What the phone does today

Every boot of the S9 starts with the calendar at the moment its BOOT image was made, and stays there for minutes:

```
STARLTE RTC: the clock says 2018-02-18 11:41:18 (1518954078); uptime 1 s: 1518954078
STARLTE RTC: not used (the year is not 2024-2099: the clock was never set); the calendar starts at sweetepoch= 1796936910
com.apple.xpc.launchd|2026-12-10 21:08:36.524589 <Notice>: hello, launchd ...
```

- The PMIC's clock (S2MPS18, read through ACPM) runs and is set up (`CTRL 0x02`, `CAPSEL 0xf0`), but nothing has
  ever set it: it counts on from 2018. The kernel reads it (`rtc_pmic=1`) and rightly does not use it.
- So the calendar starts at `sweetepoch=`, which `tools/ios27/s9/make-boot-image.sh` writes into the BOOT image's
  command line when the image is made. A BOOT image flashed ten days ago starts every boot ten days ago.
- The kernel never wrote the PMIC's clock: the platform expert's `setGMTTimeOfDay()` was empty, and both drivers
  (`bsd/dev/starlte_rtc.c` in the fork, `drivers/power/pmic/hakios.s2mps18_rtc.c` on the 16.5 line) are read-only by design.

Later in the boot the time is corrected. The console log does not say by whom; `timed` is the only time daemon
running (started within ten seconds of boot), so it is taken to be `timed`, from the network. launchd's own dated
lines bracket when, on phone 1's four 27.3 boots of 20 December (times UTC, as the Mac mini stamped the lines):

| boot | network (DHCP) | last line still dated 10 Dec | first line dated 20 Dec |
|---|---|---|---|
| 03:30 | 03:36:23 | 03:35:06 | 03:44:47 |
| 15:03 | 15:09:26 | 15:07:48 | 15:14:37 |
| 16:38 | 16:44:57 | 16:43:52 | 16:58:44 |
| 17:17 | 17:17:50 | 17:17:23 | 17:21:56 |

launchd prints a dated line only now and then, so each pair is a bracket, not the moment: the correction came after
the network was up and no later than 4 to 14 minutes after it. Until then every program sees a date ten days old.
On the 16:38 boot an Apple ID sign-in showed "Verification Failed" at 16:49 and 16:52, inside that boot's bracket;
whether the clock was still wrong at those moments is not known, and neither is whether a stale clock is what
sign-in fails on.

## The floor from the root (no new BOOT image)

`tools/ios27/fullroot/steps.d/42-clock.sh` (run by the full root build and by `gate/channel/mkroot.sh`;
`ENABLE_CLOCK_FLOOR=0` leaves it out):

- writes the time the root is built into `/usr/local/share/scion/clock-build`;
- installs `/usr/libexec/scion-clockd` (`tools/ios27/clock/`) as the LaunchDaemon `org.scion.clockd`, `RunAtLoad`.

`scion-clockd` at start raises the clock to the newer of

1. the root's build time, and
2. the last time it saved on the phone, `/private/var/db/scion-clock/last`, written every five minutes and when the
   daemon is stopped,

and says one line on the console:

```
scion-clockd: the clock said 2026-12-10 21:08:36 UTC; raised to 2026-12-20 16:26:02 UTC (when this root was built)
scion-clockd: the clock said 2026-12-10 21:08:36 UTC; raised to 2026-12-20 17:03:10 UTC (the last time saved on this phone)
scion-clockd: the clock says ..., not behind the floor ...: left alone
```

The rules (`clock_floor.h`, tested on the host by `tools/clock-floor-test.sh`):

- **Never backwards.** A clock at or past the floor is left alone.
- **A saved time is believed only between the build and ten years after it.** 1970, the hardware clock's 2018 and a
  clock once set to 2090 by mistake are not carried into later boots.
- **The save file never goes back**, and is written whole beside itself and renamed.

So a restart resumes within five minutes of where the phone was (less the time it was off), and a freshly installed
root at the time it was built, not at the BOOT image's date. `timed` still corrects the rest from the network.

What this is not: it is a LaunchDaemon, so it runs among launchd's first jobs, not before them. `timed` and `apsd`
start in the same seconds; `akd` started 57 seconds into the 16:38 boot. launchd's own first lines will still carry
the old date. The step removes a save file the base image carries (a base pulled from a phone), so a new root never
starts later than its own build.

The idea of a floor from what the volumes know is ios-hyper's (its CHANGELOG, "The clock no longer starts in
1970", done there in process 1); no code of theirs is used.

## Setting the hardware clock (kernel, needs a BOOT image)

The fork (Scion-Project/xnu#188, in the pin of `profiles/ios-27.conf` from `fc7a9541` on, so in every iOS 27 kernel
built from here) adds `rtc_pmic_set=1`, **off by default**: when iOS sets the calendar, the platform
expert's `setGMTTimeOfDay()` writes the same time to the PMIC's clock, so the next boot's read finds the real time
and the floor above is hardly needed.

- The write is the sequence of Samsung's kernel driver for this PMIC (`drivers/rtc/rtc-s2mps18.c`, read for the
  facts): the seven counters at `0x05`..`0x0B` in binary (hours with bit 6 from noon on, the weekday as one bit),
  then `UPDATE` (`0x02`) with WUDR (bit 1). The phone's own log agrees with the layout: `HOUR 0x4c` for 12:19,
  `WEEK 0x01` for a Sunday.
- Written only when the time is one the boot's read would use (2024 to 2099, not behind `sweetepoch=`), the clock is
  already set up (binary, 24-hour, `CAPSEL[7:4] = 0xF`), and it differs by more than two seconds from what this boot
  wrote: once when the time is first set, then only when it is stepped.
- `CTRL`, `CAPSEL`, WTSR/SMPL and the alarms are never written.
- The encoding is pure (`bsd/sys/hakios.starlte_rtc_regs.h`) with a host test in the fork
  (its `starlte-rtc-test.sh`): held against `gmtime()` and read back with the boot read's masks across 2024-2099.

To prove on a phone (one BOOT image with `rtc_pmic_set=1` on the line):

1. after the network is up: `STARLTE RTC: rtc_pmic_set: the clock is set to 2026-.. UTC (UPDATE was 0x00; write 1 of this boot)`;
2. restart: `STARLTE RTC: the clock says <the real time>` and `STARLTE RTC: using the clock: ...`, and launchd's first
   lines dated today;
3. Android or recovery, if booted afterwards, show the same time (S-Boot and Samsung's kernel read this clock as UTC).

Not known until then: whether the PMIC's write buffer is taken as described on this phone, and whether S-Boot's read
at the next boot latches the counters the way it has for the 2018 time.

## Files

| | |
|---|---|
| `tools/ios27/clock/clock_floor.h` | the rules, pure |
| `tools/ios27/clock/scion-clockd.c`, `build.sh`, `org.scion.clockd.plist`, `scion-clockd.entitlements` | the daemon (ad-hoc signed with `com.apple.private.settime`, which the kernel's `settimeofday()` asks for) |
| `tools/ios27/clock/clock_floor_test.c`, `tools/clock-floor-test.sh` | the host test |
| `tools/ios27/fullroot/steps.d/42-clock.sh` | the root step |
