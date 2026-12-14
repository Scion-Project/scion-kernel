# Frankel boot framebuffer handoff

The pinned XNU 8796 tree already contains the native CPU software display stack:
- `MiniIOMobileFramebuffer` composites IOSurface layers into the boot framebuffer;
- `MiniIOSurface` provides CPU-backed shared surfaces;
- `GenericARMPE` starts both services.

A previous QEMU run without a synthetic GOP framebuffer showed the service
starting with an empty `vinfo` (0x0, depth 0). The loader has a GOP-to-
`boot_args.Video` handoff path; the new test supplies a synthetic GOP and
checks whether that handoff reaches the native framebuffer service.

This patch is deliberately narrow: when the existing service starts and
`vinfo` is still unusable, it reads the `PE_Video` handoff and asks XNU's
existing `PE_initialize_console` path to map it. Invalid or incomplete
handoffs are not mapped.

When the QEMU-only `fb_test=1` boot argument is present, the same service
allocates a small BGRA `MiniIOSurface`, fills a checkerboard, and sends it
through `drawLayer()` under the swap lock with helper threading temporarily
disabled. This exercises the actual CPU IOSurface compositor, not just a
raw framebuffer write. The kernel reads back the red and green pixels from the mapped framebuffer and logs PASS only when both match. The QEMU monitor screenshot must also contain non-black RGB pixels.

No second framebuffer implementation is added. The DPU frame kicker remains
opt-in; QEMU uses the CPU software path only.