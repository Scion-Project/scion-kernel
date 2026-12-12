# What a Metal client costs in memory (12 December 2026)

`/var/local/mtl2-clients` lists the processes that get a Metal device, and by default it lists backboardd alone, because
"every client wires at least 57 MiB". This page says where that number comes from, what the native driver (`mali-metal/`)
costs instead, and what is being done so that every process can have a device.

M = measured (the source named), I = inferred, N = not known.

## 1. Why GPU memory is expensive here

Three facts of the kernel driver (StarbiteMali, in the xnu fork) decide everything below:

- **Every GPU buffer is wired kernel memory.** A buffer object is an `IOBufferMemoryDescriptor` in the kernel's task. It is
  not in the process's footprint, jetsam does not count it against the process, and the pager cannot take it.
- **A heap buffer is allocated in full.** Mali's "grow on fault" heaps are not implemented (nothing handles GPU page faults),
  so a 32 MiB tiler heap is 32 MiB of wired pages from the moment it is made, used or not.
- **Nothing is purged.** The "may discard" hint is answered "kept"; a buffer is given back only when its owner frees it.

The kernel has a cap on the total (boot-arg `sweetspeed&134217728`, or `sbm_cap_mb=` / `sbm_client_cap_mb=`; off by
default): all clients together 35 % of memory, one client half of that. The S9's kernel sees 2940 MiB, so 1029 MiB and
514 MiB. It prints `STARLTE GPU: <process>[pid] holds N MiB of buffers` at every 32 MiB step, cap or no cap.

## 2. The 57 MiB: it is the bridge's PanVK device

A process on the bridge path (metal2vulkan over Mesa's PanVK) pays this, per Vulkan device (M: Mesa 26.2.6 with our patches,
`src/panfrost/vulkan/`):

| what | size | when | why |
|---|---|---|---|
| tiler heap | 32 MiB | `vkCreateDevice` | upstream asks for 128 MiB and relies on grow-on-fault; our patch makes it 32 because it is wired in full |
| indirect-draw varying buffer | 17.2 MiB (250,000 vertices × 72 bytes) | `vkCreateDevice` | asked for "allocate on fault", which this kernel wires in full |
| shared thread-local storage | 8 MiB | first batch that needs it | one per device rather than one per batch (our patch) |
| **total** | **57.2 MiB** | | before a single texture |

After that come 64 KiB command-pool slabs kept for the device's life (`STARBITE_PANVK_SPARE_KB` bounds them), descriptor
pools, and the textures themselves. PosterBoard on the bridge was measured at +154 MiB of wired memory (STATUS.md).

## 3. The native driver: 16 MiB, all of it one buffer

Measured on the host with the fake GPU (`mm_fake_gpu`, every buffer counted; a scratch program that walks the Metal calls):

| step | wired, cumulative | new buffers |
|---|---|---|
| device open | 16,385 KiB | `mm-tiler-heap` 16,384 KiB, `mm-sample-positions` 1 KiB |
| command queue, libraries, functions | 16,385 KiB | none |
| first render pipeline | +128 KiB | `mm-code` 64 KiB, `mm-state` 64 KiB |
| first render pass | +64 KiB | `mm-pass` 64 KiB |
| textures, buffers | their own size | |

So the fixed cost of a native device is the tiler heap (`MM_TILER_HEAP_BYTES`, 16 MiB; `MM_TILER_HEAP_MB=` in `mtl2-env`
changes it), made eagerly when the device opens. A process that opens a device and never draws (many do: a framework asks
for the default device to read its capabilities) wires 16 MiB for nothing.

**How much of the heap is used.** The GPU writes the heap's new bottom into the tiler's heap descriptor. The driver's dumps
on the phones carry it (`tiler: polygon list ..., heap ..., bottom now ...`); over every dump in the logs kept on the Mac
mini (M, 12 December): 2,160 backboardd passes with a moved bottom, mean 80 KiB, **largest 202 KiB**, none over 256 KiB;
the polygon list's header starts 32 KiB in. A compositor's pass is a few hundred triangles; a game's is not, so this number
is a floor for what an app needs, not a ceiling.

The rest is ordinary: the three images are file-backed and shared between processes (`StarbiteMetal` 21.8 MB,
`libmali_metal.dylib` 10.9 MB of which 2.1 MB is writable data, `libvulkan_panfrost.dylib` 17.4 MB; M, a built bundle on the
mini), and the driver already trims its caches when idle (3 s: keeps 16 MiB of pass buffers and 48 MiB of resource buffers;
deep idle: 16 and 8) and on the system's memory-pressure event. Its `mali-metal: memory:` line, every 10 s, lists the live
buffers by kind.

## 4. The lazy tiler heap (`MM_LAZY_HEAP=1`, off by default)

