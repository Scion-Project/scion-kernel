# Scion Code-Quality & SOLID Architecture Audit (December 2026)

Scope: **`Scion-Project/scion-kernel`** (`main` at `5c394602`, build system, `drivers/`, `socs/`, `userland/`, `mali-metal/`, `tools/`, `configs/`, `ci/`) and **`Scion-Project/xnu`** (`scion/xnu-12377` at `2021d74d`, 476 files modified vs upstream `ac9718fb`), targeting iOS 27 on Samsung Galaxy S9 (`STARLTE`, Exynos 9810).

> **Active / Off-Limits Files (Audit Only in Pass 1)**:
> `mali-metal/**` (open PRs `#533`, `#558`, `#559`, `#561`, `#562`), `xnu:bsd/dev/starlte_gpu.c` (`#87`), and files touched by open PRs (`#446`, `#457`, `#545`, `#556`, `#563` in `scion-kernel`; `#77`, `#79`, `#80`, `#83` in `xnu`) are audited here and left untouched until performance work lands.

---

## 1. Executive Summary & Top Ten Findings

Rapid feature bring-up (~100 PRs across multiple agents in two days) produced working hardware bring-up on `STARLTE`, but left structural debt across both repositories:

1. **Diverged dual-copy drivers and a live physical memory-map conflict (`0xD8000000`)**: Six files live in *both* `scion-kernel` and `xnu` and have diverged silently. Worse, `socs/exynos9810/include/hakios.exynos9810_mem.h:57` defines `EXYNOS9810_MEM_CAMERA_PA` at `0xD8000000ULL`, whereas `xnu:bsd/sys/hakios.exynos9810_mem.h:18-31` puts `DISPLAY_PA`/`DPU_SCAN_PA` at `0xD8000000ULL` and moves `CAMERA_PA` to `0xDE000000ULL` — while `drivers/camera/exynos/hakios.exynos_camera.c:1049` (copied via `profiles/ios-27.copy:7`) still documents `0xD8000000-0xD9FFFFFF`.
2. **`sweetspeed` god-bitmask with 29 packed switches and magic literals**: `xnu:osfmk/arm64/sweet_a64e.c:66-105` defines `SWEET_SPEED_*` macros only for bits `1..16`, leaving bits `32..268435456` (e.g., `sweetspeed=442337279` in `tools/ios27/cmdline/starlte-rc.txt`) as raw integer literals across 12+ files (`sleh.c`, `SweetFramebuffer.cpp`, `StarbiteMali.cpp`, `starlte_touch.c:1148-1151`, `starlte_smp.c:442`, `hakios.s6e3ha8.c:722`).
3. **Broken module boundaries & hidden coupling**: `xnu:bsd/dev/starlte_touch.c` (1,179 lines) owns touchscreen I2C, Exynos ACPM mailbox/PMIC/DVFS/SRAM (`starlte_pmic_read/write`, `starlte_acpm_dvfs_send`), CPU DVFS boot defaults, `starcpu=` reporting, USB console `touch`/`button` handlers, and `sweetswipe=` scripts. `xnu:bsd/dev/herolte_ufs.c` (2,039 lines) owns UFS I/O, persistent log, crash dumps, `sweetwdog`, `sweethalt`, `sweetreboot`, `scionup`, and the 15s heartbeat loop.
4. **~400 ad-hoc `extern`s and copy-pasted IPC structs bypass headers**: Although `xnu:bsd/sys/hakios.xnu.h` exists as the kernel/driver seam, files re-declare `ml_io_map`, `IOSleep`, `kernel_sysctlbyname`, `loader_return`, etc., ad-hoc (plus duplicate `extern`s inside the *same* file in `herolte_ufs.c:53-55,962-964`, `sleh.c:653-654,1365-1366`, and `sweet_early.c:21,151`). `struct starlte_chg_report` is copy-pasted verbatim between `xnu:bsd/dev/starlte_charger.c:202-209` and `xnu:iokit/Kernel/arm/SweetBattery.cpp:24-31`.
5. **Locking bugs, torn shared state, and multi-second busy-spins under locks**: `xnu:bsd/dev/starlte_usbcon.c:51,67` ignores `tap_lock()` returning `false` after 1M spins and enters the critical section unlocked; `xnu:bsd/dev/starlte_charger.c:202-226,490,504-516` tears multi-field `report` writes and mixes atomic/non-atomic access on `k_temp_dc`; `starlte_charger.c:326-335` (`delay(50000)` x 61 = >3s) and `xnu:bsd/dev/starlte_muic.c:62,137` busy-spin while holding `muic_bus_lock`.
6. **Massive cross-file code & runtime patch duplication**: `drivers/camera/exynos/hakios.exynos_camera.c` (4,069 lines) and `hakios.exynos_camera_star2.c` (4,483 lines) share **1,422 / 2,045 (>69%)** identical >25-char lines; 4 drivers in `xnu:bsd/dev/` (`starlte_overlay.c`, `starlte_guard.c`, `starlte_warm.c`, `a5xelte_emmc.c`) roll private IEEE CRC-32 helpers despite `<libkern/crc.h>` (`xnu:bsd/libkern/crc32.c`); and `tools/ios27/metal/mk-bundle27.sh:21` applies **18 `.diff` patches** from `tools/ios27/metal/patches/` at build time onto Scion's *own* `tools/ios27/metal2/` C++/ObjC++ sources.
7. **Oversized multi-job monoliths**: `userland/src/HakiosMetalCA.m` (8,721L), `userland/src/metal_drv_test.m` (7,737L), `drivers/modem/hakios.mpss.c` (6,383L), `userland/src/eagl.c` (4,845L, duplicated by `tools/ios27/ca-gpu/hakios/eagl.c` 4,335L), `drivers/camera/hakios.camera.c` (4,754L), `drivers/wifi/hakios.wifi.c` (4,432L), `userland/src/inject_sb.c` (4,150L), and (off-limits) `mali-metal/src/{objects.c,encoder.c}` (`7,103L`, `4,014L`) and `xnu:bsd/dev/starlte_gpu.c` (3,094L).
8. **Hot-path & default-on diagnostics**: `sweet_sample.c:69-85` (`sweetsample` defaults to `"SpringBoard,backboardd"` every 60s), `starlte_smp.c:187` (`startop=1` default), `starlte_smp.c:447` + `herolte_ufs.c:1728-1748` (`starlte_ufs_heartbeat` 15s loop), `SweetFramebuffer.cpp:2080-2089` (first 400 pointer moves logged in `present()`), and `StarbiteMali.cpp:1261-1291` (`STARLTE GPU CALLS` inside `externalMethod`).
9. **Dead legacy board code linked into `STARLTE`**: `herolte_gpu.c` (1,396L), `herolte_touch.c` (816L), `herolte_battery.c` (216L), and `a5xelte_touch.c` (671L) are still compiled under `optional scion_generic_arm64` in `xnu:bsd/conf/files`, even though `xnu:iokit/bsddev/IOKitBSDInit.cpp:805-964` never selects those board paths on S9. `profiles/ios-27.copy:39` also copies all `FRANKEL` (Pixel 10) UFS/DPU/PCI files into every `ios-27` tree unused by `STARLTE`.
10. **Duplicated/stale CI, build scripts, and blind validation tools**: `ci/github-check.yml` has drifted 131 lines behind `.github/workflows/check.yml`; `xnu/apply.sh:27-43` vs `xnu/apply-series.sh:30-44` duplicate `drivers/map` copying (`apply-series.sh:16,18,32` even prints `"apply.sh:"` errors); `tools/boot-args.py:139` defaults to `profile="ios-16.5"` and misses ~90+ `ios-27` boot-args; `tools/provenance.allow:13,18,19` holds 3 stale warnings.

---

## 2. Map of Scion-Owned Code

### 2.1 `Scion-Project/scion-kernel` (`main`)

| Area | Files | Lines | Responsibility & Build Mechanism | Primary Callers / Consumers |
| --- | --- | --- | --- | --- |
| `drivers/core/` | 11 | 1,464 | `hakios.physmap.cpp` (WC/cached DMA map), `hakios.stubs.c` (disabled-driver stubs), `hakios.platform.c` (`kern.hakios`), `dev_strict.h`, version/exec/systrace | `profiles/ios-27.copy` copies `physmap.cpp` & `dev_strict.h`; `drivers/map` serves legacy profiles |
| `drivers/audio/` | 11 | 13,268 | Exynos `abox` (`hakios.exynos_abox.c`), codecs (`max98512`, `cs47l93`), Qualcomm `adsp`/`audio`/`guard` | Copied into `xnu/bsd/dev/` via `profiles/ios-27.copy:51-55`; userland audio plugin |
| `drivers/bluetooth/` | 6 | 3,396 | `bcm4361` HCI/VSC UART BT stack + IOKit `hakios.bt_node.cpp` | Copied into `xnu/bsd/dev/` & `iokit/Kernel/` via `profiles/ios-27.copy:56-59` |
| `drivers/camera/` | 11 | 18,972 | Generic `hakios.camera.c` (4,754L), Exynos `hakios.exynos_camera.c` (4,069L), `_star2.c` (4,483L), `_rear.c`, `ak737x.c`, `s2mpb02_torch.c` | Copied into `xnu/bsd/dev/` via `profiles/ios-27.copy:7-10`; called by `userland/src/camera_device.c` |
| `drivers/display/` | 12 | 4,237 | `s6e3ha8.c` (+ gamma/star2 headers), `exynos_dpu.c` (1,043L), `lga_dpu.c`, `lga_panel.c`, `sweetfb/` headers | `s6e3ha8` headers & `sweetfb/` headers copied via `profiles/ios-27.copy:15-18`; **`s6e3ha8.c` & `exynos_dpu.c` diverged in `xnu`** |
| `drivers/gpu/` | 9 | 12,006 | Legacy `adreno/`, `mali/`, `vgpu/` (`drivers/map`) | Legacy iOS 16–26 profiles; NOT built in `ios-27` (replaced by `xnu:bsd/dev/starlte_gpu.c`) |
| `drivers/haptic/` | 2 | 1,032 | `hakios.haptic.c` + conf | `drivers/map` |
| `drivers/input/` | 9 | 14,207 | `hakios.ssp.c` sensor hub, `bcm_shub.h`, `s6sy761.c`, `goodix.c`, `buttons.c`, `exynos_keys.c` | `ssp.c` & `bcm_shub.h` copied via `profiles/ios-27.copy:12-13` |
| `drivers/media/` | 6 | 2,741 | `m2m_scaler.cpp`/`m2m_core.h` (copied in `ios-27`), `exynos_mfc.c` + MFC test headers (`drivers/map`) | `m2m_scaler` copied via `profiles/ios-27.copy:61-62` |
| `drivers/modem/` | 8 | 12,066 | `hakios.shannon.c` (Exynos CP), `hakios.mpss.c` (6,383L QMI/IPA), `ipa.c`, `cell.c`, `ext4ro.h` | `shannon.c` & `ext4ro.h` copied via `profiles/ios-27.copy:35-36`; `userland/src/telephonyd.m` |
| `drivers/net/` | 2 | 1,491 | `hakios.net.c` + conf | Copied into `xnu/bsd/dev/` via `profiles/ios-27.copy:34` |
| `drivers/power/` | 22 | 7,773 | `exynos_cpufreq.c` (2,120L), `exynos_tmu.c` (524L), `scion_gov.c`, `exynos_poweroff.c`, `max77705/*`, `thermal*`, `battery*` | `scion_gov.c`, `exynos_tmu.h`, `thermal_gov.h`, `exynos_cpufreq_ceiling.h` copied via `ios-27.copy:24-27`; **`cpufreq.c`, `tmu.c`, `max77705_charge.h` diverged in `xnu`** |
| `drivers/soc/` | 8 | 3,787 | `exynos_hsi2c.c`, `exynos_spi.c`, `exynos_acpm.c`, `exynos_tee.c`, Qualcomm GLINK/RPMh | `hsi2c.c` & `spi.c` copied via `profiles/ios-27.copy:6,11` |
| `drivers/storage/` | 13 | 12,185 | `ufs/` (`hakios.ufs.c`, `ufshc.c`, `ufshc*.h`), `exynos_sd.c`, `ext4.c`, `sparse.c`, `apfs_check.c` | `ufs/` (`FRANKEL`) copied via `profiles/ios-27.copy:41-45`; unused by `STARLTE` |
| `drivers/usb/` | 5 | 3,166 | `hakios.dwc3.c`, `exynos_usb.c`, `usb_acm.h`, `usb_glue.h` | Copied via `profiles/ios-27.copy:19-21,23` |
| `drivers/virtio/` | 8 | 3,955 | `hakios.pci.c` + virtio blk/net/input/sound/console | `hakios.pci.c` (`FRANKEL`) copied via `profiles/ios-27.copy:40` |
| `drivers/wifi/` | 9 | 9,234 | `brcmfmac` (`hakios.exynos_pcie.c`, `hakios.brcmfmac.c`), `lx.c`, `sta.c`, `apple80211.c`, `wlan.cpp`, `wifi.c` (4,432L) | Copied via `profiles/ios-27.copy:28-33` |
| `socs/exynos9810/` | ~12 | ~700 | `include/hakios.exynos9810_{soc,mem}.h`, `soc.conf`, `configs/` | `exynos9810_soc.h` copied via `profiles/ios-27.copy:22`; **`exynos9810_mem.h` diverged in `xnu`** |
| `userland/src/` | 302 | 87,720 | `HakiosMetalCA.m` (8,721L), `metal_drv_test.m` (7,737L), `hakiosmetal_air.m` (6,337L), `eagl.c` (4,845L), `inject_sb.c` (4,150L), `metalvk/`, `camera_device.c` (2,260L), `init.c` (1,851L), `var_store.c` (1,742L), `gnssd.m` (1,936L) | Daemons, dylibs, CA/Metal shims, bring-up tests packed into iOS rootfs |
| `mali-metal/` *(off-limits)* | 96 | 37,873 | Native Mali Bifrost Metal driver (`src/objects.c` 7,103L, `encoder.c` 4,014L, `air.c`, `shaders.c`, `drm_gpu.c`, `tests/`, `mmtest/`) | Built as `HakiosMetal` bundle + host tests (`make test`) |
| `tools/`, `xnu/`, `ci/`, `profiles/` | 820 | 182,627 | `tools/ios27/{metal2,ca-gpu,mesa-ios,fullroot,s9,cmdline}`, `tools/*.py`, `xnu/{apply,apply-series,fork,sync-drivers}.sh`, `xnu-build.sh`, `Makefile` | CI (`check.yml`), kernel fork checkout/build (`ios-27.conf`), rootfs pipeline |

