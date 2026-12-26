# Absorbing the community S9+ port

Source: [danstronics/ios-s9plus-exynos](https://github.com/danstronics/ios-s9plus-exynos), a Scion-based
port that runs iOS 16.5 on one Galaxy S9+ (SM-G965F, `star2lte`). Its repository was read as data only; nothing from it
was run. This page lists what it has that this tree does not, what was taken, and what was left.

## Licence position

* Its `LICENSE` says two licences apply by directory: the kernel parts (here: the fork `Scion-Project/xnu`, `drivers/`) are
  APSL 2.0 derivatives of Apple's XNU; "everything else that is ours" (loader, `userland/src/`, tools, scripts, docs, device
  layer) is MIT, (c) 2025-2026 the HakiOS authors. `NOTICE` and `SOURCES.md` add: no blanket licence for every component,
  original notices stay with the source, Mesa keeps its per-file licences, Metal/Vulkan work carries MIT and GPL-2.0+/LGPL-3.0+.
* Taken as code: `touch_queue.h` and its test (MIT, ours-layer files), and the Panfrost mapping-cache patch (a patch to
  Mesa 25.0.7, so Mesa's licence applies to the lines it adds). Each carries a header naming the source.
* `core/` is a Scion snapshot with their changes, so most of it is already ours; the APSL parts that differ were not copied,
  only read for facts.
* Not taken: anything in `metal-wip/` (GPL-family metal2vulkan patch; summary only below), and nothing Apple or vendor:
  they ship no SYSTEM image, firmware or MAC. This tree must not gain any either.

## Where their tree stands against ours

Their `core/` is an older Scion revision (`67297be`). On the framebuffer, touch, Mali and Mesa DRM code ours is
**ahead**, so a file diff is mostly noise. Already ours: Bixby as Home (`hakios.exynos_keys.c`), `fb_native` (375-point-wide
canvas on the full panel), swap-wait before the GPU draws into the scanned surface (their "tearing" fix is `fb_swapwait=1`,
which ours turns on with `fb_zc`), slow-frame filtering, `fb_dpp`, `isa_floor`, `mali_gov`, the cpufreq governor, `ufs=2`.

## Candidates

| Topic | Theirs | Status here |
|---|---|---|
| Touch backlog / latency | `touch_coalesce=1`: a slow reader gets the newest pending MOVE; DOWN/UP kept | **Ported** (PR "touch_coalesce"), off by default |
| Mesa mapping cache | `HMC=1` keeps a cached BO's CPU mapping (`panfrost-cache-mapping.patch`) | **Ported** as `tools/mesa/panfrost-mapping-cache.patch`, env-gated; applies to Mesa 25.0.7, untested on a phone |
| Mesa pack pointer | `panfrost-pack-pointer.patch` | Already covered by our `panfrost-cast-and-pack.patch` |
| Mesa advisory/DRM client | `HFT=1` versioned submit trap, `HWC=1` private-BO completion cache (`hakios.drm.c`, `hakios.mali_fast.h`, `hakios-wait-cache.h`) | Left: needs a matching kernel trap in `hakios.mali.cpp` (not in ours) and a phone to show a gain |
| Flicker / tearing | `fb_swapwait`, zero-copy hold, surface-hash skip (`glhash=1\|2`, XXH3 in `eagl.c`) | Swapwait is ours; `glhash` left (userland, changes what is drawn, needs frame timings from a phone) |
| 1188x2442 canvas, status-bar insets | `fbwidth=1188 fbheight=2442 fb_nativeui=2`: MobileGestalt kept at the iPhone X identity, `display_native.c` injects logical geometry, insets and keyboard layout hooks for the curved edges | Left: ours solves the shape with `fb_native` instead; theirs is a private dyld-injected UIKit shim built on the older framebuffer code. Worth a trial on a phone once someone has one; the 1188x2442 numbers and the supported-size list (1368/1440x2960, 1080x2220, 1188x2442) are recorded here |
| Render-thread CPU placement | `fb_cpu=N` binds backboardd's swap thread (`hakios_mali_bind_current_cpu`) | Diagnostic only; left |
| Bixby as Home | `exynos_keys.c` | Already ours |
| Per-phone MAC | Public BOOT template has MAC slot cleared (18-byte `fw/mac.info` at one offset); installer reads `/efs/wifi/.mac.info` in TWRP, checks size, hex format, unicast bit, not all-zero, then writes it into a RAM copy only | Policy matches ours (no MAC in the repo). Design notes kept; no code taken, the offsets are their build's |
| Installer verification keeping TWRP | `installer/update-binary`: star2lte-only, bootloader string, BOOT size, SYSTEM sha256 before any write, RAM backup of BOOT, hash of the built image before write, `dd conv=fsync`, full read-back, RECOVERY hash unchanged, rollback from RAM on failure, writes BOOT only | Pattern worth copying into `scion-installer`; every hash in it is their build's, so it would be rewritten rather than copied |
| Memory / cores | `cpus=6 bootcpu=2`; contiguous bank only; "full RAM and all cores unfinished"; `star2lte-ram.md` records 4 GB high banks `0x880000000`/`0x900000000` and the first bring-up steps | Notes only. `star2lte-ram.md` has addresses worth cross-checking with `docs/devices/star2lte.md` |
| GPU voltage | `mali_uv=750000` and `star2lte-gpu-stock.config`: the S9+ sample's stock ASV top is 750 mV, not the 950 mV the old driver used | Left: our Mali driver sets its own rail (`hakios.mali.c`, B6OUT capped at 0x68) and the figure is **one phone's** ASV table. Candidate for a per-device argument once measured on a second phone |
| Installed command line | `loader_platform=star2lte ... cpus=6 bootcpu=2 mali=9 ufs=2 ufs_native_ro=1 s6sy761=1 exynos_keys=1 fb_dpp=1 tmu=3 max77705=1 usb_gadget=5 wifi_pcie=6 brcmfmac=8 ...` (full line in their `profiles/installed-gles.json`) | A hardware-verified line for one phone. Several of these are not in our catalogue (`mcp`, `mcs`, `fb_cpu`, `fb_nativeui`, `glhash`) so a `configs/star2lte-installed.config` is a follow-up, not guessable here |
| `metal-wip` | AdrenoMetal frontend + metal2vulkan patch, native Vulkan for IOSurface import, unfinished kernel cache-range API; 104 Metal checks and 56 Vulkan-import checks reported in development; per-line cache trap about 163 ms for 12 MiB | Summary only. Not default, not 60 FPS, GPL-family patch: not copied |

## What was not done

No phone was attached and nothing was booted. Items marked left need hardware to judge, a kernel counterpart, or a decision
on a UIKit injection shim.

## iOS 27, 25 December 2026

Source: [danstronics/ios27-s9plus-exynos](https://github.com/danstronics/ios27-s9plus-exynos), the same author's port of this
tree's iOS 27 to the same Galaxy S9+, as it stood on 25 December 2026 (on this repository's 5a71d086). Read as data only;
nothing of it was run. **What was taken is tested by its author on one S9+, not by us**; the host tests are ours. The licence
position is the one above: `drivers/` and the kernel's parts APSL-2.0, the rest MIT, Mesa patches under Mesa's terms.
Commits that carry the author's code carry the author's name.

### Taken

| Topic | What it is | Where |
|---|---|---|
| Texture reference counts | counted atomically: a texture was freed under backboardd when two threads changed the count at once | `native-metal/src/support/refs.h` |
| Metal watchdog | the time a whole process was suspended is no GPU hang | `native-metal/src/queue/wait.c` |
| Storage in turns | a long read lets a waiting thread have the disk every 64 KiB; writes stay whole here (a warm restart may take the disk between two turns) | fork `bsd/dev/herolte_ufs.c` |
| Auto-brightness | the light sensor's properties CoreBrightness reads (from UniXNU's QcomQshSensors), and a steady light given again | fork `SweetHIDSensors.cpp`, `hakios.ssp_light.h` |
| looksmgr | the author's small app for Liquid Glass, transparency and motion; optional, `ENABLE_LOOKSMGR=1`. Its choice of the screen's size shows only on a kernel that reads that size from the disk, as his does | `tools/ios27/looksmgr/` |
| Bluetooth switched off | bluetoothd jumped to address 0 (our serial transport has no close function) and then ended itself because the transport did not power off. Their two places are of 27.2.1; 27.3's were found by the code around them | `tools/ios27/fullroot/steps.d/93-bt-off.sh` |
| The decoder's pictures | the hardware decoder's frames stay in its process, a copy is given out; 20 pictures held, not 6 | `tools/ios27/video/mfc27_frames.h` |
| The outcome of a Wi-Fi join | iOS 27 reads it from the event itself: without it every join counted as failed, and the network was not kept | `drivers/wifi/hakios.apple80211_lqm.h` |
| Functions and pipelines | a refused function is not read again; a render pipeline says what its functions bind | #1119 |
| Scaler | the memory-to-memory scaler's common case about ten times faster, byte for byte the same | #1116 |
| IOSurface release in two steps; double tap to wake; the H.264 encoder; GPU buffers reused | see the pull requests | #1117; #1118; #1120; #1121 |
| The S9+ as a board | its name in the device tree, its panel by ID, `make-boot-image.sh --board`, `flash.sh` | [ios27/INSTALL-S9PLUS.md](ios27/INSTALL-S9PLUS.md) |