With `MM_LAZY_HEAP=1` in `/var/local/mtl2-env` the heap and the sample-positions buffer are made at the device's **first
render pass** (`mm_pass_begin`), not at `mm_device_new`. A device that never draws wires nothing; one that only runs
compute passes wires no heap (a compute job has no tiler). Once made, the heap stays for the device's life, exactly as
today; every pass of a device shares it, so two threads beginning their first passes together make one heap
(`heap_lock`).

It says so once per process:

```
mali-metal: switch: MM_LAZY_HEAP=1: the tiler heap (16 MiB) is made at a device's first render pass, not when it opens
mali-metal: tiler heap: 16 MiB made at the first render pass (MM_LAZY_HEAP=1)
```

A failed allocation at the first pass is the same failure as any other at pass begin: no encoder, the frontend's refusal
path. Tests: `mali-metal/tests/test_lazy.c` (device open holds zero bytes; queue, library, pipeline, textures, buffers and a
completed compute pass make no heap; the first render pass makes exactly one; later passes none; four threads at once make
one; closing leaves nothing; two deliberately broken variants are shown to fail).

## 5. The heap given back (`MM_IDLE_HEAP=1`, off by default)

Every pass starts its polygon lists at the heap's base and the kernel runs one chain at a time, so nothing in the heap
outlives the passes that are alive. With `MM_IDLE_HEAP=1` in `mtl2-env` the driver frees the heap, and the next render
pass makes it again:

| when | what goes |
|---|---|
| no commit for the deep-idle time (`MM_IDLE_DEEP_MS`, 60 s) | the heap, after the deep trim of the caches |
| the system's memory-pressure event | both caches (as before) and the heap |
| the process enters the background (`UIApplicationDidEnterBackgroundNotification`, or an extension's `NSExtensionHostDidEnterBackgroundNotification`) | both caches and the heap: a suspended process's GPU memory stays wired, so it leaves with as little as it can |

A render pass that is alive holds the heap (its descriptors name the address): a give-back asked for meanwhile waits for
the last such pass to end, and is called off if another pass begins first (the process is drawing). backboardd and
SpringBoard never enter the background; they give the heap back only after 60 s without a frame (the screen off) or at
memory pressure. Making a heap again costs one 16 MiB wired allocation at the first frame after the wait.

```
mali-metal: switch: MM_IDLE_HEAP=1: the tiler heap is given back when the process has not drawn for the deep-idle time, ...
mali-metal: tiler heap: 16 MiB given back (no commit for 60000 ms, deep; MM_IDLE_HEAP=1); the next render pass makes it again
mali-metal: tiler heap: 16 MiB given back (the process entered the background; MM_IDLE_HEAP=1); the next render pass makes it again
mali-metal: tiler heap: 16 MiB made again (it was given back: MM_IDLE_HEAP=1)
```

It does not need `MM_LAZY_HEAP=1` (a heap made at the open is given back the same way). Tests: `tests/test_lazy.c`.

## 6. How much of the heap is used: the high-water mark

When a render pass that completed is destroyed the driver reads where the GPU left the heap's bottom in the pass's heap
descriptor, and keeps the most of any pass. It says so after its 10 s memory line, once a pass has been read:

```
mali-metal: tiler heap: high-water 202 KiB of 16 MiB (the last pass 33 KiB; 3 passes read; made 1 times, given back 0)
```

A pass that did not complete, a bottom that did not move (a clear runs no tiler) and a bottom outside the heap are not
counted. The descriptor is read through the process's cacheable mapping after the GPU wrote it, so a read can be stale:
the mark is a floor, never too high. `mm_device_heap_stats` has the numbers for a test.

What follows, in separate pull requests: a first heap smaller than 16 MiB, replaced by a larger one **before** a pass
that might need it, once phones running apps have reported their marks (what Bifrost does when a tiler heap overflows on
this kernel is N, so growth cannot wait for a fault); and a root-build option that gives every process a device, native
first, with a deny-list and the kernel's per-client cap as the budget, default unchanged until a phone has run it.

## 7. What N clients cost on a 4 GB phone

The kernel sees 2940 MiB. Wired GPU memory comes off the top for everyone: it is not in any process's footprint, so jetsam
kills other processes to make room for it and never the one holding it. Before a texture:

| clients | bridge (57 MiB) | native (16 MiB) | native, lazy heap, drawing | native, lazy heap, not drawing |
|---|---|---|---|---|
| 1 | 57 MiB | 16 MiB | 16 MiB | 0 |
| 5 | 286 MiB | 80 MiB | 80 MiB | 0 |
| 10 | 572 MiB | 160 MiB | 160 MiB | 0 |
| 20 | 1,144 MiB (over the 1029 MiB cap) | 320 MiB | 320 MiB | 0 |

With the heap given back (section 5) the drawing column counts only the processes drawing at that moment: on a phone,
the compositor, SpringBoard and the app in front.