### 2.2 `Scion-Project/xnu` (`scion/xnu-12377`)

Excluding upstream files copied at build time from `scion-kernel`, the Scion-owned files checked directly into `xnu` are:

| File(s) in `xnu` | Lines | Responsibility | Primary Callers / Consumers |
| --- | --- | --- | --- |
| `bsd/dev/starlte_gpu.c` *(off-limits)* + `starlte_gpu_tri.h` | 3,094 + 210 | Exynos 9810 Mali-G72 GPU driver (`kjob`/ring/MMU/IRQ/DVFS/`sgu_*`/`stargpu_*`) | `iokit/Kernel/arm/StarbiteMali.cpp`, `hakios.exynos_tmu.c` (`starlte_gpu_thermal`) |
| `bsd/dev/starlte_touch.c` | 1,179 | **Overloaded**: S6SY761 touch I2C + ACPM mailbox + PMIC R/W (`starlte_pmic_*`) + ACPM DVFS/fvmap + CPU DVFS boot defaults + `starcpu=` + USB console touch/button + `sweetswipe=` | `SweetHID.cpp`, `starlte_sd.c`, `starlte_rtc.c`, `starlte_usbcon.c`, `hakios.exynos_acpm_dvfs.c`, `hakios.exynos_cpufreq.c` |
| `bsd/dev/starlte_sd.c` | 1,775 | Exynos DW-MMC microSD driver + root/crash-dump block writer (`starlte_sd_dump_log`) | `herolte_ufs.c`, `IOKitBSDInit.cpp` |
| `bsd/dev/starlte_warm.c` | 993 | Warm-restart state preservation, memory region dump/CRC, `sweetwarm*` sysctl/reboot | `herolte_ufs.c` (`starlte_warm_from_restart`), userspace `sysctl kern.sweetwarm_*` |
| `bsd/dev/starlte_charger.c` | 568 | MAX77705 charger, AFC 9V negotiation, USB switch, battery temp/mode (`k_temp_dc`, `report`) | `SweetBattery.cpp`, `hakios.exynos_tmu.c` (`starlte_charger_battery_dc`) |
| `bsd/dev/starlte_smp.c` | 506 | Secondary core boot/PSCI probe, CPU clock survey, `startop=1` sampler, `sweet_a64e`/`sweet_lse` report, `0xf1` core mask | `SweetCPU.cpp`, `herolte_ufs.c`, `sleh.c` |
| `bsd/dev/starlte_wifi.c` | 347 | S9 Wi-Fi PCIe/firmware rootfs loader & config helpers for `brcmfmac`/`hakios.wifi` | `hakios.wifi.c`, `hakios.brcmfmac.c` |
| `bsd/dev/starlte_overlay.c` | 251 | Boot overlay table verification & CRC check (`sboverlay=`) | Kernel init / rootfs |
| `bsd/dev/starlte_muic.c` | 217 | MAX77705 MUIC cable/ID polling + fuel gauge I2C helpers (`starlte_fg_read`) | `starlte_charger.c`, `SweetBattery.cpp` |
| `bsd/dev/starlte_guard.c` | 184 | Memory guard page/region CRC (`scion_guard=`, also compiles under `-DSCION_GUARD_HOST`) | `xnu-guard` host tool / kernel init |
| `bsd/dev/starlte_rtc.c` | 175 | S2MPS18 PMIC RTC read & `sweetepoch=` offset (`rtc_pmic=`) | BSD clock init |
| `bsd/dev/starlte_usbcon.c` | 175 | USB console text tap (`starlte_usb_tap_text`), `loader_return` audio quiesce, `hakios_acpm_pmic_*` forwarding stubs | `a5xelte_emmc.c`, `hakios.exynos_tmu.c`, `hakios.dwc3.c` |
| `bsd/dev/starlte_fw.c` | 58 | Firmware file loader helper | `starlte_wifi.c`, Exynos drivers |
| `bsd/dev/starlte_c2.c` | 55 | `kern.hakios.c2.stats` sysctl frontend for `osfmk/arm64/sweet_c2.c` | Userspace sysctl readers |
| `bsd/dev/herolte_ufs.c` + `herolte_ufs_wfilter.h` | 2,039 + 148 | **Overloaded**: UFS host controller + persistent ring (`herolog`) + crash dump (`sweetdumpfile`) + `sweetwdog` + `sweethalt` + `sweetreboot` + `scionup` + `starlte_ufs_heartbeat` | `bsd_init`, `kern_shutdown`, `starlte_smp.c` |
| `bsd/dev/herolte_{gpu,touch,battery}.c` | 1,396 + 816 + 216 | Legacy S7 (`HEROLTE`) drivers; compiled under `scion_generic_arm64`, never called on `STARLTE` | Dead on S9 (`IOKitBSDInit.cpp:805-964`) |
| `bsd/dev/a5xelte_{emmc,touch,keys}.c` | 758 + 671 + 166 | Legacy A5 (`A5XELTE`) drivers + active global `a5xelte_log_snapshot` console ring in `a5xelte_emmc.c` | `herolte_ufs.c` (`a5xelte_log_snapshot`); `a5xelte_touch.c` dead on S9 |
| `bsd/dev/hakios.exynos_acpm_dvfs.c` | 219 | Adapter forwarding `hakios_acpm_dvfs_*` / `hakios_acpm_pmic_*` back to `starlte_touch.c` | `hakios.exynos_cpufreq.c`, `hakios.exynos_abox.c` |
| `bsd/dev/hakios.exynos_cpufreq.c`, `_dpu.c`, `_tmu.c`, `hakios.s6e3ha8.c`, `hakios.max77705_charge.h` | 2,386 + 780 + 706 + 756 + 488 | Forked copies of `scion-kernel` drivers, **all 5 diverged from `scion-kernel`** | `starlte_touch.c`, `SweetFramebuffer.cpp`, `starlte_charger.c` |
| `bsd/dev/sweet_sample.c`, `frankel_stubs.c`, `hakios.base.c` | 248 + 162 + 30 | Thread stack sampler (`sweetsample`), Pixel 10 (`FRANKEL`) UFS stubs, VMAPPLE `kern.hakios` node | `herolte_ufs.c`, `starlte_sd.c`, `sweet_amfi` |
| `bsd/kern/sweet_amfi.c` | 763 | In-kernel AMFI / codesign / `sweetinject` / developer mode stand-in (`security.mac.amfi`) | `kern_exec.c`, `mac_framework` |
| `osfmk/arm64/sweet_{a64e,c2,m3off,early,prof}.c`, `machine_routines_scion.c` | ~2,869 | ARM64 LSE/A64E emulation & traps (`sweetspeed` bitmask), C2 core idle, M3 big-core hotplug, early UART/boot, PC profiler | `sleh.c`, `cpu_common.c`, `hakios.exynos_cpufreq.c`, `starlte_smp.c` |
| `iokit/Kernel/arm/StarbiteMali.cpp` + `StarbiteAccelerator.cpp` | 1,374 + 57 | IOKit GPU user client / IOAccelerator shim over `starlte_gpu.c` | Userspace Metal / `Starbite` GL (`HakiosMetalCA`, `mali-metal`) |
| `iokit/Kernel/arm/Sweet{Framebuffer,Surface,Battery,CPU,Entitlements,KeyStore,Media,PlatformExpert,Watchdog}.cpp` | ~6,003 | IOKit display/IOMFB (`SweetFramebuffer` 2,866L), `IOSurface` (1,314L), HID (`hid/SweetHID*.cpp`), battery, CPU, keystore, PE | SpringBoard/backboardd, userspace IOKit clients, `bsd/dev/` drivers |

---

## 3. Directory, Header & Build-System Audit

### 3.1 Dual-Repository Layout & Build-Time Overlay Splits Ownership

At build time, `profiles/ios-27.conf` invokes `profiles/ios-27.copy` (55 active copy entries) and copies files from `drivers/` and `socs/exynos9810/include/` directly over `xnu/bsd/dev/`, `xnu/bsd/sys/`, and `xnu/iokit/Kernel/`. Meanwhile:
- Five drivers + one SoC header exist in **both** repositories and are **NOT** in `profiles/ios-27.copy`, causing silent divergence:

| File in `scion-kernel` | File in `xnu` | Divergence | Impact |
| --- | --- | --- | --- |
| `socs/exynos9810/include/hakios.exynos9810_mem.h` (101L) | `xnu:bsd/sys/hakios.exynos9810_mem.h` (39L) | **PAs conflict at `0xD8000000`** | `CAMERA_PA` (`0xD8000000`) in `scion-kernel` collides with `DISPLAY_PA` (`0xD8000000`) in `xnu` |
| `drivers/power/exynos/cpufreq/hakios.exynos_cpufreq.c` (2,120L) | `xnu:bsd/dev/hakios.exynos_cpufreq.c` (2,386L) | Fork adds `gov_wake`, `ocp_guard*`, `sweet_m3off_*` | Two governor codebases maintained separately |
| `drivers/power/exynos/thermal/hakios.exynos_tmu.c` (524L) | `xnu:bsd/dev/hakios.exynos_tmu.c` (706L) | Fork embeds `thermgov*` (`profiles/ios-27.copy:24-25` still copies `hakios.exynos_tmu.h` & `thermal_gov.h` from `scion-kernel`!) | Header comes from `scion-kernel`, `.c` comes from `xnu` |
| `drivers/display/dpu/exynos/hakios.exynos_dpu.c` (1,043L) | `xnu:bsd/dev/hakios.exynos_dpu.c` (780L) | Fork strips features / changes FB integration | Diverged DPU state machine |
| `drivers/display/panel/s6e3ha8/hakios.s6e3ha8.c` (741L) | `xnu:bsd/dev/hakios.s6e3ha8.c` (756L) | Documented patch-0428 divergence (`profiles/ios-27.copy:5`) | Intentional fork delta, but hard to audit |
| `drivers/power/max77705/hakios.max77705_charge.h` (535L) | `xnu:bsd/dev/hakios.max77705_charge.h` (488L) | Different struct/register helpers | Header drift across boards |

### 3.2 Headers, Interface Boundaries & Ad-Hoc `extern`s

Scion already established the right seam headers in `xnu:bsd/sys/`:
- `hakios.xnu.h` (33L, `_SYS_HAKIOS_XNU_H_`): declares `ml_io_map*`, `kvtophys`, `FlushPoC_DcacheRegion`, `delay`, `IOSleep`, `kernel_sysctlbyname`, `loader_return`.
- `hakios.log.h` (12L, `_SYS_HAKIOS_LOG_H_`): declares `hakios_say` / `#define say hakios_say`.
- `hakios.physmap.h` (28L, `_SYS_HAKIOS_PHYSMAP_H_`): declares `hakios_physmap_{wc,cached}`.
- `hakios.exynos_acpm.h` (59L, `_SYS_HAKIOS_EXYNOS_ACPM_H_`): declares the public ACPM/PMIC/DVFS/cpufreq interface.

**The gap**: Most `.c`/`.cpp` files ignore these headers and copy-paste ad-hoc `extern` prototypes (**~400 declarations across `xnu` and `scion-kernel`**):
- `ml_io_map` is re-declared `extern` in ~15 files (`a5xelte_emmc.c:28`, `a5xelte_keys.c:23`, `a5xelte_touch.c:16`, `herolte_battery.c:18`, `herolte_gpu.c:24`, `herolte_touch.c:26`, `herolte_ufs.c:50`, `starlte_sd.c:62`, `hakios.exynos_tmu.c:102`, `hakios.exynos_cpufreq.c:545`, etc.) instead of `#include <sys/hakios.xnu.h>`.
- Cross-driver private symbols are wired via 20+ inline `extern` blocks:
  - `xnu:bsd/dev/hakios.exynos_cpufreq.c:194-246,543-545,2265`: 25 ad-hoc `extern`s reaching into `sweet_m3off`, TMU, thermal_gov, GIC SPI, ACPM, and `sweet_speed_flags`.
  - `xnu:iokit/bsddev/IOKitBSDInit.cpp:810-954`: ~25 ad-hoc `extern`s into `starlte_*`, `herolte_*`, `a5xelte_*`.
  - `xnu:bsd/dev/starlte_warm.c:128-150`: ~20 ad-hoc `extern`s.
  - `drivers/usb/hakios.dwc3.c:156-187`: ~25 ad-hoc `extern`s (`starlte_touch.c` / `usbcon`).
  - `xnu:bsd/dev/hakios.exynos_tmu.c:102-105`: directly `extern`s `starlte_gpu_thermal`, `starlte_charger_battery_dc`, `loader_return` and calls `loader_return()` on thermal trip.
