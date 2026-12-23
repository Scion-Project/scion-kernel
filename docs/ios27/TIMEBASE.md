# Swift concurrency's sleeps and the S9's 26 MHz counter

## What was wrong
On the S9 `mach_timebase_info` is 500/13: the ARM generic counter runs at 26 MHz. Apple's phones have 24 MHz (125/3).
libswift_Concurrency's `swift_dispatchEnqueueWithDeadline` (what `Task.sleep`, `ContinuousClock.sleep`, `SuspendingClock.sleep`
and every other Swift-concurrency deadline ends in) turns the deadline into mach ticks with a constant `ns * 3 / 125` (for very
large values `ns / 125 * 3`). It never asks for the timebase. On the S9 that tick count is 24/26 of the real one, so the deadline
lands about 7.7 % of the uptime in the past and dispatch runs the job at once. Any sleep shorter than about uptime / 12 returns
immediately: after 40 min of uptime, nothing under about 3 min waits at all.

Measured on phone 1, 11 Dec 2026 (kernel MF4dsh, 24B156 root, uptime ~38 min; probe `clk`, own code, built with the Xcode SDK):

| call | asked | waited |
|---|---|---|
| `Task.sleep(nanoseconds:)` | 1 / 50 / 200 / 1000 ms | 0.21 / 0.15 / 0.14 / 0.13 ms |
| `ContinuousClock.sleep(until:)` | 1 / 50 / 200 / 1000 ms | 1.1 / 0.17 / 0.14 / 0.14 ms |
| `SuspendingClock.sleep(until:)` | 1 / 50 / 200 / 1000 ms | 0.25 / 0.20 / 0.13 / 0.12 ms |
| `DispatchQueue.asyncAfter(.now() + 200 ms)` (libdispatch converts with the real timebase) | 200 ms | 207 ms |

`mach_absolute_time`, `mach_continuous_time` and `clock_gettime_nsec_np(CLOCK_UPTIME_RAW / MONOTONIC_RAW)` all agree with each
other and with the 500/13 timebase (probe `tb`). The clocks are right; only the conversion in libswift_Concurrency is wrong.

## What it caused
Every Swift loop of the form "do something; `try await sleep(...)`" became a busy loop:
- **Settings** (`Preferences`): the indexing-progress row (`IndexingProgressSectionModelProvider`) polls
  `SpotlightKnowledge.PipelineCompleteness.currentStatus()` and then sleeps on a `ContinuousClock`. With the sleep gone it asked
  `spotlightknowledged.updater` about 100-270 times a second, each time on a new XPC connection. The updater checks the caller's
  entitlement on every connection: `SecTaskCopyValueForEntitlement` on Preferences' 57 KB DER blob takes ~3.6 ms (probe `sprobe ent`).
  Result while Settings is open: the updater at 87-89 % of a core, Preferences 22-45 %, launchd 3-8 %. The kernel's entitlement path
  (`csops` DER blob read: 0.47 ms) is not the problem. On a root where the updater job was trimmed (docs/ios27/PACING.md), the same loop
  showed up as failed bootstrap look-ups instead.
- **searchpartyd**: "NVRAM retry sleep 15/30/60 s" returned at once. Thousands of NVRAM reads per second piled up as work items
  (25 -> 156 MB in under a minute), it was killed at its memory limit and relaunched, and findmydeviced ran at 100 %
  (FULLROOT.md, "Stop-gaps (tracked)").
- Probably more of the daemons that burn CPU "with nothing to do". Re-measure them with the fix before looking for other causes.

## The fix
`tools/ios27/speed/swift-timebase.py CACHEDIR` finds that conversion in the dyld shared cache by its instruction sequence (one site
in 24B156, in `dyld_shared_cache_arm64e.01`). It rewrites 7 words: every deadline takes one path, which computes
`ticks = umulh(ns, ceil(13 * 2^64 / 500))`. That is ns * 13 / 500 for any 64-bit ns, never early and at most one tick (38 ns) late.
The root build runs it as cache-pipeline step 5c, and `check-root.sh` fails a root without it. For an existing root image:
attach it and run the script on `System/Library/Caches/com.apple.dyld`. The root's cache files are hard links of the cryptex copy,
so one write covers both. `--dry-run` says whether a cache is patched. `--numer/--denom` are there for another device's timebase.
No Apple code is in the repository: the script carries only the instruction patterns it looks for and the words it writes.
`tools/ios27/speed/timebase-test.py` (run by CI) checks it and `audio-timebase.py` on synthetic caches with no network and no image. It covers four cases: a stock cache gets the expected words; a patched one is reported and left alone; an unknown or half-patched one is refused and nothing is written; a dry run writes nothing.

