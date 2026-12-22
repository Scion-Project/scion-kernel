# native-metal

What a native Metal driver does whatever its GPU is: the bridge's `nmb_*` calls
(`tools/ios27/metal2/bridge/NativeMetalObjects.h`) as `mmd_*`, over the GPU's own half. The Galaxy S9's driver
(`mali-metal/`) is built from it; the Pixel 10's (`pvr-metal/`) is to be.

| | |
|---|---|
| `src/objects.c` | the Metal objects: device, buffers, textures and IOSurfaces, samplers, libraries, pipelines, queues and command buffers with their threads, encoders, blits, events |
| `src/ycbcr.h`, `src/conv.h`, `src/conv_body.h` | the arithmetic of formats no GPU here samples itself (extended range, two-plane YCbCr), once for the CPU and once for shaders |
| `tools/gen-stubs.py` | from the bridge's header: the `mmd_*` declarations, a refusing stub for every call not implemented, and the table of all calls |

A driver compiles these files itself, with its own headers in the include path; there is no library of its own here.
The host tests are the drivers' (`mali-metal/tests/`).
