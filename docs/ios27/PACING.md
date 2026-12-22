# iOS 27 on the Galaxy S9: what holds a home-screen flick near 30 a second (24 November 2026)

Phone 2 (iOS 27.2.1, 24B156), fork kernel `scion/xnu-12377` f523de65 with the charger guard, the owner's root. Every number here
was measured on the phone with the console flicks of `msr.sh` (20 page flicks 1.2 s apart, then the Settings list and
open/close), seven minutes after SpringBoard started (after the slow mode). M = measured, I = inferred.

## 1. The answer

The "30 fps" of a flick is two different things, and neither is the clock of the big cores:

1. **About half of the frames of every flick are a SpringBoard animation that asks for 30 a second.** Around each page slide
   SpringBoard runs small animations whose frame rate range prefers 30 (seen: `SBFFluidBehaviorSettings` 20..120 preferred 30,
   a display link 20..120 preferred 30). CoreAnimation draws them every second refresh exactly: its render thread wakes at
   every refresh and goes back to sleep in 20 to 60 us on every other one; the frame itself is 4 to 12 GPU chains, 2 to 3 ms of
   GPU, 3 ms of render, nothing held (M). This is Apple's own choice, made the same way on an iPhone. (Since 12 December, `sbfps.m` raises it to 60: section 7.) It
   is why the old yardstick (frames per 5-s window) sticks near 30 whatever is changed.
2. **The page movement itself is GPU-bound.** SpringBoard sets the page's offset 53 times a second (p50 16.7 ms apart), but
   the window server shows 35 to 37 of those frames a second: a heavy frame (40 to 86 chains) costs 25 to 30 ms of GPU, and
   two fragment passes are about 18 ms of it (one of 11.5 to 12.9 ms, one of 6.4 to 7.6 ms) (M). The render thread's CPU
   encode, 12 to 16 ms a heavy frame, overlaps the GPU's work on the frame before (M).

Not the cause (M): the vsync source (CoreAnimation's render thread wakes every 16.7 ms; the panel refreshes at 60 Hz, the
DECON's frame counter moves by one each refresh), the present path (present 1.8 ms; SwapEnd holds p50 0 ms), a frame-rate
limit we report (CoreAnimation renders at every refresh when it has something new), the kernel's GPU queue (10 us of idle
between two waiting chains), GPU waits by the render thread (it makes none: all of them, about 30 a second, are by the bridge's completion
thread `metal2vulkan-queue-wait`).

## 2. A frame, end to end (trace T5/T6/T10, home-screen flicks, fast mode)

