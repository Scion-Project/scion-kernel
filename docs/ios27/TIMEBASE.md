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

Why not the kernel: user space reads the counter directly (commpage user timebase), so the kernel could only fake a 24 MHz
timebase by trapping every `mach_absolute_time`. That would cost every process, to fix one library.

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
