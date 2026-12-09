# iOS 27 on the Galaxy S9: what makes a flick smoother this week, pass by pass (9 December 2026)

The owner's verdict after using the phone: it must be smoother. This page takes the frame of a heavy home-screen flick
apart, says what each available change should take out of it and what it costs to look at, and says how to test
each one on the phone. Everything new here is a switch, **off by default**, and **none of it has run on a phone**. All of
it was worked out at the desk, from the logs of the test phones. M = measured on a phone (where), I = inferred from
measurements, G = a guess (why), N = nobody has measured it.

Sources: [GPU-PASSES.md](GPU-PASSES.md) (the pass list and the Mali's counters), [PACING.md](PACING.md) and its traces
(T5, T6, T10 of 24 November, phone 2), [PERFORMANCE.md](PERFORMANCE.md), [PRESENT.md](PRESENT.md), the pass-log boots D3
of 24 November, and the perfmap boot (phone 1). The fps-data runs of 9 December (fps60-1209) agree with these: 33 frames a
second shown while a page moves, 92 % of intervals over 16.7 ms.

## 1. The resolution iOS draws at

**iOS does not draw the panel's 1440 x 2960.** It draws an **828 x 1702** canvas at @2x (414 x 851 points: the iPhone 11's
width, the panel's shape) and the kernel scales it 1.739 times to the panel (M: the swap surfaces, the pass log's drawable).
Where that is set:
- the device tree's `/arm-io/disp0` canvas (`mkadt_starlte.py --canvas`; `make-boot-image.sh --canvas`, default 828x1702
  since #426), which is the size the framebuffer gives iOS;
- the boot line's `sweetfb_lw`/`sweetfb_lh` (828 built in, 1702 on the default line), which the kernel scales from and
  which the touch screen's mapping follows (`SweetHID.cpp`);
- the scale: @2x, from the iPhone 11 identity (`artwork-scale-factor` 2).

So iOS already shades **0.33 x** the panel's pixels and **0.59 x** FHD+ (1080 x 2220, Samsung's default). Taken
literally, "render at FHD+ like Samsung" would **add 70 % of the pixels**. It would also need a layout no iPhone has: 360
points at @3x, narrower than any iPhone UIKit has status bar and layout data for, or 540 points at @2x, an iPad-like width
on a phone. Rejected.

Who does the upscale today (M, PRESENT.md): the GPU present, a bilinear quad into the panel's buffer, about 2 ms of GPU a
frame. The DECON's VGF0 can do it in hardware (`sweetfb_dpp=1` in the fork: a Catmull-Rom scaler, 1/2x to 8x, sharper
than bilinear). It is built and has never run on a phone.