| Stage | Where it is measured | Light frame (the 30-a-second animation) | Heavy frame (page moving) |
|---|---|---|---|
| SpringBoard moves the page | `sbpage.m`: `setContentOffset:` | - | every 16.7 ms (p50), 52.8 a second |
| Render thread wakes (CoreAnimation's display timer) | `cawake.m`: `display.primary` run loop | every 16.7 ms; every other wake ends in 20-60 us | never sleeps: late |
| Render (wake to SwapEnd call) | ring `S` | 3.1 ms | 12-25 ms |
| First chain queued | ring `B` | wake + 2.8 ms | in a burst just before SwapEnd |
| SwapEnd held (for the frame before's chains) | ring `S` to `R` | 0 | 5-18.5 ms |
| GPU work of the frame | ring `B`-`E`, `sgu_dump` | 2-5 ms, 4-14 chains | 25-30 ms, 40-86 chains; f 11.5-12.9 ms + f 6.4-7.6 ms + ~30 small |
| Our tick takes it, waits for its chains | ring `F`, `G` | next tick, nothing to wait | up to 25-35 ms |
| Present (GPU scale to 1440x2960) | ring `G` to `P` | 1.8 ms | 1.8-2.6 ms |
| On the panel | DECON frame counter at `P` (`dpu_probe=1`) | +2 refreshes each frame | +1 to +3 |

Swap-to-present p50 15 ms. In refreshes between swaps (runs of a flick, T5 / T6 / T10): heavy 1.79 / 1.72 / 1.76 (33.5 /
34.8 / 34.1 a second), light 2.0 exactly.

## 3. The proofs

- **GPU clock** (T7, `stargpu=455000`, the GPU 20 % slower, a lower level of Samsung's table): heavy frames 1.79 -> 1.90
  refreshes (33.5 -> 31.7 a second), light frames unchanged at 2; flicks 28.5-29.6 -> 26.8 fps on the old yardstick, the
  Settings list 20.9-22.7 -> 18.9 (M). The GPU is a stage the movement depends on; the light frames do not depend on it.
- **CPU clock** (bigcore-1124 F1066, the big cores at 1066 MHz): flicks 28.5 fps, unchanged on the old yardstick (M). With
  half of that yardstick fixed at 30 by the animation above and the movement GPU-bound, that is what both models predict (I).
- **Light frames' cadence**: the render thread wakes at every refresh with nothing new on every other one (M), while the
  requests seen in SpringBoard ask for 30 (M). A test that raises those requests to 60 (`sbpage.m` with `pd_raise=1`) is built
  and not run: it would show the light frames' cadence moving and the heavy frames not (the prediction).

## 4. What would make the movement 60

The GPU time of a heavy frame has to fall from 25-30 ms to under 16.7 ms, and two fragment passes are most of it:
1. Name the two passes (which render target, size, format, shader, blend and samples): the bridge's pass log
   (`tools/ios27/metal2/PassLog.h`) during one flick, matched to `sgu_dump`'s long chains by order.
2. Usual suspects for an 11.5 ms full-screen fragment pass on a Mali-G72 MP18 at 572 MHz with the memory bus at 1794 MHz:
   a large texture minified without mipmaps (the wallpaper), a blur done with many taps at full size, an extended-range
   (RGBA16Float, `SWEET_MTL2_DEXR=1`) target read and written several times, no AFBC on CoreAnimation's own targets.
3. Then the render thread's 12-16 ms of encode becomes the next limit at ~60-80 a second.

## 5. Tools

- Fork (`agent/pacing/frame-trace`): `kern.hakios.sweetfb_trace_go=S` starts the framebuffer's event ring from the USB
  console (6144 events, printed S seconds later with the first event's mach time); `P` carries the DECON's frame counter with
  `dpu_probe=1`; GPU waits by thread (`W`/`X`); `sgu_dump=S` also starts from it and prints 480 chains with the GPU's idle time
  before each. All off by default.
- `tools/ios27/perf/fbt-timeline.py LOG`: the ring, `cawake` and `sbpage` lines as one timeline, per-stage quantiles, swaps by
  size per flick, the page movement's own rate, the GPU waits by thread.
- `tools/ios27/perf/frame-observers/` (diagnostics, never in a root): `cawake.m` for backboardd (its CoreAnimation threads' run
  loops), `sbpage.m` for SpringBoard (the page offset, its main run loop, the frame rate requests it makes).

## 6. The distribution, and what did not move it (9 December 2026)

Phone 2 (iOS 27.2.1), scion-kernel main c71c9d15 (BOOT `xnu-boot-L1`) with `sweetspeed=442353663 sweetfb_prof=1 dpu_probe=1` for
the measurement, the owner's root. Method, the same for every run: boot, 420 s after SpringBoard (past the slow mode and the
post-boot widget burst), then four phases, each starting the event ring (`sweetfb_trace_go`) from the USB console: **flicks**
(20 home-screen page flicks 1.2 s apart), **settings** (open Settings, 16 list flicks), **openclose** (Settings opened and
closed 4 times), **switcher** (open the app switcher, 12 card swipes). Every run that changes the shaders (the `sbpv` knobs,
another Metal bundle) follows a warm-up boot with the same image (pipelines compiled). Big cores stop the run at 78 C.
`tools/ios27/perf/frame-dist.py` turns the dumps into the distribution: frame intervals in refreshes from the DECON's frame
counter, every interval up to 150 ms counted (a slow frame is a drop, not a pause). Frames shown a second = 60 x frames /
refreshes (M throughout).

### The baseline (two boots, B1 / B2)

| Phase | Frames shown a second | > 16.7 ms | > 33.3 ms | Worst |
|---|---|---|---|---|
| Home flicks | 30.2-30.7 | 77-80 % | 11 % | 100 ms |
| Settings list | 30.8-31.2 | 80 % | 10 % | 86-108 ms |
| Settings open/close | 20.9-21.2 | 56-58 % | 43-44 % | 122-126 ms |
| App switcher | 28.6-29.0 | 85-89 % | 12 % | 114-146 ms |

Inside the movement alone (presents <= 50 ms apart) a flick is 32-33 a second: intervals 1 refresh 97, 2 refreshes 304,
3 refreshes 20. So the flick is the 2-refresh frame almost every time, as sections 1 and 2 say; the misses beyond that (>33.3 ms)
are 5 %. Heavy swaps take 1.69-1.84 refreshes; present 1.8 ms. While flicking: backboardd 45 % of a core, SpringBoard 33 %;
big cores 56-61 C. Open/close is the worst phase: 43 % of its frames take 3 refreshes or more (app launch work, not drawing).

### One change at a time, against that baseline (frames shown a second: flicks / settings / openclose / switcher)

| Change | Result | Verdict |
|---|---|---|
| `sweetfb_dpp=1` (present on the DPP) | 20.7 / 31.5 / 21.2 / 29.8; flicks 51 % > 33.3 ms, worst 139 ms | worse on flicks |
| `sweetfb_nowait=1` (do not wait for a frame's chains) | 27.1 / 12.8 / 23.7 / 27 presents in the whole phase; 87-98 frames a 5 s replaced before shown | broken |
| `sgu_pri=92` (GPU completion thread priority) | 29.8 / 31.3 / 20.7 / 28.8 | no effect |
| `kern.hakios.gov_frame_big=1794000` | the big cores already run at 1794 MHz minimum = maximum | no-op |
| `STARBITE_DRM_SEQ=1` | already on as `STARBITE_DRM_FENCES=1` (console: "fences by chain number on") | not a change |
| xnu PR 77 (fixed-cadence tick locked to the vsync phase) | 29.9 / 30.4 / 22.1 / 29.1; tick period p90 33.3 ms | neutral |
| PR 452's Metal bundle, knobs off (control R0) | 30.5 / 31.2 / 20.5 / 28.3 | neutral (equals the baseline) |
| PR 452 `sbpv=256` | 30.3 / 30.2 / 20.6 / 30.3; heavy swaps 1.79 refreshes | no GPU gain |
| xnu PR 79 (StarbiteMali createBO without the client lock) | 29.6 / 31.2 / 21.2 / 28.3; submit max 55 ms (baseline 62-110) | neutral |
| xnu PR 80 (`sweetfb_dpp=1` with a mailbox flip, no latch wait) | 30.3 / 31.6 / 21.2 / 29.6; 0 flips waited for | fixes dpp's flicks, lands on the baseline |
| PR 457 (metal2vulkan's containment and guest isolation off), 3 boots | 29.6-30.7 / 30.9-31.2 / 20.1-21.1 / 26.2-29.1 | neutral |
| metal2vulkan without the software half-denormal path (not a PR yet), 2 boots | 20.9-21.8 / 34.6-35.2 / 22.0-22.2 / 31.6-31.8; flick motion 39-40 fps but 57 gaps >100 ms | Settings faster, pixel-exact; flicks stall |
| PR 452 `sbpv=512` (PanVK reports `shaderFloat16`) | **31.4 / 37.8 / 23.2 / 32.9** | **faster, not pixel-exact** |
| PR 452 `sbpv=768` (both), 2 boots | **32.6-33.7 / 36.5-38.2 / 23.1-23.9 / 32.2-33.8** | **faster, not pixel-exact** |

`shaderFloat16` is the only change that moved the numbers. Inside the movement: flicks 32-33 -> 35-37 a second, the Settings
list 32 -> 40, the switcher 32 -> 36-37; the share of Settings frames over 16.7 ms 80 % -> 48 %; flick intervals 1:2:3
refreshes 97:304:20 -> 134:252:16. The Mali's own bilinear filter (`sbpv=256`) did nothing measurable, though PR 452 expected
most from it: the 8-bit filter emulation is not where the heavy frame's time goes.

**Pixels** (the USB console's `shot`, 1440 x 2960, Settings' root page and Home, against the control R0; on Home the Notes
and Clock icons are left out, as they change between two boots of the same image): two boots of one image differ by 19-31k
px of at most 3 levels on Home and 0 px on Settings. `sbpv=256`: within that. `sbpv=512`: Settings 53,481 px differ by up
to 3 levels, identical in three boots (deterministic); Home ~505k px, up to 8 levels. The G72's fp16 arithmetic does not
round as metal2vulkan's fp32 + `OpQuantizeToF16` does, so under the project's pixel-exact rule it is not a default. The
lead: find the operation(s) that differ (rounding mode, FMA, denormals), keep those in fp32, or take 16-bit storage and loads
without 16-bit arithmetic, and measure again.

### Settings' CPU spin (not a frame-time cause, but heat)

From the moment Settings opens (its root page, not only iPhone Storage) `Preferences` takes 83-103 % of a core and `launchd`
20-56 %, until Settings leaves the screen. It does not change the Settings list's frame distribution (the spin is there in
every run above, faster or not), but it takes the big cores from 56-61 C to 66-77 C. The syscall trace
(`sweettracename=Preferences sweettrace=200000`) shows no failing syscall and no filesystem call: the main run loop wakes
itself about 50 times a second and makes one synchronous Mach call each time. The message dump (`sweetmsg=1`) names it: an
XPC lookup of the Mach service `com.apple.spotlightknowledged` (`lookup-handle`), about 58 a second, each answered by
launchd with an error, and asked again at once. The root on that phone (built 18 November) still had 112 jobs in
`launchd-disabled.plist`, the speed trim that was withdrawn that day, among them `com.apple.spotlightknowledged.updater`, whose
`MachServices` provide that name (and `suggestd`, `parsecd`, `spotlight.IndexAgent`, `corespotlightservice`). Today's root
step (`fullroot/steps.d/edit-launchd.py`, `DAEMON_SET=bp`) moves out only the 18 hardware-less jobs of `daemons-bp.keys`, so
a root built now has the service and should not spin; an older root needs that step run again.

Update, 11 Dec 2026: with the service present the loop did not go away, it moved: `spotlightknowledged.updater` then took
87-89 % and Preferences 22-45 %. The cause of both is the loop's own `ContinuousClock.sleep`, which returned at once on the S9
(libswift_Concurrency converts deadlines with Apple's 24 MHz ratio; the S9 counts at 26 MHz). TIMEBASE.md has the cause and the
fix (`speed/swift-timebase.py`, cache-pipeline step 5c); with it the row polls every ~5 s and the whole phone sits at 8-12 %
with Settings open.

### What 60 needs

The distribution says it plainly: >33.3 ms frames are 5-12 %, the rest of the misses are the steady 2-refresh frame. Every
timing knob (where the frame waits, how it is flipped, the tick's phase, thread priorities, locks on the submit path) left
the numbers where they were; the GPU time of the heavy frame (25-30 ms) is what sets them. Taking the heavy frame under
16.7 ms needs the fragment passes of section 4 roughly halved; fp16 is the first measured step (heavy frames a refresh
shorter about a third of the time). Half of the flick's frames are SpringBoard's own 30-a-second animation (section 1) and
stay at 30 whatever the GPU does.

## 7. SpringBoard's own frame rate requests raised to 60 (12 December 2026)

Phone 2, iOS 27 24B156, native mali-metal (`device Mali-G72 MP18 (mali-metal)`, launch proven), kernel xnu agent/vsync-1212
with every new switch off, `sweetfb_hold` 20000, frame info off. M = measured, I = inferred.

**Why a flick ran at ~44 a second (M).** With the SpringBoard observer (`perf/frame-observers/sbpage.m`, which also logs every frame
rate request SpringBoard makes), six captures of five Home-page flick pairs: 39.0 refreshes a second with a new frame in motion (median).
About 85 % of the refreshes without a new frame were ticks at which SpringBoard had committed nothing new; backboardd missed a ready
frame ~1 a second. SpringBoard's home screen display link registers `15..120` preferring 15 (some launches `20..120` preferring 30),
and some of its fluid settings and animations ask for `20..120` preferring 30 or `30..120`. Raising every request under 60 to 60
(same boot, same captures): 53.1 a second (exact Mann-Whitney p = 0.0022, 6 vs 6). So section 1's "Apple's own choice, left as it is"
is reversed: on this 60 Hz panel it costs a third of a flick's frames, and on an iPhone with ProMotion it is a power saving we don't need.

**The change.** `tools/ios27/metal/sbfps.m`, built into `m.dylib` (`s9/build-small-libs.sh`), which the kernel's built-in
sweetinject already puts into SpringBoard. In SpringBoard only, a request whose maximum is under 60 gets 60 as its maximum and
preferred rate; one whose preferred rate is under 60 gets 60 as preferred; `-[CADisplayLink setPreferredFramesPerSecond:]` under
60 becomes 60. Hooked: `CADisplayLink` (range and fps), `CAAnimation`, `SBFFluidBehaviorSettings`, `SBFAnimationSettings`; each is
replaced only when its type encoding is iOS 27's. **On by default**; `sb_fps=0` on the boot line or `/private/var/local/sb_fps_off`
(then `killall SpringBoard`) leaves the requests as Apple made them. The console says which (`SBFPS[pid]: raised to 60 ...` /
`SBFPS[pid]: off (...)`), and every 30 s how many requests were raised (on a working launch, about 80 % of them).

**The A/B (M).** `vs-fa` (flicks, the Settings list, app open/close, the app switcher; 3 rounds per gesture per run, motion fps
from the FBT ring's presents; STRICT counts every interval of the capture). Same boot, modes alternated, SpringBoard restarted
for each run. Pair a used the observer build with its raise switch; pairs b and c used `sbfps.m` itself (built alone and inserted next
to `m.dylib`; off = the file). 9 rounds per gesture per mode, medians [range], exact two-sided Mann-Whitney:

| Gesture | Off: motion / strict fps | On: motion / strict fps | p (motion; strict) |
|---|---|---|---|
| Flicks | 43.8 [42.2–47.4] / 39.5 [37.6–42.7] | **58.7** [58.1–58.8] / **57.4** [55.8–57.9] | 4e-5; 4e-5 |
| App open/close | 53.2 [52.3–54.6] / 38.7 [37.7–39.3] | 54.9 [54.4–55.5] / **53.8** [52.5–55.2] | 0.0002; 4e-5 |
| App switcher | 56.4 [56.1–56.9] / 47.4 [47.2–48.7] | 56.4 [56.0–57.4] / **51.8** [51.4–52.3] | 0.77; 4e-5 |
| Settings list | 56.0 [54.5–57.7] / 51.7 [50.8–53.0] | 55.2 [54.4–57.2] / 51.7 [50.9–52.1] | 0.40; 0.99 |

Pooled flicks: frames longer than 33.3 ms went from 19–21.5 % to 1.0–1.9 %. Pictures after Spotlight typing and fast
Settings scrolls are identical at ~1 s and 12 s with it on (the stale check), as they are without it. Cost: more frames
drawn. Each run's start temperature was 1–3 °C higher with it on (median flicks 49.7 → 52.5 °C), and a few on-rounds ran
under the 70 °C big-core cap (1586 MHz). That works against the on side, so the gains are if anything understated.

**What is left (I: pair a's on-captures, where the observer was in SpringBoard, each motion tick without a new present classified as GPU work pending at the tick / SpringBoard's main loop awake / nothing awake).**
- Flicks, ~57.5 a second: 2–3 holes a second, mixed.
- App open/close, ~53.5: ~4 a second with GPU work still pending at the tick (the heavy zoom frames: GPU-bound, section 4),
  ~1.5 with SpringBoard awake but nothing new.
- The switcher, ~53: ~5 a second with SpringBoard's main loop awake and no new frame, which looks like SpringBoard-side commit time.
- The Settings list, ~52: ~5 a second with nothing awake that we see, i.e. the app (Preferences) itself not committing,
  plus ~3 with SpringBoard awake.
  The raise does not touch apps.

## 8. What the remaining holes are, and two CPU levers (19 December 2026)

Phone 2, iOS 27 24B156, kernels of the ch-n4..ch-n7 line and the test kernel `pacing-arms-pa1`; holes classified by
`holes.py` (the FBT ring: every motion refresh that shows no new frame), fps = frames shown a second. M = measured, I = inferred.

**The holes are the client's main thread, CPU-bound (M).** A main-thread observer (`tools/ios27/metal/frameobs.m`, built into
`m.dylib`, off unless `/private/var/local/frameobs_on` exists; `speed/frameobs-phase.py` aligns it with the FBT ring) and a 1 kHz
main-thread sampler (`mt_prof`, thread state and backtrace per sample) show:
- the client's frame work (Preferences in Settings, SpringBoard on the home screen) starts at a fixed late phase, about T+12 ms
  after the tick, and normally lasts 1-3 ms (8 ms in the switcher);
- the refreshes left empty are fed by frames whose main-thread work from that start runs past the next tick: spans longer
  than 16.7 ms in which the thread is RUNNING 96-99.9 % of the samples (SwiftUI/AttributeGraph in Settings,
  SpringBoardHome and widgets on the home screen). They are not waits on locks, IPC, or the GPU.

**Dead ends (M, each one boot or one switch, holes and the client's start unchanged):**
- the server's phase, `kern.hakios.sweetfb_fi_shift` swept from 0 to +8000 us: the client's start moves 1:1 with it (T+12 at 0,
  T+4 at +8000). The client-to-server gap is fixed inside CoreAnimation (about 6.5 ms), so no shift gives the client more time;
- `IOMFBDisplayRefresh` / the CAV path (the server told about each refresh): no change;
- CoreAnimation's environment: client preferred latency, triple-buffered latency, `CA_DISPLAY_LINK_SHIFT=0.008`: no change
  (with the shift, render-late 131, no-swap 17).

**Where the main thread runs (M).** XNU here is symmetric (`hw.nperflevels=1`, clutch, one processor set) and
`sweetspeed&65536` recommends cpu0 (an A55) with the four M3s (0xf1). The UI's main threads spend 16-25 % of their running time
on cpu0, which in most windows sits at 455-715 MHz (it reaches 1794 only at full load); the M3s stay at 1794 MHz, Samsung's
ceiling with three or four on.

**Two levers, one test kernel, three arms (M).**
The test kernel `pacing-arms-pa1` (never a channel default) carried both, switchable at run time, so one boot gave every arm:
- `kern.hakios.ui_cpu0` (rule `drivers/power/exynos/cpufreq/hakios.ui_cores.h`): 1 takes cpu0 out of the recommended set while the
  interface is in use and for 500 ms after; bound threads and interrupts stay where they are.
- `kern.hakios.m3off_hold`: with the test defaults `m3off=2 ocp_guard=1 cpufreq_gov_big_max=2314000` it holds two M3s
  offline, so the other two may run at 2314 MHz (Samsung's limit for two on). It gives them back at 70 C; the 75 C stop
  is unchanged.

Gate `fps.sh 1` per arm, shown/s from `holes.py`. Holes are render-late plus no-swap over the four workloads. Stalls are
main-thread RUNNING runs of 16.7 ms or more in 17 s of `mt_prof` at 1 kHz (SpringBoard for flicks and open/close, Preferences
for Settings), given as count / total ms. ABBA order base, cpu0, m3, m3, cpu0, base; each cell gives both runs.

| Arm | Flicks | Settings | Open/close | Switcher | Holes | Stalls fl / se / oc | Big zone mean / max |
|---|---|---|---|---|---|---|---|
| base | 58.44, 58.68 | 55.87, 56.16 | 57.28, 56.82 | 54.93, 55.42 | 114, 110 | 92/2549, 66/5499, 47/1314; 91/2505, 69/5038, 51/1331 | 53.5 / 64 C |
| `ui_cpu0=1` | 58.89, 58.89 | 56.74, 56.50 | 57.56, 56.97 | 55.07, 56.16 | 102, 96 | 76/2010, 61/3958, 50/1203; 74/1999, 59/4207, 46/1185 | 53.4 / 64 C |
| `ui_cpu0=1` + hold | 57.95, 57.68 | 56.10, 56.93 | 56.97, 56.02 | 55.59, 56.12 | 112, 111 | (not comparable, below) | 55 / 70.7 C |

With the hold, the governor put the two M3s at 1794 MHz more often than at 2314, because the rate follows load. A second
ABBA forced 2314 while frames move (`kern.hakios.gov_frame_big=2314000`, 467 of 544 governor lines at 2314):

| Arm | Flicks | Settings | Open/close | Switcher | Holes | Big zone max |
|---|---|---|---|---|---|---|
| `ui_cpu0=1` | 58.95, 59.10 | 55.44, 56.62 | 56.92, 57.19 | 56.40, 55.61 | 104, 99 | 63 C |
| `ui_cpu0=1` + 2 M3s at 2314 | 58.06, 58.17 | 56.30, 57.26 | 57.45, 56.04 | 56.33, 54.80 | 98, 119 | 71.6 C |

- **cpu0 kept from the UI wins everywhere.**
  - fps: +0.3 to +0.6 on each workload.
  - Holes: -12 %.
  - Main-thread stall time: flicks -22 %, Settings -26 %, open/close -12 %.
  - Temperature: unchanged.
  - It is off by default (xnu `kern.hakios.ui_cpu0`, boot-arg `ui_cpu0=`): mode 1 cost the lock, below.
  - **Mode 1 cost the lock (19 Dec, phone 2, `pacing-arms-pa1`).**
    - The gate's lock leg failed with `ui_cpu0=1`: 2 cycles never went dark, and 20 of 50 display-offs came more than
      3 s after the Power press.
    - A/B on one boot, 17 lock presses each (`gate/suite/lock.sh`):

      | `ui_cpu0` | off under 1 s | off in 1-2.6 s | press ignored (off at the lock screen's timeout) |
      |---|---|---|---|
      | 0 | 14 | 1 | 2 |
      | 1 | 7 | 3 | 7 |

    - The late ones are presses acted on 4.4-5.4 s late, not slow fades. `gate/suite/lock.sh` wakes, swipes up to Home,
      and presses Power 3-4 s later. After the swipe Home animates at 60 fps for 5-8 s with no finger down (the governor's
      61 frames a second). A press in that phase reached the HID client (`key 0x30 down (1 clients)`), but no
      ambient-light stop and no backlight fade (`sel 50`) followed for 4.4-5.4 s; then the normal fade and off ran,
      labelled auto-lock (more than 3 s). When W is short the next "wake" press is the one that locks, which the gate
      counts as "not dark" and "wake press lost": the same event.
    - In that phase mode 1 holds cpu0 out. The A55s carry only FP16-pinned threads (the poster) and sit at 455 MHz with
      0 % load, the M3s at 13-34 %; with cpu0 offered, cpu0 runs at 1794 MHz and 60-100 % load there. Nothing runnable
      is starved in aggregate, so something waits; which thread on what is not proven yet (SpringBoard spindump at such a
      press, `notes/scion/stability-1219.md`).
  - **Mode 3** keeps the stall win where it was measured (flicks, Settings, open/close are all finger-driven) and stays out
    of the lock and the post-unlock phase: cpu0 is held out only while frames move and a touch is under 2 s old and came after the display last
    came on; never for 3 s after a Power press or while the display is off. Touches are SweetHID's (the panel and the
    console's injected ones alike). Rule and tests: `hakios.ui_cores.h`, `tools/ui-cores-test.sh`.
- **Two M3s at 2314 do not pay.**
  - fps: flicks about 0.9 lower, the rest within noise.
  - Heat: the big zone reaches 70 C within seconds of a gesture, and at idle sits above the gate's 52 C cool-down line.
  - Its stall counts are not comparable: the sampler is starved with two M3s and three A55s offered (3,000 of 17,000 samples
    missing, 200-360 gaps over 3 ms), so running time is under-counted.
  - The hold stays a test switch, off.

**Settings' updater, again (M).** With the 11 December fix the indexing-progress row polls about every 5 s. The roots of the
ch-n* channels were built from a base without cache-pipeline steps 5c (`swift-timebase.py`) and 5d (`audio-timebase.py`), so
`Task.sleep`/`ContinuousClock.sleep` returned at once again and `spotlightknowledged.updater` ran at 40-90 % whenever
Settings was open. The updater itself is present and works; what it does is answer a poll that comes too often.
`gate/channel/mkroot.sh` now runs `gate/channel/cachefix.sh`, which applies 5c, 5d and 5e (`cntfrq-fix.py`) to every root it
builds and checks each with `--dry-run` ("already patched"), so a channel root can no longer lose them (#843).
On phone 2 with the fixed root (ch-n7's root plus 5c and 5d), the updater used 1.94 s of CPU in 30 minutes covering seven
gate Settings runs, against 1:22 in 43 minutes on ch-n7's root.

**Emulated LSE atomics (I).** The M3s lack ARMv8.1 LSE; the cache's LSE atomics are rewritten to LL/SC bodies
(`fullroot/pipeline/cache/aot/rewrite-grow.py`). They account for about 10-13 % of the UI threads' samples on the M3s. A CAS
there is a branch to a per-site thunk (STR x30, BL), a shared body (SUB sp, STP, MRS TPIDR_EL0 and TBNZ to pick the A55's native
op or the loop, LDAXR/compare/STLXR loop, DMB ISH for the fully ordered forms, MOV, LDP, ADD sp, RET), and the thunk's
LDR x30 and B back: about 18 instructions and four taken branches around a two-instruction loop. The barrier is not
redundant (an LSE `...AL` atomic is fully ordered; the LL/SC pair alone is not; Linux's arm64 LL/SC fallback does the same),
and a failed CAS already skips it. What can be tightened: per-site self-contained stubs (no BL/RET, no x30 save) for the
hottest sites ranked by sampled PC, and the M3 loop as the fall-through of the dual test. An inline fast path is not possible:
the site is one instruction. Expect a fraction of the 10-13 %, not all of it; a separate change.

**Caution.** `kern.hakios.sweetprof` (the kernel's per-pid profiler) is not for runs that are measured afterwards on the same
boot: after one use backboardd's idle CPU tripled and the GPU interrupt was lost (#841). The userland samplers (`bb_prof`,
`mt_prof`) are fine.