- **Same-file duplicate `extern`s**:
  - `xnu:bsd/dev/herolte_ufs.c:53-55` duplicated verbatim at `L962-964` (`kernel_thread_start`, `thread_deallocate`, `hz`).
  - `xnu:osfmk/arm64/sleh.c:653-654` duplicated at `L1365-1366`.
  - `xnu:osfmk/arm64/sweet_early.c:21` duplicated at `L151`.
- **Copy-pasted shared structs (ABI fragility)**:
  - `struct starlte_chg_report` is defined identically in *both* `xnu:bsd/dev/starlte_charger.c:202-209` and `xnu:iokit/Kernel/arm/SweetBattery.cpp:24-31`.
  - `struct sweet_burst_rec` is defined inline in `xnu:bsd/dev/sweet_sample.c:101-104` to match `xnu:osfmk/kern/exception.c`.

### 3.3 Include Hygiene & Register Map Isolation

1. **Missing `#ifndef` / `#pragma once` include guards**:
   - In `xnu`: `bsd/dev/starlte_gpu_tri.h` (210L). *(All 24 `bsd/sys/hakios.*.h` headers in `xnu` already have include guards.)*
   - In `scion-kernel`: `drivers/storage/ufs/host/hakios.ufshc.lga.h` (817L), `userland/src/sbca_warmup.h` (60L), `xnuloader/platform.h` (42L), and `xnuloader/scion_splash_logo.h` (1,509L). *(Excluded from standalone-header guard additions: `drivers/media/mfc/hakios.exynos_mfc_test.h` is an array-initializer byte include, `userland/src/sbca-qc/24{A446,B156}.h` are generated by `sbca_table.py`, and headers with long preambles like `hakios.s6e3ha8_gamma.h`, `hakios.thermal_gov.h`, and `hakios.exynos9810_mem.h` already place `#ifndef` below their doc header.)*
2. **Broken header symlink/overlay dependency**: `xnu:bsd/sys/hakios.exynos_soc.h:4` unconditionally `#include <sys/hakios.exynos9810_soc.h>`, which does *not* exist in `xnu` at all until `profiles/ios-27.copy:22` copies `socs/exynos9810/include/hakios.exynos9810_soc.h` into `xnu/bsd/sys/`. Compiling `xnu` standalone fails without `scion-kernel` copying it.
3. **Hardcoded SoC physical addresses per `.c` file instead of `hakios.exynos9810_soc.h`**: For example, `xnu:bsd/dev/starlte_sd.c:69-74` hardcodes `SD_PA`, `CMU_PA`, `FSYS1_PA`, `PINCTRL_PA`, `ALIVE_PA` locally, and `starlte_touch.c`, `starlte_smp.c`, `starlte_warm.c`, and `starlte_rtc.c` each map their own PMU/CMU/APM regions independently.
4. **Build config layout (`xnu:bsd/conf/files`, `profiles/ios-27.copy`)**:
   - `xnu:bsd/conf/files` dumps all ~53 S9 + legacy S7/A5 + Pixel 10 (`FRANKEL`) files flatly under `bsd/dev/` with `optional scion_generic_arm64` / `optional scion_frankel`. There is no per-subsystem `config_*` granularity (`CONFIG_STARLTE_LEGACY` vs `CONFIG_STARLTE_CORE`), so `herolte_{gpu,touch,battery}.c` and `a5xelte_touch.c` are compiled and linked into every `STARLTE` kernel despite being unreachable.
   - All `drivers/*` in `scion-kernel` share one flat `drivers/map` for older XNU bases (`profiles/ios-16.5.conf`, `ios-26.conf`), while `ios-27.conf` sets `drivers none` and uses `profiles/ios-27.copy` — yet `profiles/ios-27.copy:39` unconditionally copies Pixel 10 (`FRANKEL`) files into `STARLTE` trees too.

---

## 4. Ranked Findings

### Priority 1 — Correctness, Safety & Silent Conflict Bugs

1. **[P1] Conflicting `0xD8000000` physical memory-map definitions between repos**
   - `socs/exynos9810/include/hakios.exynos9810_mem.h:57` puts `EXYNOS9810_MEM_CAMERA_PA` at `0xD8000000ULL`.
   - `xnu:bsd/sys/hakios.exynos9810_mem.h:18-31` puts `EXYNOS9810_MEM_DISPLAY_PA` / `DPU_SCAN_PA` at `0xD8000000ULL` and moves `CAMERA_PA` to `0xDE000000ULL`.
   - `drivers/camera/exynos/hakios.exynos_camera.c:1049` still carries comments assuming `0xD8000000-0xD9FFFFFF`.
   - **Fix**: Reconcile to one authoritative memory-map header in `socs/exynos9810/include/hakios.exynos9810_mem.h` copied via `profiles/ios-27.copy`, or make `xnu` authoritative and delete the conflicting definition.

2. **[P1] Silent lock-acquisition bypass in `xnu:bsd/dev/starlte_usbcon.c:51,67`**
   - `tap_lock()` returns `false` after 1,000,000 failed spin attempts, yet both callers (`L51`, `L67`) discard the return value and proceed to mutate the USB ring buffer unlocked.
   - **Fix**: Use an `lck_spin_t` (matching other drivers) or abort/drop the write cleanly when `tap_lock()` fails.

3. **[P1] Torn structs, mixed atomic/non-atomic access & 3-second busy-waits under locks**
   - `xnu:bsd/dev/starlte_charger.c:202-226,490,504-516`: `report` (`struct starlte_chg_report`) is updated field-by-field and read via `*r = report` without a lock; `k_temp_dc` is read atomically (`os_atomic_load` at `L198`) but written non-atomically (`L490`).
   - `xnu:bsd/dev/starlte_charger.c:326-335`: `afc_ask()` spins with `delay(50000)` up to 61 iterations (>3 seconds total CPU stall) while holding `muic_bus_lock`.
   - `xnu:bsd/dev/starlte_muic.c:62,137`: similarly spins with `delay(10000)` / `delay(50000)` under `muic_bus_lock`.
   - `xnu:bsd/dev/starlte_smp.c:282-400`: reads and `bzero()`s `sweet_lse_sites` / `sweet_a64e_sites` without synchronizing against concurrent trap updates in `sweet_a64e.c`.
   - `xnu:bsd/dev/starlte_warm.c:315`: uses an unsynchronized `static uint8_t h[2048]` scratch buffer inside `warm_header()`.
   - **Fix**: Document lock discipline at every shared global declaration, use `IOSleep()` instead of multi-second `delay()` polling where thread context permits (outside spin/IRQ paths), and add sequence counters/locks on `report` & site arrays.

4. **[P1] Resource leak in `xnu:bsd/dev/starlte_wifi.c:187-190`**
   - Files tracked beyond `WIFI_FILES_KEPT` (12) are dropped from the tracking table without being released/closed.

### Priority 2 — Architecture & SOLID Violations

5. **[P2] God-file ownership inversion: `starlte_touch.c`, `herolte_ufs.c`, `starlte_muic.c`, `starlte_usbcon.c`, `starlte_smp.c`**
   - `xnu:bsd/dev/starlte_touch.c` (1,179L) mixes 6 unrelated domains: S6SY761 touchscreen I2C, Exynos ACPM IPC mailbox, S2MPS18 PMIC R/W (`starlte_pmic_*`), DVFS/fvmap (`starlte_acpm_dvfs_send`), `starcpu=` reporting, and USB console `touch`/`button` + `sweetswipe=`. Meanwhile `xnu:bsd/dev/hakios.exynos_acpm_dvfs.c` (219L) merely bounces calls back to `starlte_touch.c`, and `xnu:bsd/dev/starlte_usbcon.c:136-154` forwards `hakios_acpm_pmic_*` to `starlte_touch.c` while also owning `loader_return` audio quiesce and `dwc3` stubs!
   - `xnu:bsd/dev/herolte_ufs.c` (2,039L) mixes UFS host driver + persistent `herolog` ring + `sweetdumpfile` crash dumper + `sweetwdog` + `sweethalt` + `sweetreboot` + `scionup` + `starlte_ufs_heartbeat`. Simultaneously, `xnu:bsd/dev/a5xelte_emmc.c:620-758` owns the global `a5xelte_log_snapshot()` console ring!
   - `xnu:bsd/dev/starlte_muic.c` (217L) mixes USB MUIC detection with MAX77705 fuel gauge I2C (`starlte_fg_read`).
   - `xnu:bsd/dev/starlte_smp.c` (506L) mixes SMP boot/PSCI probe, clock survey, `startop=` sampler, `sweet_prof`/`sweet_a64e`/`sweet_lse` counters, and `0xf1` core policy.
   - **Fix**: Split `exynos_acpm.c` (extract mailbox/PMIC/DVFS from `starlte_touch.c`, deleting `hakios.exynos_acpm_dvfs.c` forwarding shim), extract `starlte_power_ctl.c` (`wdog`/`halt`/`reboot`) and `sweet_klog_ring.c` (log ring + crash dump) from `herolte_ufs.c` & `a5xelte_emmc.c`, and move `starlte_fg_read` into `starlte_charger.c` / a `max77705_fg.c`.

6. **[P2] `sweetspeed` 29-bit god-bitmask (`xnu:osfmk/arm64/sweet_a64e.c:66-105`)**
   - Packs 29 independent behavioral flags (FP fastpath, A64E traps, LSE atomics, Metal/FB/GPU/scheduler/touch tweaks) into one decimal integer (`442337279` in `starlte-rc.txt`). Only bits `1..16` are named (`SWEET_SPEED_*` at `L101-105`); higher bits (`32..268435456`) are checked as raw powers-of-two in 12+ files (`sleh.c`, `SweetFramebuffer.cpp`, `StarbiteMali.cpp`, `starlte_touch.c:1148-1151`, `starlte_smp.c:442`, `hakios.s6e3ha8.c:722`).
   - **Fix**: Move all bit definitions into a single header `<arm64/sweet_speed.h>` first (zero behavior change), then split mature permanent behaviors vs opt-in debug flags.

7. **[P2] Massive code & runtime-patch duplication**
   - **Dual camera drivers**: `drivers/camera/exynos/hakios.exynos_camera.c` (4,069L) and `hakios.exynos_camera_star2.c` (4,483L) share **1,422 of 2,045 (>69%)** >25-char lines (only front/rear/tele sensor descriptors vary).
   - **Four private IEEE CRC-32 implementations**: `xnu:bsd/dev/starlte_overlay.c:44-63`, `starlte_guard.c:44-58`, `starlte_warm.c:296-309`, and `a5xelte_emmc.c:317-327` each reimplement bit-by-bit CRC-32 despite `xnu:bsd/libkern/crc32.c` (`<libkern/crc.h>` already used by `starlte_sd.c:59`). *(Note: `starlte_guard.c` also compiles for host tools under `-DSCION_GUARD_HOST`, so `#ifndef SCION_GUARD_HOST` can select `<libkern/crc.h>` in kernel.)*
   - **Duplicated userland Metal / EAGL trees**: `userland/src/eagl.c` (4,845L) vs `tools/ios27/ca-gpu/hakios/eagl.c` (4,335L); `userland/src/metalvk/NativeBridgeMetalFrontend.mm` (2,664L) vs `tools/ios27/metal2/NativeBridgeMetalFrontend.mm` (2,779L); `tools/metal/bridge/NativeMetalObjects.rs` (2,618L) vs `tools/ios27/metal2/bridge/NativeMetalObjects.rs` (2,483L, *open PR `#457`*).
   - **18 build-time `.diff` patches applied onto Scion's own sources**: `tools/ios27/metal/mk-bundle27.sh:21` applies 18 diffs from `tools/ios27/metal/patches/` onto `tools/ios27/metal2/` (`NativeBridgeMetalFrontend.mm`, `HotMetal2.mm`, etc.) during bundle creation, while `tools/ios27/metal2/build-starbite-metal.sh` compiles `metal2/` *without* those patches.
   - **Per-driver MMIO helpers**: 52 files in `scion-kernel/drivers/` (178 raw `*(volatile uint32/64_t *)` casts) and 15 Scion files in `xnu/bsd/dev/` (65 raw casts outside `munge.c`), plus `rd`/`wr` duplicated in `hakios.exynos_dpu.c` and `hakios.exynos_mfc.c`.

