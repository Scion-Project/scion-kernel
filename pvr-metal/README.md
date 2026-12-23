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
| Compute shaders from NIR, Mesa's form for them | `compiler/nir/` | arithmetic of 8 to 64 bits, branches and loops that instances go through differently, buffers, addresses, atomics, threadgroup memory, barriers, arrays of a shader's own, SIMD-group and quad functions with a SIMD-group of 32 as on Apple's GPUs, textures sampled, gathered, compared and read, texture buffers, images written and atomics on them. Not here yet: textures chosen at run time |
| Vertex and fragment shaders | `compiler/graphics/` | attributes in all of Metal's formats, instances, point sizes, layers, viewports, clip distances; inputs over w or not and beside a pixel's middle, slopes and a texture's own level, SIMD-group functions, fragments given up, depth and sample masks of the shader's own; every format there is to draw to, up to eight targets, read, masked and blended, by the core where it can and in the shader where it cannot. Not here yet: more than one sample a pixel, and a stencil value of the shader's own, for which nobody knows an instruction of this core |
| A shader while it is compiled | `compiler/ir/` | blocks of the core's instructions on values without registers |
| Registers, waits and words | `compiler/back/` | done for what is above. Values there is no register for go to memory |
| What the GPU is told about images and samplers, and where their texels are | `state/` | every format Metal and this GPU both have, 1D to 3D, cubes, arrays, levels. Not here yet: more than one sample a pixel, and images compressed without loss |
| From Apple's AIR to NIR | [tools/mesa/air](../tools/mesa/air) | shared with mali-metal |
| Starts of tiles: clearing and loading as small fragment shaders | `compiler/graphics/pvr_start.h` | all formats, one sample a pixel |
| Pictures and grids of compute: the lists the GPU reads, state, bindings, the ends of tiles, both jobs | `stream/` | plain, numbered and indirect draws, several samples, discarded and loaded targets, compute with barriers, threadgroup memory and indirect sizes, scratch memory. Refused: several viewports or layers, more than eight words a pixel, visibility tests, starts of tiles with several samples loaded |
| The Metal plug-in | - | not started |

Nothing here has run on a phone.

`sh pvr-metal/tests/pvr-isa-test.sh` tests the instructions, `sh pvr-metal/tests/pvr-state-test.sh` images and samplers,
`sh pvr-metal/tests/pvr-sim-test.sh` the simulator and `sh pvr-metal/tests/pvr-stream-test.sh` pictures and compute, on any machine with a C compiler and Python.
`sh pvr-metal/tests/pvr-nir-test.sh` compiles shaders, Metal functions of all three kinds among them, runs them on the simulator and looks at
what they stored. That one needs the build of Mesa that `tools/mali-metal-test.sh` makes.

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
