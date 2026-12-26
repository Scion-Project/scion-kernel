# native-metal

What a native Metal driver does whatever its GPU is: the bridge's `nmb_*` calls
(`tools/ios27/metal2/bridge/NativeMetalObjects.h`) as `mmd_*`, over the GPU's own half. The Galaxy S9's driver
(`mali-metal/`) is built from it; the Pixel 10's (`pvr-metal/driver/`) is the second.

| | |
|---|---|
| `include/` | the interface between the two halves, what a back end implements: the GPU's memory and submissions (`mm_gpu.h`), device, images and samplers, formats and packed state objects (`mm_state.h`), shaders, pipelines, passes; and what a driver's tests and tools ask of the objects (`mm_objects.h`) |
| `src/objects.h` | what every file below needs: the refusals and the calls between threads |
| `src/device/` | the device: opened and released, what it answers, its cache of memory, giving memory back, the 10 s report |
| `src/memory/` | buffers (the caller's memory too) and heaps |
| `src/texture/` | textures: formats, over a buffer or an IOSurface, views, AFBC, memory zeroed before a first read, uploads and read-backs; samplers |
| `src/held/` | the formats no GPU here samples itself (extended range, two-plane YCbCr), held in a half-float copy; their arithmetic is there once for the CPU and once for shaders (`conv_body.h`) |
| `src/pipeline/` | libraries, functions, render and compute pipelines, binary archives |
| `src/queue/` | queues and command buffers with their submit and completion threads, cache maintenance, events, timing, the watchdog |
| `src/encode/` | render and compute encoders: what is bound, state, draws, passes merged |
| `src/blit/` | copies, fills and mipmaps, by the CPU or as a pass |
| `tools/mm_journal.[ch]` | the front end's journal of pipelines read back, for the host tools that make those pipelines again |
| `tools/gen-stubs.py` | from the bridge's header: the `mmd_*` declarations, a refusing stub for every call not implemented, and the table of all calls |

A back end gives, next to those functions, a header of its own called `mm_driver.h`: its name (every refusal and log line
starts with it), its limits, and its packed blend and depth/stencil states. `mali-metal/` has the example: `include/mm_driver.h`,
`src/states.c`, `src/gpu.c`. No file here names a GPU's registers, descriptors or instructions.

A driver compiles these files itself, with its own headers in the include path; there is no library of its own here.
The host tests are the drivers' (`mali-metal/tests/`).
