<!-- SPDX-License-Identifier: MIT-0 -->
# pvr-metal

Metal on the PowerVR GPU of the Pixel 10 (DXT-48-1536, core 71.2.2448.1212), native: Apple's shaders to the GPU's own
instructions, and the work sent to it by this project's kernel driver (`drivers/gpu/pvr`, `drivers/soc/lga/gpu`). It
follows [mali-metal](../mali-metal), which does the same for the S9.

What there is:

| Part | Where | State |
|---|---|---|
| The GPU's instructions, made and read | `compiler/isa/` | seven kinds: floats, whole numbers, logic and shifts, conversions, reciprocals and sines, loads and stores, waits and branches. Not here yet: textures, a fragment's inputs and outputs, a vertex's outputs |
| Whole instructions for a compiler, and the numbers the core has ready | `compiler/isa/pvr_make.h`, `pvr_constants.h` | the same seven kinds |
| One shader instance of the core, simulated | `compiler/sim/` | the same seven kinds. It stops where a real core would give wrong results without a word: a register nobody wrote, a result that was not waited for, a field nobody understands |
| A compiler from NIR | - | next. The front end from Apple's AIR to NIR is `tools/mesa/air` |
| Pictures: triangles, textures, targets | - | not started |
| The Metal plug-in | - | not started |

Nothing here has run on a phone.

`sh pvr-metal/tests/pvr-isa-test.sh` tests the instructions and `sh pvr-metal/tests/pvr-sim-test.sh` the simulator, on
any machine with a C compiler and Python.

How the instructions were found is said in `compiler/isa/pvr_isa.h`: the vendor's compiler was given instructions with
one field changed at a time, and the words were compared. A field that is not understood is called `PVR_X` and a number.

What the instructions do was found the same way: small shaders with known answers, and the simulator corrected until it
gave those answers for random inputs. Half floats are worked out in full precision, and what the core does with numbers
that are none (NaN) is not known, so neither is tested against a core.