8. **[P2] Oversized files & over-long functions**
   - `userland/src/HakiosMetalCA.m` (8,721L), `userland/src/metal_drv_test.m` (7,737L), `drivers/modem/hakios.mpss.c` (6,383L), `userland/src/hakiosmetal_air.m` (6,337L), `userland/src/eagl.c` (4,845L), `drivers/camera/hakios.camera.c` (4,754L), `drivers/wifi/hakios.wifi.c` (4,432L), `userland/src/inject_sb.c` (4,150L), `xnu:iokit/Kernel/arm/SweetFramebuffer.cpp` (2,866L), `xnu:bsd/dev/herolte_ufs.c` (2,039L).
   - *(Off-limits audit-only)*: `mali-metal/src/objects.c` (7,103L) & `encoder.c` (4,014L, `mm_pass_draw` ~560L), `xnu:bsd/dev/starlte_gpu.c` (3,094L).
   - `tools/arch-check.py:35` explicitly exempts `mali-metal/` and `hakios-metal/` from file-size tracking, hiding growth in those areas.

### Priority 3 — Dead Code, Hot-Path Noise, Build Scripts & Naming Hygiene

9. **[P3] Dead / unreachable code & stale symbols**
   - Dead `HEROLTE` / `A5XELTE` board files compiled into `STARLTE` (`xnu:bsd/conf/files`): `herolte_gpu.c`, `herolte_touch.c`, `herolte_battery.c`, `a5xelte_touch.c` (never called by `IOKitBSDInit.cpp:805-964`).
   - `xnu:bsd/dev/starlte_usbcon.c:124`: dead prototype `int hakios_panel_brightness(int level);` with no caller in `starlte_usbcon.c`.
   - `xnu:bsd/dev/starlte_usbcon.c:171` vs `xnu:bsd/dev/hakios.base.c:30` vs `drivers/core/hakios.platform.c:25`: duplicate `SYSCTL_NODE(_kern, OID_AUTO, hakios, ...)` definitions.
   - `userland/src/inject_sb.c:48,70`: duplicate `#include <unistd.h>`.
   - `tools/provenance.allow:13,18,19`: 3 stale allowlist lines (`devices/redwood/...`) flagged by `provenance-check.py`.

10. **[P3] Hot-path diagnostics & logging left ON by default**
    - `xnu:bsd/dev/sweet_sample.c:69-85`: `sweetsample` defaults to `"SpringBoard,backboardd"` sampling every 60s when omitted from boot-args.
    - `xnu:bsd/dev/starlte_smp.c:187`: `startop` defaults ON (`1`), emitting periodic SMP sample logs.
    - `xnu:bsd/dev/starlte_smp.c:447` & `xnu:bsd/dev/herolte_ufs.c:1728-1748`: `starlte_ufs_heartbeat` 15s infinite loop & banner run continuously.
    - `xnu:iokit/Kernel/arm/SweetFramebuffer.cpp:2080-2089` (*open PRs `#77,#80`*): logs the first 400 pointer moves on every `present()` frame.
    - `xnu:iokit/Kernel/arm/StarbiteMali.cpp:1261-1291` (*open PR `#79`*): `STARLTE GPU CALLS` counters in `externalMethod`.
    - `xnu:bsd/dev/starlte_gpu.c:3043` (*off-limits*): `stargpu` defaults to probe mode (`2`).
    - Logging fragmentation: 10+ ad-hoc print styles (`hakios_say`/`say`, `IOLog`, `kprintf`, `printf`, `[HOT-MTL2]`, `[SWEET]`, `[STARLTE]`) with no single leveled macro.

11. **[P3] Duplicated build scripts, stale CI copy & `boot-args.py` iOS-27 blind spot**
    - `ci/github-check.yml` vs `.github/workflows/check.yml`: 131-line drift (`ci/github-check.yml` is stale).
    - `xnu/apply.sh:27-43` vs `xnu/apply-series.sh:30-44`: duplicate `drivers/map` + `external-files` copy loop, with stale `"apply.sh:"` error prefixes at `xnu/apply-series.sh:16,18,32`.
    - Overlapping build scripts under `tools/ios27/`: `build-xnu-12377-ios.sh` vs `build-xnu-ios.sh` vs `build-xnu-12377.sh` (partially factored into `dxb-common.sh`); `tools/ios27/metal/bridge.sh` vs `tools/ios27/metal2/build-m2v-bridge.sh`; `tools/ios27/ca-gpu/{build-sbca,build-sbca27,install-sbca,install-sbca-ios26}.sh`.
    - `tools/ios27/metal/rust.sh:6`: hardcodes shared `/tmp/rustup-init-m27` instead of `mktemp` under `$TMPDIR`.
    - `tools/boot-args.py:139`: defaults `fork_sources(profile="ios-16.5")`, missing ~90+ `ios-27` (`scion/xnu-12377`) boot-args during docs checks.

12. **[P3] Inconsistent naming & history comments**
    - Four naming eras coexist on Exynos 9810: `herolte_*` (S7 UFS/touch/GPU), `a5xelte_*` (A5 console log/keys), `starlte_*` (S9 GPU/touch/charger/SD/SMP), `sweet*` / `Sweet*` / `Starbite*` (mach/IOKit), and `hakios.*` (`drivers/`).
    - Stale history banners: e.g., `xnu:bsd/dev/starlte_smp.c:39` still logs `"PROJECT STARBITE - iOS 16 on a Galaxy S9"`, and `xnu:bsd/dev/starlte_charger.c` / `starlte_warm.c` carry long inline changelog narratives better suited to git commits.

---

## 5. Catalogue of Boot-Args, Sysctls & Environment Switches

Total scan across `scion/xnu-12377` Scion files and `scion-kernel` (`drivers/`, `socs/`, `userland/`, `mali-metal/`, `tools/ios27/`): **~218 unique Scion/modified boot-args in `xnu`**, **~260+ unique boot-args in `scion-kernel`**, **~90 `kern.hakios.*` / `kern.sweet*` sysctls**, and **~45 `getenv()` switches**. Representative/active switches grouped by disposition:

### 5.1 Boot-Args (`PE_parse_boot_argn`)

| Boot-Arg | Default | Location (`file:line`) | Current Use & Caller | Recommendation |
| --- | --- | --- | --- | --- |
| `cpus=8`, `serial=3`, `debug=0xc`, `rd=ufsroot0`, `ufsroot=USERDATA`, `ufsrw=1`, `rootrw=1`, `wdt=-1`, `-noprogress` | Board defaults | `xnu:bsd/dev/herolte_ufs.c:1853-1858`, `bsd/vfs/vfs_subr.c:1261`, `osfmk/arm64/machine_routines.c:1176`, `SweetCPU.cpp:231` | Core boot command line (`tools/ios27/cmdline/starlte-*.txt`) | **Keep** (`ufsrw`/`rootrw`/`rd` standard) |
| `sweetspeed` | `0` (sets in cmdline: `442337279`) | `xnu:osfmk/arm64/sweet_a64e.c:123` | 29-bit mask controlling FP, A64E, LSE, Metal, FB, touch, SMP | **Refactor -> split** into named flags + make matured bits permanent |
| `sweetfb_native`, `sweetfb_scale`, `sweetfb_lw`, `sweetfb_lh`, `a5fb_hz`, `a5fb_keep_on`, `a5fb_noconsole`, `sweetfb_noconsole`, `sweetfb_gpu` | `0` (set in cmdline) | `xnu:iokit/Kernel/arm/SweetFramebuffer.cpp:577-761,1857-1859,2682`, `SweetHID.cpp:491-530` | Display geometry, HiDPI scaling, 60Hz, quiet console, GPU FB (`starlte-fast.txt` / `starlte-rc.txt`) | **Make permanent** board defaults in `STARLTE` DT/config; drop `a5fb_*` aliases |
| `sweetfb_dpp`, `fb_dpp`, `fb_flip`, `sweetfb_prof`, `sweetfb_trace`, `sweetfb_layerlog`, `sweetfb_frameinfo`, `sweetfb_copythreads`, `sweetfb_nowait`, `sweetfb_relbuf`, `sweetfb_cav`, `sweetfb_rate`, `sweetfbcrop`, `sweetfbdump`, `sweetfbstats` | `0` | `xnu:iokit/Kernel/arm/SweetFramebuffer.cpp:703-761,1293,1686,1918-1984`, `starlte_warm.c:535-536` | Display pipeline bring-up experiments & frame loggers | **Remove** dead A/B knobs (`fb_flip`, `sweetfbdump`); **Keep** `sweetfb_dpp` (until permanent) |
| `stargpu`, `stargpu_mv`, `stargpu_cool`, `stargpu_selftest`, `sbpv`, `perfmap`, `sgu_*` (17 keys), `sbmtl`, `sbgl`, `sbm_*` (5 keys) | `stargpu=2`, `sgu_*` defaults | `xnu:bsd/dev/starlte_gpu.c:216,1702,2446-2512,2821-3046`, `StarbiteAccelerator.cpp:39`, `StarbiteMali.cpp:351-1355`, `bsd_init.c:519` | GPU kjob queue tuning, Metal/PanVK mode (`sbgl=0` in `starlte-rc.txt`, `sbmtl=1` in `starlte-fast.txt`) | **Audit after perf lands**; promote settled `sgu_*` defaults & drop one-off bring-up knobs |
| `cpufreq_gov`, `cpufreq_gov_*` (5 keys), `gov_*` (9 keys), `ocp_guard*`, `m3off`, `m3off_auto`, `sweetm3unpin` | `cpufreq_gov=0` (cmdline `=1`) | `xnu:bsd/dev/hakios.exynos_cpufreq.c:1874,2251-2293`, `sweet_m3off.c:137`, `sweet_a64e.c:720` | Exynos 9810 DVFS governor, M3 hotplug & OCP guard | **Keep** policy/debug overrides; **Make permanent** `cpufreq_gov=1` on `STARLTE` |
| `tmu`, `tmu_poll`, `tmu_log`, `tmu_stop`, `thermgov`, `thermgov_*` (6 keys) | `tmu=0`, `thermgov=0` | `xnu:bsd/dev/hakios.exynos_tmu.c:441-495,647-659` | Exynos TMU polling & thermal governor (`scion-kernel` has `tmu_enable`, `tmu_ungate`, `tmu_batt_stop` too) | **Keep** `tmu` / `thermgov` mode switch; remove fine-grain test overrides once tuned |
| `sweetchg`, `sweetafc`, `sweetchg_drain`, `sweetbattery`, `sweetfg` | `0` | `xnu:bsd/dev/starlte_charger.c:549-557`, `SweetBattery.cpp:411-420` | Battery/charger/AFC9V control | **Keep** (`sweetchg`, `sweetafc`); consolidate `sweetbattery`/`sweetfg` |
| `sweetwarm`, `sweetwarm_smp`, `sweetwarmed` | `0` | `xnu:bsd/dev/starlte_warm.c:974-982` | Warm restart state checkpoint/restore | **Keep** during bring-up; gate behind one switch |
| `sweethalt`, `sweetreboot`, `sweetwdog`, `sweetdumpfile`, `herolog`, `ufsrootoff`, `ufsrootlen`, `ufscache`, `ufswait`, `ufsmulti`, `scionup` | `0` (`sweetreboot=86400` in cmdline) | `xnu:bsd/dev/herolte_ufs.c:454-455,1073,1341-1891` | Watchdog/reboot timers, persistent log, UFS geometry | **Keep** `sweetwdog`/`sweetreboot`/`ufs*`; split out of UFS driver |
| `sweetc2`, `sweetc2dry`, `sweetc2cpu`, `sweetc2max`, `sweetc2delay`, `sweetc2log`, `sweetc2flags`, `sweetprof_us` | `0` | `xnu:osfmk/arm64/sweet_c2.c:787-809`, `sweet_prof.c:155` | C2 idle state & timer profiler bring-up | **Remove** `sweetc2dry`/`sweetc2cpu`; keep master `sweetc2` |
| `startouch`, `startouch_ms`, `startouchpwr`, `starcpu`, `sweetswipe` | `startouch=0` (`sweetswipe=4` in `starlte-8core`) | `xnu:bsd/dev/starlte_touch.c:319,730,1154-1165` | Touch polling/power, CPU dump, synthetic swipe script | **Make permanent** touch on `STARLTE`; **Remove** `sweetswipe` & `starcpu` once stable |
| `startop`, `starsmpprobe`, `sweetsample`, `smpburst*` (4 keys) | `startop=1`, `sweetsample="SpringBoard,backboardd"` | `xnu:bsd/dev/starlte_smp.c:188,458`, `sweet_sample.c:69,133-241` | Default-on SMP top & 60s userspace stack sampler | **Change default to 0** (opt-in only) |
| `usb_gadget`, `usb_muic`, `rtc_pmic`, `sboverlay`, `scion_guard`, `sweetepoch` | `usb_gadget=5` in cmdline | `xnu:bsd/dev/starlte_{muic,rtc,overlay,guard}.c` | USB serial console, PMIC RTC, guard pages, overlay | **Keep** (`usb_gadget`, `rtc_pmic`, `sweetepoch`) |
| `sdprobe`, `sdhold`, `sdbench`, `sdlog`, `sdhs`, `sdrw`, `sdroot`, `sddiv`, `sdfifo32` | `0` | `xnu:bsd/dev/starlte_sd.c:341-1677` | microSD probe/clock/bench/dump toggles | **Remove** bring-up bench switches (`sdbench`, `sdhold`, `sdprobe`); keep `sdroot`/`sdrw` |
| `wifi`, `wifi_*` (17 keys), `sta_rejoin`, `brcmfmac` | `sta_rejoin=3`, `wifi_noise=1` in `starlte-rc.txt` | `drivers/wifi/*.c`, `xnu:bsd/dev/starlte_wifi.c:109-321` | `brcmfmac` bring-up step/trace/pause flags | **Remove** single-experiment `wifi_step`/`wifi_new`/`wifi_pause`/`wifi_fine` after stabilization |
| `panel*` (5), `fb_psr`, `dpu_probe`, `cam_s9*`, `cam_rear*`, `cam_af*` (12), `abox*` (19), `cp*` (14), `shub*` (16), `bt*` (12) | Mostly `0`; `cam_s9_cached=1` in `starlte-rc.txt` | `drivers/{display,camera,audio,modem,input,bluetooth}/**` | Per-step hardware bring-up harnesses (`<subsys>_step`, `_only`, `_pause`, `_watch`) | **Standardize** bring-up step harness behind `<subsys>_debug=` or compile out in release |
| `sweetacl`, `sweeteacces`, `sweetappsandbox`, `sweetatpath`, `sweet_extkit_unsigned_cache`, `sweetinject`, `sweetmemscale`, `sweetcrashimg`, `sweetcrashterse`, `sweetquiet`, `sweetmsg`, `sweetfast`, `sweetscan`, `sweet_sr_spec`, `sweet_vmlog`, `extra_ram*` | Varies (`sweetacl=1`, `sweetmemscale=4`, `extra_ram=1` in cmdline) | `xnu:bsd/kern/{bsd_init,kern_exec,kern_exit,kern_memorystatus,kern_proc,sweet_amfi}.c`, `osfmk/` | iOS userspace bring-up compatibility, injection, swap scaling, extra DRAM banks | **Keep** `sweetinject`, `sweetmemscale`, `extra_ram*`, `sweetacl`; **Remove** `sweet_vmlog`/`sweetmsg` |
| `herofg`, `herogpu`, `herotouch*`, `a5gpu`, `a5keys`, `a5log`, `a5touch*`, `a5fb_*` | `0` | `xnu:bsd/dev/{herolte_*,a5xelte_*}.c`, `A5XELTEGPU.cpp:268`, `SweetFramebuffer.cpp` | Legacy S7 / A5 hardware switches | **Remove** dead S7/A5 switches once legacy files are retired |
| `ufs`, `ufs_native*` (17 keys), `abl_fdt`, `lga_*` (5 keys), `adreno*` (12), `mfc*` (5), `virtio_*` (10), `modem*` (20), `apfs_check` + 12 subkeys, `adsp*` (7) | `0` | `scion-kernel/drivers/**` | Qualcomm/Pixel-10/QEMU drivers (`drivers/map` + `FRANKEL`) | **Keep** within their respective non-`STARLTE` profiles |

