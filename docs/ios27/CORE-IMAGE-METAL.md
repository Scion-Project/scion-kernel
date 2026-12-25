# Core Image's Metal kernels on our Metal device (13 December 2026)

Core Image renders with Metal when the process has a Metal device. On our device (the frontend in `tools/ios27/metal2/`,
`NativeBridgeMetalFrontend.mm`) that path stopped at its first step. This file says what Core Image asks a device for, what is
now answered, how it is switched on, what was measured, and what is not done.

## What Core Image asks for

Observed on the phone with a probe of our own (a command-line tool that logs the requests it makes), in our own words:

1. A library from Metal source: `newLibraryWithSource:options:error:`. Kernels written in the Core Image kernel language
   are turned into Metal source by Core Image itself (about 90 000 characters for a one-line kernel: its prelude and the kernel).
2. For each kernel function, `-returnType` and `-arguments` of the `MTLFunction`: the type of what it returns, and for every
   argument its name, kind (value, struct, pointer, texture, sampler) and data type. A function that answers nothing is
   treated as "not a kernel": `+[CIKernel kernelsWithString:]` gives no kernels, and a later use of the result traps.
3. Its own function libraries from disk, the stitchable ones (`ci_stdlib_stitchable.metallib`, `ci_filters_stitchable.metallib`,
   `ci_raw_stitchable.metallib`); these loaded before this work.
4. For each render, one stitched library: a graph that calls the kernel and Core Image's own helpers (colour management,
   clamping, the fill) joined into one function, e.g. 6 functions for a one-line colour kernel, 10 for CIColorControls.
5. A compute pipeline with that function as its compute function (`newComputePipelineStateWithDescriptor:options:reflection:error:`,
   no linked functions, no reflection asked for), and the dispatch.

## What answers now

| Request | Before | Now (switch on) |
|---|---|---|
| library from source | the base class's own object: functions that say nothing, and that no back end of ours can run | our library (`NBLibrary`) over the AIR, functions `NBFunction` |
| `-returnType`, `-arguments` | nil | read from the AIR by `AirReflect.h`: the values a device of the vendor gives for the same source (checked on a Mac, see the test) |
| stitched library (both selectors, and the two with a completion handler) | refused | our library over the one AIR module the graph becomes |
| compute pipeline from the stitched function | never reached | the frontend's existing compute path, unchanged |

The code is `tools/ios27/metal2/KernelLibraries.h`, installed onto the frontend's classes by one line of
`NativeBridgeMetalFrontend.mm` in the processes the switch names, and `AirReflect.h` (the reader).

### Reflection of pipelines

`newRenderPipelineStateWithDescriptor:options:reflection:error:` and its compute siblings (the asynchronous ones go through
them) hand back what a pipeline's functions bind, when the options ask for it. `AirStages.h` reads a function's buffers,
textures, samplers, threadgroup memory and vertex attributes from the AIR of the library it came from, with the names, indices,
sizes, strides and struct members; `StageReflection.h` makes `MTLRenderPipelineReflection`, `MTLComputePipelineReflection` and
`-[MTLFunction vertexAttributes]` of that. A framework that binds by name (VFX, SceneKit, an app's own material system) gets
nil and binds nothing without it. Read at the first question about a function, once.

- The oracle is a Mac: `tests/stage-reflection-test.sh` compiles `tests/air-stages/sample.metal`, asks the Mac's own Metal
  device and this code, and compares every binding and attribute. The reader's own test runs on any host.
- An argument behind a function constant is listed whatever the constant's value; a device leaves out those that are off. One
  whose index is an expression over constants is not listed.
- A function the reader cannot read gives no reflection for its pipeline (one line `reflection: NAME: why`), never a guess.
- It needs the library's bytes, which `KernelLibraries.h` records, so it is on where the switch below names the process.

### What comes from the system and what is ours

- **From the system's Metal language front end** (the part of the OS that turns Metal source into AIR for every app and every
  device; it knows nothing of a GPU): Metal source to AIR, and a stitching graph to one AIR module. We reach it through the base
  class every Metal device has (`_MTLDevice`), which is what a third-party app's `newLibraryWithSource:` already did on the phone.
- **Ours**: everything after the AIR. The library and function objects, the reflection (our own bit-stream reader for the AIR's
  metadata), and the compile for the GPU (metal2vulkan and PanVK today).
- **Not used, not loaded, not asked for**: any GPU compiler or compiler plug-in of the vendor. The base class's library is kept
  beside ours only so that its functions can be handed back to the front end when a graph names them; the AIR is taken from
  it by having it write itself out as a `.metallib` (to a scratch file that is removed at once).

## Switch

`SWEET_MTL2_KERNEL_LIBS=<processes>` in `/var/local/mtl2-env`. The value is a list in the syntax of `mtl2-clients`
(`tools/ios27/metal2/mtl2_clients.h`: names, shell patterns, `-PATTERN` to exclude, `*` for every process), e.g.

    SWEET_MTL2_KERNEL_LIBS=SBRendererService PosterBoard

