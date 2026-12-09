# iOS 27 on the Galaxy S9: the two long GPU passes of a home-screen flick (24 November 2026)

Phone 2 (iOS 27.2.1, 24B156), the owner's root as found, the fork kernel with the charger guard, Mali-G72 MP18 at 572 MHz.
Follows [PACING.md](PACING.md): a heavy flick frame costs 25-30 ms of GPU and two fragment passes are about 18 ms of it.
M = measured on the phone, I = inferred, N = not checked. Every measurement was taken seven minutes after SpringBoard
started (after the boot's slow mode), with the console flicks of `msr.sh`.

**Result in one line: the two passes are named and their cost is located (in the draws, spread over every kind of draw), but
no pixel-exact change that makes them cheaper was found in this round. Nothing here changes what runs on a phone.**

## 1. What the two passes are (M)

Read with the pass log (`SWEET_MTL2_PASSLOG`, `tools/ios27/metal2/PassLog.h`; first run on a phone here) in backboardd during
the flicks, matched by order and by the size of the tiler job before each to `sgu_dump`'s chains. A heavy frame is one command
buffer of 15 render encoders:

| # | Target | Draws | What | GPU |
|---|---|---|---|---|
| e0-e4 | 168x76 -> 46x22 -> 60x36 x2 -> 222x130, BGRA8 private | 1-2 each | a small blurred element: `downsample_4`, `narrow_blur_15` x2, upsample | ~76 us each |
| e5 | the drawable (below) | 3 | fill, the wallpaper (920x1208 BGRA8 over a buffer, 1 level), one more image | 1.7-2.3 ms |
| e6-e11 | 414x404, then 480x464 BGRA8 with 5 levels | 1-2 each | the glass backdrop: a copy of the drawable and `variable_blur_downsample` into each level | ~76 us each |
| **e12** | **the drawable** | **51-68** | **the page: `glass_background_cr_lph` x2, `glass_background_sdf_cr_lph` x3, the icons and labels (`TimgBvcm*`, `Timg*_Ialp`, `TimgA3Xhfn_Isrc`, `Tdkf*`, `Tmua*`, `Tcim*`, ...)** | **10.7-16.4 ms (mean 13.4)** |
| e13 | 174x174 BGRA8 | 1 | a copy of the drawable (the dock's backdrop) | ~0.2 ms |
| **e14** | **the drawable** | **35-49** | **the dock: `TbdsA3Xhf_Isup_Isrc` over the 174x174 copy, `Tdkf*`, `TimgBvcm*`, icons, `Tmua*`** | **5.9-7.8 ms (mean 6.4)** |

The drawable in e5, e12 and e14: color 0 = 828x1702 `BGRA8Unorm` over an IOSurface, loaded and stored; color 1 = 828x1702
`RGBA16Float` memoryless, don't-care load and store; color 2 = 828x1702 `R32Float` memoryless, don't-care. Color 1 is
CoreAnimation's offscreen group in tile memory (the `*S1*` pipelines draw into it, `*_IsrcM1` read it back); no pipeline
writes color 2. Blending is fixed-function, premultiplied over (one, one-minus-source-alpha) on color 0 (or 1). CoreAnimation
makes two samplers only: linear and nearest, no mip filter, anisotropy 1. Each long pass is one fragment chain: our layer
does not split it. 16 bytes a pixel in the tile buffer: 16x16 tiles (the G72's 8 KiB budget), transaction elimination off
(more than one target; it would not help a moving page anyway). In some boots and moments a frame has only the e12-like pass.

Which is which: e12 is the page of icons with their glass (the folder and widget backgrounds), e14 the dock (I, from the draws
and the 174x174 backdrop; the names are CoreAnimation's own).

## 2. Where the time goes (M, diagnostic builds only)

A diagnostic knob (kernel sysctl `kern.hakios.mtl_knob`, set from the USB console; the frontend reads it at each command
buffer) dropped or changed classes of draws within one boot, and `sgu_dump` (re-armed at each `sweetfb_trace_go`) gave the
chains of three heavy-flick stretches per setting. Means of the long (>= 8 ms) / medium (4-8 ms) fragment chains:

| Change (diagnostic: pictures wrong) | Long | Medium |
|---|---|---|
| none (D3 / V1b / V2b boots) | 13.4 / 12.7 / 11.6 | 6.4 / 6.0 / 5.6 |
| no `glass_background*` draws (5 draws) | 10.2 | 6.4 |
| no `*_Ialp` draws | 10.8 | 5.7 |
| no `TimgBvcm*` draws | 10.6 | 5.8 |
| no `Tdkf*` draws (6 draws) | 11.8 | 6.0 |
| no `Tmua*` draws | 12.9 | 5.0 |
| no `TimgA3Xhfn_Isrc` draws | 12.9 | 5.6 |
| no `TbdsA3Xhf`/`Tcim*` draws | 12.7 | 6.3 |
| no draw at all in a pass of 1 Mpx or more | none over 4 ms; the empty pass (load + store of the drawable) <= 1.8 ms | |
| blending off on every color | 13.8 | 6.0 |
| no writes to colors 1 and up | 13.1 | 6.8 |
| no writes to color 2 | 14.1 | 6.4 |
| every fragment sampler nearest (no filtering) | 12.9 (V2b: 11.6 without) | 5.3 |

And the shaders as PanVK compiles them (`BIFROST_MESA_DEBUG=shaderdb`, a cold-cache boot, 34 pipelines before the heat stop):
the icon and fill fragment shaders are 24-233 instructions, about 1-6 cycles a thread by the compiler's estimate, no spills;
the blur shaders 1,300-2,100 instructions. (The glass shaders were not reached.)

So (I):
- The cost is **in the draws**, spread over every kind: a glass draw about 640 us, an icon or label draw about 200-280 us.
  It is not a fixed cost of the pass (load, store, a flush, a split): an empty pass is under 2 ms.
- It is **not** the blending, **not** the writes of the tile-memory colors, **not** texture filtering, and **not** the shaders'
  arithmetic: an icon-sized quad (about 36,000 pixels) at 200 us is about 50-70 GPU core-cycles a pixel, against 1-6 cycles of
  arithmetic the compiler counts.
- **Not checked (N), the suspects left**: (1) the tile-buffer reads in rasterization order (CoreAnimation's shaders read colors
  back, framebuffer fetch; PanVK lowers them to tile loads that must wait for every earlier fragment of the pixel, so
  overlapping layers run one after another inside a tile and the texture latency is not hidden); (2) forward pixel kill off for
  every pipeline (`mesa26-panvk-ios.patch`: any rasterization-order pipeline; metal2vulkan marks every pipeline so), which
  leaves the opaque layers (`TimgBvcm*`, the wallpaper) shading pixels that later layers cover; (3) a per-tile, per-draw cost
  of the bin hierarchy (the tiler jobs of these passes are 0.7-1.2 ms for under 1,000 vertices); (4) texture fetch latency
  as such. Each needs its own diagnostic: (1) a PanVK build whose input-attachment loads count (or skip) per draw; (2) a PanVK
  build with forward pixel kill allowed for pipelines that read no color, checked for exact pixels; (3) `STARBITE_PANVK_BINS`
  (its `aa` value hung a boot before: needs care); (4) a frontend that binds 1x1 textures.

## 3. Checks on the way (M)

- **The fork head** (`scion/xnu-12377` 9bc42aa7 = a494fb4's tree, PR 69's last commit never run before): built (rc 0), booted
  on phone 2 with the found kernel's line and the guard (`sweetchg=2 ... the guard`), Wi-Fi associated, Bluetooth's kernel
  control up, no panic; flicks 28.4 fps, Settings list 21.0, open/close 18.8, big 62.3 C max: the same as the found kernel
  (29.1 / 21.7 / 13.2 in PACING.md's A0). Nothing to fix or revert.
- **The pass log costs nothing visible**: with it on, flicks 29.2 fps, Settings list 21.9, open/close 13.1.
- **Heat**: a boot whose backboardd pipeline cache was moved aside (to see every compile) reached 80.0 C 45 s after
  SpringBoard; a boot just after a root push reached 77.1-78.1 C in the same first minute. Both were sent to recovery to cool
  at once. Do not run a cold-cache boot again; watch the first minute of any boot.

## 4. Tools

- `tools/ios27/perf/sgu-dump-chains.py LOG MARKS`: the fragment chains of `sgu_dump` printed after each round's start in a
  marks file (`HH:MM:SS K<knob> R<round> start`), by knob: count and mean of the long (>= 8 ms), medium (4-8 ms) and short
  (1-4 ms) fragment chains, the fragment and tiler time summed.
- The diagnostic builds themselves are not in a repository: a frontend that drops or changes draws must never reach a root.
  What they did: the frontend reads `kern.hakios.mtl_knob` (a 3-line `SYSCTL_INT` with `CTLFLAG_KERN` so that the USB console
  can set it) at each command buffer; bits 1-128 skip draws by fragment-function name, 32 every draw of a pass of 1 Mpx or more,
  256 blending off, 512/1024 colors' write masks to zero, 2048 nearest samplers. The kernel also re-armed `sgu_dump` at each
  `sweetfb_trace_go` (one line in `sweet_fb_trace_go_sysctl`). Shader statistics: `BIFROST_MESA_DEBUG=shaderdb` in
  `mtl2-env` and backboardd's stderr reopened to a file (Mesa prints them to stderr); they print only at a compile, so only a
  cold cache shows them all (see Heat).

## 5. The Mali's own counters (28 November, phone 2, current main)

Fork kernel `scion/xnu-12377` f2f59dd (current main) with the counter diagnostic `sgu_pc=S` (Scion-Project/xnu#73, off by default:
the G72's hardware counters sampled after every app chain with the GPU idle, fragment chains summed by run time; decoded by
`tools/ios27/perf/gpu-counters.py` with Arm's G72 layout). Owner's root; seven minutes after SpringBoard; the console flicks of
`kx2.sh` (sgu_pc armed 4 s into each round, 3 rounds per setting). M = measured, I = inferred.

**Baseline the same day (M, current main, owner's root, no counters):** flicks 28.0 fps on the 5-s-window yardstick
(26.7 29.1 28.7 27.5), Settings list 21.5, open/close 13.9; 33.1 frames a second in motion (presents p50 33.0 ms, in refreshes
1:84 2:316 3:23).

### What one long pass does (M, 216 chains of >= 8 ms, mean 11.8 ms; the medium ones: 151 of 4-8 ms, mean 5.2 ms)

| Per pass | Long (e12-like) | Medium (e14-like) |
|---|---|---|
| pixels shaded (quads x 4) | 4.5 Mpx = 3.2 x the 1.41 Mpx drawable | 2.7 Mpx |
| tiles | 5,579 (16x16) | 5,574 |
| fragment-active core-cycles per 2x2 quad | 102 | 68 |
| instructions issued per quad | 60 | 40 |
| cycles with no warp ready to issue, per quad | 26 | 18 |
| texture instructions / L2 texture read beats per quad | 4.2 / 0.69 (0.46 external) | 4.1 / 0.79 |
| load/store reads per quad (L1 hits: 0.01 beats) | 4.6 | 3.0 |
| varying instructions per quad | 0.9 | 0.8 |
| **"other" L2 read beats per quad** (Arm: any unit not named: instruction and descriptor fetches) | **9.8 (157 B)** | **7.4** |
| L2 read lookups (slice 0 of 4) | 751 k | 363 k |

So (I): the cores are busy for the whole pass (18 cores x 11.8 ms = the fragment-active cycles), shading 3.2 layers a pixel at
about 100 cycles a quad. The arithmetic is not the limit (60 instructions over three execution engines is 20 cycles), texture
and load/store traffic is small and mostly hits L1; the largest traffic by far is **"other" reads from L2: about 32 KB per
16x16 tile, 180 MB a pass**, with a quarter of the cycles starved of ready warps. That fits the shader cores refetching
instructions (and draw descriptors) for every tile: each tile walks ~30-60 draws of about a dozen different pipelines, and
backboardd's shader binaries average 6.4 KB (51 unique of the first 64 uploads, 324 KB).

### Tried on the phone, same boot, against the same boot's baseline (M; diagnostic knobs, pictures not checked)

| Change | Long pass | Medium |
|---|---|---|
| none (K0, two boots) | 11.75 / 12.34 ms | 5.18 ms |
| forward pixel kill forced on wherever the shader can and reads no destination (PanVK, ignoring the unwritten colors and rasterization order) | 12.03 | 5.16 |
| every fragment texture replaced by a 4x4 one (frontend) | 11.19 (-5 %) | 5.91 |
| only linear textures (over a buffer or IOSurface, or shared) replaced | 11.34 | 6.07 |
| identical shader binaries pointed at one copy (PanVK) | 12.30 (vs 12.34) | - |

- **Forward pixel kill is not the lever** (M): forced on, nothing changes. It is off in these passes for two reasons besides
  rasterization order: color 2 is bound and never written (`rt_mask & ~rt_written`), and almost every draw blends (reads its
  destination). QUAD_FPK_KILLER stays at 0.3-0.6 a quad.
- **Textures are not the lever** (M): -5 % with no texture data at all.
- **Duplicate shader code is not it** (M): nearly every binary is unique already.
- **Bigger tiles are impossible** (code): Mesa caps Bifrost (v7) tiles at 16x16 (`pan_max_effective_tile_size`), whatever the
  bytes a pixel (with only BGRA8 it would still be 16x16). Suspect (2) of section 2 is closed.
- **Shared rasterization-order reads** were not separately measurable (no runtime switch for a compiled `LD_TILE`); the draws that
  fetch (`*_Isrc`) were the cheapest per draw in section 2, so they are unlikely to be the bulk.

### What is left for 60 (I)

The heavy frame needs its ~18 ms of the two passes under ~10 ms. With 3.2 layers a pixel fixed by CoreAnimation, the per-quad
cost has to halve. The counters point at instruction/descriptor fetch per tile, so the next measurements are: (a) the size of
each fragment binary in the two passes (shaderdb names + sizes; the `_Ialp`/`Bvcm` icon shaders and the glass shaders are the
most expensive per draw) and what makes them large (metal2vulkan's lowering, the input-attachment fallback paths PanVK emits for
every fetch, fp32 where Metal says half); (b) a build that shrinks them (constant-folded attachment targets for fixed passes,
mediump), measured with these counters (the "other" beats per quad must fall) and checked pixel-exact; (c) the G72's descriptor
traffic per draw per tile. The light 30-a-second frames are SpringBoard's choice (PACING.md) and stay.

### Safety notes from this run

- The first counter build hung two fragment chains (2 s each, GPU reset, recovered): the dump address register moves on by one
  dump (33 x 256 B) after every sample, so later dumps landed in the present's tiler heap; the GPU present then fell back to
  the CPU copy until reboot. The kernel now sets the address before every sample, and issues counter commands only with the GPU
  idle (nothing at a chain's start).
- First boots after a root push reached 82 C (to TWRP at 80 C, cooled to 34 C, the second boot peaked at 77 C).

## 6. Where the shader code comes from: Metal's 8-bit linear filter, emulated (9 December, desk; NOT measured on a phone)

Read in metal2vulkan's source at the pinned commit (720ef1ce; `crates/metal2vulkan/src/lower/sampler/native.rs`,
`device/policy.rs`, `device/driver_facts.rs`), I = inferred:

- **Every linear sample of a 2D 8-bit unorm texture is emulated.** Under the default `Unorm8LinearFilterPolicy::Exact`, and on
  every device not in metal2vulkan's table of measured filters (NVIDIA, RADV, ANV and lavapipe are; PanVK is not), Metal's
  filter is computed in the shader: the four texels fetched and weighed at Metal's 1/256 footprint step, "about 574
  instructions per sample site, the bulk of a large fragment function's size". The texture's class is a run-time value, so
  every linear sample site carries the emulation whatever is bound; a BGRA8 or RGBA8 texture (CoreAnimation's layer
  contents, the icons, the wallpaper's snapshots) runs it.
- **It fits the counters of section 5 (I):** 4.2 texture instructions per quad (four fetches of one emulated sample), 60
  instructions issued per quad, shader binaries of 5.9 KB on average and up to 70 KB (`SBFS`), "other" L2 reads that look like
  instruction fetch, and a pass that fell only 5 % when every texture was a 4x4 one (the emulation's instructions stay).
- **The switch** (`sbpv=0x100`, `tools/ios27/metal2/bridge/NativeMetalObjects.rs` and `bridge/patches/0104`): the policy
  `DeviceWithinOneCode`, which hands such a sample to the Mali's own bilinear filter at the centre of Metal's step: one texture
  instruction instead of four and the weights. metal2vulkan's bound for the devices it measured is under one code (1/255) a
  channel; the G72 has not been measured, so the phone test's screenshots are the measurement: a pixel difference of at
  most 1 in 255 against the same screen with the switch off (the clock and other moving parts masked).
  The module keeps both arms (the class is read at run time): the gain is GPU time and instruction fetch, not module size.
- **The `half` rounding** (`sbpv=0x200`, `mesa26-panvk-fp16-knob.patch`): PanVK reports `shaderFloat16` only from v10, so on
  the G72 metal2vulkan rounds each `half` result by `OpQuantizeToF16` (a flush-to-zero pair; Bifrost's flush is a clause flag)
  and then rounds a result below the smallest normal `half` again, exactly. With the bit PanVK reports the feature and the
  rounding is the device's own conversion pair. Smaller gain expected (a few instructions per `half` result).

Both switches change metal2vulkan's profile and so the keys of its shader cache: the first boot with a switch compiles every
CoreAnimation pipeline anew (heat: the first boot after a root push already reached 77-82 C); measure on the second boot.

## 7. The display's tick while swiping (from the fps60 r2 run, 29 Nov; switches already in the fork)

In the R0 window (phone 2, `sweetfb_prof=1`) the framebuffer's own lines while swiping: `ticks avg 19186 us (max 39697)`,
`tick slept for the GPU avg 9818 us (max 35303)`, swap to shown avg 18-20 ms (max 40.7 ms); at idle the ticks are 16667 us.
The vsync tick sleeps for the frame's GPU chains and holds the timer, so the display's own cadence falls to about 52 a second
while swiping and a frame can wait 35-40 ms: those are the dropped frames between the GPU-bound ones. The fork has the fix,
never run on a phone: `sweetfb_nowait=1` (`PRESENT.md` section 6), and the present by the DPP's scaler instead of the GPU's
scaled copy, `sweetfb_dpp=1` (`PRESENT.md` section 2), which also takes 1.8-2.6 ms of scaling off the GPU each frame.