### 5.2 Sysctls (`SYSCTL_*` under `kern.hakios.*`, `kern.*`, `security.mac.*`)

- **`kern.hakios.*` telemetry & control** (`xnu` + `scion-kernel`):
  - Thermal (`hakios.exynos_tmu.c:136-147,295-306`): `temp.{big_mc,little_mc,g3d_mc,isp_mc,max_mc,hottest,sensors,reads,battery_c}`, `thermal_max_mc`, `thermgov.{mode,changes}` — **Keep** (consolidate duplicate `temp.max_mc` / `thermal_max_mc` with `hakios.thermal_provider.c:71-77`).
  - Power/CPU (`hakios.exynos_cpufreq.c:490,1854`, `starlte_c2.c:39`, `starlte_charger.c:162-163`): `gov_policy`, `m3off_stats`, `c2.stats`, `chg_mode`, `chg_afc` — **Keep**.
  - GPU/FB experiments (`starlte_gpu.c:1105-1107,1275,1705`): `sweetfb_trace_go`, `sweetfb_dpp`, `sgu_dsball`, `sbpv` — **Remove** experiment toggles once defaults settle.
  - Storage/SD/UFS (`hakios.ufs.c:306-389,1926-1928`, `hakios.ufshc.c:466-480`, `hakios.exynos_sd.c:304-308`, `hakios.apfs_check.c:1780`): `ufs_*`, `ufs_native_*`, `var_save`, `var_busy`, `sdcard*`, `kern.hakios_switch_root` — **Keep** operational counters/controls; prune bring-up counters.
  - Camera/Sensors/Modem/USB/BT (`hakios.ak737x.c:203-209`, `hakios.exynos_camera*.c:3041-3313,497`, `hakios.exynos_camera_rear.c:1005-1013`, `hakios.shannon.c:378-380,1932`, `hakios.dwc3.c:393-399,1452-1455`, `hakios.bcm4361_bt.c:1560`, `hakios.mpss.c:5135-5148`): **Keep** state/cellular readouts; **Remove** manual injection sysctls (`camera_selfread`, `sensors_selfread`, `devsh`, `go`) in production builds.
- **Root `kern.*` sysctls outside `kern.hakios.*`** (`herolte_ufs.c:1384,1475-1479`, `starlte_touch.c:812`, `starlte_warm.c:964-966`): `kern.sweethalt_test`, `kern.sweetwdog_*`, `kern.sweet_first_present`, `kern.sweetwarm_{go,dry}` — **Move under `kern.hakios.*`** for namespace consistency, and **delete** `starlte_usbcon.c:171` duplicate `SYSCTL_NODE(_kern, OID_AUTO, hakios, ...)`.
- **`security.mac.amfi.*` & `hw.*`** (`sweet_amfi.c:737-744`, `kern_mib.c:1196-1197`): `developer_mode_status`, `developer_mode_resolved`, `hw.features.allows_security_research`, `hw.optional.bmi{1,2}` — **Keep** (required by iOS userspace).

### 5.3 Userland / Metal Environment Variables (`getenv`)

- **Metal2 / HotMetal2** (`tools/ios27/metal2/*` and `userland/src/metalvk/*`): `SWEET_MTL2_CONSOLE` / `HOT_MTL2_CONSOLE`, `SWEET_MTL2_LOG_PIPELINES` / `HOT_MTL2_LOG_PIPELINES`, `SWEET_MTL2_DRAWNOTE`, `SWEET_MTL2_SKIPLUMA`, `SWEET_MTL2_FBPROBE`, `SWEET_MTL2_YCCPROBE`, `SWEET_MTL2_YCCFLAT`, `SWEET_MTL2_YCC_KEEP`, `SWEET_MTL2_PASSLOG{,_RATE,_CBS,_LINES}`, `NMB_DEVICE_BASE_NSOBJECT`, `HAKIOS_METAL_TRACE`, `HAKIOS_METAL_STRICT`, `HAKIOS_VK_ICD`, `METAL_TRI_STEPS` — **Drop `HOT_MTL2_*` aliases**; gate probe headers behind compile-time `#ifdef SCION_METAL_DEBUG` once bring-up finishes.
- **`mali-metal/` *(off-limits)***: `MM_VERBOSE`, `MM_LOG_FILE`, `MM_SKIP_PIPELINES`, `MM_NO_LOAD_HYGIENE`, `MM_NO_PASS_DSB`, `MM_IDLE_TRIM_MS`, `MM_WATCHDOG_S`, `MTL2_NATIVE_FAILED_EXIT`, `MM_PIPELINES_*`, `MM_TEST_*`, `MM_GUARD_*` — **Audit after active PRs merge**.
- **DRM / GL / CA / Camera**: `STARBITE_DRM_{FENCES,KMADVISE,LEAKS,SEQ,STATS,SYNC,TRACE}` (`tools/ios27/mesa-ios/starbite-drm/`), `SBGL_FULLHASH` (`ca-gpu/hakios/eagl.c:672`), `SBCA_EDR` (`userland/src/sbca.c:1017`), `GFX_ERRORS`, `GFX_SHARE` (`userland/src/gfx/`), `HAKIOS_CAMERA_NO_TELE_ZOOM` (`camera_device.c:455`), `HAKIOS_ISP_SLOW` (`camera_isp.c:771`), `MEIF_SERIAL` (`gnsstool.c:768`), `LOCTOOL_SHOW` (`loctool.m:40`) — **Keep** test-harness vars (`MM_TEST_*`, `STARBITE_DRM_STATS`); **Remove** one-off debug toggles (`LOCTOOL_SHOW`, `GFX_ERRORS`).

---

## 6. Proposed Target Structure

### 6.1 Concrete Directory & Header Layout (`xnu` + `scion-kernel`)

In `scion-kernel` (`drivers/` stays the single source of truth; `xnu` consumes via `profiles/ios-27.copy` or stops keeping diverged copies):

```text
xnu/bsd/dev/scion/                    # Scion-owned XNU kernel drivers, organized by subsystem (replaces flat bsd/dev/starlte_* / herolte_* / a5xelte_*)
  core/
    scion_klog.c                      # Unified persistent log ring + crash dumper (extracted from herolte_ufs.c + a5xelte_emmc.c)
    scion_power_ctl.c                 # sweetwdog / sweethalt / sweetreboot / warm-restart orchestration (extracted from herolte_ufs.c + starlte_warm.c)
  exynos9810/
    exynos_acpm.c                     # Extracted from starlte_touch.c + hakios.exynos_acpm_dvfs.c (single owner of APM mailbox, PMIC SPEEDY, DVFS fvmap)
    exynos_smp.c                      # Renamed/trimmed from starlte_smp.c (SMP bring-up & recommended cores only; profiler metrics live in sweet_prof.c)
    starlte_s6sy761.c                 # Touch I2C driver ONLY (trimmed starlte_touch.c)
    starlte_sd.c                      # DW-MMC microSD driver ONLY
    starlte_muic_chg.c                # MAX77705 MUIC + charger + AFC + fuel gauge behind shared muic_bus_lock
    starlte_rtc.c                     # S2MPS18 PMIC RTC
    starlte_wifi_fw.c                 # Extracted firmware loading helpers (from starlte_wifi.c + starlte_fw.c)
    starlte_gpu.c                     # *(off-limits now)* later split into starlte_gpu_{core,mmu,kjob,dvfs}.c
  legacy/                             # *(gated by CONFIG_SCION_LEGACY, off for STARLTE)*
    herolte_*.c, a5xelte_touch.c, a5xelte_keys.c

xnu/bsd/sys/                          # Public inter-driver kernel interfaces (1 responsibility per header):
  hakios.xnu.h                        # Existing XNU seam (ml_io_map, kvtophys, IOSleep, delay, kernel_sysctlbyname, loader_*) — MUST be included instead of externs
  hakios.log.h                        # Leveled SCION_LOG_{ERR,WARN,INFO,DBG}(subsys, fmt, ...) + hakios_say compat macro
  hakios.mmio.h                       # New: shared mmio_read{32,64} / mmio_write{32,64} / mmio_rmw32 helpers with explicit barriers
  hakios.clk.h                        # New: uniform Exynos CMU clock gate/divider helper contract
  hakios.physmap.h                    # Existing WC / cached IOMemoryDescriptor DMA mapper
  hakios.exynos9810_soc.h             # Checked into xnu or synced cleanly: ALL S9 physical block bases (CMU/PMU/APM/PINCTRL/SD/DPU/G3D)
  hakios.exynos9810_mem.h             # Reconciled S9 carveout memory map (single source of truth, resolving 0xD8000000)
  hakios.exynos_acpm.h                # Public ACPM IPC, PMIC R/W, and DVFS interface (implemented by exynos_acpm.c)
  hakios.charger.h                    # New: shared `struct starlte_chg_report` + temp/battery accessors (used by charger, TMU, SweetBattery)
  hakios.klog.h                       # New: crash log / snapshot / usb_tap interface (removes starlte_usbcon/a5xelte_emmc cross-calls)
  hakios.sweet_speed.h                # New: named bit constants for `sweet_speed_flags()` (moving off `osfmk/arm64/sweet_a64e.c` magic numbers)

scion-kernel/
  drivers/core/                       # Host-testable C utilities (`crc32` host shim, strict dev, stubs)
  userland/src/                       # Single canonical MetalVK & EAGL sources (retiring duplicate tools/ios27/metal2 + 18 runtime patches)
  tools/tests/ + mali-metal/tests/    # Host unit tests (`make test`) for config/boot-args, guard CRC, thermal governor, AIR/encoder
```

### 6.2 Logging Macro & Test Conventions

- **Consistent logging macro (`hakios.log.h`)**: Keep `hakios_say` / `say` as legacy alias while introducing leveled `SCION_LOG(level, tag, fmt, ...)` backed by one rate-limited helper, with `DBG` compiled out or defaulted off unless `<tag>_debug=1` (solving the `startop=1` / `sweetsample` / `SweetFramebuffer` 400-line spam problem).
- **Host tests (`make test`)**: Pure logic modules (`starlte_guard.c`, `starlte_overlay.c` validators, `drivers/power/exynos/thermal/hakios.thermal_gov.h`, `tools/boot-args.py`, `tools/drivers-check.py`, `mali-metal/tests/`) run on Linux CI hosts with stubbed MMIO/XNU headers (`-DSCION_HOST_TEST`). Hardware register/IRQ drivers require on-phone verification.

---

## 7. Ordered Plan of Small Behaviour-Preserving PRs

> **Rule**: Pure file moves/renames stay separate from code edits; every PR stays `< ~400` changed lines with one theme. Items marked **[OFF-LIMITS NOW]** wait until active performance PRs merge.

