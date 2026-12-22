<!-- SPDX-License-Identifier: MIT-0 -->
# pvr-metal

Metal on the PowerVR GPU of the Pixel 10 (DXT-48-1536, core 71.2.2448.1212), native: Apple's shaders to the GPU's own
instructions, and the work sent to it by this project's kernel driver (`drivers/gpu/pvr`, `drivers/soc/lga/gpu`). It
follows [mali-metal](../mali-metal), which does the same for the S9.

What there is:

| Part | Where | State |
|---|---|---|
| The GPU's instructions, made and read | `compiler/isa/` | seven kinds: floats, whole numbers, logic and shifts, conversions, reciprocals and sines, loads and stores, waits and branches. Not here yet: textures, a fragment's inputs and outputs, a vertex's outputs |
| A compiler from NIR | - | next. The front end from Apple's AIR to NIR is `tools/mesa/air` |
| Pictures: triangles, textures, targets | - | not started |
| The Metal plug-in | - | not started |

Nothing here has run on a phone.

`sh pvr-metal/tests/pvr-isa-test.sh` tests the instructions on any machine with a C compiler and Python.

How the instructions were found is said in `compiler/isa/pvr_isa.h`: the vendor's compiler was given instructions with
one field changed at a time, and the words were compared. A field that is not understood is called `PVR_X` and a number.