Why not the kernel: see "Why not the kernel" below.

## Verified
Phone 1, 11-12 Dec 2026: MF4dsh kernel, 24B156 root with the stop-gap job set (FULLROOT.md) and this patch. Only USERDATA was written.
- `clk` at 1.5 min uptime: asked 1 / 50 / 200 / 1000 ms, waited 1.8-2.3 / 50.6-54.9 / 210-212 / 1012-1041 ms. At 64 min uptime:
  50 -> 54.9, 200 -> 208-213, 1000 -> 1010-1067 ms. That is within libdispatch's default timer leeway; `asyncAfter` was as late, 200 -> 212 ms.
- Settings, root page open (the indexing-progress row shown): the whole phone was at 8-23 % (8 cores = 800 %). The updater was asked
  every ~5.2 s and showed ~0 %. The same root without the patch: 266-426 % on entry and ~130 % steady (updater 89 %, Preferences 22 %).
- searchpartyd, started by hand for 4 min: 7.3 MB flat, no log traffic and no kill. Without the patch: 25 -> 156 MB in 50 s,
  then killed at its limit.
- 41-min soak, Home Screen with two Settings visits: mean 14.6 %, 232 of 248 ten-second samples at or under 20 %, no memory-limit kill,
  big cores at most 59.6 C.

## The audio host clock

### What is wrong
The audio stack has its own copy of Apple's 24 MHz. It does not ask `mach_timebase_info`:
- CoreAudio's host-time API: `AudioGetHostClockFrequency()` returns 24000000.0. `AudioConvertHostTimeToNanos` is `ticks * 125 / 3` and
  `AudioConvertNanosToHostTime` is `ns * 3 / 125` (128-bit multiply and divide, compiled in).
- The same conversion is compiled inline all over the audio frameworks: AudioToolbox, AVFAudio, AudioSession(Server), CoreMIDI, PHASE,
  AudioDSPGraph, CoreAudioKit, SpatialAudioServices, libEmbeddedSystemAUs.
- The doubles 24e6 and 1/24e6 turn ticks into seconds and back: AVAudioTime, ticks per frame, audio timeouts and `AudioTimeStamp.mHostTime`.
  They are in CoreAudio, AVFAudio, AudioToolbox(Core), CoreHaptics, caulk, PHASE, VoiceProcessor, libAudioDSP(Core), libEmbeddedSystemAUs,
  AudioDSPGraph, CoreMIDI and GameControllerServer (hold times of the system buttons of game controllers).

On the S9 every such conversion is off by 26/24: seconds computed from host time are 8.3 % too long, and host time computed from seconds is
7.7 % too short.

Measured on phone 1, 12 Dec 2026 (MF4dsh, 24B156 root; probe `tbp clocks`, own code):

| call | S9 (26 MHz) answer | right answer |
|---|---|---|
| `AudioGetHostClockFrequency()` | 24000000.0 | 26000000.0 |
| `AudioConvertHostTimeToNanos(26000000)` (1 s of ticks) | 1083333333 | 1000000000 |
| `AudioConvertNanosToHostTime(1000000000)` | 24000000 | 26000000 |
| `AVAudioTime.seconds(forHostTime: 26000000)` | 1.083333 | 1.000000 |
| `AVAudioTime.hostTime(forSeconds: 1.0)` | 24000000 | 26000000 |
| `CMClockConvertHostTimeToSystemUnits`, `CMClockMakeHostTimeFromSystemUnits`, `CMClockGetTime` (CoreMedia) | right | |

CoreMedia, and so AVPlayer's clock, uses the real timebase.

### What it can cause
These effects are inferred from the code and were not measured on the phone:
- Playback scheduled at "now + N seconds" through AVAudioTime (e.g. `AVAudioPlayerNode.play(at:)` or `scheduleBuffer(at:)` with a host
  time from `hostTime(forSeconds:)`) starts 7.7 % of N early.
- Host times reported back as seconds are 8.3 % long: `AudioTimeStamp` to seconds, latency and IO durations.
- Audio-side timeouts are 7.7 % short.
- CoreHaptics converts host ticks to seconds with 1/24e6, so pattern timing is probably affected the same way. It was not tested: the phone
  is kept quiet.

