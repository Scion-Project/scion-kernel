# mali-metal

A native Metal driver for the Galaxy S9's Mali-G72 (Bifrost v6, job manager): Metal's render passes and draws
encoded straight into Bifrost job chains and framebuffer descriptors, without metal2vulkan's translation and
PanVK's Vulkan layer in between. The design, the costs it removes and the milestones are in
[docs/ios27/NATIVE-METAL.md](../docs/ios27/NATIVE-METAL.md).

This is **M0**: desk work, host-tested, off everywhere. Nothing in the bundle builds or loads it yet.

| | |
|---|---|
| `include/mali_metal.h` | the driver's C interface: GPU backend ops, the fake GPU, images, samplers, pipelines, the pass encoder |
| `src/encoder.c` | render pass → FBD + tiler context + fragment job; draw → vertex job + tiler job, attribute/varying records, push uniforms (viewport transform), texture and sampler tables |
| `src/shaders.c` | the built-in shaders (nir_builder) compiled by Mesa's Bifrost compiler; M0.5 replaces them with AIR → NIR |
| `src/objects.c` | the Metal objects: the bridge's `nmb_*` ABI as `mmd_*` (device, buffers incl. no-copy, textures incl. over a buffer, samplers, library, pipelines, queues, command buffers with a completion thread, render encoders, draws) |
| `src/fake_gpu.c` | the host tests' GPU: buffers at addresses from the kernel's own allocator (`drivers/gpu/mali/hakios.mali_va.h`), submissions recorded |
| `tools/gen-stubs.py` | generates, from the bridge's header, the `mmd_*` declarations, a refusing stub for every call not implemented, and the ABI table |
| `tools/mesa-host.sh` | fetches and builds the PanVK pin's Mesa (26.2.6 + the pin's patches) for the host: only the libraries linked here |
| `tests/` | the host tests (below) |

## Tests

    tools/mesa-host.sh            # once: Mesa 26.2.6 under out/mesa (about 450 MB; rm -rf out/mesa removes it)
    make test                     # ASan + UBSan
    make abi                      # no Mesa: the object layer against the generated ABI

What they hold:

- a **clear pass** and a **textured draw** (a strip over a 256x128 BGRA8 target, a 64x64 RGBA8 texture, a linear
  sampler) encoded on the fake GPU, and every chain decoded by **Mesa's pandecode** for the G72's GPU_ID with no
  complaint (in a child process, every live buffer mapped);
- **structure**: job indices, the tiler job's dependency on its vertex job, every descriptor pointer inside a live
  buffer, shaders in executable buffers, and the descriptors unpacked and compared with what was asked (framebuffer
  size and bounds, render target base/pitch/clear word, tile size, sample positions, tiler context size, hierarchy
  mask and heap, vertex buffer address/stride/terminator, texture size and surface, first vertex);
- **mutation twins**: five deliberately broken copies (a tiler job without its dependency, attribute buffers outside
  memory, a framebuffer half as wide, a moved render target, a vertex shader pointing at data) must each be caught,
  and pandecode must fail on the one that sends it outside memory;
- **the Metal ABI end to end**: a frame through `mmd_*` as the frontend would make it (a vertex buffer at Metal
  index 30, the target a texture over a no-copy buffer as an IOSurface arrives), completion handlers on another
  thread, the submission decoded; and the refusals the fallback depends on (MTLLoadActionLoad, blending, instancing,
  compute, metallibs, a phone backend), each NULL/false with its reason;
- the generated ABI: every `nmb_*` has an `mmd_*` of the same type (a compile-time check), 48 implemented and the
  rest refusing with `mali-metal: not supported: <name>`.

## Off by default

The switch is per process and does not exist yet in the frontend (M1, see the design doc §7): until a process is
named in `/var/local/mtl2-native`, nothing changes; a refusal sends that process back to metal2vulkan.