The options, for the two long fragment passes, whose cost follows the number of 16x16 tiles (GPU-PASSES.md §5: 5,579
tiles; the counters' cost is per tile):

| Option | What changes | Pixels | The two long passes (18 ms today) | Sharpness | Layout | Touch | Screenshots |
|---|---|---|---|---|---|---|---|
| (a) iOS at a lower native size, the DPU scaling it | canvas 750 x 1542 (375 points @2x, `--canvas 375pt`) | 0.82 x | **-3.2 ms (to ~14.8)** (I) | 1.92x upscale against 1.74x: a little softer; with `sweetfb_dpp=1` the bicubic scaler gives some of it back | 375 points: the iPhone SE / 11 Pro width (Apple's own layouts); everything 10 % larger, less on a screen | follows `sweetfb_lw/lh`, nothing to do | 750 x 1542 |
| (a') the same, smaller still | 640 x 1316 (320 points) | 0.60 x | -7 ms (I) | clearly soft (2.25x) | 320 points: no iOS 27 iPhone has it; layouts will break | as above | 640 wide |
| (b) a lower scale factor at the same layout | 414 points at @1.5 (621 x 1277) | 0.56 x | -8 ms | soft | iOS has no fractional UIKit scale; artwork is @2x/@3x only | - | - |
| (c) only the offscreen passes smaller | the blur and backdrop targets | - | **under 0.5 ms**: they are already small (e0-e4, e6-e11: ~76 us each) | - | - | - | - |

(b) is not something iOS can be asked for (UIKit's scale is an integer; iPhones only use 2 and 3). (c) saves nothing that
counts: the cost is in the two passes over the whole drawable, not in the offscreen ones. **(a) at 375 points is the one
honest option**, and it needs no new kernel code. `make-boot-image.sh --canvas 375pt` (scion-kernel #467) makes the image and sets
the default line's `sweetfb_lw=750 sweetfb_lh=1542`.

The status bar is the one open risk. UIKit picks a notched status bar by the screen's exact pixel width, and the iPhone 11
identity has no 750-wide entry. If the status bar is wrong, the root step's `SCION_STATUSBAR_PROVIDER` names the 375-point
layout (`_UIStatusBarVisualProvider_Split1125`).

**The owner's decision:** 375 points (18 % fewer pixels, softer, larger UI) or today's 414.

## 2. The frame budget, pass by pass

A heavy flick frame (one command buffer of 15 render passes, GPU-PASSES.md §1; M unless marked). The columns are the
switches of this page and of the open PRs, each alone, then together. The predictions are I. Each assumes the pass's
cost follows its pixels where pixels change, and the knob runs of GPU-PASSES.md §2 where draws go away.

| Pass | Today (ms) | 375pt canvas | Reduce Transparency | both | both + #452 `sbpv=256`, if its estimate holds (-33 % on e12/e14) |
|---|---|---|---|---|---|
| e0-e4 a small blurred element (5 passes, BGRA8) | 0.4 | 0.35 | 0-0.4 (N: whether it is glass) | 0.3 | 0.3 |
| e5 the drawable: fill, wallpaper (920x1208), one image | 2.0 (1.7-2.3) | 1.65 | 2.0 | 1.65 | 1.65 |
| e6-e11 glass backdrop: drawable copy + 5 blur levels | 0.45 | 0.37 | 0 if materials are opaque (N) | 0 | 0 |
| **e12 the page: icons, labels, 5 glass draws** | **13.4** (10.7-16.4) | 11.0 | 10.2 (no `glass_background*`: M, 13.4 -> 10.2) | 8.4 | **5.6** |
| e13 dock backdrop copy (174x174) | 0.2 | 0.16 | 0 (N) | 0 | 0 |
| **e14 the dock** | **6.4** (5.9-7.8) | 5.25 | 6.3 (the dock material's own draw: M, 6.4 -> 6.3) | 5.2 | **3.5** |
| tiler jobs, ~30 small chains, other clients | ~4.5 (I: 25-30 minus the above) | ~4.3 | ~4.3 | ~4.1 | ~4.1 |
| **GPU of the frame** | **27 (25-30)** | 23 | 23 | **19.6** | **15.2** |
| present (GPU scale to the panel) | 2.0 (1.9-2.1) | 1.85 | 2.0 | 1.85 | 1.85 |
| ... with `sweetfb_dpp=1` (copy, the DPU scales) | 1.1 (I, PRESENT.md) | 0.9 | 1.1 | 0.9 | 0.9 |
| **GPU a frame, present included** (today's present in the first column, `sweetfb_dpp=1`'s in the others) | **29** | 24 | 24 | **20.5** | **16.1** |

60 a second needs a frame's GPU under 16.7 ms, under ~14.5 with margin. Read from the table: no single switch gets
there. All of them together only touch it if #452's mixed-filter estimate holds on the G72. That has not been measured;
its own estimate is "not 60 on its own". The CPU's encode of the same frame (12-25 ms, M, PACING.md) is then the limit,
and the native-driver effort addresses that.

**Reduce Transparency is a guess until measured.** The table assumes it makes CoreAnimation draw the materials opaque and
drop their backdrop passes, the five `glass_background*` draws, the backdrop copy and its blur levels. If iOS 27 only
"frosts" the glass and still blurs, the gain is nothing. The phone test decides (`phone-tests-1209-smooth.md` S2).

### What else was looked for in the pass list, and is not there (M, D3 pass log)

- **Redundant loads, stores and clears.** CoreAnimation already uses Clear or DontCare loads on its offscreen targets
  (`L2`/`L0` in the log) and DontCare stores on the memoryless ones (colors 1 and 2). The drawable is loaded and stored
  in each of its three passes: the two later ones must load it, and the first starts with a fill and the wallpaper. Telling
  whether they cover every pixel opaquely would mean reading their uniforms: under 0.7 ms (an empty pass's load + store is <= 1.8 ms), not
  attempted.
- **RGBA16Float targets in DRAM.** None in a flick: every offscreen target of the 15 passes is BGRA8, and the RGBA16Float
  color is memoryless (tile memory). The extended-range targets appear in the app switcher and the transitions
  (RENDERING.md). `SCION_CA_DEEP=0` (below) asks CoreAnimation for 8-bit targets everywhere.
- **MSAA**: none (one sample everywhere). **Full-screen copies**: the backdrop copies are 414x404 and 174x174, not full
  screen. **Passes that could merge**: e12 and e14 are separated by the dock's backdrop copy of e12's result, which a
  tile-based GPU cannot do inside one pass.
- **Framebuffer fetch instead of a copy**: CoreAnimation's `*_Isrc` draws already read the tile (framebuffer fetch). They
  were the cheapest draws per draw.
- **Damage-limited redraw**: a flick moves the whole page, so the damage is the whole screen. CoreAnimation already
  scissors smaller updates (the pass log's `sc`).
- **A cheaper device class.** The bridge already answers `supportsFamily:` for the lowest families (Apple1-3,
  Common1-2) besides what PanVK supports. CoreAnimation chooses Liquid Glass by the device (the iPhone 11 identity), and
  iOS 27 runs on no lower-class iPhone that the phone could honestly say it is. Claiming another model changes the
  artwork, the layout and the services, and that is not "asking iOS". The honest levers are the user's own settings below.

### The iOS settings (root step `40-prefs.sh`, `edit-prefs.py`; each also a toggle in Settings)

| Variable at root build | Setting | Expected | Visual cost |
|---|---|---|---|
| `SCION_REDUCE_TRANSPARENCY=1` | Accessibility > Display & Text Size > Reduce Transparency | -3 to -4 ms a heavy frame (table, G until S2) | folders, the dock, Control Centre and the widget backgrounds opaque or frosted instead of see-through glass: the biggest change to the look |
| `SCION_REDUCE_MOTION=1` | Accessibility > Motion > Reduce Motion | fewer heavy frames: app open/close becomes a cross-fade instead of a zoom, no parallax (G) | Apple's simpler animations |
| `SCION_CA_DEEP=0` | `CAEnableDeepFramebuffer` NO for every process (global domain and backboardd) | the switcher's and transitions' extended-range targets (8 bytes a pixel as RGBA16Float) at 4 bytes; with #452 `sbpv=256` their samples use the Mali's filter (8-bit only). Flicks: about nothing (none in a flick). Open/close and the switcher: N | the panel is driven at 8 bits either way; at worst a little banding in blurs (N) |
| `SCION_STATUSBAR_PROVIDER=C` | UIKit's status bar layout | only for a canvas no iPhone has (375pt) | - |

## 3. Pacing: how much of the roughness is the cadence

From the raw ring of traces T5, T6 and T10 (home flicks, the presents' DECON frame counter; this page's analysis, M):

| Trace | intervals | 0 refreshes (a frame never shown) | 1 (16.7 ms) | 2 (33.3 ms) | 3 (50 ms) | mean | interval changes between neighbours |
|---|---|---|---|---|---|---|---|
| T5 | 675 | 2.4 % | 20.0 % | 70.5 % | 7.1 % | 1.82 (32.9 a second) | 36 % |
| T6 | 672 | 3.4 % | 20.7 % | 68.9 % | 7.0 % | 1.79 (33.4) | 41 % |
| T10 | 428 | 2.3 % | 22.2 % | 69.2 % | 6.3 % | 1.79 (33.4) | 37 % |

- **Uneven, not only slow.** A steady 33 a second on a 60 Hz panel would be 2-refresh frames with ~18 % single ones.
  What is measured has, on top of that, 6-7 % frames held for 50 ms (about two a second) and 2-3 % never shown. Four
  intervals in ten differ from the one before. The 50 ms ones read as hitches, and the 16.7/33.3 mix as judder.
- **No near misses to catch.** The frames whose swap came 0-3 ms after a tick (which a slightly earlier latch would
  catch) are 5-11 %. That is no more than chance (3 ms of 16.7 is 18 %): late latching is not the problem.
- **The tick sleeps.** The framebuffer's 60 Hz tick takes a frame and then sleeps for its GPU chains: p50 0-1 ms but
  **p90 24-25 ms, max 35-43 ms** while flicking. While it sleeps there is no tick, so the next frame is shown a refresh
  late and the cadence slips. The fork has the fix built: `sweetfb_nowait=1` (PRESENT.md §6, never run). Fork PR #77 keeps
  the tick on its 60 Hz grid after an overrun, with zero timer leeway. Both are in the phone sheet.
- **The 30-a-second SpringBoard animations** are SpringBoard's own frame-rate ranges (preferred 30, PACING.md §1), made
  the same way on an iPhone 11. They do not come from anything Scion reports: the display is reported at 60 Hz
  (CoreAnimation's default heartbeat; nothing says ProMotion), and no thermal pressure or Low Power Mode is reported.
  They are left as Apple made them.

**`sweetfb_rate=30`** (fork PR, off by default): the display is said to refresh at most 30 times a second, by the answer
CoreAnimation reads for it (`IOMFBDisplayRefresh`, `displayMinRefreshInterval` = 1/30 s). For as long as the heavy frame
needs 25-30 ms, that gives 33.3 ms every frame instead of the mixture above. A governor that switches between 30 and 60
by itself would have to tell CoreAnimation at run time, and the kernel has no such channel: CoreAnimation reads the
display's refresh once and times its renders by its own timer. So it is a boot switch for the A/B, and the owner judges
by eye whether an even 30 is smoother than an uneven 33. Whether CoreAnimation honours the interval as a cap is N: the
switch's once-a-second `SWEET FB CAV: N swaps/s` line says it (about 30 while flicking, if it does).

## 4. The clocks and the heat

- **The GPU clock does not ramp.** It is raised to 572 MHz once, at boot, and stays there (`sg_clock_up`), stepping down
  only for heat (455 MHz from 85 C, 260 from 95 C). Nothing to fix at the start of a gesture. The APM's table has a 598 MHz
  level at 750 mV (perfmap, phone 1). That is +4.5 % (about -0.8 ms a frame) but above Samsung's `gpu_max_clock_limit`,
  so it is the owner's call and is not built.
- **The GPU's voltage is the large one.** Every boot runs vdd_g3d at **950 mV**. The APM's table for this chip asks
  **737.5 mV** at 572 MHz, which is what Samsung runs. That is (950 / 737.5)^2 = **1.66 x the GPU's dynamic power** at the
  same clock. Heat is what stops the phone's runs: the 80 C rule, and 85 C takes the clock to 455 MHz, -20 %.
  **`stargpu_mv=N`** (fork PR, off by default) sets vdd_g3d to N mV after the clock is raised. The value is floored at
  the APM's own voltage for the level + 25 mV and capped at 950. `stargpu_mv=775` gives 775 mV: about **-33 %** of the
  GPU's dynamic power (I), so slower heating and no 455 MHz step in a long session. Frame time is unchanged.
- **The CPU's touch boost exists** (`hakios.exynos_cpufreq.c`): the M3s at 1469 MHz or more and the A55s at 1690 or more
  until 300 ms after the last touch, and the M3s at 1261 or more while frames come. A boost to the top (1794 MHz) is
  boot arguments only: `gov_boost_big=1794000 gov_frame_big=1794000`. Today it changes nothing measurable: the flick is
  GPU-bound (bigcore-1124: the M3s at 1066 MHz gave the same 28.5). Once the GPU's frame falls under the CPU's encode
  (12-25 ms), it is the first thing to try. It is in the phone sheet as the last step.
- **The memory bus** runs at 1794 MHz (PLL_MIF 3588 MHz, perfmap), Samsung's level for this GPU clock. The counters put
  the long passes' traffic in L2, not DRAM (GPU-PASSES.md §5). Not a lever.

## 5. What to expect, honestly

| | Today | 375pt + Reduce Transparency + `sweetfb_dpp=1` + `sweetfb_nowait=1` | ... + #452 `sbpv=256`, if its estimate holds |
|---|---|---|---|
| Flick, GPU a heavy frame | 25-30 ms | ~20 ms | ~16 ms |
| Flick in motion, without the native driver (CPU encode 12-25 ms) | 33 a second, uneven | 40-45, steadier (G) | 40-50: the CPU's encode is the limit (G) |
| Flick in motion, with the native driver | - | 45-50 (G) | 55-60, with drops (G) |
| Settings list scrolling (old yardstick 21) | 21 | 25-28 (G) | 28-35 (G) |
| App open/close (old yardstick 14-19, ~20 seen) | ~20 | 25-30; with Reduce Motion a cross-fade instead (G) | 30-35 (G) |
| If 60 stays out of reach | | `sweetfb_rate=30`: an even 30 | |

The G rows scale the measured GPU share. App open/close's own pass list has not been taken apart: no pass-log window has
been tied to an open/close yet (the D3 windows are flicks). It is the first capture of the phone sheet's S0.

## 6. The changes (all off by default)

| Switch | Where | PR | Expected | Visual cost |
|---|---|---|---|---|
| `--canvas 375pt` | `tools/ios27/s9/make-boot-image.sh` | [scion-kernel #467](https://github.com/Scion-Project/scion-kernel/pull/467) | -18 % fragment work: -3.2 ms in the long passes, -4 ms a frame | larger, softer UI (section 1) |
| `SCION_REDUCE_TRANSPARENCY=1`, `SCION_REDUCE_MOTION=1`, `SCION_CA_DEEP=0`, `SCION_STATUSBAR_PROVIDER` | `tools/ios27/fullroot/steps.d/edit-prefs.py` | [scion-kernel #468](https://github.com/Scion-Project/scion-kernel/pull/468) | RT -3 to -4 ms (G); RM fewer heavy frames; deep: transitions | Apple's own reduced look |
| `sweetfb_rate=30` | fork `SweetFramebuffer.cpp` | [xnu #81](https://github.com/Scion-Project/xnu/pull/81) | an even 33.3 ms cadence | 30 a second everywhere |
| `stargpu_mv=N` | fork `starlte_gpu.c` | [xnu #82](https://github.com/Scion-Project/xnu/pull/82) | -33 % GPU dynamic power, no 85 C clock step | none |
| `sweetfb_dpp=1`, `sweetfb_nowait=1` | fork, already built | (existing) | -0.9 ms present, no tearing; no sleeping tick | none |
| `gov_boost_big=1794000 gov_frame_big=1794000` | existing arguments | - | the encode, once the GPU is not the limit | heat |

The phone tests: the agents' notes (`phone-tests-1209-smooth.md`), one switch a boot, against a same-day baseline.

## 7. Decisions for the owner

1. **The resolution**: 375 points (0.82 x the pixels, larger and slightly softer UI, Apple's SE/11 Pro layout) or keep 414.
   Recommended: try it; keep it only if the flick gains 4+ frames a second and the status bar is right.
2. **Reduce Transparency as the S9's default** if S2 shows the gain: it changes the look most, and it is Apple's own setting.
   The user can switch it back in Settings.
3. **vdd_g3d**: 775 mV (the APM's 737.5 + margin) instead of 950, if a soak shows no GPU fault.
4. **598 MHz**: +4.5 %, above Samsung's limit. Not built; only after 3, and only if the heat allows.
5. **An even 30 (`sweetfb_rate=30`) against an uneven 33-45**: judged by eye, until the GPU's frame is under 16.7 ms.