| Order | Repo | PR Theme | Behavior Preserving? | Verification (`CI` vs `Phone`) |
| --- | --- | --- | --- | --- |
| **1** | `scion-kernel` | Add missing `#ifndef` include guards on 4 standalone headers (`hakios.ufshc.lga.h`, `sbca_warmup.h`, `xnuloader/{platform,scion_splash_logo}.h`); remove 3 stale `tools/provenance.allow` lines (`L13,L18,L19`) | Yes | **CI only** (`check.yml`: `provenance-check.py`, `drivers-check.py`, kernel build) |
| **2** | `scion-kernel` | Deduplicate `drivers/map` sync loop between `xnu/apply.sh` & `xnu/apply-series.sh`, fix `"apply.sh:"` typo, use `mktemp` in `tools/ios27/metal/rust.sh` | Yes | **CI only** (`bash -n`, `check.yml`) |
| **3** | `scion-kernel` | Sync stale `ci/github-check.yml` with `.github/workflows/check.yml` (or point `ci/` to reusable workflow); update `tools/boot-args.py` to scan `ios-27` fork too | Yes | **CI only** (`python3 -m py_compile`, `boot-args-test.py`, `check.yml`) |
| **4** | `xnu` + `scion-kernel` | **Dead code & duplicate `extern`/include cleanup**: remove dead `hakios_panel_brightness` & duplicate `SYSCTL_NODE(_kern, OID_AUTO, hakios)` in `starlte_usbcon.c`, update stale `"iOS 16"` banner in `starlte_smp.c`, deduplicate same-file `extern`s (`herolte_ufs.c`, `sleh.c`, `sweet_early.c`), add `#ifndef` guard in `starlte_gpu_tri.h` | Yes | **CI** compiles `kernel-s9-ios27` (`fork_commit` bump); smoke boot on **Phone** optional |
| **5** | `xnu` | **Replace 4 private CRC-32 implementations** (`starlte_overlay.c`, `starlte_guard.c`, `starlte_warm.c`, `a5xelte_emmc.c`) with `<libkern/crc.h>` (`crc32()`) (retaining `#ifdef SCION_GUARD_HOST` host helper) | Yes | **CI** + host test (`xnu-guard`) + **Phone** warm-restart/overlay smoke |
| **6** | `xnu` | **Header hygiene wave 1**: introduce `<sys/hakios.charger.h>` (`struct starlte_chg_report`), replace ad-hoc `ml_io_map`/`IOSleep` `extern`s with `#include <sys/hakios.xnu.h>` across untouched `bsd/dev/` files | Yes | **CI** (`kernel-s9-ios27` compile) |
| **7** | `xnu` | **Locking & safety fixes**: fix `tap_lock()` return-value ignore in `starlte_usbcon.c`, synchronize `report` & `k_temp_dc` and bound `afc_ask()` busy-spin in `starlte_charger.c`/`starlte_muic.c`, fix `starlte_wifi.c` leak past `WIFI_FILES_KEPT` | Behavior fix (preserving nominal path) | **CI** + **Phone** (USB console, AFC charger, Wi-Fi connect) |
| **8** | `scion-kernel` + `xnu` | **Reconcile `0xD8000000` memory-map conflict** & split/sync diverged `hakios.exynos_{cpufreq,tmu,dpu}` + `hakios.max77705_charge.h` (single source of truth) | Needs verification per diff | **CI** + **Phone** (camera, display, thermal, cpufreq boot) |
| **9** | `xnu` | **Name `sweetspeed` magic bits**: extract all 29 bits into `<arm64/sweet_speed.h>` and replace decimal literals in 12+ files | Yes | **CI** + **Phone** (boot with `starlte-rc.txt`) |
| **10** | `xnu` | **Default-off hot-path noise**: set `startop` & `sweetsample` defaults off, gate `starlte_ufs_heartbeat` behind debug flag | Tunable change | **CI** + **Phone** (idle power/log check) |
| **11** | `xnu` | **De-tangle ACPM / power / klog ownership**: extract `exynos_acpm.c` out of `starlte_touch.c` (+ delete `hakios.exynos_acpm_dvfs.c` trampoline), extract `scion_klog.c` & `scion_power_ctl.c` out of `herolte_ufs.c`/`a5xelte_emmc.c`, retire dead `herolte_{gpu,touch,battery}`/`a5xelte_touch` from `STARLTE` build | Yes | **CI** + **Phone** (touch, DVFS, PMIC RTC/SD, reboot/wdog) |
| **12** | `scion-kernel` | **Retire 18 Metal2 runtime patches & duplicate userland copies**: land `tools/ios27/metal/patches/*.diff` directly or unify `userland/src/metalvk/` vs `tools/ios27/metal2/`, `userland/src/eagl.c` vs `ca-gpu/hakios/eagl.c`, and factor shared Exynos camera probe (`hakios.exynos_camera{,_star2}.c`) | Yes (per split PR) | **CI** (`metal-bundle` build) + **Phone** (SpringBoard + Camera) |
| **13** | `xnu` + `scion-kernel` | **[OFF-LIMITS NOW] Deferred cleanup** of `mali-metal/` (`objects.c`, `encoder.c`), `starlte_gpu.c`, `SweetFramebuffer.cpp`, `StarbiteMali.cpp`, `userland/src/{HakiosMetalCA.m,audio_plugin.c,camera_*}` once open PRs land | Wait for active work | **CI** + **Phone** (Metal/GL benchmarks & UI) |

---

## 8. Progress on Steps 7–13 (11–12 December 2026; the fourth shift's state is at the end of this section)

The step numbers are the rows of §7. The prototype mismatches and per-driver headers come from §3.2 and are listed last.

Class **A** = mechanical: identical build output expected, verified by a build compare or byte identity of the inputs. Class **B** = changes behaviour and needs a phone boot before merge. Charger work also needs the owner present.

