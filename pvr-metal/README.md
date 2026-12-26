<!-- SPDX-License-Identifier: MIT-0 -->
# pvr-metal

Metal on the PowerVR GPU of the Pixel 10 (DXT-48-1536, core 71.2.2448.1212), native: Apple's shaders to the GPU's own
instructions, and the work sent to it by this project's kernel driver (`drivers/gpu/pvr`, `drivers/soc/lga/gpu`). It
follows [mali-metal](../mali-metal), which does the same for the S9.

What there is:

| Part | Where | State |
|---|---|---|
| The GPU's instructions, made and read | `compiler/isa/` | fourteen kinds: floats, whole numbers, logic and shifts, conversions, reciprocals and sines, loads and stores, waits and branches, which instances go on, textures, where a texel is, a fragment's inputs, results of vertices and fragments, colours stored or blended, and read back |
| Whole instructions for a compiler, and the numbers the core has ready | `compiler/isa/pvr_make.h`, `pvr_make_graphics.h`, `pvr_constants.h` | all of them |
| A task of the core, simulated: up to 128 instances that run together | `compiler/sim/` | all of them, textures with the filters of a sampler too. It stops where a real core would give wrong results without a word: a register nobody wrote, a result that was not waited for, a branch only some instances would take, a field nobody understands |
| Compute shaders from NIR, Mesa's form for them | `compiler/nir/` | arithmetic of 8 to 64 bits, branches and loops that instances go through differently, buffers, addresses, atomics, threadgroup memory, barriers, arrays of a shader's own, SIMD-group and quad functions with a SIMD-group of 32 as on Apple's GPUs, textures sampled, gathered, compared and read, texture buffers, images written and atomics on them. Not here yet: images to write chosen at run time |
| Vertex and fragment shaders | `compiler/graphics/` | attributes in all of Metal's formats, instances, point sizes, layers, viewports, clip distances; inputs over w or not and beside a pixel's middle, slopes and a texture's own level, SIMD-group functions, fragments given up, depth and sample masks of the shader's own; every format there is to draw to, up to eight targets, read, masked and blended, by the core where it can and in the shader where it cannot; pixels of 2, 4 and 8 samples, shaders that run once for each of them and inputs worked out where a sample is or what is covered. Not here yet: where in its pixel a sample is, and a stencil value of the shader's own, for which nobody knows an instruction of this core |
| A shader while it is compiled | `compiler/ir/` | blocks of the core's instructions on values without registers |
| Registers, waits and words | `compiler/back/` | done for what is above. Values there is no register for go to memory |
| What the GPU is told about images and samplers, and where their texels are | `state/` | every format Metal and this GPU both have, 1D to 3D, cubes, arrays, levels, flat images of 2, 4 and 8 samples a pixel (how much memory, not where each sample is). Not here yet: images compressed without loss |
| From Apple's AIR to NIR | [tools/mesa/air](../tools/mesa/air) | shared with mali-metal |
| Starts of tiles: clearing and loading as small fragment shaders | `compiler/graphics/pvr_start.h` | all formats, one sample a pixel or several |
| Pictures and grids of compute: the lists the GPU reads, state, bindings, the ends of tiles, both jobs | `stream/` | plain, numbered and indirect draws, several samples, discarded and loaded targets, compute with barriers, threadgroup memory and indirect sizes, scratch memory. Refused: several viewports or layers, more than eight words a pixel, visibility tests |
| The Metal driver under the object layer all GPUs share ([native-metal](../native-metal)) | `driver/` | the device, memory, textures, samplers, render pipelines, kernels, passes of both kinds, blits and conversions as passes, waits between jobs, compiled shaders kept on the disk, the phone's kernel under it (`driver/kernel/`), a GPU of the process's own memory for tests. Passes of four samples a pixel, which live in the tiles and leave as their average, are off unless `MM_MSAA=1`. Refused by name: other numbers of samples, textures of several samples read by a shader, alpha to coverage. Not run yet: any of it on a phone; the side to the kernel has only met a kernel of the test's own |
| The questions for the first day with a real chip, answered by the simulated core and by the chip, and compared | `ask/` | 60, all of them answered as they should be by the simulated core but for four it cannot be asked; how to run them on the phone: [docs/pixel10-gpu.md](../docs/pixel10-gpu.md) |

Nothing here has run on a phone.

