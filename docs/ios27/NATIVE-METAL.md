# A native Metal driver for the Galaxy S9's Mali-G72 (design, 9 December 2026)

Today iOS 27's Metal reaches the Mali-G72 MP18 (Bifrost v6, GPU_ID 0x6221) through three layers: Starbite's frontend
(`tools/ios27/metal2/NativeBridgeMetalFrontend.mm`, `HotMetal2.mm`), metal2vulkan's runtime behind the bridge's C ABI
(`tools/ios27/metal2/bridge/NativeMetalObjects.h`, the `nmb_*` calls), and Mesa 26.2.6's PanVK over the `starbite-drm` shim
and the kernel's StarbiteMali. This page describes a fourth option: a Metal driver written directly on Mesa's Panfrost
libraries, called `mali-metal/` in this tree. It replaces the second and third layers for the processes it is turned on for.
M0 (below) is in this pull request. Nothing else on this page has been built or run yet.

M = measured (the page and log named), I = inferred, N = not known.

## 0. Status: ON by default for backboardd (10 December 2026)

The owner decided on 10 December to make the native driver the default ("it's not my main phone; enable it by default and fix
issues"). A root built from main since then has it on for **backboardd** only, the one process run natively on a phone:

| what | where | off switch |
|---|---|---|
| `libmali_metal.dylib` in `StarbiteMetal.bundle` | `tools/ios27/metal/mk-bundle27.sh` (built in by default); installed with the bundle by `steps.d/metal-ca/80-metal-ca.sh` | `NATIVE_METAL=0 mk-bundle27.sh` |
| `/private/var/local/mtl2-native` = `backboardd` | `tools/ios27/fullroot/steps.d/82-mtl2-native.sh` | `MTL2_NATIVE=0` at build; on a phone `rm /private/var/local/mtl2-native` and respring or reboot |
| `/private/var/local/mtl2-native-refused/` (0777, 501:501), an earlier driver's markers removed | step 82 | |
| the native shader cache in `/private/var/local/m2v-cache/u501/mali-metal/` (501:501, dir 0755, files 0644) | step 82, from `WARM_MALI_METAL` (default `tools/ios27/fullroot/warm-mali-metal/`, git-ignored), only when its `MANIFEST` names the sha256 of the root's `QuartzCore.framework/default.metallib`; otherwise none, said loudly | `WARM_MALI_METAL=none` |

To run more processes natively: `MTL2_NATIVE_PROCESSES="backboardd SpringBoard"` at build time, or edit the file on the phone
(syntax of `mtl2-clients`, `tools/ios27/metal2/mtl2_clients.h`: names or shell patterns, `*`, `-pattern`, `#` comments; read once
per process, at its device open). Step 82 writes nothing when the
root uses the OpenGL ES compositor (`ENABLE_METAL_CA=0`) or the bundle has no `libmali_metal.dylib` (it says so loudly).
`check-root.sh` checks the dylib and the marker directory whenever `mtl2-native` names a process.

**WebKit's GPU process (`WEBKIT_GPU_NATIVE=1` at build time, off by default until phone 2's W1 test passes; step 82).**
It adds `com.apple.WebKit.GPU` to `mtl2-native` and to `mtl2-clients`. Why (12 Dec, phone 2, `con-tt-combo1-1212-1520.log`,
evidence in the PR): on metal2vulkan the GPU process opened its device in 6.5 s and 4.8 s (backboardd's native open: 0.18 s),
then PanVK began the 24 522-NIR-instruction compute shader that took 25.1 s on 18 Nov (`PANVK: compute shader compiled in
25099 ms, 250224 bytes`, `con-xnu-boot-L4-1118-2103.log`), on the thread that asked; WebKit's rendering backend stopped
answering, the UI process declared the GPU process Unresponsive and runningboardd killed it 15-16 s after its exec, every
launch, so the compile never finished and never reached the cache. Without a device the GPU process lives but draws nothing
(the page is black). Natively the device opens in well under a second (backboardd: 0.18 s). Unknown until W1:
which framework asks for that compute shader, and whether this driver builds it fast. One thing to watch: the launch guard
counts a kill before 600 command buffers as a failed launch, and WebKit ends its GPU process whenever Safari goes away, so
after a short session look for `mtl2-native-refused/com.apple.WebKit.GPU` (with it, the next launch is metal2vulkan's again).
W1 (phone 2, 12 Dec) saw exactly that: device in 63 ms, no PanVK compile, the page drawn, and the marker left at Safari's
close ("1 command buffers"). So the switch also writes `com.apple.WebKit.GPU 1 15` (`WEBKIT_GPU_PROVEN=`, default `1 15`)
first in `/private/var/local/mtl2-native-proven`: its launch is proven by one command buffer completed 15 s after its device
opened, and a close after that leaves no marker; backboardd, named in no line, keeps 600 and 15. The file and its rules are
below ("A proof of a process's own"; it needs the dispatch that reads it, sk #686).

**Every process (`METAL_EVERYWHERE`, on by default since 13 Dec 2026, `=0` at build time turns it off;
`steps.d/83-metal-everywhere.sh`).** By default the bridge list is `*` (every process may fall back, so a fallback still
draws; each one is a mali-metal bug to fix) and `/private/var/local/mtl2-native-proven` gains `backboardd 600 15` and
`* 1 2` (`METAL_PROVEN=`), so an app closed from the switcher after one command buffer completed 2 s in is not sent to the
bridge at its next launch (15 s was too long: apps opened and closed within it were marked, phone 2, 13 Dec). `METAL_BRIDGE=backboardd`
gives the stricter list described next. It writes
`mtl2-clients` and `mtl2-native` as `*` (less `METAL_DENY` and `METAL_NATIVE_DENY`), so every process gets a device and gets
it from this driver, and a third list, `/private/var/local/mtl2-bridge` = `backboardd` (plus `METAL_BRIDGE_CLIENTS`): the
processes that may fall back to metal2vulkan. When that file exists, a process it does not list has mali-metal or no Metal
device at all, never the bridge (`nmd_device_open` returns none and says `not listed in mtl2-bridge: no Metal device`),
because metal2vulkan's PanVK device wires 57 MiB before its first texture and this driver's wires 16 MiB or, with the two
heap switches the step puts in `mtl2-env` (`MM_LAZY_HEAP=1`, `MM_IDLE_HEAP=1`), nothing until the process draws. The
step also puts the feature switches there (`MM_MSAA=1`, `MM_DEPTH=1`, `MM_VISIBLE=1`, §9; `SWEET_MTL2_KERNEL_LIBS=*` is 80-metal-ca.sh's): a
merged feature is on by default (14 December), so a pipeline that needs one is not refused for it. So a
process that meets something this driver refuses keeps drawing natively for that launch (the refused call fails, as
today), is marked, and has no device from its next launch until the marker is removed: the markers in
`mtl2-native-refused/` are then the list of what apps need that the driver lacks. Without the file nothing changes.
The memory budget is the kernel's cap (`sbm_cap_mb=`, `sbm_client_cap_mb=` or `sweetspeed&134217728`, LIQUID-GLASS.md).

The safety net (§7, "Fallback"): the launch guard's marker is armed before mali-metal loads. A refusal or a GPU-failed
command buffer always leaves it, at once. A reboot never does, and nor does a lack of frames (backboardd at a lock screen
draws nothing, so it is not proven; before 14 December each reboot of a locked phone sent it to the bridge, phone 2): the
armed file names its boot, and one of an earlier boot is dropped unmarked. Crashes, kills or watchdog-ended hangs in one
boot mark after `MTL2_NATIVE_STRIKES=` (3) in a row, so a crash loop still ends on the bridge. That holds **until the
launch is proven**: 600 command buffers completed and 15 s since the device opened (`MTL2_NATIVE_PROVEN_CBS=`, `MTL2_NATIVE_PROVEN_S=`
in `mtl2-env`). The proven launch removes its marker and does not arm it again, so an ordinary reboot, a respring or a
`launchctl kickstart -k` of a backboardd that drew its first frames does not send the next boot to the bridge (backboardd
never exits cleanly; before the proof, 10 December, every reboot did). A launch that dies early is still marked, so a
crash loop at start costs three restarts, never a boot loop.

**Processes that stay native** (`/var/local/mtl2-native-stay`, mtl2-clients' syntax; step 83 writes `cameracaptured`,
`METAL_NATIVE_STAY=` names others, empty removes it). A listed process stays on mali-metal whatever happens: a refusal or a
failed command buffer is logged (`not marked (mtl2-native-stay)`) but never marked and never ends the process, no armed file
is written, and a marker an earlier launch left is removed at device open (`listed in mtl2-native-stay: ... removed`). It is
for a process that metal2vulkan serves worse than mali-metal's refusals do. cameracaptured, with the Camera never opened, has
pipelines of its graph refused at launch (tile shaders, compare samplers, SIMD-group kernels) and carries on; marked for
that, its next launch was metal2vulkan's (phone 2, N8, 14 Dec), which refuses the same imageblocks, compiled its large
fragment shaders for 90 s of CPU each until PanVK's budget abandoned them, and passed cameracaptured's 256 MB memory limit
within about 12 minutes: killed and started again 70 times in 9 hours, one core busy throughout, both camera sensors powered
up at each launch.

**A proof of a process's own** (`/var/local/mtl2-native-proven`, absent by default). 600 command buffers fit a compositor,
not a process that draws on demand: WebKit's GPU process completed fewer than 10 in 2 min on example.com (phone 2, 12 Dec,
W1), and WebKit or runningboardd kills it when Safari closes, so its marker always stayed and its next launch was
metal2vulkan's (the 15 s Unresponsive loop). Lowering `MTL2_NATIVE_PROVEN_*` in `mtl2-env` would lower backboardd's guard
too, since every process reads that file. Instead this file gives named processes thresholds of their own:

    # PATTERN               CBS  SECONDS
    com.apple.WebKit.GPU    1    15

One line per rule; `#` starts a comment; PATTERN is a shell pattern on the process's name (as in `mtl2-clients`, but
`-PATTERN` is not allowed here). The first line that matches wins, over `mtl2-env`'s values too; a process that no line
matches keeps `MTL2_NATIVE_PROVEN_*` (600 and 15), so backboardd's guard is unchanged unless a line names it (or is `*`).
CBS 0 counts as 1. A line that is not a pattern and two numbers is reported in the log and skipped. The launch line names the
line it used: `... until this launch is proven (1 command buffers and 15 s, /var/local/mtl2-native-proven line 2)`.
It stays hang-safe: the proof is checked only when a command buffer **completes** on mali-metal, so a launch that hangs, or
dies, before one completes at least SECONDS after the device opened is never proven and its next launch is the bridge's, as
before. The cost: once proven, a later crash or kill of that process (Safari's close included, which is the point) no longer
sends its next launch to the bridge; a refusal or a failed command buffer still does. The limit: a launch that completes
nothing after SECONDS (a page that draws once and is then left alone until Safari closes) is not proven, and its next launch
is the bridge's. On phone 2 (W1, 18:14:50Z) the GPU process completed a command buffer again 28.6 s after its device opened
with no input, which a 15 s line proves.

**The native shader cache.** It is compiled from Apple's shader library, so it is never in git. Its coverage is what the
render server never has to compile on its render thread: a pipeline missing from it is made synchronously the first time
a surface needs it, ~1 s each for Liquid Glass on the S9's big cores (ccfreeze-1217: the first Control Centre open of a
fresh root froze the screen for 4-12 s while backboardd compiled ~16 of them; one light-appearance switch took 23 s).
So the journal it is made from is not "whatever a phone happened to do" but `gate/suite/walk.sh`, the UI walk the
gate's cc leg also runs (Control Centre and each module's expanded view, Notification Centre, Spotlight, the switcher,
jiggle mode, context menus, Settings pages, Safari, Notes, the volume HUD, the lock screen; dark and light):

    # on the phone: SWEET_MTL2_LOG_PIPELINES=1 in /var/local/mtl2-env, backboardd restarted, then on the Mac mini
    GATE=$PWD/gate PHONE=p2 RUN=<dir> bash gate/suite/walk.sh 1     # twice: a second pass catches what the first missed
    # pull /var/local/m2v-cache/u501/pipelines.log; it joins the journals the last cache was made from (JOURNAL a:b:c)
    make -C mali-metal pipelines        # builds out/host/bin/mm-pipelines
    MM_CACHE_ROOT=<root, mounted read-only> tools/ios27/metal2/mk-mali-metal-cache.sh mali-metal/out/host/bin/mm-pipelines \
        <root>/System/Library/Frameworks/QuartzCore.framework/default.metallib last-union.log:pipelines.log \
        tools/ios27/fullroot/warm-mali-metal [StarbiteMetal.bundle/libmali_metal.dylib]

It writes the `*.bin` entries (`MM_PIPELINES_CACHE`, §8) and `MANIFEST` (`quartzcore <sha256>`, `entries <n>`, `mali_metal
<sha256>`). A full root takes it through step 82; a gate channel root through `gate/channel/mkroot.sh BASE OUT BUNDLE
VARLOCAL WARM_DIR`, which refuses a MANIFEST naming another QuartzCore or another libmali_metal.dylib. Entries are keyed
by their input (MM_CACHE_VERSION, the GPU, the function's bitcode and constants, the targets, the layout), not by the
compiler: a driver whose compiler output changes must bump MM_CACHE_VERSION, or an old entry is used as it is. Before
ccfreeze-1217, mm-pipelines kept only the first 256 specialized names of a journal: every later pipeline (the Liquid Glass
ones among them) was refused on the host and was missing from every warm cache made since.
Until 18 Dec only QuartzCore's library was offered, so a journal line whose functions are in another library was refused
here ("no function ... in the library") and compiled on the phone at every fresh root's first boot: SpringBoard's RenderBox
(uber_vertex, plane__vertex, path_*, primitive_*) and SiriUICore pipelines (its 24 "binary archive miss" refusals, options
0x4, are CoreAnimation's cache-only first asks of exactly these), and cameracaptured's NRFV1 render pipelines. With
`MM_CACHE_ROOT` every .metallib of the root is offered after QuartzCore's (the journal does not say which library a function
came from; the key is the function's bitcode, not its library), the root's `mtl2-env` MM_* switches are the phone's, and
every kernel of every library is made as a compute pipeline (`MM_CACHE_KERNELS`, default all): a compute pipeline's entry
is keyed by its function alone, and the journal had no compute pipelines, so cameracaptured compiled ~130-250 of them (NRFV1,
MPSImage, CoreImage, the Cinematic frameworks) for 22-33 s at the first boot. The frontend now journals compute pipelines
too ("K" lines, with their constant values), which mm-pipelines makes again: a kernel its process specializes has another
key and is covered only once a phone's journal with K lines joins the union. Not made on the host: the kernel-libs
sources (SWEET_MTL2_KERNEL_LIBS: compiled from source in the process), the ~30 metallibs that are binary archives only
("not an MTLB container"), and what the driver refuses anyway. com.apple.MapKit.SnapshotService runs on metal2vulkan
(no "(mali-metal)" on its device line): its misses are PanVK's cache (`harvest-m2v-cache.sh`), not this one.

Where the cache lives and how it survives. The phone's cache is in the root image (`/private/var/local/m2v-cache/u501/
mali-metal`). It grows on the device: every pipeline made on the phone is written there and found on the next visit and
after a reboot (ccfreeze-1217: a second walk of the same root compiled almost nothing). A root install or a revert puts the
image's own cache back, so what survives a reinstall is what the channel's root carries. That is why the warm cache goes
into every channel root, through step 82 or `mkroot.sh WARM_DIR`, and then into stable when such a root is promoted. The
durable artefact is the journal, not the entries. It is compiler-independent and kept on the Mac mini, out of git: QuartzCore
function names and constants. For a new libmali_metal, `mk-mali-metal-cache.sh` remakes the entries from the journal with
that build's mm-pipelines. The MANIFEST check stops a cache made for another driver. Not yet automatic: pulling the phone's
own journal lines before a reinstall (they join the union as one more JOURNAL, `a.log:b.log`).

The compile itself: a Liquid Glass fragment shader (VfxXgh + A2/A3Xghfc) is ~40k values. Most of its compile was the
Bifrost register allocator's interference pass walking every node for every write; `mesa26-bifrost-ra-livelist.patch`
(17 Dec) walks only the live ones, so these pipelines take 1.10 s instead of 1.78 s on the mini, with byte-identical output.

**Known issues** (the list to burn down; these were the exit criteria before the owner's decision):

1. **A rare GPU fault** (faults A-D, both phones): cause not found yet. #551 (a DSB on the encoding thread at a pass's end and at
   commit; `MM_NO_PASS_DSB=1` turns it off; and `mmtest stress`, which reproduces it) and xnu #86 (flush retry and replay,
   FLUSH_MEM on unmap, no free after a timed-out wait, counters) are merged as hardening and diagnostics: on phone 1 (10 Dec) the
   stress test still faults at the same rate with and without them. Done when `mmtest stress` and N hours of soak on a phone
   show no fault, no "pass memory changed" and no hang.
2. **Memory growth**: backboardd on mali-metal reached 324-379 MB RSS on phone 2 (10 Dec, after Photos), against about 250 MB
   or less on metal2vulkan. Done when backboardd stays at or under the bridge's figure through the four gestures and an app
   session.
3. **Slow app close**: flicks and Settings are at least the bridge's frame rate; open/close is not yet (the close-path work,
   P7 #552 and GPU conversions). Done when all four gestures are at least the bridge's.
4. **A day of normal use** with the marker never written.

## 1. What exists already, and what that decides

| Piece | Where | What it gives this driver |
|---|---|---|
| **hakios-metal** | `hakios-metal/` (+ `userland/src/HakiosMetalCA.m`) | A native Metal driver for the **Adreno** (POCO X5 Pro, iOS 16.5): command queue, command buffers in commit order, render/compute/blit, textures, samplers, PM4 encoder, a fake GPU that runs its streams on a host, and every check written down. On the same phone and content it gives page swipes at **100-104 fps against 50-57** for metal2vulkan on Turnip, and about 10 ms of GPU a frame against 14-21 ms (M: `docs/reference/metal.md`). It is the template for this driver's layering and tests. Its code is not shared: everything below the object layer is Adreno-specific. |
| **Scion's AIR → NIR front end** | `tools/mesa/air/` (MIT, ~1.4 MB of C, `docs/air.md`) | Apple's shader bitcode into NIR with our own bitcode reader. It has fed ir3 on the phone (hakios-metal's sweep: iOS 16.5 CoreAnimation 39/39 vertex and 95/95 fragment functions) and, under drm-shim, **panfrost's Bifrost v6 compiler** (`tools/mali-drmshim-check.sh` step 2, pandecode-checked). |
| **The G72's first draw** | `tools/ios27/gpu/starlte-g72-tri.c` | A tiler job and a fragment job packed with Mesa's v6 genxml macros, a Bifrost shader from Mesa's compiler, checked with pandecode, run on the phone by the kernel. Its second blob is the GPU present (a textured quad), which every frame on the phone uses today. M0's encoder follows its layout. |
| **The kernel's GPU interface** | `tools/ios27/mesa-ios/starbite-drm/` → StarbiteMali | Panfrost's DRM requests (SUBMIT, WAIT_BO, CREATE_BO, MMAP_BO, GET_PARAM, GET_BO_OFFSET, MADVISE) as IOKit selectors, plus `SBM_SURFACE` 0x103 (a BO over an IOSurface), `SBM_IMPORT_HOST` 0x104 (a BO over process pages), async submits and per-chain waits (`SBM_WAIT_SEQ`). PanVK uses exactly this interface today, so the native driver does too. |
| **The frontend's seam** | `NativeMetalObjects.h` | The frontend reaches metal2vulkan only through ~110 `nmb_*` C functions (device, buffers, textures, libraries, pipelines, queues, command buffers, encoders, events, fences). |

So the shape the brief expected is right, with two corrections from the code:

1. **The shader path does not depend on metal2vulkan at all.** Scion already has its own AIR → NIR front end and has fed
   the Bifrost compiler with it. The native driver uses that front end, in the process, at pipeline creation. metal2vulkan's
   AIR → SPIR-V translator is not used, wrapped or vendored. (§3)
2. **The driver does not need its own Objective-C object graph.** It implements the frontend's `nmb_*` ABI, so the Starbite frontend,
   with all its Metal selector coverage and the fixes of the last month, stays in front of both back ends. (§7)

## 2. The shape

```
Metal.framework ── HotMTL2Device / NativeBridgeMetalFrontend.mm (unchanged objects, one dispatch table)
                     │                                  │
          nmb_* → metal2vulkan → PanVK          mmd_* → mali-metal (this driver)
          (the default)                           │  objects: device, queue, command buffer, encoders, textures, pipelines
                     │                            │  encoder: render pass → Bifrost v6 job chains (Mesa genxml, pan_desc helpers)
                     │                            │  shaders: AIR → NIR (tools/mesa/air) → Bifrost (Mesa's compiler), cached
                     └────────── starbite-drm (Panfrost DRM requests) ──── StarbiteMali (kernel)
```

It is implemented in C11 so that Mesa's genxml macros (`pan_pack`, `pan_section_pack`) and pan_desc/pan_texture helpers are used
as Mesa uses them. Only GPU architecture 6 is built. Mesa is an external dependency pinned at the PanVK pin (26.2.6, same tarball
and sha256 as `tools/ios27/metal/mk-panvk27.sh`, with the same patch list applied). Nothing of Mesa is copied into the repository.

What the driver uses from Mesa (all MIT): `genxml` v6 packers and `pandecode` (tests and a debug switch), `lib/pan_desc`/`pan_texture`/
`pan_format`/`pan_encoder`/`pan_jc.h` (framebuffer, texture and job-chain helpers), `compiler/` (NIR → Bifrost), `compiler/nir`, `util`.
It does **not** use the Vulkan runtime, PanVK, gallium, libpan's OpenCL helpers or any precompiled shader.

## 3. The shader path

**Decision: AIR → NIR with Scion's own front end (`tools/mesa/air`), NIR → Bifrost with Mesa's compiler, in the process, cached
by content.**

- Reused unchanged in role: the front end's bitcode reader, metadata → NIR interface, function constants, sampler words, `[[stage_in]]`
  attributes, argument buffers, framebuffer fetch (`docs/air.md` §3). It is MIT and in this repository. On the GPU side, `pan_preprocess_nir`,
  `pan_postprocess_nir`, `pan_shader_compile` (`src/panfrost/compiler/pan_compiler.h`) and `pan_shader_prepare_rsd`.
- New work: **port the front end from Mesa 25.0.7's NIR to 26.2.6's** (it was written against 25.0.7; NIR intrinsics and lowering passes
  changed between them). This is the first desk item after M0 (M0.5, §9). Then the Bifrost-specific lowerings: descriptor indices to
  the draw's texture/sampler/UBO tables (as gallium's `pan_nir_lower_res_indices`), sysvals, and framebuffer fetch to Bifrost's
  tile reads (`pan_nir_lower_framebuffer`, as panfrost's GL fetch).
- Not used: metal2vulkan's AIR → SPIR-V translator. Licence is one reason (GPL-2.0+/LGPL-3.0+ in the per-frame process). Quality is the
  other: perf-desk's finding (scion-kernel #452) is that metal2vulkan emulates Metal's 8-bit linear filtering in the shader on PanVK.
  GPU-PASSES.md also names the input-attachment fallback PanVK emits for every fetch, and fp32 where Metal says half. Translating AIR
  straight to NIR lets each of these become one Bifrost instruction or hardware state.
- When the front end cannot translate a function, that process uses the bridge (§7). It never silently draws less. Coverage of
  iOS 27.2's QuartzCore library is **N** and is the gate for M2: the host sweep of M0.5 measures it.
- Compiles stay off the UI thread under the frontend's existing CompileQueue rules (synchronous calls compile on the caller, with no
  timeout: QuartzCore treats a refused pipeline as fatal). Mesa's compile budget patch (`mesa26-panvk-compile-budget.patch`, in the
  Bifrost allocator) protects this compiler too, since it is the same compiler. Binaries are cached by blake3 over the AIR function,
  the function constants, the pipeline state that changes the code, and the compiler build. The warm-cache harvest of
  `harvest-m2v-cache.sh` gets a sibling directory. Shared warm caches cannot be reused across back ends.

## 4. Per-frame cost: today, and what a native driver changes

A heavy home-screen flick frame on current main (fast mode, phone 2), from PACING.md, PERFORMANCE.md §7-9, GPU-PASSES.md and the
1209 fps-data notes:

| Stage | Today | Source | Native driver |
|---|---|---|---|
| CoreAnimation's render (wake → SwapEnd) | 12-25 ms heavy, 3 ms light | M PACING §2 | shrinks by the encode share below |
| of which our side of encoding (frontend + metal2vulkan runtime + PanVK recording) | **79 % of an encoder's time; 82 us a draw**; 7.1 of the 9.0 ms main pass (87 draws); 150-300 us for each small pass of 1-2 draws (a heavy frame has 15 encoders) | M PERFORMANCE §7 (pass log's bridge column) | I: 15-25 us a draw. hakios-metal records 200 draws in 2.6 ms first call to last pixel (419 us GPU) on the Adreno's CPU. Main pass ~1.5-2.2 ms, small passes ~30-60 us. **Saves about 6-9 ms of a heavy frame's CPU.** |
| split of that 82 us between frontend / runtime / PanVK | **N** on the phone. Host bench: the runtime alone 3.5 us a draw (7.1 with a texture) on an M1, "several times" slower on the M3 | M METAL.md host-bench; I | the frontend's share stays (it stays in front); the runtime's and PanVK's go |
| Submission | 1-2 us a submit (kernel queue) | M LIQUID-GLASS | unchanged |
| Fences / completion | waits by the bridge's `metal2vulkan-queue-wait` thread; honest per-chain waits behind `STARBITE_DRM_SEQ` | M PACING §1 | one completion thread per queue waiting on `SBM_WAIT_SEQ` for the command buffer's last chain; handlers in commit order |
| Vertex/tiler chains | ~366 us a chain average with the direct draws (815 us before); ~190 us a draw | M PERFORMANCE §9.1 | one VERTEX + TILER pair a draw with every descriptor written by the CPU: no copy jobs, no helper job, no min/max search (the direct-draw patches already removed the helper). Small further gain (I), and IDVS later |
| Fragment passes | e12 page 10.7-16.4 ms, e14 dock 5.9-7.8 ms, ~18 ms together; ~100 core-cycles a quad, "other" L2 reads (instruction and descriptor fetch) the largest traffic | M GPU-PASSES §1, §5 | **the tile work itself is unchanged.** Possible gain only from smaller fragment binaries (fewer instruction fetches per tile) and no fetch fallback. Size N, 0-30 % (I). Forward pixel kill and texture data were ruled out as levers (M) |
| Present | 1.8-2.6 ms GPU scale | M PACING §2 | unchanged (kernel) |

What the native driver does **not** change:

- The GPU work of the two big passes (CoreAnimation draws 3.2 layers a pixel).
- The present.
- SpringBoard's 30 Hz animations (PACING §1: the light frames).
- The producer limits: Preferences at 75-136 % while its list scrolls, and SpringBoard's main thread in the slow mode.

What it does change:

- The render thread's encode time.
- Per-draw vertex/tiler overhead.
- Pipeline compile cost: one compiler instead of a translator, SPIR-V and NIR from SPIR-V.
- Shader quality, which is the one lever on the fragment passes.

## 5. Bifrost specifics that matter

- **Render pass → jobs.** A render encoder is one JM batch:
  - a vertex/tiler chain (one VERTEX and one TILER job a draw, linked by `next_job` and job-index dependencies as `pan_jc_add_job` links them);
  - a FRAGMENT job over a multi-target framebuffer descriptor (v6 `Framebuffer`: parameters, padding, optional ZS/CRC extension, render
    targets), with one tiler context and heap per batch.
  - A pass with no draws is a FRAGMENT job only (the clear).
  - **Pass merging** (`MM_PASS_MERGE`, off by default; 1 counts, 2 merges): a render encoder over the same attachments as one of the
    last 12 passes of its command buffer (same base, level, format, size and attachment count; no clear; no event op or CPU blit
    after it; no pass between whose memory overlaps either one's, where either writes) continues that pass instead of starting a
    new one: one writeback and one preload fewer, two chains fewer. The ten-second perf block says `pass merge` with candidates,
    merges and why the others were not. On app open/close (phone 2, 11 Dec) it merges 0.7 of 15–16 passes a frame; the rest
    are distinct targets (12–13 a frame) or the drawable split around backdrop passes that sample it (1.6–1.8), which no merge can
    remove. It cut kernel chains 3 % and queue wait 13 % there but moved no frame rate measurably, so it stays off.
- **AFBC** (on by default; `MM_AFBC=0` in `/var/local/mtl2-env` turns it off): a private, one-level 2D render target
  without ShaderWrite or PixelFormatView usage, of a format Mesa's `pan_afbc_supports_format` takes, is made AFBC 16x16 sparse
  (YTR for RGB). Never AFBC: more than one level (mipmaps are made on the CPU), held (XR) and YCbCr formats, IOSurface and
  buffer textures. CPU blits cannot read AFBC: a blit with one the GPU has not used yet demotes it to linear in place (its
  memory is sized for both layouts); one the GPU has used is refused by name. The counters (made, demoted, refused) are
  `mm_objects_afbc_stats`; tests in `tests/test_afbc.c`.
- **Load actions.** Clear writes the render target's clear words (`clear.color_0..3`). DontCare does nothing. Load preloads: v6 frame
  shader DCDs as panfrost's `jm_preload_fb` emits them (a preload shader per format, compiled once per device).
- **Store actions.** Store turns the render target's writeback on. DontCare and memoryless turn it off, so the target lives only in the tile buffer.
  CoreAnimation's colour 1 (RGBA16F) and colour 2 (R32F) are memoryless: no backing store is allocated. Colour 2 is bound and never
  written (GPU-PASSES §1), so the driver drops it from the tile buffer when no pipeline of the pass writes it. That changes the bytes
  per pixel, but tiles stay 16x16 on v6 (Mesa's cap; M).
- **Framebuffer fetch** (`*_IsrcM1`, `TbdsA3Xhf_Isup_Isrc`) reads the tile buffer with Bifrost's tile loads. Pixel kill becomes late
  and forward pixel kill goes off **for those pipelines only**; metal2vulkan marks every pipeline rasterization-order, PanVK follows.
- **Blending** is fixed function in the blend descriptor (CoreAnimation: premultiplied over) with a blend shader only for what the
  fixed-function unit cannot do (as `pan_blend`): a float target such as RGBA16Float, MIN/MAX, a blend colour. The shader is
  `GENX(pan_blend_create_shader)` compiled as PanVK's `get_blend_shader`, one per equation, format and attachment, kept by the
  device; every fragment function reserves FAU words 0-3 for the blend colour, as PanVK's do.
- **MSAA.** CoreAnimation uses one sample. Multisample targets and resolve are M4, using v6's MSAA tile-buffer layout.
- **Formats.** BGRA8 (drawables), RGBA16F, R32F, the extended-range formats (held as RGBA16F, as the frontend's `SWEET_MTL2_DEXR`; XR10
  stays withheld from the device's answers), and YCbCr 4:2:0 two-plane (format 500) as two textures and a conversion in the shader.
- **Liquid Glass passes** (GPU-PASSES §1): several small offscreen passes (downsample, narrow blur, upsample), a mip chain filled per level
  (`variable_blur_downsample`), backdrop copies of the drawable (blits). These need render-to-mip-level, sampling with a mip filter,
  and texture copies: M3/M4.

## 6. Memory, IOSurface and the drawable

What a client costs in wired memory (the bridge's 57 MiB, this driver's 16 MiB tiler heap and the `MM_LAZY_HEAP=1` switch that
makes it at the first render pass) is in METAL-MEMORY.md.

- Buffers and textures are Panfrost BOs through the shim (CREATE_BO, then the kernel maps them into the process at the "mmap offset").
  Mappings are **cacheable**. Starbite found that write-combined mappings make LSE atomics fault on the 9810, and the kernel's cleans at
  submit, from LIQUID-GLASS.md, handle coherence.
- No-copy buffers come from `SBM_IMPORT_HOST` (process pages). The read-only case is copied as the frontend's `frontend-nocopy-readonly.diff` does.
  Those pages stay cacheable, the Mali does not snoop the processors' caches, and StarbiteMali does no cache maintenance on
  them (HakiosMali's request 0x7a has no StarbiteMali twin). So the driver cleans and invalidates them itself (`DC CIVAC` from
  EL0). Without that, the first phone run (N1, 9 December) read its own 0x5a fill back out of the cache over the target the GPU
  had cleared. On iOS 27 the instruction is not trapped: N1e measured 128 KiB in 13 µs, about 10 GB/s (the 0.67 µs a line of
  earlier notes was iOS 16.5's trap), so no kernel request is needed. What M1 did wrong was the amount: every imported buffer at
  every submit and every wait, which for backboardd (a 5.6 MB drawable, a 4.4 MB wallpaper, hundreds of no-copy buffers, about
  15 passes a frame) is hundreds of megabytes a frame. Since M2 each pass records the ranges it uses (`mm_pass_uses`: loaded or
  stored targets, sampled textures, vertex, index and bound buffers, each marked written or not), and the completion thread cleans
  and invalidates only those before the submit and only the written ones after the wait (`ops->sync`, clipped to each import).
  A full-screen drawable costs about 0.5 ms each way. Until N10.2 a pass of more than 128 ranges fell back to every import,
  whole: N10.1's backboardd took SIGSEGV in `DC CIVAC` over a 1.13 MiB import whose owner had unmapped it. The list grows now
  (overlapping or touching ranges merged), every walk covers only what `vm_region` says is mapped readable (the rest is counted
  in `host_sync_unmapped` and named in the log), and an import of a length past the caller's mapping is refused.
- **IOSurface-backed textures (the drawable and every layer image)** use `SBM_SURFACE`: a BO over the surface's own pages. The render target
  writes straight into it, so there is no copy. CoreAnimation's compression is already off on this root, so surfaces are linear.
  The driver reads the plane layout (bytes per row, offset) from the surface and writes them into the render target or texture descriptor.
- **Present** stays the kernel's: CoreAnimation's SwapEnd names the IOSurface, and SweetFramebuffer's GPU present scales it to the panel
  after the frame's chains are done (PRESENT.md). Nothing in the present path changes.
- Per-command-buffer descriptor memory comes from a pool of CPU-mapped BOs reused after completion. Per-device memory is one tiler heap
  sized for the drawable (the 16 MiB of the present blob works for 1440x2960), one TLS/scratch BO, and the
  null texture. There are no per-pass TLS buffers (Starbite's 2.6 MiB-per-pass problem).

## 7. Threading, synchronisation, and living beside the Vulkan path

- **Encoding** is per command buffer and needs no device lock. Pipelines and samplers are immutable once made. Resource lifetimes are
  reference-counted and held by every command buffer that names them until it completes.
- **Making objects** happens on any thread: N7.1's journal has backboardd making pipelines on two threads at once (a 75 ms compile on
  one while the other made seven). The device's state and code pools are locked, and so are its tables of blend and colour-load
  shaders. Each grows as needed: the pools had 64 buffers of 64 KB, so pipeline creation failed after about 180 pipelines; the
  colour-load table held 8 kinds; and the backend's buffer list held 1024 live buffers. Shader code is kept once per binary
  (`mm_code_upload`), so a device's code grows with its distinct binaries, not its pipelines (`tests/test_n9.c`).
- **Commit** submits the command buffer's batches in order. Each batch is a vertex/tiler chain, then a fragment chain that depends on it
  (requirement bit 0). `SBM_ASYNC` returns at once. `MTLCommandBuffer` scheduled = submitted; completed = the last chain's sequence
  number reached. One completion thread per queue waits on `SBM_WAIT_SEQ` and calls handlers in commit order (hakios-metal's
  `CommandQueue` rules). `MTLEvent` and `MTLSharedEvent` waits are the same per-chain wait. `MTLFence` inside a queue costs nothing,
  because the kernel runs chains in order.
- **The queue's threads, and handlers on them** (#525's pipelined queue; N12.1 fixed the P1 hang it brought):
  - Each queue has a submit thread and a completion thread. The submit thread hands command buffers to the GPU in commit order,
    runs blits, event waits and XR writes in place ("synced" command buffers, after every earlier one has retired) and runs the
    scheduled handlers. The completion thread waits for each command buffer's last chain, retires it, then runs its completed
    handlers, all in commit order. At most 8 command buffers are between commit and retirement.
  - **Release never waits on the queue's own threads.** P1 (N12, the phone): Core Animation's completed handler dropped the last
    reference to its command buffer, on the completion thread, and the release waited for that command buffer's handlers to end,
    that is for the same thread. The render thread then waited for "scheduled" forever. Now a release from one of the queue's
    threads, of a command buffer that has not finished, only marks it; the completion thread destroys it once its completed handlers
    have returned. A release on any other thread still waits (watched, below) for the command buffer to finish, so nothing the GPU
    may still read is freed. Native dispatch's release wrapper asks for its wait without waiting there too.
  - **Waits from handlers.** `waitUntilCompleted` and `waitUntilScheduled` in a handler, on its own queue, wait only for what the
    other thread can bring about while it is not itself waiting on this one. What only the calling thread would bring about (on the
    completion thread, any completion; on the submit thread, a later command buffer's scheduling, or the completion of this or a
    later one) is not waited for: the call returns at once, sets the error ("... a completed handler waited for command buffer N of
    its own queue to be completed, which only this thread completes: not waited") and logs it once. The frontend
    (`patches/frontend-native-handler-waits.diff`) then does not wait for that command buffer's handlers either, nor for its own
    handler group when it is the command buffer whose handlers are running. A handler may commit new command buffers, present, and
    release any command buffer, its own included.
  - **A queue or device released from a handler** (or with command buffers in flight) is freed by its last thread, which then
    leaves (detached); a device lives until its last queue is gone.
  - **The watchdog.** A wait off the queue's threads (wait for scheduled, wait for completed, release of a running command buffer)
    that sees its queue make no progress for `MM_WATCHDOG_S` seconds (default 5; an `mtl2-env` line, `0` turns it off) logs once,
    through the log hook, what the queue's threads are doing, then refuses (the marker is written first) and exits with status 70,
    as a failed command buffer does, so the next launch is metal2vulkan's. Progress is any step of either thread, so long GPU work
    that completes command buffers does not trip it; one GPU job longer than 5 s does. The lines look like:

    ```
    mali-metal: watchdog: a wait for command buffer 812 to be completed (status 3, scheduled 1, handlers started 0) has seen its queue make no progress for 5.0 s (MM_WATCHDOG_S=5.0): the queue's threads
    mali-metal: watchdog:   submit thread: waiting for the GPU, command buffer 813, for 5.0 s
    mali-metal: watchdog:   completion thread: running completed handlers, command buffer 811, for 5.0 s
    mali-metal: watchdog: the process exits (status 70) so that it is started again (the frontend counts the hang as a strike: on mali-metal again, unless it is the third in a row in one boot)
    ```

    With `MTL2_NATIVE_FAILED_EXIT=0` it logs "... stays and waits on" instead and keeps waiting.
  - `tests/test_queue.c` runs each case in a child with an alarm, the fix and its mutation twin (`mm_queue_mutation`: release that
    waits, handler waits that block, queue release that joins, retirement after the handlers), so a reverted fix fails by timeout
    instead of hanging the suite: the last reference dropped in a completed handler (the phone's case) and in a scheduled one, a
    handler that commits, handlers that wait on other command buffers, two producer threads with many in flight, a queue released
    from a handler, and the watchdog (fires on a stuck queue, quiet over slow work that progresses, stays with
    `MTL2_NATIVE_FAILED_EXIT=0`). `make tsan` runs the whole test program under ThreadSanitizer (a step of
    `tools/mali-metal-test.sh`).
- **The switch** (on for backboardd in the root build since 10 December, §0):
  - `/var/local/mtl2-native` lists the processes that get the native back end. It uses the syntax of `mtl2-clients` (`tools/ios27/metal2/mtl2_clients.h`: names or
    shell patterns, `*`, `-pattern`, `#` comments; one parser for both files).
    No file means no process. The root build writes `backboardd` (`steps.d/82-mtl2-native.sh`; `MTL2_NATIVE=0` writes none).
  - The frontend's `nmd_device_open` (`NativeMetalDispatch.c`, generated by `tools/ios27/metal/gen-native-dispatch.py` from
    `NativeMetalObjects.h`, so the two cannot drift) reads it once, at device open. It fills the frontend's dispatch table with
    `libmali_metal.dylib`'s `mmd_*` (dlopened beside the plug-in, `RTLD_LOCAL`, looked up by name in its `mmd_abi[]`) or with the
    bridge's `nmb_*`. `patches/frontend-native-dispatch.diff` (in mk-bundle27.sh's list) adds one `#include`, which turns the
    frontend's `nmb_` call sites into calls through that table, and calls `nmd_device_open` in place of `nmb_device_open`.
    metal2vulkan is only called through its C ABI; none of its code is in `mali-metal/`.
- **Fallback** is per process, at device open. It cannot be per object: a texture of one back end cannot be drawn by the other.
  - A process gets the native back end only when it is listed and its pipelines are covered. From M2 on, coverage is a manifest written
    by the host sweep for the shipped QuartzCore library.
  - If the native device still meets something it does not implement, the call fails with "mali-metal: not supported: ...". The
    driver hands that refusal to the hook the frontend installed (`mm_set_refusal_hook`). The frontend logs it once and writes
    `/var/local/mtl2-native-refused/<process>` with the reason. The process stays on mali-metal (no switch in the middle of a frame;
    the refused call returns its failure value). The next launch of that process sees the marker and uses the bridge. A refused device
    open goes to the bridge at once and writes the marker too. A command buffer that fails on the GPU (status 5, seen when the
    frontend releases it) is treated the same way.
  - **A crash leaves the marker too.** It is written ("armed") before mali-metal is loaded, saying this launch has not ended
    cleanly, and is kept up to date with the number of command buffers that completed (at 1, 10, 100, ...). A clean exit
    (`exit()` or a return from `main`) with no refusal and no failed command buffer removes it, and so does the proof: 600
    command buffers completed and 15 s since the device opened (`MTL2_NATIVE_PROVEN_CBS=`, `MTL2_NATIVE_PROVEN_S=`), after
    which the launch is not armed again (`/var/local/mtl2-native-proven` sets other thresholds for the processes it names,
    §0). Before the proof a crash, a kill or a hang the watchdog ends is a strike, and three in a row in one boot
    mark (`MTL2_NATIVE_STRIKES=`); a reboot or a kernel panic never marks (the armed file names its boot); a refusal or a
    failed command buffer marks at once, before the proof or after it. The watchdog's hang is a strike after the proof
    too (the launch is armed again and ends unmarked): on phone 1 (20 Dec, iOS 27.3) it fired in a backboardd that had
    run for 23 minutes, with eight cores busy and 25 MiB free, was marked as a refusal, and the compositor was
    metal2vulkan's from then on, across reboots. When the
    marker cannot be written, the process does not try mali-metal at all. So a missing feature costs one restart of one
    process and a crash at start three, never a boot loop. backboardd never exits cleanly: without the proof (before 10 December) every
    reboot sent its next launch to the bridge.
  - The armed marker is a file of each launch, `mtl2-native-refused/<process>@<pid>`, with the launch's start time as the
    kernel has it. A launch finds the armed files of its name: one whose pid runs with that start time is a launch running
    beside it and is left alone; any other (the pid gone, or given again after a reboot) is a launch that did not end
    cleanly and becomes the marker `<process>` (its line kept), so this launch is the bridge's. Several launches of one name
    run at once (MercuryPosterExtension draws each gallery poster in a process of its own): until 13 December the armed
    marker was `<process>` itself, and on N6 the second and third of three such launches took the first's armed line for an
    unclean end and used the bridge. No lock is held on the file: a first version held it under `flock(2)`, and N7a's
    runningboardd ended Preferences and Notes when suspended (0xdead10cc, a suspended app holding a file lock). Each write
    is a new file renamed over the last. A refusal writes `<process>` and removes the armed file.
  - An app in the background is not armed: UIKit's did-enter-background notification removes the armed file and
    will-enter-foreground writes it again (until a clean exit or the proof). runningboardd kills suspended apps for memory
    or from the app switcher; on N7 Settings and Notes, killed that way before their first command buffer completed, left
    armed files that would have sent their next launch to the bridge. A refusal or a failed command buffer in the
    background still marks.
  - `tools/ios27/metal/native-dispatch-test.sh` (a step of check.yml) runs these cases against stand-in libraries: a refusal, a
    refused device, a failed command buffer, a crash, a SIGKILL, a clean exit, an unwritable marker, the proof, a kill in the
    background.
  - Every call the native back end does not implement returns the bridge's failure value with that reason, as M0's skeleton does.

## 8. What the M0 code is (this pull request)

`mali-metal/`. Details are in its README.

- `src/encoder.c`: render pass → Bifrost v6 job chains and framebuffer descriptor, for a clear and for draws with one texture
  (VERTEX + TILER jobs, attribute and varying records, push uniforms for the viewport transform, sampler, texture over a linear
  surface, blend state, viewport, tiler context and heap, FRAGMENT job). It is written against Mesa's genxml packers and the
  framebuffer emitter PanVK's JM path uses (`pan_emit_fb_desc`), so the descriptors are the ones PanVK already sends the G72.
- `src/fake_gpu.c`: a GPU address space on the host, laid out by the kernel driver's own allocator
  (`drivers/gpu/mali/hakios.mali_va.h`); submissions are recorded, not run.
- `src/objects.c`: the bridge's `nmb_*` ABI as `mmd_*`, with what M1 needs: device, buffers (also over caller memory, the IOSurface
  path), textures (also over a buffer), uploads and read-backs, samplers, the built-in library, render pipelines, queues, command
  buffers with a completion thread, render encoders, vertex buffers, fragment textures and samplers, viewport, scissor,
  non-indexed draws: 48 of the ABI's 139 calls.
- `tools/gen-stubs.py`: from `NativeMetalObjects.h`, at build time, the `mmd_*` declarations (so a definition whose type differs
  from its `nmb_*` does not compile), a stub for each of the other 91 calls that refuses with `mali-metal: not supported: <name>`,
  and the ABI table. A call added to the bridge becomes a refusal by itself.
- `src/shaders.c`: the M0 vertex and fragment shaders built with `nir_builder` and compiled for the G72 by Mesa's compiler. These are
  stand-ins until M0.5's AIR front end.
- `tools/mesa-host.sh`: Mesa as an external dependency, the PanVK pin exactly (version, sha256 and patch list read from
  `tools/ios27/metal/mk-panvk27.sh`), built for the host with only the libraries linked here.
- Tests: every chain walked by Mesa's pandecode for the G72's GPU_ID with no complaint; every pointer inside a buffer the fake GPU
  gave; the descriptors unpacked and compared with what was asked; the chain's links and dependencies; five mutation twins that
  must fail; a frame through the `mmd_*` ABI end to end, with the refusals the fallback relies on; and the `mmd_*` types checked
  against `NativeMetalObjects.h`. `tools/mali-metal-test.sh` is a step of `check.yml`; its Mesa half skips with a message when the
  pin cannot be fetched.

### 8.1 Since M0 (M1 and the first M2 slice)

- **Shaders through AIR** (`src/air.c`). `nmb_library_new` takes a metallib or bare AIR. A function is translated by `air_to_nir`
  (`tools/mesa/air`, Mesa 26.2.6). Vertex inputs are put at their Metal attribute index, and fragment inputs at the vertex output of
  the same name. Then `air_lower_panfrost_nir`, Panfrost's pre/post passes, the compact varying layout and the Bifrost compiler, as
  PanVK does. Device buffers (a vertex or fragment function's `device` pointers) are global memory at addresses in a driver
  table, one uniform buffer past the function's own, filled per draw, as a kernel's. What the encoder cannot bind yet is refused
  before the compiler sees it: images, device buffers chosen at run time, v6 texture size queries.
- **The shader cache**: `<cache>/mali-metal/<blake3>.bin`. The key covers the bitcode, the entry, the stage, the GPU, the struct
  sizes and (for a fragment function) the vertex function's layout. Each file is written to a temporary name and renamed into
  place, and checked against its own blake3 sum on every load: a damaged entry is a miss and is rewritten.
- **The switch and the refusal path** (§7), on for backboardd since 10 December (§0). `mk-bundle27.sh` puts `libmali_metal.dylib`
  in the bundle (`NATIVE_METAL=0` leaves it out). It exports only `mmd_abi`, `mmd_abi_count` and `mm_set_refusal_hook`.
- **M2, first slice:**
  - Constant buffers: each stage's uniform buffer table, by Metal buffer index. `setBytes` and buffers at an offset that is not a
    multiple of 16 are copied into the pass.
  - Indexed draws: the range of the indices is read on the CPU, as PanVK's CPU-direct path does. Strips restart at the
    all-ones index.
  - Cull mode and winding, through `mali-metal/tables` (#476).
  - The vertex job shades exactly the draw's vertex range.
- `mmtest --m2` checks all of this on the phone against the same reference picture as the plain triangle (phone sheet N1b).

### 8.2 The ABI: implemented or refused, and what backboardd calls per frame

137 of the 139 `nmb_*` calls are implemented; the other 2 refuse with `mali-metal: not supported: <name>` (gen-stubs): the test fixtures `fixture_air` and `function_constant_air`. What is implemented may still refuse a case by name (depth/stencil attachments, MSAA, YCbCr planes, kernel texture writes, SIMD-group functions). "Per frame" is what backboardd's heavy frame needs (from [GPU-PASSES.md](GPU-PASSES.md) §1's 15 encoders and the
frontend's methods). It is inferred, not counted: the pass log does not count calls.

| Calls | mali-metal | backboardd per frame |
|---|---|---|
| `command_buffer_new` `_commit` `_on_completed` `_release` `_status` `_error` `_wait` | implemented | yes, once a frame (`wait`: no) |
| `render_encoder_new`, `encoder_end`, `encoder_discard` | implemented. Colours 0..3, each loaded (Load), cleared or not, stored or not; memoryless colours live in the tile buffer only; a target can be one level of a mipmapped texture; no depth/stencil, one sample; a target whose memory is a format v6 does not render (RGB9E5, RGBX8Snorm: sampled here) refuses by name | yes, 15 a frame, all 15 encoded by the replay (below) |
| `render_set_pipeline`, `render_set_viewport`, `render_set_scissor` | implemented; an empty scissor skips the draws inside it (#492) | yes, every draw |
| `encoder_set_buffer` `_buffer_offset` `_bytes` | implemented: vertex and fragment 0..30. Constant buffers as UBOs; vertex buffers by the pipeline's layouts; `setVertexBytes` copied into the pass at the draw | yes, every draw |
| `encoder_set_texture`, `encoder_set_sampler` | implemented: fragment 0..15 (vertex textures refuse). Samplers through `mali-metal/tables`' `mmt_sampler_translate`: mip filters, LOD clamps, every address mode and border, compare functions, pixel coordinates; anisotropy is isotropic on this r0p1 G72, `lodAverage` not honoured (#492) | yes |
| `render_draw`, `render_draw_indexed` | implemented, instanced too: on v6's vertex/tiler path the vertices are padded per instance (`pan_padded_vertex_count`), per-vertex buffers repeat with that period (1D_MODULUS), the base instance reaches `[[instance_id]]` through FAU word 7; 0 instances draw nothing (CA's `*_blit_vert_lph` path blits read `[[instance_id]]`; 15 such pipelines in N7.1's journals). Indexed: shared or managed index buffers (read on the CPU) | yes, 100-130 a heavy frame |
| `render_set_raster` | implemented. Lines fill refuses | likely (CA sets cull none) |
| `render_set_blend_color` | implemented: each draw puts it in its fragment function's FAU words 0-3, where a blend shader reads it (v6 has no blend constant in fixed function) | rarely |
| `render_pipeline_new` | implemented: colours 0..3, framebuffer fetch (`[[color(n)]]`), AIR or built-in functions; blending by `mali-metal/tables` in the fixed-function unit (any write mask), and in a blend shader where v6 cannot (MIN/MAX, a blend colour, RGBA16Float and the other targets the tile buffer cannot blend; PanVK's `emit_blend_desc` record, word for word). Every Metal vertex format Bifrost fetches (QuartzCore's colours are Half4). `[[vertex_id]]` and `[[instance_id]]` (v6's raw vertex offset and base instance in FAU words 3 and 7, as PanVK's sysvals); `[[center_no_perspective]]` (the vertex function compiled against its fragment function's no-perspective inputs, as PanVK inlines the sysval). Device buffers in a vertex or fragment function through the driver table (QuartzCore's `fixed_vert_lph_spc`); one chosen at run time refuses by name. A colour format 550-555 is the RGBA16Float its texture is held in (N8.2 refused 550); by the same standard (a pipeline the bridge makes, mali-metal makes) a two-plane YCbCr colour format (500-620) renders as RGBA16Float, the bfloat ones (26, 66, 116) as float32 and RGBX8Snorm (302) as RGBA8Snorm, while a YCbCr texture itself stays refused by name, so no pass renders into one; A1BGR5, PVRTC, RGB9E5, depth, the one-plane YCbCr and RGBA16Float_XR (556) colour formats stay refused, as on the bridge. Texture size queries (`get_width`, `get_height`, `get_num_mip_levels`; v6 has no size instruction) read the driver table's entry for the texture, {width, height, depth or layers, levels} at the bound view's first level, as PanVK on v6 (N7.1: `variable_blur_frag_lph`). A function's own `constexpr sampler`s are made with the pipeline and bound past the API's samplers; an unbound sampler slot a function never samples gets a filler, so the sampler count Bifrost reads matches the texture count | setup and when a new layer kind appears. CA's premultiplied over is fixed function |
| `function_new` | implemented | setup |
| `function_new_specialized`, `function_new_with_descriptor`, `render_pipeline_new_with_options` | implemented: values by index or name through `air_to_nir_specialized` (#481), the cache keyed by `air_function_constants_hash`; a missing required constant or a wrong type refuses; options other than compile-to-binary and fail-on-binary-archive-miss refuse. Fail-on-miss (0x4) with archives listed is a lookup in the shader cache only: a pipeline found there is built, one not found is a failure (`a binary archive miss`, not a refusal) and Core Animation's plain retry compiles it; with no archives listed the option is ignored (N7.1: 26 pipelines had been refused for it). A function's constant data (#482) is one more uniform buffer, kept with the binary in the cache | setup, for every CA pipeline |
| `texture_new_iosurface` | implemented for one-plane surfaces (the frontend's import of the surface's pages, the plane's offset and row); a plane of a YCbCr surface refuses | yes: the drawable (e5, e12, e14), a new one as the swap chain turns |
| `texture_new`, `_new_on_buffer`, `_replace`, `_get_bytes`, `_describe`, `_release`; `buffer_*` (new, no-copy, contents, length, GPU address, release) | implemented: 2D, mipmapped (Mesa's linear layout; `replace`/`get_bytes` per level), every uncompressed one-plane colour format of `mali-metal/tables` (compressed and depth/stencil refuse), the private ARGB8 (84, 85) and RGBX (300-325) formats included, which metal2vulkan holds as RGBA with a rotated or x-channel view and v6 has (A8R8G8B8, R8G8B8X8, ...); the extended-range formats 550-555 (the private two-plane `RGB10A8_2P_XR10` and its sRGB twin, which N8.2's backboardd renders XR layers into, and `BGRA10_XR`/`BGR10_XR`) held as RGBA16Float in the driver's own memory and in a heap, as the frontend's `SWEET_MTL2_DEXR` holds 552-555 (metal2vulkan holds all six in formats of its own): `describe` keeps the Metal format, `replace`/`get_bytes` and buffer blits of a held texture refuse by name, texture copies and `generate_mipmaps` are RGBA16Float's; 1D textures (N5: QuartzCore's lookup tables, R16Uint/R16Float/R32Float/RG32Float 1024-4096 wide) as PanVK's 1D images, sampled with a 1D descriptor; a 1D texture as a colour attachment refuses; 3D textures (QuartzCore's colour cubes: `fixed_frag_*_cp*` sample a `texture3d`, 24 of N7.1's backboardd pipelines) in Mesa's linear 3D layout, filled by `replace` or a blit z slice by z slice, an empty `texture3d` slot reading a 1x1x1 3D null texture; a 3D texture as a colour attachment, over a buffer or mipmapped by `generate_mipmaps` refuses | private targets of e0-e13 at setup (e6-e11's level chains), buffers of vertices and constants |
| `texture_new_view` | implemented: 2D views of slice 0, a range of levels, a format of the same size; a held texture (550-555) viewed as RGBA16Float or another held format, and an RGBA16Float texture as a held one (DEXR's views); a view keeps its parent alive | yes: e8-e11 sample a level of the glass chain |
| `texture_set_purgeable_state`, `buffer_set_purgeable_state`, `fence_*`, `encoder_update_fence` `_wait_fence` | implemented. Purgeable: the previous state is returned and the new one recorded (nothing is purged). Fences cost nothing: passes run in order | likely: CoreAnimation's texture pool (not measured) |
| `texture_new_linear`, aliasable states, `heap_*`, `device_heap_*_size_and_align`, `binary_archive_*` | implemented (#495). A heap is a budget: each resource its own allocation counted against the heap's size (aliases' contents are undefined in Metal, so separate memory is valid; more memory than the heap's size suggests); `makeAliasable` gives the bytes back to the count; placement offsets as given. Archives keep no binaries (the shader cache keeps every pipeline's): adding makes the pipeline, serializing writes a note, any file opens as an empty archive, fail-on-miss is a miss (a failure, not a refusal). Linear textures: 2D over a buffer at 64-byte alignment. Compute archive adds refuse with compute | heaps: not seen in the pass log |
| `command_buffer_on_scheduled`, `_wait_scheduled`, `_gpu_time`, `_uses_buffer`, `_uses_texture`, events, shared events (value, set, wait, notify, a command buffer's signal and wait) | implemented. A queue runs its command buffers in commit order (a ticket each), scheduled handlers before completed ones; scheduled comes once the last pass is in the kernel's queue (earlier only before an event wait), because Core Animation's server commits with `commitAndWaitUntilSubmitted` and then names the surface in its swap, and the kernel's present waits for the chains queued at the swap (§6; before #506 it came before the first submit). The cost: that wait covers every pass but the last, since passes still run one at a time; listeners on a thread of their own; `uses_*` answer 0 once complete, else unknown (the frontend waits) | every frame: the frontend's commit registers a scheduled handler each time (before this, every commit refused) |
| `blit_encoder_new`, `blit_copy_buffer` `_fill_buffer` `_copy_texture` `_buffer_to_texture` `_texture_to_buffer` `_generate_mipmaps` | implemented (#493) on the CPU, on the completion thread at the blit's place between the passes: every earlier pass waited for, no later one submitted, so exact on the tiler (a pass's colour is in memory when its fragment job completes); imported memory cleaned and invalidated around it. 2D, slice 0; mipmaps of every filterable colour format with memory: 8-bit normalized ones exactly (sRGB averaged in linear light), the others (BGR5A1, B5G6R5, RGBA16Float, RGB10A2, RG11B10Float, R32Float, RGBA32Float, ...) through Mesa's format unpack and pack as floats; integer, depth/stencil, compressed, planar and memoryless textures refuse by name (N7.1: BGR5A1's mipmaps were the first refusal). Cost: memcpy speed, about a millisecond for a full-screen texture; a GPU copy pass is the next step if the phone shows big ones | blits: mipmaps of e6-e11's levels are drawn, not generated (as far as GPU-PASSES shows) |
| `depth_stencil_new` `_release`, `render_set_depth_stencil` `_stencil_reference` `_depth_bias`; `_line_width` (1 only), `_visibility_mode` (disabled only) | implemented (#493): states through `mali-metal/tables`, recorded on the encoder; they act only with a depth/stencil attachment, and a pass with one still refuses at `render_encoder_new`. Line widths other than 1 and visibility Boolean/Counting refuse by name | CA: not in the pass log |
| `compute_pipeline_new` `_with_options` `_with_descriptor`, its queries, `compute_encoder_new`, `compute_set_pipeline` `_set_threadgroup_memory`, `compute_dispatch`, `binary_archive_add_compute` | implemented (M3): one binary for every threadgroup size, the size, grid and device buffers' addresses in a driver table (a uniform buffer past the function's own); device buffers as global memory; threadgroup memory static plus `[[threadgroup(0)]]`, sized per dispatch; a COMPUTE job a dispatch as PanVK's JM dispatch (INVOCATION, job_task_split, local storage by `pan_emit_tls` with the kernel's core count), each behind a barrier (Metal's serial dispatches). Execution width 4, 256 threads, 32 KiB. Refused by name: texture writes and read-write textures, SIMD-group functions (Bifrost's groups are 4 wide), device buffers chosen at run time, `dispatchThreads` that is not whole threadgroups (non-uniform threadgroups are Apple4+), threadgroup memory index above 0, indirect and linked functions | compute: Settings only; QuartzCore's `compute_apl`, `compute_average_luma`, `compute_sum_luma` and `sum_apl_and_compute_dimming_factor` are the shapes (HDR luma) |
| device queries (`device_name`, `_max_buffer_length`, `_linear_bytes_per_row`, `last_error`, ...); `device_answer_selector` / `_answer` (the frontend's installAnswers at device open), `_vendor_name`, `_family_waivers`, `_max_threads_per_threadgroup`, `_work_stats`, `_shader_cache_stats`, `_work_counts_text`, `last_warning`, `take_message` | implemented (#492): the bridge's selector list answered for this G72 (private counts and flags, public queries, families as over the bridge with the rows not met listed by the waivers); an unknown selector fails without refusing. Before #492 the selector list refused at device open, so every native process was marked before its first frame | setup (device open), the status overlay |

**The replay** (`mali-metal/tests/test_replay.c`): backboardd's heavy frame from the pass log's metadata (GPU-PASSES §1: the 15
encoders' targets, sizes, formats, load and store actions, memoryless colours, draw counts, the samplers and the levels e6-e11
draw into), through the ABI on the fake GPU. All 15 encoders encode, 103 draws, every submission pandecode-clean, no refusal.
What the replay cannot know: the frame's exact shaders (it uses built-in ones of the same interfaces) and any call the pass log
does not record. Those show up on the phone as refusals, by name (phone sheet N4).

**N5 and its pipeline journal** (9 Dec, phone 1). backboardd on mali-metal died 1 s after device open, in a render pipeline's
compile: `nir_lower_scratch_to_var` (Bifrost's postprocess) building a GLSL array type with Mesa's GLSL type cache never taken
(PanVK takes it in `vk_instance`; mali-metal did not). The device holds it now. Replaying the journal (`mm-pipelines` with
QuartzCore's `default.metallib`, read in place) then stopped on three more: the noperspective sysval of any vertex function
with a computed w, `[[vertex_id]]`/`[[instance_id]]` on v6, and a use-after-free of a specialized function's constant data in
the AIR front end (ASan). Each has a shader of that shape and a twin in `tests/test_n5.c` and `tests/test_compute.c`. The
journal's 35 pipelines then: 6 built, 23 refused at a device buffer in a render function (`fixed_vert_lph_spc`,
`VfxXh`/`VfxU10Xh`/`VfxU11Xh`), 6 at blending into RGBA16Float. With device buffers through the driver table and blend shaders
(10 Dec) all 35 build, none refuse, fail or crash; the calls backboardd made before it died (a depth/stencil state, a blit
encoder, seven 1D textures) are each made with no refusal (`tests/test_n5.c`, `test_n5_calls`). The same replay with
`MM_PIPELINES_CACHE` writes the shader cache the phone's first launch would write: 39 entries, keyed by content alone and the
same on the desk's x86 and on the Mac mini. N7.1 installs them in backboardd's `/var/local/m2v-cache/u501/mali-metal/` so that
its first native launch compiles nothing (`_shader_cache_stats`: 70 found, 0 compiled; §9).

## 9. Milestones

Sizes are working days for one engineer or agent who knows this tree. Phone sessions are sessions of the phone owner's time, under the heat
rule (80 °C held 20 s or 86 °C once: stop and cool; phone sheet §0).

| | Work | Done when | Desk | Phone |
|---|---|---|---|---|
| **M0** | skeleton, v6 encoder for clear and one textured draw, host tests with pandecode | `make -C mali-metal test` green on Linux; in check.yml | done here | none |
| **M0.5** | port `tools/mesa/air` to Mesa 26.2.6. Host sweep of iOS 27.2's QuartzCore `default.metallib` (from an attached root, read where it lies, nothing kept) through AIR → NIR → Bifrost | the coverage list: functions compiled / refused, refusals by reason | 3-6 | none |
| **M1** | iOS build against the shim; the frontend's dispatch table and the `mtl2-native` switch; `mmtest`: device, clear read back, one textured triangle into an IOSurface | on the phone: clear exact, triangle's pixels exact against the host reference, no GPU fault | 5-8 | 1-2 sessions (test program only, backboardd untouched) |
| **M2** | backboardd's simplest composite pass: indexed draws, vertex buffers and bytes, scissor, blending, three colour targets incl. memoryless, framebuffer fetch, QuartzCore's pipelines through AIR, drawables over IOSurface, completion handlers, the refusal marker | the home screen draws with backboardd on the native back end, picture equal to the bridge's, no refusal | 10-15 | 3-6 |
| **M3** | the full CoreAnimation pass set: offscreen passes, mipmapped targets, blits (copy, generate mipmaps), DEXR formats, YCbCr, heaps and aliasing, events; then measure against the bridge (the phone sheet's N0 numbers, again) | app switcher, Control Center, Settings, app open/close draw correctly; the comparison numbers | 15-25 | 6-10 |
| **M4** | Liquid Glass blur passes tuned, compute dispatch (Settings' large compute shader), apps' Metal, IDVS, AFBC for private targets, binary archives | open-ended; each item measured | 20-60 | many |

M0.5's state (9 Dec): QuartzCore iOS 27.2.1, 249 functions, 46 of them tile shaders (Apple4+, never reached here). Of the 203
others, 203 translate, 203 validate and 202 compile (39 vertex, 156 fragment, 7 compute; 52,657 Bifrost instructions, mean
261, max 2,477). The one failure is `compute_apl_fast`: Mesa's CLPER_I32 lowering on v6.

M1's state (9 Dec): written and green on the host. That covers:
- the phone backend (`mali-metal/src/drm_gpu.c`);
- the AIR path with its cache;
- the frontend's dispatch, the switch and the refusal path;
- `mmtest` (N1b) and the bundle with `libmali_metal.dylib`, both linked for iOS on the Mac mini.

N1e (9 Dec, phone 1) passed every run: clear, probe, the built-in and the AIR triangle, the cache, `--m2`, texture targets; the
pictures byte-exact, no fault.

M3's state (10 Dec): on the host, compute pipelines and dispatch, 1D textures, every vertex format, the blit encoder and
depth/stencil state (#493), heaps, archives and linear textures (#495), and the four N5 fixes above; 137 of 139 calls. N5
(phone 1) is the first backboardd launch on mali-metal: device open in 35 ms, then the compile crash; the fallback relaunched on
metal2vulkan cleanly. Device buffers in render functions and blend shaders followed (10 Dec): the replay of N5's journal with
QuartzCore's library builds all 35 pipelines. N7 carries this to the phone. The first launch's compile time is the next risk:
35 pipelines are compiled before the first frame. #500 lets the AIR front end fold function constants through scratch, which
takes QuartzCore's specialized fixed_frag from about 1.9 s to about 1 s a pipeline on an x86 host. A cache made at the desk
removes the rest. The driver's cache entries are named and checked by content alone: the G72's gpu_id, the bitcode, the
constant values, the targets and the linked layout, with no path, pointer, time or build id. So `mm-pipelines` with
`MM_PIPELINES_CACHE` over a phone's journal writes the entries that phone's first launch would have written: 39 for N5's 35
pipelines, 168 KiB. Installed as `/var/local/m2v-cache/u501/mali-metal/`, they load in about 9 ms a pipeline instead of being
compiled. test_n5.c's test_cache_portable pins two keys, compares two cold caches byte for byte, loads a copied cache,
refuses a changed byte, and loads two entries made by an x86-64 gcc build (tests/cache_golden.h) without compiling: 811 of 811
on that host and on the Mac mini's arm64 clang build. The replay's keys are the same on both machines, 39 of 39; 35 entries
are the same bytes and 4 are not, because gcc and clang evaluate a call's arguments in another order and NIR built inside
those calls comes out in another order (the same constants and operations, equivalent code). The phone's dylib is built with
the Mac mini's clang, so N7.1 ships the cache made there. What stands between N7.1 and the Home Screen is what the phone
names next.

N7.1 (10 Dec, phone 1) named four things. BGR5A1's mipmaps were refused, and that refusal sent the next launch to metal2vulkan.
26 pipelines were refused for options 0x4 (fail on a binary-archive miss). `variable_blur_frag_lph` was refused twice for
texture size queries, and Core Animation then aborted ("Metal failed to build render pipeline"). The cache could not hit
either: it was made from a QuartzCore library of another iOS 27 build, with the same 249 functions but different bitcode in
every one (the code compiled from them is the same for 65 of 66 entries; the names, which are the bitcode's, all differ). Each
of the four now has a test and a twin in `tests/test_n71.c`. Two more fixes came with them: shaders' own `constexpr sampler`s,
which QuartzCore uses widely and which would have failed every such draw, and `MM_CACHE_VERSION` 8. `mm-pipelines` now also
replays the console's texture lines: the texture is made as the frontend made it (device, heap or memory), and its mipmaps are
generated when it has levels. With the owner's library, N7.1's journal gives 74 of 74 pipelines built, 0 refused, and 45 of 45
texture shapes made, mipmaps for 12; N5's 35 all come from the same cache. N8 ships that 66-entry cache.

Building a pipeline is not drawing with it, so `mm-pipelines` now also draws (`MM_PIPELINES_DRAW=1`): one triangle a built
pipeline, into a target of each colour format, with a buffer, a 2D and a 1D texture and a sampler bound at every index the
functions declare, each draw's job chains through pandecode. On N7.1's journal with the owner's library it found two things
before the phone did. 62 of 74 pipelines could not draw. 21 sample one texture above index 0 (`image_rect_blit_frag`:
texture 3 alone) while Bifrost counts textures up to the highest used, and 41 read the AIR front end's null texture
(`air.get_null_texture_*`, a slot past the function's own) that mali-metal never bound. Every texture slot a draw or dispatch
leaves empty now reads Metal's null texture, a 1x1 texture of zeros made once a device, and every sampler slot without a
sampler reads the filler. Then pandecode refused 28 chains: 181 varying records of format 0, the slots the Vfx vertex
functions number and the compiler then empties. No instruction reads them; they now hold the record of a varying nobody
reads. With both fixed, 74 of 74 draw, 148 of 148 chains decode clean, all from N8's cache (the fixes change no shader).
The tests and their twins are `test_null_textures` and `test_varying_holes` (`tests/test_n71.c`). N8.1 ships them.

N13 (10 Dec, desk) closes six things the N11/N12 logs and reviews raised. Each has host tests with a mutation twin
(`tests/test_n11_xr.c`, `tests/test_drm.c`, `tests/test_replay.c`).
- **Two-plane YCbCr (500-548, `'_RB4'`).** Held in an RGBA16Float shadow converted at pass boundaries (src/ycbcr.h), every
  format and matrix checked against the test's own reference. As the bridge does: a converted texture's `_sRGB` twin
  (500<->520 ... 510<->530) is a view over the same planes; plane 1 of an unpacked surface not halved vertically
  (`'_RB4'`, `'422v'`, `'444f'`) reads its codes as luma, chroma 0, and is not a render target. Render targets: the
  bridge's 500, 502, 503, 505-507, plus 542/545 and Load. A store converts every row, compares it with the mirror and
  writes and cleans only the rows that changed, each plane's own ranges (16 at most, else one bounding range).
- **Recycled memory.** #529 stopped zeroing reused texture memory; it is zeroed again, per level, unless the level's
  first use provably writes all of it (a pass that does not load, stores, and covers the level; a whole-level replace;
  a blit or a CPU read). Replay frame 4: 8 recycled targets, 12 levels overwritten, 0 zeroed.
- **GPU-only IOSurfaces (#527).** The post-wait invalidate was skipped for surfaces only the GPU writes. Another process
  that reads one with its CPU (a screenshot, a snapshot) can then read stale lines from its own earlier reads. A clean
  or invalidate by VA is broadcast to every core, so the writer's invalidate serves every reader. The bridge invalidates
  the first 4 GPU writes in a row and then 1 in 64. mali-metal now invalidates the first 4 a surface has (counted again
  after a CPU replace) and then none: the steady flick frame still pays 0 syncs (replay: frame 1 one call, frame 4 none).
- **Import cache (#531).** It keyed on the mapping's reference count, which another process changes. It now keys on the
  VM object, its offset and protection, merged over a run (`mm_mapping_tag_of`); a changing count keeps the hit.
- **Settings card black at the top (N11).** The top ~40 % was the navigation bar's glass backdrop: a `'b3a8'`
  RGB10A8_2P_XR10 (550) texture over an IOSurface, refused natively in the N11 log, so its pass drew nothing. #530
  (N12) accepts it. The first lock frame's black came from a cold pipeline cache (N10.1: 16-20 archive misses on
  `glass_background_*_lph`; N10.2: none and a whole frame).
- **Formats over IOSurfaces (audit).** All 71 one-plane formats the bridge makes over a surface plane are made here, and each
  that Metal renders to is rendered to and stored. R10Unorm_X6 and RG10Unorm_X12 (576-579) are new: held in the
  extended-range shadow, code / 1023. Known gaps, each refused by name: the bfloat formats (26, 66, 116) as textures, depth
  formats over a surface, GBGR422/BGRG422 (240/241) over `'2vuy'`/`'yuvs'`, compressed formats over a surface, and
  RGBX8Snorm as a render target. No N-session log shows Core Animation using them.

M2's state (9 Dec): everything backboardd's frame needs by the replay above is implemented and in main (#486-#489): IOSurface
textures, function constants, fixed-function blending, colours 0..3 with load and store, memoryless targets and framebuffer
fetch, scheduled handlers and shared events, `setVertexBytes`, mipmapped textures with passes into a level, texture views,
fences and purgeable states, and the per-pass cache maintenance (§6). On the phone next: N3 (`mmtest features`, each of these
against the CPU's answer), then N4 (backboardd on the native back end, with the crash-proof marker of §7).

Phone time starts at M1. M0 and M0.5 are desk-only, and M0.5 is the go/no-go gate: if QuartzCore's library does not compile through
our front end onto Bifrost, M2's size grows by the front end work it names.

### 9.1 Depth and stencil attachments (`MM_DEPTH=1`: off in the library, on in every root step 83 makes)

Until this switch a pass with a depth or stencil attachment, a pipeline with a depth or stencil format and a depth or
stencil texture were all refused. With `MM_DEPTH=1` in the process's environment (`mtl2-env`; the driver logs
`mali-metal: switch: MM_DEPTH=1: depth and stencil attachments (Depth16Unorm, Depth32Float, Stencil8)` once) they work,
for what the hardware and this slice support. It stays off until `mmtest depth` has passed on a phone; unset, every
refusal is word for word what it was.

| Metal | With the switch |
|---|---|
| `Depth16Unorm` (250), `Depth32Float` (252) | depth attachment; 2D, one sample, the driver's memory or memoryless; `replaceRegion`/`getBytes`; sampled by a fragment function (red = depth) |
| `Stencil8` (253) | stencil attachment, the same shapes |
| `Depth32Float_Stencil8` (260) | **refused by name** (one texture as two planes: a later slice). An application that asks Metal for a combined format gets the refusal, not a wrong picture |
| `Depth24Unorm_Stencil8` (255) | refused, as on every iOS GPU (`isDepth24Stencil8PixelFormatSupported` is false) |
| load actions | Clear, DontCare and Load. Load runs a pre-frame shader in the framebuffer's second pre/post slot, as PanVK does: it writes `gl_FragDepth` / the stencil value from the attachment, for the tiles the frame touches |
| store actions | Store and DontCare; a memoryless attachment cannot be loaded or stored |
| depth test, write, compare function | the draw's `MTLDepthStencilState`, in the fragment `RENDERER_STATE` (mali-metal/tables' packing); without a depth attachment the test is Always with no write, as Metal has it |
| stencil test, operations, masks, reference | front and back separately; only with a stencil attachment |
| `setDepthBias:slopeScale:clamp:` | units as given for `Depth32Float`, twice the units for `Depth16Unorm` (Gallium's factor for fixed-point depth; `mmtest depth` measures it: 8 units must be 8 steps of the 16-bit buffer) |
| depth-only pass | no colour attachment: the framebuffer has one render target with no format, as PanVK's |
| pass merging | a pass with depth or stencil is never merged with its neighbour |

Not in this slice, each still refused or absent: a pipeline with no fragment function (shadow maps that give none need
one), `setDepthClipMode:` Clamp (the frontend does not forward it; clipping is always on), multisampled, array or cube
depth, depth/stencil resolve, a depth or stencil texture as a blit's or a kernel's target, and the combined
format above. The Z/S state of each draw is a `RENDERER_STATE` of its own in the pass's buffer (consecutive draws with
the same pipeline and state share one).

The phone test is `MM_DEPTH=1 mmtest depth 128 64` (mali-metal/mmtest/depth.c): four passes whose every pixel, depth
value and stencil value has a CPU answer (rectangles on pixel columns, one depth each), read back with `getBytes` -- a
clear of all three, depth Less with write, a stencil count of depth failures, a stencil Equal draw; then all three
loaded and a Greater / NotEqual draw; a depth-only `Depth16Unorm` pass with a bias; and that depth texture sampled. It
opens its own device, draws nothing to the screen and makes no sound. Without the switch it must print `as it must be
with the switch off` and exit 3.

### 9.2 Four samples a pixel, resolved at the store (`MM_MSAA=1`: off in the library, on in every root step 83 makes; encoder half)

The encoder (`mm_pass_begin`, `mm_pipeline_new`) takes a pass and a pipeline of 4 samples with `MM_MSAA=1` (logged once:
`mali-metal: switch: MM_MSAA=1: 4 samples a pixel, resolved at the store (MultisampleResolve)`). The shape is Metal's
usual one: the multisampled attachment lives in the tile buffer only (a memoryless image, cleared or not, never loaded
or stored), and `MTLStoreActionMultisampleResolve` writes each pixel's average into the one-sample resolve image. The
hardware does the average in the tile writeback (`MALI_MSAA_AVERAGE`, Mesa's `PAN_FB_MSAA_COPY_AVERAGE`, what Panfrost
uses for multisampled render to texture), so there is no resolve pass and no multisampled memory. The framebuffer and
the tiler take the rotated 4x grid, a draw's `RENDERER_STATE` has multisampling on and the function runs once a pixel.
A depth or stencil attachment of such a pass is the tile buffer's too (`MM_DEPTH=1`).

The write-back averages only the formats Mesa's `pan_format_supports_msaa_average` names: the blendable ones, and on
v6 not the 16-bit floats. A float or normalized format outside that set (R16Float, R32Float, RGBA16Float, ...) is
averaged by a post-frame shader instead, as PanVK resolves it (`pan_fb_resolve`, `pan_fb_resolve_shader_key_fill`;
`src/frame.c`, the framebuffer descriptor's third frame-shader draw, mode ALWAYS): it reads the tile's four samples,
writes their mean to all four, and the write-back stores sample 0 into the resolve image. The multisampled image still
has no memory. Before 20 December this was a refusal, and one such pass dropped the whole command buffer and marked the
process for metal2vulkan from its next launch (Maps on iOS 27.3, R16Float). The other way a one-sample write-back
could be had, storing sample 0 with no shader, is not a resolve: edges would alias. `mmtest msaa W H` is the phone
test: each resolved pixel of four formats is the mean of its four samples.

Refused by name: sample counts other than 4; a multisampled attachment with memory (so `Store` and
`StoreAndMultisampleResolve`, and `Load`); a resolve into another format or a smaller image; a resolve of an integer
format (it has no average; Metal resolves none); depth or stencil
resolve; a pipeline whose sample count is not the pass's. Not there at all: alpha to coverage, sample masks, per-sample
shading, sampling a multisampled texture.

**Nothing reaches this from Metal yet.** The object layer still refuses a texture or a pipeline of more than one
sample, because the bridge ABI's `NmbPassAttachment` has no resolve texture (the frontend only logs
`resolveTexture`), so a resolve target cannot arrive. The follow-up is that field (frontend and both back ends) or a
call beside the ABI, then `MTLTextureType2DMultisample` textures and `rasterSampleCount` in the object layer, and the
phone test (`mmtest msaa`: a slanted edge, each pixel's coverage on the rotated grid against the CPU's). Until then
the switch changes nothing a process can observe.

### 9.3 Visible functions and kernels that write textures (`MM_VISIBLE=1`: off in the library, on in every root step 83 makes)

What Core Image needs of a Metal driver (notes of 13 December; the frontend half is `KernelLibraries.h`,
docs/ios27/CORE-IMAGE-METAL.md). Measured on a Mac with Core Image's own requests: a source library gives *visible*
functions (`[[visible]]`/`[[stitchable]]`, MTLFunctionTypeVisible); a stitched library gives one function whose type is
**kernel**: one AIR module whose entry point reads the grid position, keeps calls to functions inside the module (they
are not inlined) and ends in a texture write; a compute pipeline is then made of that function. So "a pipeline of a
stitched function" is an ordinary kernel compile, once three things hold, and with `MM_VISIBLE=1` in the process's
environment (`mtl2-env`; the driver logs `mali-metal: switch: MM_VISIBLE=1: ...` once) they do:

| what | before | with the switch |
|---|---|---|
| a library's visible function (`nmb_function_new`) | refused: `stage: air.visible, a library function (not yet)` | a function one holds, type 5; no pipeline is made of one (each refuses by name) |
| a kernel whose entry calls functions of its module that return a `bool`, or a struct holding a texture, a sampler or a pointer | the AIR front end stopped (`a call passing a pointer inside a value`; a 32-bit branch condition) | translated: the callee is specialised on what its pointers are, as it already was for pointer arguments (tools/mesa/air; not behind the switch, nothing that translated before changes) |
| a kernel that writes a texture (`access::write`, `read_write`) | refused: `texture writes and read-write textures` | a Bifrost v6 attribute image, bound by the dispatch |

The attribute image is Gallium panfrost's (`pan_cmdstream.c`, `emit_image_attribs`/`emit_image_bufs`): attribute n is
Metal texture n; buffer record 2n is the level's memory (3D_LINEAR, the texel size as stride), record 2n+1 its
continuation (width, height, row stride); one empty record ends the table; the job's DRAW names both tables. Limits,
each a refusal or a failure by name: a 2D texture of one sample, one level view, a colour format with identity
swizzle, memory of its own (not memoryless), bound by the encoder (the null image is never written). An sRGB texture
(N7a, 13 December: AegirPoster's kernel writes an RGBA8Unorm_sRGB one) is bound as its linear twin with its bit set in
the driver table's word `MM_KT_SRGB`, and the kernel encodes what it writes and decodes what it reads by that bit, with
Mesa's curves (`mm_lower_srgb_images`): no driver offers an sRGB storage image (Vulkan has none), so what v6 does with
the format's sRGB bit in a store is not relied on. Stores and loads only; other image operations refuse. Off, a kernel with a write refuses
as before, also when its binary is in the shader cache from a run with the switch on.

Not covered: `air.visible_function_table` arguments (Core Image's own `ci_ubershader` path, which needs its
dynamic-library metallibs anyway), linked functions, SIMD-group kernels (one statistics kernel), render-stage images.

Host tests: `tests/test_visible.c` (the records word for word with Gallium's, twins `mm_image_mutation` 1, 2 and 3 (an sRGB texture without its linear twin), the sRGB lowering folded to what it stores with twin `mm_srgb_mutation`,
refusals off and on, the ABI path through pandecode) on hand-written fixtures `shaders/mm_stitch_cs.ll` and
`shaders/mm_visible_fn.ll`. The phone test is the Core Image probe (notes/scion/mali-visible-1213.md): the probe's
process in `mtl2-native`, `MM_VISIBLE=1` and `SWEET_MTL2_KERNEL_LIBS=<process>` in `mtl2-env`; pass = `kernelsWithString`
returns kernels and the eleven stock filters equal the CPU renderer's bytes (or differ by 1), as on metal2vulkan.

## 10. What to expect, and what it depends on

- **Home-screen flick (33-37 shown a second in motion today).** The heavy frame is both GPU-bound (25-30 ms) and over one refresh of
  CPU encode (12-25 ms). A native driver that removes 6-9 ms of encode and some vertex/tiler time while leaving the fragment passes as
  they are predicts **about 38-45 fps in motion** (I, ±5). Reaching 60 still needs the fragment passes near 10 ms, which only smaller
  fragment binaries could bring here; that size is N.
- **App open/close (~20 fps).** This has many small passes and pipeline creation, the case where 150-300 us an encoder falls the most.
  The prediction is **+20-50 %** (I, wide).
- **Settings scroll (30-37).** Preferences' own CPU limits it. **Little change** is expected.
- **Depends on:** the M0.5 coverage, and the first phone measurement (the CPU encode against GPU time per heavy frame on the current path,
  split into frontend / runtime / PanVK). If the runtime and PanVK are a small part of the 82 us, the CPU gain shrinks with them.
  That measurement comes before M1 (phone sheet `notes/scion/phone-tests-1209-native-metal.md`).

## 11. Licences

- `mali-metal/` is MIT (Scion's own, as `hakios-metal/`). Where a file follows a Mesa file closely it says which, and Mesa's MIT notice applies.
- Mesa 26.2.6 is fetched and patched at build time (MIT, its notices are kept with any binary). It is never committed.
- While the switch exists, the bundle carries both back ends, so a built bundle still links metal2vulkan statically and COMPLIANCE.md's
  open item on such binaries is unchanged. A bundle built with the native back end only (after M3) would not contain metal2vulkan.
- No Apple file or header is in the tree. Metal's headers come from the SDK at build time, and the host tests do not need them.