The pitch and the playback rate are not affected:
- The sample clock is the device's own 48 kHz.
- HakiosAudio (`userland/src/audio_plugin.c`) computes its ticks per frame from `mach_timebase_info`, so its timestamps use real ticks.
- Only the conversions of those timestamps to and from seconds are off.

The scheduled-playback test could not be run from a command-line tool. Run as a launchd job (user mobile, in HakiosAudio's `dry` mode, so
nothing could be heard), the probe got a session (48 kHz, 0.085 s IO buffer, 8.8 ms output latency), but `AVAudioEngine` start failed
(-66681 at `kAUStartIO`). audiomxd marks such a client "NOT Now Playing eligible". The probe needs an app.

### The fix
`tools/ios27/speed/audio-timebase.py CACHEDIR` rewrites only sites that have been read and classified as host-clock conversions. It finds
them by instruction shape and constant value, not by address:
- A: the inline `ticks * 125 / 3` becomes `* 500 / 13`.
- B: the inline `ns * 3 / 125` becomes `* 13 / 500`. The `x + 2x` that multiplies by 3 becomes a `mul`.
- Both only in the audio images listed above, because elsewhere 125 and 3 mean other things.
- C: the 24e6 and 1/24e6 constants, each a single double whose every load was read, become 26e6 and 1/26e6. An image where the constant
  is not found exactly once is left alone, and the script says so.
- D: CoreAudio's "one second of ticks" window (24000000 built in two moves) becomes 26000000.

In 24B156 that is 155 sites, 298 edits in 12 subcache files.

Some 24000000s and 24e6s are left alone on purpose. They are not host-clock arithmetic: CoreAudio's two kdebug trace arguments, and the
libAudioDSP / libEmbeddedSystemAUs copies that no code loads. The same goes for libValidationCapsule, AudioPasscode, libRosetta and liboah.

The script refuses, and writes nothing, when the cache is:
- half patched;
- patched for another timebase;
- one where CoreAudio's own converters, one-second window and two constants are not all found in one state.

`--dry-run` says whether a cache is patched. `--numer/--denom` give another device's timebase. The root build runs the script as
cache-pipeline step 5d, and `check-root.sh` fails a root without it.

For an existing root, run it on a copy of the cache. Then put the touched files in place with both of their names: the root's cache file
and the cryptex copy are one file under two names (hard links), so a new file has to be linked under both. Reboot: the shared region is
set up at boot.

### Verified
Phone 1, 12 Dec 2026, after the swap and one reboot (24B156 root with this patch; probe `tbp clocks`, own code):

| call | before | after |
|---|---|---|
| `AudioGetHostClockFrequency()` | 24000000.0 | 26000000.0 |
| `AudioConvertHostTimeToNanos(26000000)` | 1083333333 | 1000000000 |
| `AudioConvertNanosToHostTime(1000000000)` | 24000000 | 26000000 |
| `AVAudioTime.seconds(forHostTime: 26000000)` | 1.083333 | 1.000000 |
| `AVAudioTime.hostTime(forSeconds: 1.0)` | 24000000 | 26000000 |
| a real 3 s interval, host-time delta through `AudioConvertHostTimeToNanos` / wall clock | 1.0833 | 0.99998 |

CoreMedia was right before and still is. The phone booted to SpringBoard as before, with no new crash in the audio daemons.
The scheduled-playback and haptics effects above stay unmeasured (they need an app, and the phone is kept quiet).

## Why not the kernel
The kernel could, in principle, make the counter look like 24 MHz, so that every library's built-in 125/3 is right. That was weighed and
not done:
- **No hardware help.** Exynos M3 and Cortex-A55 are ARMv8.0/8.2 cores. They have neither FEAT_ECV (counter offset, ARMv8.6) nor counter
  scaling. Nothing can make `CNTVCT_EL0` read in 24 MHz units.