`NATIVE_DRIVER=pvr tools/ios27/metal/mk-bundle27.sh` makes the Metal bundle of a Pixel 10: Apple's frontend and
`libpvr_metal.dylib` (`tools/ios27/metal2/mk-pvr-metal.sh`: this, native-metal and Mesa's NIR). Without that switch the bundle is
the Galaxy S9's, and there is no other way in. There is no driver to fall back to: a process that is not listed in
`/var/local/mtl2-native`, or whose driver is refused, has no Metal device. The bundle needs neither metal2vulkan nor a Vulkan driver.
A Pixel's root has Apple's own programs, which load arm64e only: `SCION_ARCH=arm64e SCION_PAGE_SIZE=16384` before that call
makes the bundle and the driver in it so, signed in pages of 16 KiB. Without them both are arm64.

`sh pvr-metal/tests/pvr-isa-test.sh` tests the instructions, `sh pvr-metal/tests/pvr-state-test.sh` images and samplers,
`sh pvr-metal/tests/pvr-sim-test.sh` the simulator and `sh pvr-metal/tests/pvr-stream-test.sh` pictures and compute, on any machine with a C compiler and Python.
`sh pvr-metal/tests/pvr-driver-test.sh` looks at the driver, `sh pvr-metal/tests/pvr-nir-test.sh` compiles shaders, Metal functions of all three kinds among them, runs them on the simulator and looks at
what they stored. These two need the build of Mesa that `tools/mali-metal-test.sh` makes.

`python3 pvr-metal/tests/build-tool.py pvr-sweep MESA_OUT TO` makes `TO/pvr-sweep`, which is given Metal libraries and says of each
function in them whether it became a program, how large, how long that took, and why not if not, each in a process of its own;
at the end the reasons are counted. That is how iOS's own libraries are gone through on a Mac. A function is compiled alone, with a
state made up from its own interface, so one that calls functions a pipeline links (Core Image's, SwiftUI's) or is one of them is
judged worse than the pipeline would be. Apple's shaders stay where they are: only counts and names of functions are written down.

`python3 pvr-metal/tests/build-tool.py pvr-compare MESA_OUT TO` makes `TO/pvr-compare`, which holds what this driver draws on a
software core against what Apple's GPU drew. `pvr-metal/tests/compare/on-mac.sh` is the whole way round on a Mac, whose own Metal takes
iOS's libraries: `reference.m` runs every kernel and every fragment function with made-up uniforms, textures and switches and keeps what
went in and what came out, `corners.py` and `switches.py` make the vertex functions and the switches for it, and `pvr-compare` does the
same work over and says same, nearly, different, refused or crashed. A front end's journal of pipelines (`native-metal/tools/mm_journal.h`)
can be drawn too. What the numbers are and which shaders differ for no fault of either side is a matter of reading the shader: noise made of
the last bits of a sine, and inputs that a made-up switch leaves out. `sh pvr-metal/tests/pvr-compare-test.sh` tests the tool.

`python3 pvr-metal/tests/compositor/build.py MESA_OUT TO` makes `TO/pvr-compositor` on a Mac, and
`pvr-metal/tests/compositor/on-mac.sh TO/pvr-compositor PICTURES` runs it: 30 scenes of layers, among them shadows, backdrops, 36 blends,
CoreAnimation's own filters, Liquid Glass, particles, video and bitmaps of every depth, are drawn by the Mac's CoreAnimation twice, once with the Mac's GPU and once with the phone's
front end and this driver over the software core. `look.py` says how far the two pictures are apart and in `ALLOWED` why a few are. The Mac's
GPU has to say that it is of the family ours says it is (`compositor_pose`), or CoreAnimation draws another way. What it does not show: what
a real core does, how long that takes, and iOS's own CoreAnimation, which can ask for what the Mac's does not.

How the instructions were found is said in `compiler/isa/pvr_isa.h`: the vendor's compiler was given instructions with
one field changed at a time, and the words were compared. A field that is not understood is called `PVR_X` and a number.

What the instructions do was found the same way: small shaders with known answers, and the simulator corrected until it
gave those answers for random inputs. Half floats are worked out in full precision, and what the core does with numbers
that are none (NaN) is not known, so neither is tested against a core. The same goes for the simulator's filters: a core
weighs texels with a few bits.

Some things only a real core shows, and FreeSilicon's Vulkan driver is reported to run on this one. Its notes and fixes were
read for facts and compared with what is done here. Three things changed: a wait for arithmetic (`SYNC`) counts as holding back
only the instruction it is on, a fragment's result waits for itself, and a texel is only read by number from a level that is
there. The simulator stops at a shader that gets one of the first two wrong.

The core's own way to blend is a model too: `compiler/sim/pvr_sim_graphics.c` does it by Metal's sentences, with sRGB kept
between 0 and 1. How it rounds nobody has measured.

## What the driver is built on

`driver/` implements native-metal's back end (`mm_device.h`, `mm_image.h`, `mm_state.h`, `mm_pipeline.h`, `mm_pass.h`,
`mm_gpu.h`) and has no other caller. Below it are two interfaces, each a set of headers that both sides include:

- `stream/`: what a pass becomes. It writes into rooms (`pvr_room.h`) the driver gives it, allocates nothing, takes no
  lock, and says when a room is full; then the driver changes the room and calls again.
- `drivers/gpu/pvr/user/hakios.pvr_user.h`: what a program asks the kernel's driver for. Memory comes from one of six
  heaps, each for one use, and a job is a structure `stream/` has filled in. `driver/include/pvr_gpu.h` is that service as
  the driver sees it: `driver/kernel/pvr_kernel.h` over a connection to the kernel (`pvr_service.h`, IOKit's on the phone),
  or `driver/gpu/pvr_fake.h` in tests. A device opened without a name, or as the frontend calls it on
  every phone ("starbite"), is over the first, one called "fake" over the second.

Argument buffers: what a function takes out of one is in a list of its own (`native-metal/include/mm_argbuf.h`), and a draw or a
dispatch follows it on the CPU when it is encoded (`native-metal/src/encode/argument_buffers.c`): the eight bytes at each place are a
buffer's address or the name a texture or a sampler has (`gpuResourceID`), and what they name is bound to a slot of the function's
as if the program had bound it. So hazards, residency and the null objects work as for any other binding. Two things follow
from it: a set the GPU writes, or the program after the draw is encoded, is not seen as it is then, and an array of textures
without a length, or one longer than there are slots, is refused.

A grid of threads that is not whole threadgroups (`dispatchThreads:threadsPerThreadgroup:`) is up to eight dispatches with groups
of one size each (`native-metal/src/encode/pieces.h`), without a barrier between them. The kernel function is told where its part
begins and how big the whole grid is (`PVR_SHARED_GRID`, `..._FIRST_GROUP`, `..._FIRST_INSTANCE`). What `[[threads_per_threadgroup]]`
and the others say in a smaller group was measured on Apple's GPU. The S9's driver refuses such a grid by name.

Memory a pass reads is not written again before the pass is through. The driver counts in turns (`driver/memory/pvr_turns.h`):
what is dropped in one turn can be used again once every pass that was there then has gone. States of textures and
samplers (`pvr_slots.h`) and the blocks pipelines are written into (`pvr_shelf.h`) wait for that.

Vertices come from buffers like any other to the compiler, so a pipeline gives each of the shared layer's vertex buffers
the highest number the vertex function has no buffer for (`slot_at` in `driver/pipeline/pvr_pipeline_object.h`). Buffer 31
is the driver's own.

A pass takes its memory from blocks that go round (`driver/memory/pvr_blocks.h`) and says of a state only what is
different from the draw before; after a few frames no frame asks the kernel for memory. The kernel has two queues,
pictures and compute, and the shared layer one number to wait for: `driver/gpu/pvr_submit.h` puts the last place of both
into it. What a job has to wait for comes from what it and the last jobs read and write (`driver/gpu/pvr_hazards.h`).
Other programs' jobs are not among them: for IOSurfaces, which others draw and the display shows, the kernel is told who
writes one and asked whether somebody else still does (`driver/kernel/pvr_kernel_surfaces.c`).
The shared layer's few shaders without Apple code, for blits and for formats it holds as others, are made in
`driver/compile/pvr_builtin.h`; the test compares each conversion with the one for the CPU, bit for bit, on the simulator.

`PVR_TIME=1 sh pvr-metal/tests/pvr-driver-test.sh` prints what a frame costs the CPU. The program is built with sanitizers
there; without them (-O2), on an Apple M1, a frame of two passes and a dispatch through Metal's own calls takes 0.04 ms with
10 draws a pass, 0.08 ms with 40 and 0.26 ms with 200. A frame at 120 Hz has 8.3 ms.