### Already here, or here in another form

| Topic | Here |
|---|---|
| SweetSurface's use counts, attachments and extended pixels | fork e7fe8103, `drivers/display/sweetsurf/` |
| Metal functions reused by content; samplers 16 and up; heap reference counts; a pipeline without a fragment function | #971; #969; #956, whose lock covers the heap's lists too; #962 and #963 |
| Submission thread's quality of service | #781 |
| Bluetooth pump that backs off | #961 |
| AIR front end, `tools/mesa/`, `mali-metal/tests/` | theirs is older; ours goes on from it |

### Left, and why

| Topic | Why |
|---|---|
| CPU and GPU undervolting (`uv=`, `gpu_mv`) | writes supply rails, with limits measured on one phone. The facts: that phone's big cores miscompute at -12 %, the little ones hang at -14 % at 1794 MHz, its GPU ran 572 MHz down to 625 mV and failed at 600 |
| Everything that writes the charger, the fuel gauge or the USB-C port chip | stock limits only here |
| Processes stopped or renamed by name (`audiomxd`, `installd` as "apfs", quiet-audio) | a way round a cause that is not known; not a fix |
| "USB Internet" shown as Wi-Fi, a self-made join | shows iOS a network that is not there |
| A second bank of memory above 4 GB | needs the loader and a phone. The fact: the 6 GB S9+ has 0x880000000 to 0x97fffffff too, about 5.3 GB for XNU in all |
| 64 MB less memory on the S9+ (0xD4000000 up) | for a scan-out pool the author's kernel has there; this one's is at 0xD8000000, outside the memory given out on both phones |
| `/arm-io/wlan` in the S9+'s tree | the root's Wi-Fi step lets wifid start without it, as on the S9 |
| A probe image that restarts into recovery | a bring-up tool |
| The author's measuring tools (`pmu`, `tlbtest`, `presents`, `shot`, ...) and one phone's repairs (`star2_*_move`) | not for a shared tree |
| Fault-around (four 4 KB pages entered for one fault in a 16 KB map) | in the core of the VM, for every process, with no measurement and no phone of ours to test it on. Two things to settle first: it enters neighbours before `vm_fault_complete()` has the faulted page, and `vm_fault_enter()` can take an object's shared lock again where unmodified pages are tracked (not in our build); and it needs a boot argument that is off by default |
| Camera and torch sharing a bus lock | needed only with the S9+'s camera driver. Our torch talks to that chip once, before the camera starts, and is two pins after |
| Shaders that need argument buffers (Weather's animated sky): a function that draws nothing, given for them by name (`vfx_`, `particle_`, `custom_mesh_`), and every layer of such a process shown once a second after its first ten frames | iOS is told that a function works which does not, and a layer that does move would be slowed too: it cannot be told apart by any property of the shader. A refusal is answered from memory here (`RefusedFunctions.h`). The cure is argument buffers in the compiler and the bridge |
| The screen's size from a file read as the kernel starts | the kernel would delete MobileGestalt's cache and change the canvas under a booting iOS; ours is on the boot image's line, where a bad size is undone by the image before it |
| Cache patch that switches content protection's check off | nothing here touches content protection |