- **Trapping every read.** User space reads `CNTVCT_EL0` directly: `mach_absolute_time` uses the commpage's user timebase and never enters
  the kernel. To scale it, the kernel would have to:
  - clear `CNTKCTL_EL1.EL0VCTEN` so that every read traps;
  - emulate the read (scale by 12/13 with 128-bit arithmetic, write the register, return);
  - set the commpage `USER_TIMEBASE` to none.

  Estimated cost (not measured): a trap and return is about 0.3-0.6 µs on these cores, against about 15 ns for a direct read.
  `mach_absolute_time` is behind every log timestamp, every dispatch and Core Animation timer and every IOKit/HID event. Tens of thousands
  of reads per second at idle would cost about 1-3 % of the CPU, and more under load.
- **Wide regression risk.**
  - Every absolute time that crosses the kernel boundary would have to be scaled both ways and consistently: `mach_wait_until`, kevent and
    timer deadlines, timer coalescing, thread_call, IOKit and HID event timestamps (our touch, display and audio drivers stamp
    `mach_absolute_time`), `CNTV_CVAL` programming.
  - `mach_timebase_info` would have to report 125/3.
  - A missed path gives wrong times everywhere, not just in audio.
- **What it would buy.** Only code that hard-codes 24 MHz gains. In 24B156 that is libswift_Concurrency (7 words, "The fix" above) and the
  audio stack (298 edits). The scan below found nothing else on the runtime paths.

Patching the few hard-coded sites in the cache costs nothing at run time and touches only what was read.

## Not the timebase: frame pacing and the UI
The missing frames are not a timebase effect. This rules timebase out as their cause.

**Static scan.** The whole 24B156 shared cache was scanned for 125/3 arithmetic, 24e6, 1/24e6, 24000000 and 41.67 ns constants, and every
candidate in a UI or frame-pacing image was read. No 24 MHz assumption on any UI or frame-pacing path:
- QuartzCore, RenderBox and SwiftUI: none. SwiftUI's 41666 is a 24 fps frame in µs.
- UIKit, SpringBoard and SpringBoardFoundation: 0.024, 1/24 and 41.67 are animation and layout parameters.
- backboardd's touch processing: its 24e6 is only in a log message.
- libdispatch: has a 125/3 fast path, but it is off on this device (it checks the timebase), so dispatch uses 500/13.

**Probe** (`tbp clocks` / `tbp timers`, phone 1, ~1.4 h uptime). These all agree with the 500/13 timebase, ratio 1.0000 over 3 s:
- `CACurrentMediaTime`, `CFAbsoluteTimeGetCurrent`, `NSProcessInfo.systemUptime`, `CLOCK_UPTIME_RAW` and `CLOCK_REALTIME`;
- `dispatch_time(+100 ms)` = 2600020 ticks.

Every timer primitive fires on time (0-5 ms late, within leeway): usleep, nanosleep, select, poll, kevent timers, mach_wait_until,
semaphore_timedwait, pthread_cond_timedwait_relative_np, dispatch_after, NSThread sleep, CFRunLoop and NSTimer. A 10 ms dispatch timer
averaged 10.005 ms, and a 20 ms NSTimer 19.994 ms.

**Display link** (`tbp link 300`, run as a launchd job as user mobile; from a console shell CADisplay lists no displays). 300 callbacks
from the main display (LCD) in 4992.8 ms, i.e. 60.09 Hz:
- `timestamp` and `targetTimestamp` advance by exactly 16.667 ms every frame;
- arrival times measured with `mach_absolute_time` at 500/13: mean step 16.666 ms (16.482-16.888);
- callbacks arrive 0.095 ms after `timestamp` on average.

A 24 MHz assumption in Core Animation's frame clock would show steps of 18.06 or 15.38 ms. It does not. Frame pacing runs on the real
timebase, so the frames that are missing are missing for another reason (GPU/compositor work).

# CNTFRQ_EL0 reads zero
A second, separate timebase bug on the same SoC. The sections above are about code that hard-codes 24 MHz; this one is about code
that *asks* for the frequency and is told zero.

## What is wrong
`CNTFRQ_EL0` is the register that reports the generic timer's frequency to EL0. On the S9 the firmware never programmes it, and only
higher privilege can write it, so a user-space `mrs xN, CNTFRQ_EL0` reads **0**. The counter itself is fine: `CNTVCT_EL0` ticks at
26 MHz, `CNTPCT_EL0` equals it, and the user commpage advertises the 500/13 timebase, so `mach_absolute_time` and everything built on
it are correct. Only code that reads the frequency and divides by it goes wrong — and because the value is zero, the division gives
infinity (floating point) or zero (integer), not a value that is merely off by 24/26.