| Step | State | Pull requests |
|---|---|---|
| **7** Locking & safety | Fixes written for usbcon, charger and Wi-Fi. usbcon (#94) and Wi-Fi (#96) merged 12 Dec (scion/xnu-12377 493c9c1d) after phone 1 passed both (image X9496dsh, results on the PRs); the charger fix (#95) still waits for the owner. The MUIC busy-spins under `muic_bus_lock` (`afc_ask()`'s 3 s, `delay(50000)` ×61) are **not** changed: they are charger timing, and that needs the owner present | xnu **#94** (B, usbcon tap lock: owner CPU in the lock word, same-CPU nesting, panic bypass, drops counted in `kern.hakios.usb_tap_dropped`); xnu **#95** (B, owner-present only: charger `report` published whole under a leaf spin lock, `k_temp_dc` written atomically; no limit, register or timing change); xnu **#96** (B, Wi-Fi firmware files kept in a list, one read per name, no unbounded re-read past 12 names, no duplicate on a race) |
| **8** `0xD8000000` memory map | Done (docs); the `cpufreq`/`tmu`/`dpu`/`max77705` divergence in the same row is not touched yet. There are **two** tables, not one conflict. scion-kernel's is the UEFI loader's: camera at 0xD8000000. xnu's `bsd/sys/hakios.exynos9810_mem.h` is the iOS 27 S-Boot path's: display carve-out 0xD8000000-0xDFFFFFFF, camera at 0xDE000000. `ios-27.copy` does not copy scion-kernel's, so the shared camera driver already uses the right one. Only its comments, conf help and docs gave the wrong number | scion-kernel **#581** (A, comments/docs only; `.c` line counts unchanged so `__LINE__` is unchanged) |
| **10** Diagnostics default off | Done: xnu #97 merged 12 Dec (scion/xnu-12377 83eb0f5d) after phone 1 passed both tests (12 min idle quiet; `startop=1 sweetsample=SpringBoard ufshb=1` brings all three back). `ufshb` is in the boot-arg catalogue; `boot-metrics.py` says to add `startop=1` when a log has no STARLTE TOP lines | xnu **#97** (B: `startop` default 0, or on with `sweetspeed&16384`, whose profiler reports through it; `sweetsample` off unless it names processes; UFS heartbeat only with the new `ufshb=1`. Catalogue entry for `ufshb` goes with the pin bump) |
| **11** Split `starlte_touch.c` / `herolte_ufs.c` | **In review.** Pure moves, one PR per file, no logic edits. A file split across translation units changes LTO's inlining and layout, so the build compare is per function. Done on 12 Dec for both: the moved functions compile to the same code; what changes is that the old file's statics, once inlined into their callers, are now calls (`st_thread`, `starlte_return_to_recovery`, `herolte_log_thread`), and the callees add up to what was inlined. The persistent log (`herolog`) is out too: xnu **#107** (merged 12 Dec, 815a5526; `herolte_ufs.c` 1482 → 1261, `bsd/dev/herolte_log.c` 290 lines, private `herolte_ufs_priv.h` with four accessors; compare on the PR: nm exactly the expected adds and removes, the moved code identical, 6 expected size changes). Still to do: §7's other parts of this step: the `hakios.exynos_acpm_dvfs.c` trampoline, a5xelte_emmc's power control (after xnu #91), and dropping dead `herolte_*`/`a5xelte_touch` from the STARLTE build (class B: it changes what is linked) | xnu **#98** (A: the ACPM client, 369 lines, out of `starlte_touch.c` (1161 → 838) into `bsd/dev/starlte_acpm.c`, private `starlte_acpm_priv.h`; moved text identical except 5 `static`s dropped, renames, one accessor). xnu **#99** (A: the S9's resets, pmsg ring and watchdog, 581 lines, out of `herolte_ufs.c` (2015 → 1482) into `bsd/dev/starlte_reboot.c`; public `<sys/hakios.starlte_reboot.h>` for `starlte_pmsg_note/append`; the HEROLTE build keeps its printf-only `starlte_reboot_recovery`) |
| **12** Retire the 18 Metal2 patches | Done | scion-kernel **#582** (A: patches applied in-tree, byte-identical `.mm` inputs; `mk-bundle27.sh` interface kept, `NOPATCH` refused; tests rewritten to check the source; `bundle-patches-test.sh` removed; `NativeBridgeMetalFrontend.mm`'s real size, 3413 lines, now counted) |
| **13** GPU / framebuffer files | **Declarations done** (12 Dec, fourth shift); the file splits are not started. The vsync work had landed, so the three headers of the plan below were written against the tree as it is: 51 `extern`s and in-file prototypes in nine files became includes. Build compare by the merger: 0 of 52,708 functions differ with immediates masked; merged as scion/xnu-12377 8893187a; the pin and the allow-list shrink (375 → 324) are scion-kernel #660. xnu drafts #77/#79/#80 are still open drafts and were not touched: #133 changes other lines of the same files | xnu **#101** (`<sys/hakios.starlte_gpu.h>` for `starlte_gpu_probe`); xnu **#133** (A, declarations only: `<sys/hakios.starlte_gpu.h>` and `<sys/hakios.herolte_gpu.h>` extended, new `<sys/hakios.sweet_fb.h>`; `SweetFramebuffer.cpp`, `StarbiteMali.cpp`, `SweetHID.cpp`, `starlte_gpu.c`, `herolte_gpu.c`, `starlte_touch.c`, `starlte_warm.c`, `hakios.exynos_tmu.c` and `frankel_stubs.c` include them) |
| §3.2 Prototype mismatches + per-driver headers | Done; merged 11 Dec (scion/xnu-12377 22820ae6, pinned by scion-kernel #585) | xnu **#92** (A, 7 mismatches: `IODelay`, `processor_avail_count`, `cpu_to_processor`, `thread_bind`, `thread_block` declared once in `<sys/hakios.xnu.h>`; local `void *` stand-ins gone). xnu **#93** (A, 13 per-driver public headers in `bsd/sys/hakios.<driver>.h` with guards and a contract comment; every cross-driver `extern` in a `.c` replaced by an include). xnu **#100** (A, declarations only: `<arm64/sweet_a64e.h>` and `<arm64/sweet_prof.h>`, so the A64e emulator's and the profiler's tables, structs and hooks are declared once instead of in `sleh.c`, `sweet_a64e.c`, `sweet_prof.c`, `starlte_smp.c`, `processor.c` and `sched_prim.c`; a `_Static_assert` ties `SM3R_N` to the header; build-compared on 12 Dec against 22820ae6: `nm` identical, the only code changes are 64 `MOVZ` `__LINE__` immediates in 50 functions. The first build failed on an include placed after its first use, which is why each of these PRs is built before merge). xnu **#101** (A: `<sys/hakios.{starlte_gpu,herolte_gpu,herolte_touch,a5xelte_touch}.h>`; IOKitBSDInit's own declarations of those probes gone, each driver checked against its header). Still to do: the start functions of scion-kernel drivers (`hakios_exynos_tmu_start`, `_dpu_boot_probe`, `_shannon_init`, `_shannon_quiesce`): headers in scion-kernel first, next to the driver in `drivers/map`; the camera, sensor-hub, Bluetooth and audio starts, whose headers exist but need scion-kernel's SoC headers to parse in C++; `hakios_extra_ram_canary_start` (osfmk); `starlte_smp.c:188`'s `sweet_prof_init` (after xnu #97); `a5xelte_emmc.c` (after xnu #91); `frankel_stubs.c`. Many of the symbols `frankel_stubs.c` stubs have no header at all (`sweet_log_append`, `sweet_ufs_rootdev`, `sweet_spmi_*`, `starlte_gpu_user_*`), and no build CI runs compiles it, so it waits for the headers of the files it stands in for. **Third shift, 12 Dec:** xnu **#108** (merged; the bsd/ externs become includes; `<sys/hakios.starlte_overlay.h>`, `<sys/hakios.starlte_guard.h>`), **#109** (merged, d9fedccf; `<pexpert/arm64/sweet_gic.h>`, `<kern/sweet_diag.h>`, `<console/sweet_console.h>`), **#110** (in review; `<sys/hakios.exynos_tmu_driver.h>`, `<sys/hakios.exynos_dpu.h>`, `<arm64/hakios_extra_ram.h>`, `hakios.exynos_acpm.h` exported, copy_cas and the memorystatus line and panic hook into existing headers). Each was compared on the mini: `nm` identical, code identical except `__LINE__` immediates. **The guard:** scion-kernel **#607** adds `tools/extern-check.py`, run by CI. Every `extern` in a `.c`/`.cpp`/`.m`/`.mm` of `drivers/`, `socs/` or the lines the fork adds to Apple's XNU must be listed in `tools/extern-check.allow`, and the list only shrinks. It had 429 entries at 98146001 (217 fork, 212 here); after #108–#110, 163 fork entries remain. **What remains, and why:** (a) XNU's own functions and variables with no header a Scion file may include (`ml_io_map`, `thread_bind`, `proc_selfpid`, `kvtophys`, `mdevlookup`, ...): about half the list. They stay until XNU has such a header, and that is not a cleanup change. (b) The GPU and framebuffer files (`starlte_gpu.c`, `SweetFramebuffer.cpp`, `StarbiteMali.cpp`, the `sweet_fb_*` users): hands off while scion-p2-vsync works there, see the Step 13 plan. (c) The starts and quiesces of the drivers scion-kernel copies in (`hakios_shannon_init/quiesce`, `hakios_usb_gadget_quiesce`): their headers belong next to the drivers in scion-kernel and must be added to `ios-27.copy`, one PR in each repository. (d) IOKitBSDInit's camera, sensor-hub, Bluetooth and audio starts: their headers pull in scion-kernel SoC headers that do not parse in C++. (e) Legacy boards (`HEROLTE`/`A5XELTE`/`SWEET`/`FRANKEL`: `sweet_fast_map`, `a5xelte_*`, `frankel_stubs.c`), which no S9 build compiles. (f) `starlte_boot_line` (pexpert reads osfmk's buffer; it needs a pexpert-visible header). (g) In scion-kernel's own `drivers/`, 212 entries, mostly `hakios_image_file`, `mdevlookup`, `loader_log_line` and the console hooks in `hakios.dwc3.c`. These are a driver-header pass of their own. |

**Step 5 (CRC-32), 12 December.** xnu #91 (the four private CRC-32 copies replaced by `<libkern/crc.h>` `crc32()`) merged as 6ad4a793 after phone test 7 on phone 1: (a) a warm restart with `sweetwarm=1 cpus=1` whose loader accepted the `crc32()` record, (b) no guard trip, (c) the overlay line as before, (d) root on ufsroot0 and SpringBoard up. Pinned by scion-kernel #576, then 493c9c1d (#94, #96).

**Build compare.** Run on 11 December for #92 + #93 (d42c153c against 22820ae6), as an incremental build in a separate kernel tree on the mini. The machine code is identical except for `__LINE__` values: 9 `mov wN, #line` immediates in panic and assert paths, the same line numbers in `__assert`, and the `_<line>` suffix of 58 local symbol names. `__CTF` and the UUID differ just as much between two builds of one commit, so they are build noise. Full figures on xnu#93. Do not APFS-clone a built `build/dxb-12377`: its makefiles and dependency files hold absolute paths into the source tree, so an incremental build in the clone reads the original's headers. Make a fresh tree instead: a clone of scion-kernel plus an APFS clone of `xnu-deps/build`.

**Step 13 plan** (for when xnu #77/#79/#80 are settled). About 35 `extern`s connect the GPU and framebuffer files to one another and to their callers:

| Symbols | Defined in | Declared ad hoc in |
|---|---|---|
| `sweet_fb_hold_until`, `sweet_fb_first_present`, `sweet_fb_frames_shown`, `sweet_fb_last_surface()`, `sweet_fb_trace_event()`, `sweet_fb_trace_active()`, `sweet_fb_trace_go()`, `sweet_fb_cur_{x,y,seq}`, `sweet_fb_dpp_{want,rearm}`, `hakios_fb_scanned()` | `SweetFramebuffer.cpp` (some in `starlte_gpu.c`) | `starlte_gpu.c`, `herolte_gpu.c`, `starlte_touch.c`, `StarbiteMali.cpp`, `SweetHID.cpp` |
| `starlte_gpu_present_*()`, `starlte_gpu_user_{pending,seq,wait_seq,done}()`, `starlte_gpu_va_*`, `starlte_gpu_kept/leaked`, `starlte_gpu_quiesce()`, `starlte_gpu_thermal()` | `starlte_gpu.c` | `SweetFramebuffer.cpp` (×10), `StarbiteMali.cpp`, `starlte_warm.c`, `hakios.exynos_tmu.c` |
| `herolte_gpu_present_{slot,map,draw}()` | `herolte_gpu.c` | `SweetFramebuffer.cpp` |

1. Extend `<sys/hakios.starlte_gpu.h>` (from #101) with what `starlte_gpu.c` gives others: present, user-queue, quiesce, thermal, VA counters. Its users include it. Declarations only: class A, line-noise compare.
2. `<sys/hakios.herolte_gpu.h>` likewise for the three `herolte_gpu_present_*`.
3. A C header, `<sys/hakios.sweet_fb.h>` (`__BEGIN_DECLS`), for the `sweet_fb_*` symbols the BSD drivers and `SweetHID.cpp` use; `SweetFramebuffer.cpp` includes it, so its `extern "C" { ... }` definitions are checked.
4. Only then the splits of `starlte_gpu.c` (3100+ lines) and `SweetFramebuffer.cpp`, as pure moves behind those headers, one PR each, compared per function.

`hakios.exynos_tmu.c`'s `starlte_gpu_thermal` declaration goes with scion-kernel's tmu header (that file is synced from `drivers/power/exynos/`). (Done differently in #133: the fork's own `bsd/dev/hakios.exynos_tmu.c` includes `<sys/hakios.starlte_gpu.h>`.)

**Fourth shift (12 December): done, and what remains.**

| Item | State | Pull requests |
|---|---|---|
| Step 13, declarations | Merged (see the table above) | xnu **#133** |
| Appendix B2, one launchd job-set rule | In the merge train | scion-kernel **#653** (`fullroot/launchd_jobset.py`, used by the build step and by `speed/edit-s1.py`; unit test on synthetic plists, 17 broken variants each fail it) |
| Appendix B3, `scion_ci.py` | In the merge train | scion-kernel **#655** (`workflow.py`, `verdict.py`, `run_pages.py` split out; `scion-ci-test.py`, 31 broken variants each fail it; `ci` is now a sized tree of arch-check) |
| Appendix B1's leftovers | In the merge train | scion-kernel **#656** (SPDX lines; `swift-timebase.py` writes with the header it has already parsed) |
| Externs that repeat an included header | In review | scion-kernel **#662** (A: 14 lines in ten drivers; allow-list 375 → 361, 310 together with #660) |

*Externs still listed, and why* (310 once #660 and #662 are in):

1. **XNU's own functions with no header a driver may include** (`ml_io_map`, `thread_bind`, `proc_selfpid`, `cpu_broadcast_xcall_simple`, `kernel_thread_start_priority`, ...): about half the list. Not a cleanup change.
2. **scion-kernel drivers are copied into three kernel trees, each at its own pinned fork commit** (ios-16.5 745c2ea7, ios-26 296d251e, ios-27 edfe7a7e). An `extern` in a driver can become an include only if the header declares the function at *every* pin. `<sys/hakios.xnu.h>` has `thread_bind`, `cpu_to_processor`, `thread_block`, `kernel_thread_start`, `thread_deallocate`, `pmap_valid_page`, `ml_cpu_idle_time` and `cpu_number` only at the ios-27 pin: 20 lines in `hakios.exynos_m3.c`, `hakios.exynos_tee.c`, `hakios.mali.c`, `hakios.dwc3.c` and five other drivers wait for that alone. `hakios.dwc3.c` still declares the other drivers' console commands itself for the same reason: `<sys/hakios.starlte_touch.h>` and `<sys/hakios.sweet_fb.h>` exist only at the ios-27 pin, and `hakios.sta.h`, `hakios.cs47l93.h`, `hakios.exynos_abox.h`, `hakios.sensors.h` and `hakios.net.h` are missing at the ios-26 pin. Two ways out: pin the older profiles forward, or move the drivers' interface headers into this repository beside the driver (`drivers/map`, `profiles/ios-27.copy`) so that a header travels with its driver. The second is the better structure and is the plan for the shannon and dwc3 starts and quiesces; it was not started this shift. See also B9.
3. **`IOKitBSDInit.cpp`'s starts** (`hakios_exynos_camera_init`, `hakios_ssp_init`, `hakios_bcm4361_bt_init`, `hakios_cs47l93_init`, `hakios_exynos_abox_init`, `hakios_max98512_init`, `hakios_shannon_init`): their headers pull in the SoC register headers, which do not parse as C++. Fix: one small C-only header of start functions (`<sys/hakios.starts.h>`, `__BEGIN_DECLS`, no register includes) that both the drivers and `IOKitBSDInit.cpp` include. Not started.
4. **`SweetFramebuffer.cpp`** (14 left): `hakios_scanout_*`, `hakios_panel_brightness(_nits)`, `hakios_s6e3ha8_init`, `hakios_exynos_cpufreq_frame`, `sweet_console_muted`, `a5xelte_power_pressed_at`, `ml_io_map_wcomb`. The first four belong to the panel and governor headers (item 2's question, since those drivers are also built for the older trees). **`StarbiteMali.cpp`** (6): XNU internals (`thread_tid`, `get_bsdtask_info`, `bsd_getthreadname`, `current_uthread`, `pmap_set_cache_attributes`) and `sweet_memstat_gpu_client`.
5. `drivers/usb/hakios.dwc3.c` can include `<sys/hakios.sweet_fb.h>` for `hakios_fb_scanned` only under item 2's rule.

*Not started, with the reason:*

- **A2, the Metal frontend split.** `tools/ios27/metal2/NativeBridgeMetalFrontend.mm` is 3413 lines and 29 `@implementation`s. No open PR touches it now (#457 touches only the bridge's Rust file), so it is free. The seams, by line at d27474a: objects (`NBZeroStub`, `NBObject`, 126–208); resources (`NBBuffer`, `NBTexture`, `NBSurfaceFlushState`, 209–672); shaders and pipelines (`NBFunction`, `NBLibrary`, the two pipelines, sampler, depth-stencil, 673–971); events and fences (972–1105); the encoders (1106–1643); command buffer and queue (1644–2117); heap, residency set and binary archive (2118–2471); the device (2472–end). Order: one PR that only adds a private header with the `@interface`s and makes the shared file-statics external; then one move per seam. Each needs the bundle build on the Mac and a symbol compare of `StarbiteMetal`. Not started this shift for time: step 13, B2, B3 and the review came first.
- **A5, folding `speed/edit-*.sh` into `edit-s1.py`.** Design: a declarative table of steps, each one of five kinds (cache patch at an address with the expected old words, launchd job set, copy a library, set a plist key, move a file aside), and `edit-s1.py STEP... ROOT.img`. Proof of equivalence: run the old script and the new step on two APFS clones of one root image and compare the mounted trees; the source image stays read-only. APFS clones make the copies cheap, but the mini had 7 GiB free against a 6 GiB floor all shift, and each edit writes into its clone. Not started this shift: time first, the mini's disk second.
- **`check-root.sh` and `audio-bt/edit-launchd-audio-bt.py` still spell the `hakios-inject` rule themselves.** They should use `launchd_jobset.py` (#653); wait for #609, which edits the same lines.
- **`scion_ci.py`'s next seams** after #655: the GitHub status calls (`github.py`) and the log rotation and disk checks. Both talk to the outside, so they need a fake for a test; smaller gain than the parser had.

*Second look at the files over the ceiling* (lines at edfe7a7e; all pure moves, class A, compared per function):

| File | Lines | Seam | Note |
|---|---|---|---|
| `starlte_sd.c` | 1766 | (1) the host controller and card protocol, `rd()` to `sd_up_locked()` (157–974, about 820 lines) → `starlte_sd_host.c`; (2) the MBR and partition rules, `le32()` to `hfs_signature()` (1042–1297, about 255 lines) → `starlte_sd_part.c`; the block device, `rootdev` and probe stay | (2) parses what an SD card says about itself: it has no hardware access and should get a host test with hostile tables (overlapping, past the end, extended chains) when it moves |
| `herolte_ufs.c` | 1261 | the partition lookup, `ufs_find_partition()` and `hakios_ufs_read_partition()` (398–609, about 210 lines) → `herolte_ufs_part.c` behind the existing `herolte_ufs_priv.h` | Built for STARLTE, so the compare works. After it the file is about 1050 lines: SCSI transport, block device, init and probe, which belong together |
| `starlte_warm.c` | 967 | the slot and record format, `rd32()` to `warm_free()` (275–476) → a header-only `hakios.warm_slot.h` in scion-kernel with a host test | The format is shared with the loader, so a test of the parser against the loader's writer is worth more than the size |
| `herolte_gpu.c` | 1395 | the present path, `hgp_*` and `herolte_gpu_present_*` (960–1251) → `herolte_gpu_present.c`, which is exactly what `<sys/hakios.herolte_gpu.h>` declares | **Do not split yet:** no build of any kind compiles the HEROLTE configuration, so the move could not be checked. See B7 |
| `starlte_gpu.c` | 3375 | step 13's item 4: the `sgu_*` user queue, the present path and the bring-up are three files | Only after xnu #77/#79/#80 are closed or landed: #79 and #80 rewrite the present path |

---

## Appendix A. Second Pass: New Mess Since 10 December (11 December 2026)

Scope: what landed on `main` from 10 December, about 110 non-merge commits, plus `tools/`, `tools/ios27/fullroot/steps.d/`, shell helpers and docs. Most commits were `mali-metal/` work, which is off-limits and not audited. Highest priority first.

| # | Priority | Finding | Fix | Class |
|---|---|---|---|---|
| A1 | P1 | **The Metal frontend kept growing as patches on patches.** Three more `frontend-*.diff` landed on 10 Dec (`pipeline-log`, `surface-cache`, `texture-log`); `mk-bundle27.sh` was edited 6 times; two CI tests existed only to keep the diffs applying | Folded: scion-kernel #582 | A |
| A2 | P1 | **`NativeBridgeMetalFrontend.mm` is 3413 lines** with the patches in, against a ceiling of 800 and a recorded allowance of 2779. It mixes the device and queue, pipeline compile (`gCompiler`), texture/IOSurface handling, logging budgets and the native-driver switch | Split along those seams, one file per PR, after #582 merges and when no Metal work is in flight on it (check with the pass-merge agent). **Agreed with the pass-merge agent, not started.** It is one Objective-C++ file of about 60 file-static functions and 20 classes whose `@interface`s are local to it. A split first needs a private header of those interfaces, with the shared statics made external: a mechanical edit, but not a pure move, and only the bundle build on the Mac checks it. Order: the header PR, then one move per seam, each checked by the `metal-bundle` CI build and a symbol compare of `StarbiteMetal` | A |
| A3 | P3 | **About 40 backticked `tools/...` paths in the docs do not resolve in this repository** (about 100 counting all source paths). A first look shows that most are not stale. They are paths in other trees: Starbite's tree on the build Mac (`tools/metal2`, `tools/mesa-ios` in `docs/metal.md`), the device repositories, `mali-metal/tools/` (`gen-stubs.py`, `mesa-host.sh` in `NATIVE-METAL.md`), or the retired `scion-starlte` (`tools/fetch-firmware.sh`). Others are build outputs (`tools/ios27/fullroot/warm-*`). They read as if they were here. The docs with the most: `docs/two-bases.md` (10), `hakios-metal/README.md` (9), `docs/ios27/OCP.md` and `USB-FASTBOOT.md` (8 each). `docs-check.py` checks links only | Teach `docs-check.py` to resolve backticked repo paths, with an allow-list for other trees and outputs, so that the truly stale ones show up; then fix those. **#588** (in review) checks the 843 backticked `tools/` paths. The 46 that are not here are all listed in `tools/docs-paths.allow` with the tree they belong to. None was a stale path to a file of this repository | A |
| A4 | P2 | **Duplicated shell helpers.** `sha()` is defined 9 times in 3 variants (path argument vs stdin, full line vs hash only), 3 of the copies in `fullroot/` (`steps.d/81-m2v-cache.sh`, `82-mtl2-native.sh`, `mtl2-native-test.sh`). `die()` is defined 10 times. About 20 scripts carry their own `hdiutil attach`/`detach` dance (`tools/ios27/speed/edit-*.sh` ×8, `rootrw/`, `ca-gpu/`, `memtest/`, `keystore/`) | `tools/lib/sh/common.sh` (`die`, `sha256_of`, `with_image RW|RO IMG cmd`) sourced relative to the script. Start with `steps.d`, which already shares `feature.sh`. One family per PR. **Done:** `sha()` as `tools/lib/sh/sha256.sh` (#584); the raw-image attach/detach as `rawimg.sh` beside it in `tools/lib/sh/`, used by 6 of the `speed/edit-*.sh` (#586, in review; `edit-s1.sh`/`edit-p2.sh` after the daemons agent's PR). **Not done, on purpose:** `die()`. Its 10 copies are one line each, and each names its own script; a shared file would add a `source` line and a name variable to save nothing | A |
| A5 | P2 | **`tools/ios27/speed/edit-*.sh`**: 8 one-off root edits, 10–36 lines each, with hard-coded addresses that `UPDATING-IOS.md` lists as "b" items to redo for each iOS build | Fold them into one `speed/edit-root.py STEP ROOT.img` with a table of steps, or move them under `steps.d` if they are part of the standard root. Their attach/detach is now shared (#586). The fold itself waits: it can only be checked by running each edit on a root image on the Mac, and `edit-s1.sh`/`edit-p2.sh` are being changed by the daemons agent | A (same edits) |
| A6 | P3 | **`docs/ios27/NATIVE-METAL.md`** changed 19 times on 10 Dec and is 521 lines. It is part design document, part dated log, and still names patch files that #582 removes | Pass-merge agent's file: it has agreed to reword the patch names. Split the log out later | — |
| A7 | P3 | **`tools/arch-size.allow` grows in the same PRs that grow files** (that list "only shrinks"), and `tools/arch-check.py:35` still exempts `mali-metal/` | Make arch-check fail when an allowance rises without a note naming the PR; drop the `mali-metal/` exemption when that tree is open again. **#589** (in review: `arch-check.py --base`, CI passes the pull request's base). The `mali-metal/` exemption stays for now | A |
| A8 | P3 | **`profiles/ios-27.conf` was bumped 5 times on 10 Dec** by different PRs. Pin bumps race, and the boot-arg catalogue has to follow each one | One pin-bump PR per xnu fast-forward, as the merger now does. Write it up in `docs/xnu-fork.md` | — |
| A9 | P3 | `tools/ios27/metal2/build-starbite-metal.sh` (Starbite's original builder) cannot build the in-tree frontend any more (#582 makes it say so) | Delete it once nobody needs it for reference. **#587** (in review; no caller in the repository, CI or docs) | A |

**State (12 December, end of the fourth shift):** #582, #586, #587, #588 and #589 are merged, so A1, A3, A4's raw-image helper, A7 and A9 are done. A2 and A5 are no longer blocked by other PRs and are still not started; §8's fourth-shift part has the seams, the design and the reason for each.

**State (12 December, end of the third shift):** A2 and A5 are both blocked on earlier PRs. A2 waits for #582, which puts the 18 patches into the `.mm`: a split before it merges would conflict with every patch. A5 waits for #586, which adds the shared `rawimg.sh` the fold is built on. Both PRs have passed `check-linux` and are waiting for the mini's `scion-ci/check`. A5 also needs each edit to be run once on a root image on the Mac. Earlier state: merged: A4's `sha()` (#584). In review: A1 (#582), A3 (#588), A4's raw-image helper (#586), A7 (#589), A9 (#587). Waiting: A2 (plan in its row), A5 (the fold, after the daemons agent's edits), A6 and A8 (not code).

## Appendix B. Review of the Last Day's Merged Work (12 December 2026, third shift)

Scope: what merged in scion-kernel from 11 Dec 09:00 to 12 Dec 10:00, from #580 to #606.

| # | Finding | State |
|---|---|---|
| B1 | **The timebase patchers had no test off the phone.** `speed/swift-timebase.py` (#592) and `speed/audio-timebase.py` (#595) rewrite instruction words in the dyld shared cache, found by shape | **#608**: `speed/timebase-test.py` (CI). It builds synthetic caches whose words are assembled from their encodings, with no Apple bytes. Covered: stock → exactly the expected words; patched → left alone; unknown, another-timebase and half-patched → refused with nothing written; dry run; 125/3. It fails when either patcher is broken (checked by mutation). Both scripts lack an SPDX line, and `swift-timebase.py`'s write block re-reads the header it has already parsed. Small, and left out so that the test PR changes no patcher. **Fourth shift:** both fixed in **#656** |
| B2 | **Two implementations of the launchd job-set rule.** `fullroot/steps.d/edit-launchd.py` (the build) and `speed/edit-s1.py` (an existing image) each read `daemons-hw.list`, `daemons-bp.keys` and `daemons-stopgap.list` and decide which jobs are off. Their small differences: only `edit-s1.py` leaves `hakios-inject` jobs alone; a job without a Label counts as `''` in one and as its key in the other. `edit-launchd.py`'s `--set` defaults to `min` in the code but `bp` in its docstring (harmless: `20-launchd.sh` always passes it) | Not changed: the daemons agent edits these files and the stop-gap list several times a day. Fix: one module for `wanted_off()`, used by both, with a unit test on synthetic plists. **Fourth shift: #653** (`fullroot/launchd_jobset.py`; both callers use it; the Label and `hakios-inject` differences are settled in one place and tested) |
| B3 | **`ci/scion-ci/scion_ci.py` is 927 lines** (46 functions: workflow parsing, GitHub statuses, the run loop, disk checks) **and has no test**. `ci/` is not in arch-check's size trees | Not changed. Fix: add `ci` to `SIZED_TREES` with an allowance; split the `check.yml` step parsing out with a unit test, since that is the part whose mistakes are silent. **Fourth shift: #655** |
| B4 | **The `sgu_*` timing switches** are in `starlte_gpu.c` | Hands off (vsync work): see step 13 |
| B5 | `daemons-stopgap.list`'s header still counts "all ten" and "these ten": six lines remain after #594, #598, #599 and #601 | The numbers are dated measurements, not a count of the list; correct as history. The list's own lines are the current set |
| B6 | **Safety: the Exynos GPIO data registers are written read-modify-write with no lock, from several threads.** The torch (xnu #112, `starlte_torch.c` `pin()`, GPG2 bit 4) and the camera drivers' `pin_out()` (GPG2 bit 5, the sensor reset) each read the bank's DAT register, change their bit and write the whole register back. Two such writes that overlap lose one of them. A stale camera write can relight the torch LED after the torch thread has turned it off; that thread writes "only if it changes" and then sleeps, so the LED can stay lit past `torch_max_s` and past the 45 °C stop. The other way round, a torch write can undo a sensor reset. There are at least nine private copies of the same helper: `hakios.exynos_camera.c`, `hakios.exynos_camera_rear.c`, `hakios.exynos_camera_star2.c`, `hakios.exynos_iris.c`, `hakios.s2mpb02_torch.c` (drivers/camera/exynos), `hakios.ssp.c`, `hakios.bcm4361_bt.c`, `hakios.exynos_pcie.c`, and the fork's `starlte_torch.c` | **Not fixed** (class B, two repositories, needs a phone). Reported on xnu #112. Fix: one helper, `<sys/hakios.exynos_gpio.h>` (`exynos_gpio_out(bank, bit, level)`, `exynos_gpio_cfg(...)`), that takes one spin lock per bank around the read-modify-write, and every copy above replaced by it. Until then the torch can be made safe on its own: its thread re-reads its pin one tick after going dark and at each wake. The torch is off by default (`torch=N`), so the stock line is not exposed |
| B7 | **`SweetFramebuffer.cpp` probably does not compile for the HEROLTE and FRANKEL configurations.** With the board define swapped in the STARLTE build's own compiler arguments (`-fsyntax-only`), it fails the same way before and after #133: `sweet_fb_sbx` is declared under `#if STARLTE` (about line 187) and used outside it (about lines 1016 and 1044); FRANKEL also redefines `sweet_fb_first_present`. Not confirmed by a real build of those boards, because nothing builds them | Not fixed. Either build one of them in CI (a compile is enough) or say in `docs/` that only STARLTE is kept building, and stop splitting or reviewing the other boards' files as if they were live (`herolte_gpu.c`, `a5xelte_*`, `frankel_stubs.c`) |
| B8 | **Review of 12 December's feature work** (haptics, torch, sensors, Wi-Fi bars, HFS swap, idle power, MCT, MFC, the cache-maintenance trap, USB stall handling). Read with the question "can this test fail, and is every register access bounded": the MFC stream parsers and their hostile-input tests (scion-kernel #648), the MCT register header (#646), the DWC3 End Transfer before Clear Stall (#630), the EL0 cache-maintenance emulation (xnu #125, address validated before use), the big-core parking rule and its caller (#638, xnu #127), the sensor-hub screen messages (#641) | No fault found in those. Three comments posted where there was one: xnu **#131** (the MCT test cannot tell a comparator that does not work from an interrupt status that only latches when enabled, and its disarm path may stop the counter the arch timer could be clocked from); xnu **#132** (two failure paths leave the MFC core running while the log says the block is left alone; the firmware memory window is called nobody's on the strength of our own device tree); xnu **#112** (B6) |
| B9 | **The ios-26 profile probably does not build from `main`.** Its pin (296d251e) is an older commit of the branch ios-27 pins, and it has no `<sys/hakios.net.h>`, `<sys/hakios.sensors.h>` or `<sys/hakios.sta.h>`, which `drivers/net/hakios.net.c` and others include without a condition. Read from the headers at the pin; not confirmed by a build, because no CI builds that profile | Not fixed: the owner's call. Pin ios-26 to the commit ios-27 uses (they are the same tree), or retire the profile. Either one removes the oldest pin from item 2 of §8's extern list |
