# A native Metal driver for the Galaxy S9's Mali-G72 (design, 9 December 2026)

Today iOS 27's Metal reaches the Mali-G72 MP18 (Bifrost v6, GPU_ID 0x6221) through three layers: Starbite's frontend
(`tools/ios27/metal2/NativeBridgeMetalFrontend.mm`, `HotMetal2.mm`), metal2vulkan's runtime behind the bridge's C ABI
(`tools/ios27/metal2/bridge/NativeMetalObjects.h`, the `nmb_*` calls), and Mesa 26.2.6's PanVK over the `starbite-drm` shim
and the kernel's StarbiteMali. This page describes a fourth option: a Metal driver written directly on Mesa's Panfrost
libraries, called `mali-metal/` in this tree. It replaces the second and third layers for the processes it is turned on for.
M0 (below) is in this pull request. Nothing else on this page has been built or run yet.

M = measured (the page and log named), I = inferred, N = not known.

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
  - Consecutive encoders over the same attachments with load and store actions that allow it are merged into one batch, as hakios-metal
    joins passes. A pass with no draws is a FRAGMENT job only (the clear).
- **Load actions.** Clear writes the render target's clear words (`clear.color_0..3`). DontCare does nothing. Load preloads: v6 frame
  shader DCDs as panfrost's `jm_preload_fb` emits them (a preload shader per format, compiled once per device).
- **Store actions.** Store turns the render target's writeback on. DontCare and memoryless turn it off, so the target lives only in the tile buffer.
  CoreAnimation's colour 1 (RGBA16F) and colour 2 (R32F) are memoryless: no backing store is allocated. Colour 2 is bound and never
  written (GPU-PASSES §1), so the driver drops it from the tile buffer when no pipeline of the pass writes it. That changes the bytes
  per pixel, but tiles stay 16x16 on v6 (Mesa's cap; M).
- **Framebuffer fetch** (`*_IsrcM1`, `TbdsA3Xhf_Isup_Isrc`) reads the tile buffer with Bifrost's tile loads. Pixel kill becomes late
  and forward pixel kill goes off **for those pipelines only**; metal2vulkan marks every pipeline rasterization-order, PanVK follows.
- **Blending** is fixed function in the blend descriptor (CoreAnimation: premultiplied over) with a blend shader only for what the
  fixed-function unit cannot do (as `pan_blend`).
- **MSAA.** CoreAnimation uses one sample. Multisample targets and resolve are M4, using v6's MSAA tile-buffer layout.
- **Formats.** BGRA8 (drawables), RGBA16F, R32F, the extended-range formats (held as RGBA16F, as the frontend's `SWEET_MTL2_DEXR`; XR10
  stays withheld from the device's answers), and YCbCr 4:2:0 two-plane (format 500) as two textures and a conversion in the shader.
- **Liquid Glass passes** (GPU-PASSES §1): several small offscreen passes (downsample, narrow blur, upsample), a mip chain filled per level
  (`variable_blur_downsample`), backdrop copies of the drawable (blits). These need render-to-mip-level, sampling with a mip filter,
  and texture copies: M3/M4.

## 6. Memory, IOSurface and the drawable

- Buffers and textures are Panfrost BOs through the shim (CREATE_BO, then the kernel maps them into the process at the "mmap offset").
  Mappings are **cacheable**. Starbite found that write-combined mappings make LSE atomics fault on the 9810, and the kernel's cleans at
  submit, from LIQUID-GLASS.md, handle coherence.
- No-copy buffers come from `SBM_IMPORT_HOST` (process pages). The read-only case is copied as the frontend's `frontend-nocopy-readonly.diff` does.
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
- **Commit** submits the command buffer's batches in order. Each batch is a vertex/tiler chain, then a fragment chain that depends on it
  (requirement bit 0). `SBM_ASYNC` returns at once. `MTLCommandBuffer` scheduled = submitted; completed = the last chain's sequence
  number reached. One completion thread per queue waits on `SBM_WAIT_SEQ` and calls handlers in commit order (hakios-metal's
  `CommandQueue` rules). `MTLEvent` and `MTLSharedEvent` waits are the same per-chain wait. `MTLFence` inside a queue costs nothing,
  because the kernel runs chains in order.
- **The switch**, off by default:
  - `/var/local/mtl2-native` lists the processes that get the native back end. It uses the syntax of `mtl2-clients` (names, `*`, `-name`).
    No file means no process.
  - `HotMetal2.mm` checks it before `nmb_device_open` and fills the frontend's dispatch table with `mmd_*` (native) or `nmb_*` (bridge).
    A one-line `#include` turns the frontend's ~160 `nmb_` call sites into calls through that table (generated from
    `NativeMetalObjects.h`, so the two cannot drift).
- **Fallback** is per process, at device open. It cannot be per object: a texture of one back end cannot be drawn by the other.
  - A process gets the native back end only when it is listed and its pipelines are covered. From M2 on, coverage is a manifest written
    by the host sweep for the shipped QuartzCore library.
  - If the native device still meets something it does not implement, the call fails with "mali-metal: not supported: ..." and the driver
    writes `/var/local/mtl2-native-refused/<process>`. The next launch of that process uses the bridge. A missing feature therefore costs
    one restart of one process, never a boot loop.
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

M1's state: the phone backend (`mali-metal/src/drm_gpu.c`: starbite-drm's CREATE_BO / MMAP_BO / IMPORT_HOST / SUBMIT pairs linked by a
sync object), its host test against a stand-in kernel, `mmtest` and its iOS build (`tools/ios27/metal2/mk-mmtest.sh`, syntax-checked
with the iOS SDK) are written and green on the host; the frontend's dispatch table and the `mtl2-native` switch are what remains of M1.

Phone time starts at M1. M0 and M0.5 are desk-only, and M0.5 is the go/no-go gate: if QuartzCore's library does not compile through
our front end onto Bifrost, M2's size grows by the front end work it names.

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