**Off by default**: nothing in the root or the boot line sets it, and without it (or in a process it does not name) not one
method is replaced. A process still needs a Metal device in the first place (`mtl2-clients` and an injected group).

The process must be on metal2vulkan, or on mali-metal with `MM_VISIBLE=1` in `mtl2-env` (docs/ios27/NATIVE-METAL.md 9.3:
visible functions held, kernels that write textures; off by default until its phone test). Without that switch mali-metal
refuses a visible function (`nmb_function_new`: "stage: air.visible, a library function"); the function object is then nil and
Core Image stores through a NULL main program (seen once on the phone, on purpose). So in a process that is on mali-metal
without `MM_VISIBLE=1` the frontend does not install this and says so (`kernel-libs: not installed: this process is on
mali-metal ...`); the window server, which is, is not a Core Image client.

## Tests

- `tools/ios27/metal2/tests/air-reflect-test.sh` (anywhere): the reader.
- `tools/ios27/metal2/tests/kernel-libraries-test.sh`. Anywhere: the frontend installs this in one place only, behind the
  switch's list and the mali-metal check, and nothing in the root's steps, the boot lines or the S9 build sets the switch.
  On macOS with a Metal device (elsewhere that part says so and is skipped): installs
  `KernelLibraries.h` on the Mac's own device classes and compares, for the six functions of `air-reflect/sample.metal`, what
  our objects say with what the device said before the install (return type; every argument's kind, index, access, data type;
  struct members with offsets; arrays; pointers; textures); builds a stitched library through both selectors and compares the
  result's reflection; checks the refusals (a function whose source is not known) and the switch's list.

## Measured on a phone

Phone 2 (Galaxy S9, Mali-G72), 13 December, metal2vulkan and PanVK. The code of `KernelLibraries.h` was installed from a probe
of our own onto the frontend's classes in the probe's process (the bundle on that phone predates this file), so this is the
code, not yet the bundle.

The CPU reference comes from a second tool run in a process that has **no** Metal device (not in `mtl2-clients`), which
writes each bitmap to a file; the probe renders the same image with a Metal `CIContext` on our device and compares all bytes.
(A `CIContext` asked for the software renderer in a process that *has* a device is no reference: it made the same stitched
libraries and compute pipelines on our device.)

| Render (RGBA8, sRGB) | Our device against Core Image's CPU renderer |
|---|---|
| CIColorControls, 16x16 | identical (0 of 1024 bytes differ) |
| CISepiaTone, CIColorMatrix, CIExposureAdjust, CIColorInvert, CIAreaAverage, 32x32 | identical (0 of 4096) |
| CIGaussianBlur (radius 2) | largest difference 1 (144 of 4096 bytes) |
| CIAffineTransform (rotation) | 1 (136) |
| CILanczosScaleTransform (0.5) | 1 (186) |
| CIPhotoEffectMono | 1 (15) |
| CIUnsharpMask | 1 (128) |
| a colour kernel and a sampling kernel from `+[CIKernel kernelsWithString:]` | no CPU reference exists (the CPU renderer leaves the buffer untouched for them without a device); the colour kernel's pixel is what the arithmetic gives (27 6 128 128 for 0.5 x sRGB (0.5, 0.25, 1, 1), no colour matching), the sampling kernel gives 64 112 169 255 where the blur gives 62 109 166 |

`kernelsWithString` returns its kernel (`CIColorKernel`; before: none). 38 stitched libraries were made in that run, of 5 to
12 functions each; none was refused. Heat: the phone peaked at 60.2 C.

One run on mali-metal (the probe's process listed in `mtl2-native`): refused as described under "Switch", and the process went
back to metal2vulkan on its next launch by the frontend's own guard.

## Not done

- **On a phone from the bundle itself**: the measurements above ran the same code from a probe. A root whose bundle has it,
  with the switch in `mtl2-env`, has not booted yet.
- **SBRendererService** (the wallpaper's colour analysis; it aborts once per boot in an assertion that it must render with
  Metal): it has no device at all today. It needs to be in an injected group and in `mtl2-clients`, and then this switch. Not
  changed here.
- **mali-metal**: visible functions and kernel texture writes are behind `MM_VISIBLE=1` (NATIVE-METAL.md 9.3), phone test
  pending; linked functions and visible function tables are not there. Until the phone test Core Image's Metal path is
  metal2vulkan only.
- **Core Image's three non-stitchable libraries** (`ci_stdlib.metallib`, `ci_filters.metallib`, `ci_raw.metallib`): the bridge
  refuses their kind (a dynamic library); Core Image logs "Failed to load" and goes on with the stitchable ones. Dynamic
  libraries (`newDynamicLibrary:`) and `preloadedLibraries` on a pipeline are refused as before.
- **Pipeline reflection** is nil as before; the renders above did not need it.