## What it caused
- **WebKit / Safari — the relaunch loop.** JavaScriptCore's WTF monotonic clock caches a nanoseconds-per-tick scale as
  `1e9 / (double)CNTFRQ_EL0`. With a zero frequency that scale is `+inf`, so `WTF::ApproximateTime::now()` returns `+inf`. Every wait
  on the Approximate clock then "expires" the instant it is taken — even one given an unbounded deadline — so each WebContent process
  fails the first synchronous IPC it makes to the UI process and Safari shows "A problem repeatedly occurred" and relaunches for ever.
  A shim that writes the correct 38.4615 ns/tick into that cached scale makes example.com reach `didFinishLoad` with zero
  `waitForSyncReply: Timed-out` (phone 2). The engine's other clocks (pthread, mach, `clock_gettime`) were never involved.
- **VisualLocalization (ARKit visual positioning).** Its profiling timers compute `1e6 / (double)CNTFRQ_EL0` microseconds-per-tick at
  24 sites; all become `+inf`, so its internal timing and telemetry are garbage. A cold path, not on any current gap or test.
- **apsd (the push daemon).** A conversion of the form `(ticks * C) / CNTFRQ_EL0` done in *integer* arithmetic: an ARM64 `udiv` by
  zero yields 0 (no trap), so whatever interval it derives collapses to zero. One on-disk site, low impact, not fixed by the cache pass
  (see below).
- **Not affected:** anything reading `CNTVCT_EL0` / `CNTPCT_EL0`, and the whole `mach_absolute_time` family, which read the counter and
  not the frequency.

## The census (24B156)
In the dyld shared cache, 25 reads of `CNTFRQ_EL0`, all one shape (`mrs; ucvtf; <load numerator K>; fdiv`): 1 in JavaScriptCore
(K = 1e9) and 24 in VisualLocalization (K = 1e6). Reads of `CNTVCT_EL0` (102) and `CNTPCT_EL0` (1) are correct hardware and are left
alone. In the on-disk Mach-Os of the root, one further reader: `apsd`, in the integer `udiv` shape above.

## The fix
`tools/ios27/speed/cntfrq-fix.py CACHEDIR` rewrites the span from the `mrs` to the `fdiv` at each of the 25 cache sites so that it
materialises the result the division should have produced, `K / 26000000`, as a 64-bit double constant (a `movz`/`movk` sequence into
the integer register, an `fmov` into the destination double, and a `NOP` to pad the span). The numerator K is read from the site, so
the correct scale is baked in whatever it was; 26000000 (= 500/13 MHz) is the one named frequency constant. `CNTVCT_EL0` and
`CNTPCT_EL0` sites are never touched. The pass is idempotent: it keys off the remaining zero-frequency `mrs CNTFRQ_EL0` anchors, so a
cache with none reports "already patched", and it refuses (does not guess) any `CNTFRQ_EL0` read whose surrounding shape it does not
recognise. `tools/ios27/speed/cntfrq-test.py` builds synthetic caches for both numerator kinds, checks the baked scale bit-for-bit,
and shows broken variants (wrong register, truncated span, an unrecognised reader) being refused rather than mis-patched.

It is pipeline step **5e** and is **on by default** since the phone test passed (sk #669: `ApproximateTime::now()` finite, 0 sync-IPC
timeouts, every Safari page reaches `didFinishLoad`); `CNTFRQ_FIX=0` turns it off, and `check-root.sh` requires it unless the root was built that way.

The `apsd` integer site cannot be fixed in place (only the `mrs` and the `udiv` words are free, and loading 26000000 into the divisor
register needs two words plus the `udiv`). It is left to the kernel trap-and-emulate fallback (boot-arg `sweetcntfrq=1`), which makes
every `mrs CNTFRQ_EL0` return 26000000 at run time regardless of the instruction shape, and so also covers JIT-compiled readers that
are not in the cache at all.

## The Pixel 10
The Tensor G5's counter is said to run at 38.4 MHz (`CNTFRQ_EL0`, which its boot loader sets, so programs may read it): 625/24 nanoseconds a tick. The
same constants are wrong there by 24/38.4. `tools/ios27/fullroot/steps.d/46-timebase.sh` puts the numbers of `TIMEBASE_HZ` (38400000) into the
Pixel's otherwise stock cache. Tried in QEMU with a counter of that rate; on a phone the loader's first line (`CNTFRQ=`) has to agree first.
