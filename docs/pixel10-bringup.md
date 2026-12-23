<!-- SPDX-License-Identifier: MIT-0 -->
# Pixel 10: to a framebuffer, with software rendering

**Draft. Nothing here has run on a phone. This page asks no one to run it; [scion-frankel's FIRST-TEST.md](https://github.com/Scion-Project/scion-frankel/blob/main/FIRST-TEST.md) does, with its wipe warning.** Only the Exynos 9810 has booted
([docs/soc-support.md](soc-support.md)). `scion-frankel` and `scion-soc-lga` are written and seen in QEMU only. The Pixel 6a results quoted are
[PixOS](https://github.com/PixOS-Project/pixelios-kernel)'s.

The first graphical milestone is CPU software rendering: it must not depend on a working PowerVR driver. It still needs a real, verified framebuffer and a working display presentation path (either a safely inherited ABL pipeline or a complete DPU/DSI/panel driver); a software rasterizer cannot make an unverified physical display work.

## The route

`fastboot boot` from RAM, on an unlocked phone. Nothing is written to storage, and a restart brings Android back. Unlocking wipes the phone,
and `fastboot flashing lock` wipes it again.

```
fastboot boot xnu-frankel.img  ->  ABL  ->  socs/lga/shim  ->  xnuloader ("frankel")  ->  XNU
                                   image v4,  EL2 kept for PSCI;    found by the tree's    GICv3, timer,
                                   AVB footer UEFI services at EL1  root compatible        ABL's framebuffer, root in RAM
```

| Step | Done when | Already there | Missing |
|---|---|---|---|
| 1. Unlock, record `ro.bootloader` | `fastboot flashing unlock` done | `devices/frankel/README.md`, Bring-up | a phone whose data is expendable |
| 2. A serial log, if possible | ABL's lines on a 1.8 V UART | README: USB-C SBU, `fastboot oem uart enable`; **assumed** from the Pixel 6a | not checked on a Pixel 10 |
| 3. `fastboot boot` accepted | the phone leaves fastboot | `mkimage.sh`, `mkxnuimg.py`, the AVB footer. PixOS: a 6a ignores an unsigned image | unknown on this boot loader's version |
| 4. The shim runs | the shim's boot banner on the inherited console | `shim/` handoff, watchdogs stopped; no synthetic panel pattern is used | the framebuffer has to be found: below |
| 5. The loader runs | the loader's real boot banner text | `platform_frankel`, unchanged `xnuloader` | |
| 6. XNU to `launchd` | `-v` on the panel | GICv4 frames in `gic_v3_irq.c`; PSCI by HVC through the shim; core 0 alone first; root in RAM | whether ARMv9.2 cores run XNU 8796 unchanged is unknown |
| 7. Picture from CoreAnimation | the lock screen | **guess**: the software route is QEMU's; the kernel's frame kicker (below) | whether its two writes start a frame |
| 8. The system image | SpringBoard | read-only UFS driver for Google's host, GPT, mount, to the home screen in QEMU (below) | whether ABL leaves the host up; DMA; everything on the phone |

No GPU, no touch, no USB, no modem are in this list on purpose (USB and touch have their own sections below). Storage is a second route, below ("Storage: the system image off `userdata`").

## CPU rasterizer: portable core, not yet connected to the Pixel

`drivers/display/sweetfb/hakios.sweetfb_raster.h` is the first implementation step. It is a host-testable C rasterizer core with explicit 32-bit channel masks, stride and backing-length validation, clipped fills, canonical-ARGB image blits, alpha composition and accumulated damage rectangles. Its host tests exercise XRGB/BGRA layouts, row padding, clipping, transparent and half-alpha pixels, blit source padding, damage union and malformed descriptors under address/undefined-behaviour sanitizers.

The QEMU display smoke captures the real boot console after PID 1 starts; it does not draw a synthetic checkerboard or color bands. The former QEMU-only red/green IOSurface pattern has been removed. This intentionally does not claim that CoreAnimation can yet present a real desktop: the production compositor and physical panel path still need implementation and validation.

The rasterizer deliberately does **not** guess the Pixel 10's framebuffer format or address. The separate one-shot DPU inventory can read the active layer's register metadata, but it does not establish CPU memory ownership, cache attributes or SMMU mappings, allocate a scan-out buffer, program the DPU, send DSI/DSC packets, or present a frame. The rasterizer is not yet linked into XNU or CoreAnimation. The hardware-facing integration remains blocked on the facts below; the CPU renderer removes the GPU driver as a prerequisite, not the physical display driver.

## Reading the Pixel 10's active framebuffer metadata

The public Google DC9x00 source gives enough register definitions to inventory all display planes without assuming which one ABL uses:

| Register | Offset from DC9x00 base | Meaning |
|---|---:|---|
| FE0 / FE1 read-source selectors | `0x140` / `0x40140` | bit 0: 0 = shadow bank, 1 = active bank |
| Layer address low/high | layer base + `0x2c` / `0x30` | 40-bit address |
| Layer stride | layer base + `0x44` | bytes per row |
| Layer size | layer base + `0x5c` | width in bits 15:0, height in bits 31:16 |
| Layer config | layer base + `0x88` | enable, swizzle, tile mode, rotation and format |

FE0 has hardware layers 0–5, based at `0x18000 + layer_id * 0x4000`; FE1 has layers 8–13, based at `0x58000 + (layer_id - 8) * 0x4000`. The DPU node is at `0x0EC00000 + 0x200000 = 0x0EE00000`. The config format codes include `0x00` A8R8G8B8 and `0x01` X8R8G8B8; tile mode 0 is linear. Swizzle values 0–3 are ARGB, RGBA, ABGR and BGRA. Google's `vs_dc_hw.c:dc_hw_reg_dump()` saves the FE0/FE1/BE read-source selectors, switches the requested bank, reads the registers, and restores the original selectors. The new one-shot `lga_fb_dump=1` follows that read-bank-only pattern for both FE0 and FE1, restores both exact original selectors, and logs each enabled layer; it does not reprogram a plane, output, panel, DSI link or SMMU.

The DPU SMMUv3 node is at `0x0ED80000`. The ARM SMMUv3 global `CR0` is at offset `0x20`, `CR0ACK` at `0x24`, and `CR0.SMMUEN` is bit 0. The device tree assigns layer 0–5 stream IDs 1–6 and layer 8–13 stream IDs 9–14. Treat the global SMMU as active only when `CR0.SMMUEN` and `CR0ACK.SMMUEN` are both set; a mismatch is reported as uncertain. Even an active SMMU does **not** prove that a stream is translated: each active layer's stream-table entry must be inspected to distinguish stage-1/stage-2 translation from bypass. The diagnostic logs the stream ID requiring that audit, not an assumed `IOVA`. If both global bits are clear, a layer address is only a physical-address candidate; memory ownership and cache attributes still need validation before CPU writes.

Implemented:
- `drivers/display/dpu/lga/hakios.lga_fb_regs.h` decodes FE0/FE1 layer register words and hardware-layer/SID offsets and recognizes only enabled, linear, unrotated 32-bit RGB layouts as directly compatible with the current CPU rasterizer.
- It converts the four documented swizzles into explicit channel masks; the rasterizer still receives masks rather than guessing a format.
- `lga_fb_dump=1` scans all 12 FE0/FE1 hardware layers, logging each enabled layer's address, SID, byte stride, dimensions, format, swizzle, tile mode, rotation, channel masks and SMMU global state once at startup.
- Host tests cover FE0/FE1 base offsets and SIDs, address reconstruction, geometry, byte stride, layout rejection and all four channel-mask mappings.

**Evidence boundary:** these are source-derived register facts and host-tested decoding, not a Pixel 10 register dump. No framebuffer address, active format, SMMU state, CPU mapping, cache coherency or successful panel update has yet been observed on the phone. The diagnostic boot argument has not been run on hardware.

Sources: [Google DC9x00 register dump and active-bank selection](https://github.com/azagramac/pixel10-kernel-aosp/blob/6f689be7fa23ce6c6a30a5895e290c3892706486/private/google-modules/display/vsi-drm/verisilicon/9x00/vs_dc_hw.c), [FE0 layer registers](https://github.com/azagramac/pixel10-kernel-aosp/blob/6f689be7fa23ce6c6a30a5895e290c3892706486/private/google-modules/display/vsi-drm/verisilicon/9x00/vs_dc_reg_fe0.h), [format and swizzle selection](https://github.com/azagramac/pixel10-kernel-aosp/blob/6f689be7fa23ce6c6a30a5895e290c3892706486/private/google-modules/display/vsi-drm/verisilicon/9x00/vs_dc_pre.c), [LGA DPU and SMMU device tree](https://github.com/azagramac/pixel10-kernel-aosp/blob/6f689be7fa23ce6c6a30a5895e290c3892706486/private/devices/google/lga/dts/lga-dpu.dtsi), [LGA SMMU device tree](https://github.com/azagramac/pixel10-kernel-aosp/blob/6f689be7fa23ce6c6a30a5895e290c3892706486/private/devices/google/lga/dts/lga-smmu.dtsi), [ARM SMMUv3 register definitions](https://github.com/torvalds/linux/blob/master/drivers/iommu/arm/arm-smmu-v3/arm-smmu-v3.h).

## Can the boot loader's framebuffer be inherited?

How iOS's frames reach the panel since, and showing them without a copy: [pixel10-scanout.md](pixel10-scanout.md).

**Evidence levels in this section: *source-read* is Google's driver and device trees read, nothing run; *guess* is inference from
them; *unknown* is what no source here says. Nothing is *tested*.** Sources are the table below; Google's files are GPL-2.0, read for
facts, nothing copied. Paths are below `private/google-modules/display/vsi-drm/verisilicon/9x00/` unless they say otherwise
(`azagramac/pixel10-kernel-aosp` at `6f689be7fa23`).

### What Google's driver says

| # | Fact | Level | Where |
|---|---|---|---|
| 1 | The panel is a **command-mode** DSI panel with **DSC**: the `flea` family (`panels/muzel/panel-gs-flea.c`, beside `fleb` and `bmea`: which one a frankel has is not read from a tree), 1080 x 2424, 60 Hz (TE width 8606 us), 120 Hz and 30 Hz; `mode_flags` lacks `MIPI_DSI_MODE_VIDEO`; DSC 1.2a with two encoders, 8 bpc. The 60 Hz mode is commented "aligned to bootloader setting": ABL leaves the 60 Hz mode | source-read | `flea_modes`, `pps_config` |
| 2 | **ABL leaves the panel and the DPU running, and Google's kernel keeps them so.** The panel driver has a smooth hand-off (`gs_panel_handoff`, `CONFIG_GS_PANEL_SMOOTH_HANDOFF_ENABLED`): reset and enable GPIOs high and every rail on means "enabled at boot", no init commands are sent again. The DSI encoder skips the first modeset's frame when nothing changed "so that splash image can be kept", and only "if DPU is powered on" (`vs_mipi_dsi_encoder_check_skip_first_frame`) | source-read | `common/gs_panel/gs_panel.c`, `vs_mipi_dsi2h.c` |
| 3 | **Self-refresh is the panel's, not the DPU's.** In command mode the panel keeps its own copy of the picture; the splash stays on the glass whatever the DPU does. There is no DPU state that "refreshes" it. New content reaches the panel only as a frame the DPU sends. So writing to ABL's buffer **alone** changes nothing on the panel (inference from 1 to 3) | source-read, guess | the same |
| 4 | **Starting one frame** of a DC9x00 with chip id 0x9400 (`hw->rev == DC_REV_0`; the tree has tables 0x9400/0x316 and 0x9400/0x32A, product 0x02094000): `dc_hw_start_trigger` clears the pending FRM_START status, `online_trigger` writes **`OUTPUT0_START` (0xB6000) = 1** after setting the panel-to-output mux, and for a command-mode output not in auto mode `dc_hw_sw_sof_trigger` writes **`OUTPUT0_SW_CONFIG` (0xB6004) = 1** ("software panel start, ready"). Command mode with a software trigger is the default (`is_display_cmd_sw_trigger`: command mode and not `VS_OUTPUT_MODE_CMD_AUTO`, which only a debugfs knob sets). When it enables the TE interrupts the driver also writes `OUTPUT0_START` once and `SH_OUTPUT0_CLK_EN` (0xB60B4) = 1. These are written past the register cache (`dc_write_immediate`) | source-read | `vs_dc_hw.c`: `dc_hw_start_trigger`, `online_trigger`, `dc_hw_sw_sof_trigger`, `dc_hw_enable_vblank_irqs`; `vs_dc.c`: `is_display_cmd_sw_trigger` |
| 5 | The panel's **TE** pulls the transfer: TE rising and falling edges are interrupt bits of the back end (BE_INTR_STATUS 0x80008; for output 0 bit 0 frame start, 1 frame done, 2 underrun, TE edges in the same register); the driver counts a frame from FRM_DONE | source-read | `vs_dc.c` `vs_dc_handle_interrupts`, `vs_dc_reg_be.h` |
| 6 | **A frame counter exists: `DEBUG_DSI0_FRAME_CNT` at 0xB6434**, read-only, "DSI0 frame counter in timing gen". The panel is on output 0: the first DSI host has `verisilicon,mux-id = <0>`. That the counter counts frames *sent* is read from its name | source-read, guess | `vs_dc_reg_be.h`; `devices/google/lga/dts/lga-dpu.dtsi` |
| 7 | **Whether a kick of just these two registers is enough** with ABL's layers, mux and DSC left as they are is not shown by anything read: Google's driver starts frames of a pipeline it set up itself | guess | |
| 8 | **The SMMU.** The DPU's 21 stream ids (1 to 26) are behind `dpu_smmu`, an SMMUv3 at 0x0ED80000 (`non-coherent-ttw`, 8 stream-id bits), and `vs_drv` attaches an IOMMU domain for them when every output's node has `iommus`. Nothing in the display driver or the trees says what ABL does with that SMMU: **unknown from source**; no splash region or `simple-framebuffer` is in the trees either | unknown | `lga-smmu.dtsi`, `lga-dpu.dtsi`, `vs_drv.c` |
| 9 | **Finding the framebuffer** has no static answer. The layer's address is in FE0's layer registers (layer 0 at 0x01802C, high byte 0x018030, stride 0x018044, size 0x01805C, config 0x018088; layers 1 to 5 each 0x4000 on; FE1's layers 8 to 13 from 0x58000). Those are the **shadow** group: `FE0_REG_READ_SRC` (0x140, bit 0: 1 selects the active group) and the back end's (0x80000) pick which group a read returns, and the shim reads without changing them. If SMMU_CR0.SMMUEN is set the address is an IOVA and not physical | source-read | `vs_dc_reg_fe0.h`, `dc_hw_reg_dump` |

What that means for step 4 and 7: **a kick is very likely needed** (3, 4); the two registers to write are named (4); the counter to read
back is named (6); whether the DPU's own state survives the `fastboot boot` hand-over, and the SMMU, are only learned on a phone (8).

`scion-soc-lga`'s shim has the probe for exactly this (`scion.probe=HOLD`, `scion.kick=1`; its README): it logs the controller's
identity, output 0's registers and the counter, paints four bands on a timeline, starts one frame between the third and the fourth,
and writes its log to ramoops' console zone. What it cannot say: why a frame did not arrive, if none does.

### Still open

- **The framebuffer** is found, in order, by `scion.fb=` on the command line, a `simple-framebuffer` node should ABL add one, and DC9x00
  layer 0's address if SMMU_CR0.SMMUEN is off (9). Whether ABL leaves that SMMU off is unknown (8).
- **The kick** (4, 7). If it works, a kernel driver has to start a frame whenever the screen changes: none is written. Until then the
  shim's `scion.kick=1` gets the stage bands and the loader's banner to the panel, and the kernel's own picture does not appear.
- **Whether ABL turns the display off at hand-over**, as PixOS found it does to UFS on a 6a (`soc/google/gs101/docs/08-abl-ufs-shutdown.md`):
  2 says Google's own kernel finds it on after ABL, not that `fastboot boot` leaves it on.
- **Which panel a frankel has** (1): `flea` or `fleb` (`bmea` is the 10 Pro's; `lga-frankel-display.dtsi` lists only these two for an MP frankel). `lga_panel=1` reads the identity (below, "The panel's brightness").

## Sources for a DC9x00 driver

| Source | What | Licence | Use |
|---|---|---|---|
| `private/google-modules/display/vsi-drm/verisilicon/` in [azagramac/pixel10-kernel-aosp](https://github.com/azagramac/pixel10-kernel-aosp) at 6f689be7fa23, a public copy of Google's kernel | the phone's own DRM driver: register layout, start sequence | GPL-2.0 (`vs_drv.c`'s SPDX line) | facts only |
| Linux `drivers/gpu/drm/verisilicon` at 05441d697f7f | mainline DC-series driver; Kconfig `depends on RISCV`. Whether it covers a DC9x00 is **not established** | GPL-2.0-only | facts only |
| `lga-dpu.dtsi`, `lga-smmu.dtsi` through `scion-soc-lga`'s README | addresses, layers, SMMU | GPL-2.0 | facts, as already recorded |

## The display driver (`hakios.lga_dpu.c`, on by default on the phone)

**Written, compiled and host-tested against a model; not seen on a Pixel 10.** The panel is a command-mode one: it keeps its own copy of the picture and
shows a new one only when the controller sends it, and the DC9x00 sends a frame only when told (fact 4). So the boot loader's picture stays on the glass
whatever is drawn into its buffer, until something starts frames. The driver is in parts, one responsibility each:

| File | What |
|---|---|
| `drivers/display/core/hakios.disp_core.h`, `.c` | the display core, shared by every SoC: a controller's driver registers a table (`struct hakios_disp_ops`), a panel's driver another (`struct hakios_disp_panel_ops`), and the display service calls `hakios_disp_present / _latched / _refreshes / _hz / _power / _set_hz`. The Galaxy S9's DECON is behind the same table (`hakios.exynos_disp.c`) |
| `drivers/display/core/hakios.disp_pacing.h` | plain C: one frame a refresh. On the panel's tearing-effect pulse when the controller reports it, on a timer when not; no frame while the panel sleeps, none when nothing was drawn (once the display service presents), a frame forced when the controller never says "done" |
| `drivers/display/core/hakios.disp_timing.h` | plain C: a refresh as nanoseconds (60 and 120 Hz), and whether a DSI link carries a compressed picture at a rate |
| `drivers/display/dpu/lga/hakios.dc9x00_regs.h`, `hakios.dc9x00.h` | plain C: the controller's registers and the list of the ones this kernel may store to; taking over the boot loader's layer, showing another buffer on it, starting a frame, reading what the controller reported |
| `drivers/display/dpu/lga/hakios.lga_dpu.c` | the kernel side: maps the controller, checks who it is, registers with the core |
| `drivers/display/dpu/lga/hakios.lga_dpu_report.c` | `lga_fb_dump=1`: the layers and the SMMU as the boot loader left them, in the log |
| `drivers/soc/lga/board/hakios.lga_board.h` | is this a Pixel 10 or QEMU running its kernel (the device tree's `/arm-io` `device_type`, which the loader sets to its platform's name) |

**What it does at start**, on the phone (in QEMU nothing is mapped unless `lga_dpu=BASE` says where RAM stands in for the controller):

1. reads the chip id (0x20: has to be 0x9400) and output 0's mode (0xB6008 bit 1: has to be command mode), or nothing is ever written;
2. reads the controller's SMMU's `CR0` and `CR0ACK` (reads only, ever): with the SMMU off a layer's address is physical memory; with it on, or between
   the two, it is the SMMU's own and no other buffer can be shown (the boot loader's buffer still is, and frames are still started);
3. takes over the one layer the boot loader left on, **as it is**: exactly one layer on, linear, unrotated, 32-bit, or none is taken. Nothing is
   written, so the panel never goes blank;
4. registers with the display core, which starts a frame every refresh.

**A frame** (`dc9x00_frame_start`): the three register switches (the layer's `LAYERn_CONFIG` bit 0, `PANEL0_CONFIG`, `OUT0_CONFIG`) are set, `FRM_START` is
cleared in `BE_INTR_STATUS` (write 1), then `OUTPUT0_START` = 1 and `OUTPUT0_SW_CONFIG` = 1 (fact 4). **Another buffer** (`dc9x00_show`): the layer's switch
off, its address (low and high) and stride stored, the switch on again; the size, the format and everything else stay the boot loader's. The complete list
of registers ever stored to is `dc9x00_may_write()`: those seven and the read selectors. The mux, the DSC, the clocks, the output path, the interrupt enables,
the SMMU and every rail are never written.

**Vsync without interrupts.** The controller's interrupts reach the GIC through an interrupt aggregator this kernel has no driver for, so they are not
used: `BE_INTR_STATUS` (0x80008) is read at each look and what was seen cleared. At first the pacer looks every half millisecond, which tells a 60 Hz
panel from a 120 Hz one by the pulses' spacing; once it has the pulse it looks a sixteenth of a period after one is due and every eighth of a period
after that until it comes, so a frame starts within an eighth of a period of the pulse. With four pulses missed in a row it looks quickly again, and
with none for 120 refreshes it settles on a timer and the frame counter (0xB6434) until the rate is set or the panel woken. On the pulse it looks once
a refresh, so a panel that changed its rate unasked would not be noticed: the panel's driver says when it changes one (`hakios_disp_mode_changed`).

| Boot argument | What |
|---|---|
| `lga_display=0` | not started: the boot loader's picture stays |
| `lga_kick=HZ` | the plain way, as before: a frame every 1/HZ s on a timer alone, the pulse not looked for (`mkimage.sh -K` asks for 30) |
| `lga_fb_dump=1` | the layers and the SMMU's state, once, in the log |
| `lga_dpu=BASE` | the controller elsewhere: RAM, in QEMU (`qemu/run-lga-ufs.sh`) |

**Checked on a computer**: `tools/disp-timing-test.sh` (25 mistakes each caught), `tools/disp-pacing-test.sh` (simulated panels at 60 and 120 Hz with
jitter, lost pulses and a controller that never says done; 53 mistakes), `tools/dc9x00-test.sh` (a model that keeps the registers written apart from the
registers in use and counts every blank frame, every buffer changed under a switch that was on, every store off the list; 77 mistakes); every kernel file
compiles against the S9's ios-16.5 and ios-27 trees (`tools/ios27/ksyntax.py`). The per-frame order agrees with what another port of this controller
family replays on a Pixel 11 ([hesm4tt/ios-cubs](https://github.com/hesm4tt/ios-cubs), MIT; nothing copied).

**Not known until a phone runs it**, each with what the log will say:

- whether the boot loader leaves the DPU's SMMU on (`lga_dpu: layer N taken over ... (physical: the SMMU is off)` or `the SMMU's address`);
- whether `BE_INTR_STATUS` latches the tearing-effect pulse and "frame done" with the interrupt enables as the boot loader left them (the identity line
  prints them; the five-second `disp: lga-dc9x00: N Hz by the panel's pulse` (or `by a timer`) line says which, and how many pulses were seen);
- whether the pulse reaches the controller at all, and whether its rising edge is the blanking's start (used) or its end;
- whether `OUTPUT0_START` and `OUTPUT0_SW_CONFIG` start a frame with the mux, DSC and output path exactly as the boot loader left them (the frame counter
  in the five-second line moves, or does not);
- whether the register switches are levels or act on each store, and which state the boot loader leaves them in (they are stored before every frame);
- whether the controller waits for the pulse itself after a software start, in which case the pacing is doubled work but harmless.

**Not done.** The controller's interrupt through the aggregator (a driver of its own). The S9's display service has its own way to its DECON; the Pixel's calls
`hakios_disp_present()` for every frame it drew (iOS 27: the fork's `SweetFramebufferPanel.h`), so only frames that were drawn are sent; until its
first call the core starts a frame every refresh. A buffer of the display service's own (zero-copy) needs the SMMU off or a driver for it.

QEMU (`qemu/run-lga-ufs.sh`, needs a kernel built on the Mac): RAM stands where the controller would be (`lga_dpu=0x90000000`; chip id, command mode and
one layer put there by `-device loader`). The log shows the identity line, the layer taken over, and the five-second line with the counter at 0: nothing
counts frames in RAM, so QEMU shows the flow and the reporting, and **nothing about whether a frame starts**. That is the phone's to say.

Run once that way on the build Mac (22 Dec 2026, the iOS 27 kernel and the root of `qemu/frankel-ios27-gate.sh`, with the same RAM and `lga_dpu=0x90000000
lga_fb_dump=1`): `lga_dpu: layer 0 taken over as it is: 1080x2424, rows of 4320, at 80000000`, then the pulse looked for, none found, and
`disp: lga-dc9x00: 60 Hz by a timer; 297 refreshes, 75 frames started (+75), 0 done, 74 not reported done in time, 0 underruns, 0 pulses seen` every five
seconds, 300 refreshes apart: a frame every fourth refresh, as nothing in RAM says one is done. That was with `wfi=0`. Without it the same run counts about
60 refreshes in five seconds: a core of QEMU's that has halted is woken tens of milliseconds late on a busy host, so QEMU's timers say nothing about
the phone's. With `lga_display=0` the driver prints its identity line and starts nothing.

## The panel: brightness, sleep and refresh rate (`hakios.lga_panel.c`, on by default on the phone)

`drivers/display/panel/lga/hakios.lga_panel.c` (what is said to the panel) over `hakios.lga_panel_dsi.c` (the DSI host's command interface), with the
arithmetic and the list of commands that may be sent in `hakios.lga_panel.h` and the panels' facts and command tables in `hakios.gs_panels.h`. Built into
the Pixel 10's kernel alone (`CONFIG_HAKIOS_LGA_PANEL`), on by default on the phone (`lga_panel=0` turns it off), nowhere else unless `lga_panel_dsi=BASE`
says where a DSI host is. **Written and host-tested; not run on a Pixel 10.**

**Which panel.** A frankel carries one of two panels, and its device tree lists both (`lga-frankel-display.dtsi`: `google,gs-flea` and `google,gs-fleb`,
DSI at 756 Mbps); the boot loader picks one, and the driver asks the panel itself which it is: its picture parameter set (DCS 0xA2, the panel's own
copy of the DSC settings) names the slice, 540 x 101 on a flea and 540 x 24 on a fleb. Both are 1080 x 2424, command mode, DSC 1.2a with two slices 540 pixels wide, four lanes, 60 and 120 Hz. They
differ in their vendor command sets, their DSC slice height (flea 101 lines, fleb 24), their porches and their brightness ranges:

| | flea | fleb |
|---|---|---|
| Porches (HFP/HSA/HBP, VFP/VSA/VBP) | 32/12/16, 8/2/16 | 32/12/16, 12/4/15 |
| TE width, 60 / 120 Hz | 8606 / 276 us | 8390 / 275 us |
| Normal range, MP (DBV) | 128-3499 (1-1400 nits) | 1-3826 (1-1400 nits) |
| High brightness (DBV, never used here) | 3500-4095 (to 2000 nits) | 3827-4095 (to 2000 nits) |
| 140 nits | DBV 1225 | DBV 1870 |

Source: Google's panel drivers `panels/muzel/panel-gs-flea.c` and `panel-gs-fleb.c`, and `common/gs_panel/` (**MIT**, each file's SPDX line; Copyright 2023
Google LLC), in `azagramac/pixel10-kernel-aosp` at 6f689be7fa23. The table keeps their notice (NOTICE, `LICENSES/MIT-Google-gs_panel.txt`); no code of those
drivers is copied. The revision is the build code's (DCS 0xDB) as `gs_panel_get_panel_rev()` reads it (0xA0: MP); for an MP phone Google's driver takes the
first brightness configuration of each panel, and so does this.

**What it does.** The boot loader initialises the panel and Google's own kernel does not send its init sequence again (fact 2 above), so neither does this.
It uses the command interface (CRI) of the DSI host the boot loader left running (a Synopsys DSI2 host at 0x0EFD8000):

| `lga_panel=` | What |
|---|---|
| 0 | off: the DSI host is not mapped |
| 1 | read only: the host's id, version and status; the panel's power mode (DCS 0x0A), identity (0xDA, 0xDB, 0xDC) and the brightness the boot loader set (0x52), in the log |
| 2 (the default) | the same, then it registers as the panel's brightness (`hakios_panel_register`) and as the display core's panel (`hakios_disp_panel_register`) |

| | Commands (all from `hakios.gs_panels.h`, each checked against `lga_panel_may_send()` before it is sent) |
|---|---|
| Brightness | a level 0-255 becomes DCS 0x51 with a DBV inside the panel's normal range, high byte first; the first four are read back with 0x52 |
| Sleep (`hakios_disp_power(false)`) | display off (0x28), sleep in (0x10), with the panel's waits (flea 0 and 120 ms, fleb 100 and 120 ms; a panel that is not known gets the longer). The core starts no frame meanwhile. The rails and the reset line are not touched: the panel sleeps powered |
| Wake (`hakios_disp_power(true)`) | sleep out (0x11), 120 ms, display on (0x29); then the rate and the brightness it had are sent again |
| Rate (`hakios_disp_set_hz`, `lga_panel_hz=60\|120`) | flea: `F0 5A 5A`, `83 08` (60 Hz) or `83 00` (120 Hz), `F7 2F`, `F0 A5 A5`; fleb: `2F 02` (60 Hz) or `2F 00` (120 Hz), then the empty command. Only for a panel that is known; never on fleb at revision EVT1.1 or with its revision unread (Google's driver sends that revision a 71-byte table too, which is not here). **120 is sent at start** (`lga_panel_hz=0`: nothing, the panel stays at the rate the boot loader left); the display core measures what came of it from the panel's pulses, and iOS is told that and not what was asked |

`lga_panel_kind=1` says flea, `=2` fleb, for a panel that does not answer 0xA2 or answers something else. Such a panel, without it, gets only the DBVs inside every normal range of both panels (184-3427), so a wrong guess cannot
reach high brightness mode on either, and no rate. `lga_panel_brightness=N` sets a level once the panel has answered. Nothing is written unless the
panel answers its power mode with "sleep out, display on"; the only stores are to the CRI's header and payload FIFOs; the only commands sent are the ones
above: no init sequence, no high brightness mode, no vendor command but the two panels' rate commands. Level 0 is the range's bottom, not "pixels off" as
in Google's drivers. The rate and sleep commands are from the same MIT panel drivers (`flea_change_frequency()`, `fleb_change_frequency()`,
`flea_off_cmds`, `fleb_off_cmds`, the init lists' sleep out).

**The DSI host's command interface**: CORE_STATUS 0x20 (bit 16 busy, bit 18 read data available), TX header 0x2C0, TX payload 0x2C4, RX header 0x2C8, RX
payload 0x2CC, from Linux's generic Synopsys DSI2 driver (`dw-mipi-dsi2.c` at c720af66fe0f, GPL-2.0+: facts only); the header word's bit 24 (low power), 28
(read) and 29 (long packet) and the host's address as the Pixel 10 Pro port's shim used them on a phone (`Scion-Project/scion-blazer` `shim/tgl_dcs.c`, MIT,
Anders Madsen, with his permission; nothing copied): it read DCS 0x0A and 0x05 and wrote a 0x51 that read back as sent, on a Pixel 10 Pro (Tensor G5, the
same display block, a different panel).

**Checked on the host** (`tools/lga-panel-test.sh`, sanitizers, in CI): the table against itself (slices tile the picture, high brightness starts where normal
ends, 12-bit DBVs); the revision decode for every build code; every level's DBV, for every panel and revision and for "either", inside the normal range,
never in high brightness mode, never darker for a higher level; the 0x51 bytes against the 0x51 commands Google's drivers send whole (flea's AOD levels 0x016D
and 0x02F5, fleb's 0x0EF2 = 3826, its normal top); the CRI words; the rate and sleep sequences byte for byte against Google's, the list of commands that may be
sent against every one-, two- and three-byte command, and each command as its DSI packet; 48 mistakes put into copies of the headers, each caught.
**Not checked anywhere**: whether a rate command alone changes the rate without the rest of Google's mode set (its drivers also retune the tearing-effect
width); whether the panel keeps its state across sleep in and out with its rails on (the rate and brightness are sent again in case not); which rate the
boot loader leaves; that this host takes CRI commands while the boot loader's frames
run (on the 10 Pro it did); the replies' exact data types on this panel; which panel a given phone has; the panel's brightness curve between the range's ends.

**First run on a Pixel 10** (after the bring-up checklist's steps 1 to 7, on a phone whose data is expendable): boot with `lga_panel=1` and read the log's
`lga_panel:` lines (power mode, extinfo, revision, DBV now). If the power mode reads with bits 4 and 2 set, boot again with `lga_panel=2
lga_panel_brightness=40` and then `=220`: the panel should be visibly dimmer, then brighter, and the read-back DBV should equal the one sent. The
`lga_panel:` lines say which panel answered and that 120 Hz was sent, and the display core's five-second line should measure 120 from the pulses;
`lga_panel_hz=60` is the way back.

**iOS at 120 Hz.** iOS's display service (the fork's `SweetFramebuffer.cpp`, `SweetFramebufferPace.h`) waits at its start for the panel's driver to be
through and takes the rate the core measured. At more than 60 Hz it says so as an iPhone 14 Pro does: `supports-apt` in the device tree's `disp0`, and in
`IOMFBDisplayRefresh` the shortest interval and the length of a step, half a refresh. CoreAnimation then draws up to 120 frames a second and holds what has
not asked for more to 60, as on the iPhone. At 60 Hz `supports-apt` is left out: with it apps would be held to 30. Its ticks come from the core, right
after each refresh, so a frame has the whole refresh to be drawn in. Frames go into two buffers in turn and are shown whole (`SweetFramebufferFlip.h`): one
takes about 7 of the 8.3 ms to be sent, and drawn into the buffer that is being sent it would show torn. `sweetfb_flip=0` is one buffer, as before, and so
is a core that does not take the second one (a controller behind its SMMU).

## Storage: read only, unless a partition of this port's own is named

The Galaxy S9 mounts `system.apfs` from a partition of its flash and its small root from RAM; this is the same for the Pixel 10 with one
difference: **the image writes nothing**. `frankel_ufs_defconfig` (`devices/frankel`) builds `hakios.ufshc.c` with its `lga` entry and the image says
`ufs_native=4 ufs_native_soc=lga ufs_native_ro=1 system_apfs=ufs_userdata`; init mounts `/dev/ufs_userdata` read only and makes it the root.

| What | Fact | Level |
|---|---|---|
| Host | Google's `google,ufshc` at 0x3C400000 (top block 0x3C410000, PHY SRAM 0x3C700000), a UFSHCI 4.0 host; SMMUv3 in front, identity-mapped | source-read |
| Doorbell mode | single doorbell is the default (`CONFIG.QT` 0, +0x300); Google's driver turns on its multi circular queue; the driver here refuses to go on if `QT` is set | source-read; unknown what ABL leaves |
| Quirks | `UFSHCD_ANDROID_QUIRK_36BIT_ADDRESS_DMA` (DMA width 36 bits whatever CAP says: the driver checks its memory is below 2^36) and `UFSHCD_ANDROID_QUIRK_SET_IID_TO_ONE` (lga only: the high nibble of UPIU byte 4 is 1 in every command, NOP and query included; done in the `nexus` hook before each doorbell) | source-read |
| Descriptors | 16-byte PRDT entries, offsets in dwords, no vendor nexus bit: as the standard (and QEMU's) host; nothing says otherwise | guess |
| Top block | reported before anything is taken: version, card detect, `ENC_STAT`, `PWR_CTRL` (which M-PHY firmware ABL selected: ROM, or the patched SRAM image, Google's mode 2), `AWUSER_VC` (Google sets 1 and 1), `CONFIG`, `MCQCONFIG` | source-read offsets |
| Cold re-init | `ufs_native_cold=1`, off by default, below ("Cold re-init"): CPM power domains, reset and power pads, reference clock, 40 KB of M-PHY firmware, link startup. No PMIC write | source-read; QEMU for the logic it can reach |
| What does apply from PixOS (Pixel 6a, `soc/google/gs101/docs/08-abl-ufs-shutdown.md`, MIT, nothing copied) | ABL's shutdown leaves the *device* in power-down and the *link* in Hibern8 while the host registers stay on; the cure there is hardware reset + HCE + link startup (Exynos/gs101 registers: do not apply), with "H8 exit + START STOP UNIT" as an untested softer way. Here: the driver already sends START STOP UNIT (ACTIVE) when `bCurrentPowerMode` is not active; `ufs_native_h8exit=1` (off) sends UIC DME_HIBERNATE_EXIT first (`mkimage.sh -U 5 -H`). Untested anywhere | partly guess |
| G5 vs the 6a | whether ABL shuts the host down at all on `fastboot boot`; Google's kernel assumes it is up ("We assume the power domain is in ON state when enter kernel"); an S2MPU stopped DMA from low RAM on the 6a; none known for a Pixel 10 | unknown |

**Read only is the default, enforced four ways.** The `lga` entry has `.read_only = true` (`hc_pol.ro`: no window of `ufs_native_write=`, `ufs_write=` or the
file volume opens over a partition) and `.guard`, the write guard below, which denies everything until `ufs_native_allow=` names a partition;
`ufs_native_ro=1` keeps it shut whatever is named. `audit-image.py --ufs-ro` refuses an image whose `.config` or command line could write, requires
`ufs_native_soc=lga` and `ufs_native_ro=1`, and does not know `ufs_native_allow=`: **no image `mkimage.sh` makes today can write.** And
`qemu/run-lga-ufs.sh` attaches the disk `readonly=on` at the host, so a write could not have landed there either.

### Writes, and the guard over them

**Written, tested in QEMU, not run on the phone.** The first write on a phone is a step of its own, for the phone's owner to approve; nothing here makes, moves or
resizes a partition, and there is no partition of this port's own on any phone yet. `ufs_native_allow=NAME[,NAME...]` (own mode, step 5) lets
partitions that exist already be written, through `/dev/ufs_NAME` (a file system can be mounted from it) and `/dev/rufs_NAME`.

| Part | What it does |
|---|---|
| `hakios.ufs_guard.h` | the decisions, in plain C: names, ranges, commands; `tools/ufs-guard-test.sh` checks it and that broken copies of it fail |
| `hakios.ufs_guard_gpt.h` | both partition tables of a unit, checked against each other; the mark by which a change is seen |
| `hakios.ufs_guard_frankel.h` | the names never written on this phone, and the only ones this port may give its own (`scion*`, `ios*`, `darwin*`) |
| `hakios.ufshc_guard.c` | the guard's one state in the controller's driver: armed once, stopped for good, refusals counted and said (`kern.hakios.ufs_guard`) |
| `hakios.ufs_rw.c` | the block devices of the allowed partitions: any run of bytes, FUA, the cache flush |

The guard is asked in `hc_refusal`, which every command passes twice before a doorbell is rung, so nothing above the controller's driver goes round it. The rules, by
the names they are counted under:

| Rule | Refuses |
|---|---|
| `default-deny` | every write while nothing is allowed: no `ufs_native_allow=`, or one with a name that may not be written (one such name refuses the whole list) |
| `read-only` | every write under `ufs_native_ro=1` |
| `never-sent-command` | whatever is not a read, WRITE(10), WRITE(16) or SYNCHRONIZE CACHE(10): FORMAT UNIT, UNMAP, WRITE BUFFER, MODE SELECT, SECURITY PROTOCOL OUT, task management; once armed also START STOP UNIT and every query that writes |
| `well-known-unit` | RPMB, boot, device, REPORT LUNS |
| `other-unit` | every general-purpose unit but the one the allowed partitions are on |
| `partition-table` | everything before the first usable block and after the last: the protective MBR, both GPT headers, both tables |
| `denied-partition` | any block of a partition on the phone's list: `userdata`, `super`, `metadata`, `misc`, `persist`, `frp`, `devinfo`, `boot*`, `vbmeta*`, `bl*`, `*efs*`, `modem*` and the rest, and every name ending in `_a` or `_b` |
| `outside-the-partition` | a write not wholly inside one allowed partition |
| `stopped` | everything after the tables were found changed or unreadable, or the device said write protected |

An allowed name must be in no list of Android's, be one of this port's own patterns, and be found once, on one unit with 4096-byte blocks that is neither a boot unit nor write
protected. Its blocks come from the GPT read in this run: both headers' and both tables' CRCs right, the copies equal, no partitions overlapping. The tables are read
again at every opening for writing (a mount) and must be bit for bit what they were; they are not watched between openings.

Errors: a command answered with a unit attention, an abort, busy, or a full queue is sent again, five times at most; one that is not answered in time turns the path off. If the
device was reset with writes not yet flushed, the next flush fails. FUA goes to the device as FUA. There is no UNMAP, and the devices do not offer it.

**What QEMU shows** (`qemu/lga-ufs-write-test.py`, QEMU 8.2.2, the kernel from `frankel_ufs_defconfig` with the ios-16.5 profile and the guard of the phone): a unit with `userdata`,
`super`, `metadata`, `scion` and `spare`, a second one beside it; process 1 writes `scion` with eight processes at once and tries the rest; the guard's own test
hands forbidden commands straight to the slots. From the host, every byte outside `scion` is what it was (SHA-256), every byte of `scion` is the pattern, and QEMU's
own trace of the SCSI commands has no write outside it. With no list, with `ufs_native_ro=1`, with `userdata` in the list and with a damaged backup table, no write
command reaches the device; with a table changed under the running kernel, the next opening stops the writes. A `scion` that is to be encrypted on a host without
encryption, or that holds the record of a key nobody asks for, is neither read nor written. **What it cannot show**: the same things on the phone's host and
flash, its real partition names, a device reset, busy or failing under load (QEMU's never is), FUA and the cache at a loss of power, UFS's unit attentions, and iOS writing.

**The root on such a partition, read-write** (`qemu/lga-ufs-root-test.py`, the ios-16.5 kernel): `rd=ufsroot0 ufs_root=NAME ufs_native_allow=NAME`, and either `rootrw=1` (read-write from the
start) or a root that comes read only and `mount -uw /`, as iOS's `mount-phase-1` does it. Eight starts over one disk, whose partition `ios_root` holds an empty journaled HFS Plus volume: process 1 makes it a root
from a RAM disk, then runs off it; eight processes write, rename and delete files; `reboot(2)` unmounts it, or the machine is ended as it stands and the next start replays the journal. Every file a start had
flushed is there in the next ones, `fsck.hfsplus` finds nothing wrong, and no byte outside the partition changed. Without the list, or with `ufs_native_ro=1`, the root stays read only and `mount -uw /` fails;
with `rootrw=1` as well there is no root and the kernel stops, saying why, because a file system that believes it may write would lose its writes without a word. **Not run**: the same on
the ios-27 kernel (it takes the same arguments through the same driver, and is built on macOS), Apple's `launchd` on a root it may write, a real loss of power, a phone. The volume's journal has to be at least
1 MB: XNU refuses a smaller one on 4 KB sectors.

**The file volume in `userdata`** (`docs/no-wipe-filevol.md`) can no longer be written on this phone: `userdata` is on the list, whatever `ufs_native_ro=` says.

### Inline encryption

**Off by default, and never run on a phone.** The kernel says in the log what the host can do (`hakios.ufshc_crypto.c`: `CAP`, `CCAP`, the capability registers and `ENC_STAT`,
reading only, at the first look). `ufs_native_encrypt=4` would have the host encrypt the iOS partition: [pixel10-encryption.md](pixel10-encryption.md) has the steps, the keys and
what they are worth. Without it every descriptor that asks for encryption is refused. QEMU's controller has no inline encryption, so what the G5 answers is unknown until a phone run.

Read in Google's GPL-2.0 sources (GrapheneOS/kernel_pixel, branch `17-qpr2-muzel`: `soc/rdo/drivers/ufs/ufs-pixel-crypto.c`, `ufs-google.c`, `lga/ufs-regs-gen.h`,
`soc/gs/include/linux/gsa/gsa_kdn.h`, `soc/gs/drivers/soc/google/gsa/`, `lga-base.dtsi`, `lga-mba.dtsi`); facts only, no code taken:

| What | Fact | Level |
|---|---|---|
| Registers | UFSHCI's own: `CCAP` 0x100, `CRYPTOCAP_0` 0x104, `_1` 0x108; each slot 0x80 bytes from 0x500. Reset values: 2 capabilities, both AES-XTS with a 256-bit key and data units of 512 bytes to 32 KB; 64 slots | source-read; the values on a phone unknown |
| Slots | the hardware that hands keys over (KDN) has 16; 15 are usable, 0 to 14: one has to stay empty for the engine's self-test with a zero key, which one is not said (Google's driver never uses 15) | source-read |
| Keys | **wrapped ones only.** Google's security processor (the GSA) is "the only entity that can manage these keys": the kernel hands it a wrapped key and a slot's number, and never sees the key. Whether the host's own key registers take a raw key is not said, and is not to be tried | source-read |
| What Google uses | AES-256-XTS, 4096-byte data units, a data unit number of 8 bytes; after the GSA has put the key in, the kernel writes 0x80000008 and 0 to the slot's words 16 and 17 (on, capability 0, 4096 bytes) | source-read |
| Turning it on | always on; the standard's enable bit in `HCE` is not there | source-read |
| A slot changing | no encrypted request may run: Google's driver stops all I/O and waits for what is in flight | source-read |
| The request | the GSA can be told to expect the slot and the data unit number in the request descriptor or in the PRDT (command 75). Google's UFS driver never tells it, and has no PRDT code of its own, so the request descriptor's standard fields are what is left | inferred |
| Self-test | `ENC_STAT` (top block + 0x8): bit 4 done, 3:0 failures; Google's driver waits for it after the host is powered | source-read |
| The GSA | mailbox block at 0x0E010000 (the same block as the CPM's, version 2, one message at a time, 16 words): request {command, count, arguments}, answer {command with bit 31, error, count, values}. 70 makes a long-term wrapped key, 71 rewraps one for this boot, 72 derives a secret from one, 73 puts one into a slot (or empties it), 74 puts all back after a power loss, 75 chooses the mode. Data through one 4096-byte buffer below 2^36, which the GSA reads behind an SMMUv3 (`amb_smmu`, 0x05B80000, stream 0x8201) | source-read |

**Unknown until a phone run**: what the boot loader leaves in the slots, whether the GSA answers this kernel, whether that SMMU lets the buffer through as the boot
loader leaves it, how long a wrapped key is, and whether a wrapped key made here still works after an Android update or a bootloader unlock.

**Not done, on purpose**: reading or writing any slot but this kernel's own (14; the others can be another system's), command 72, raw keys. If the GSA does not answer, AES-XTS on the CPU above the block device is the
way that needs nothing of Google's; it is not written.

### Read-only system image, in QEMU

**What QEMU shows** (`qemu/run-lga-ufs.sh`, QEMU 11.1.3, `-cpu max`, 8 cores, 7 GB, XNU's window 4.2 GB, the QEMU `ufs` device holding a GPT
(`tools/mkgpt.py`: Pixel-like partition names, `userdata` holding the system image): the shim, the loader, `frankel_ufs` kernel, `ufs_native_soc=lga-qemu`
(the entry's quirks on QEMU's PCI controller), the GPT read (17 partitions), `/dev/ufs_userdata` mounted read only and made the root, launchd, the jobs
started (100 spawned lines by minute four), SpringBoard's home screen drawn by the CPU into the framebuffer (a picture taken through the monitor, `qemu/fbshot.py`), all eight
processors active (the loader's own core joins after the kernel asks). **What it cannot show**: the real `lga` entry's addresses and the top block (no such
device in QEMU), ABL's state, the M-PHY, the SMMU, DMA, timing, MCQ-versus-doorbell, whether the IID setting is what the host wants, and anything of a
panel. `lga-qemu` and `lga` differ in exactly the PCI discovery, `may_enable` (QEMU's controller is enabled from reset; the phone's never) and the `look` hook.

## Cold re-init (`ufs_native_cold=1`)

For a phone whose ABL leaves the host down (PixOS saw that on a 6a; **not known for a Pixel 10**). `drivers/storage/ufs/host/hakios.ufshc.lga.h`, entered from
`hc_own_probe` before any host register is read; `mkimage.sh -U 5 -F FW` asks for it. **Never run on a phone.** After step 20 the existing driver goes on from NOP OUT.

**Sources.** *GOS*: [GrapheneOS kernel_pixel](https://github.com/GrapheneOS/kernel_pixel) `17-muzel`, `private/google-modules/soc/rdo/` (blob `3dc90b3e` of `ufs-google.c`, line numbers below; GPL-2.0, facts only, nothing copied).
It is the flow of the factory image's own module: `ufs.ko` of frankel `cp3a.261005.005`'s `vendor_boot` has its strings ("phy init skipped", `psm_status_hsios`). *AOSP*: `private/devices/google/lga/dts/`, `muzel/dts/` in `azagramac/pixel10-kernel-aosp` at
6f689be7fa23 (older: sets `T_ACTIVATE` to 0xA before the PHY; GOS and the module's flow do not, and neither does this). *Levels*: **source-read**, **data-read** (the factory image's files), **guess**, **unknown**. Nothing is *tested* on a phone.

### How Linux gets power, and what is reachable after ABL

| Thing | Who owns it | How Linux asks | From EL1 here |
|---|---|---|---|
| Power domains `hsio_s`, `hsio_s_ufs_prep`, `hsio_s_ufs` | the CPM (a microcontroller with Google's `cpm.img`) | mails on the **non-secure** AP client of its mailbox (MBA), `cpm_ap_ns_req` 0x05260000, `cpm_ap_ns_resp` 0x05261000: request, polled for the answer. `lga-mba.dtsi:517-539`; `power_controller_main.c:214,305` | the client is the AP's; whether the CPM answers after ABL's hand-over is **unknown**. Linux resets the queue at its own boot, after ABL's use of it, and this does the same (source-read) |
| PHY reset | CPM, same mailbox | `rst-cpm.c:70`, service 8 | same |
| Reference and aux clock gates | **EL3** (`use-smc` in `lga-cpm-clk.dtsi:336,368`) | SIP call 0x82000702 (LPCM 6; clock 3 or 16; 1), `clk-cpm.c:301` | a plain SMC from EL1: the shim leaves `HCR_EL2.TSC` clear. EL3's answer without pKVM below it is **unknown**; a refusal ends the attempt with the register dump. Nothing in the secure world is changed, read or patched |
| Rails: L1S 0.75 V, L24S 1.2 V (PHY), S11S 2.5 V (VCC), S13S 1.2 V (VCCQ) | PMIC DA9188, through the CPM | **Linux does not set them**: `google,monitor-only`, "leave as default PMIC OTP value" (`lga-ap-pmic.dtsi:17,634,659,685,931`; volts in `lga-frankel-pmic.dtsi:429-461,645`). `UFS_PWR_EN` gates VCC and VCCQ ("Set UFS_EN to 0 to disable vcc/vccq", `ufs-google.c`). The only PMIC write in Google's UFS driver is behind `google,cpm-override`, in no tree (`:413`) | **no PMIC mail exists in this code**: no voltage is set, read or written |
| Pads RESETB, PWR_EN, REFCLK | AP | MMIO, `lga-pinctrl.dtsi:1369-1385,1454-1468`, `common.c` (`DMUX` = bit of the function; `TXDATA` OE, out, pull) | allow list; `hsio_s` must be on |
| M-PHY firmware, 40960 bytes (the "125 KB" written here before was the header's source text) | Google's | `lga/ufs-phy-fw-patch.h`, version 02.28; loaded in mode 2 | `ufs-phy-fw.py` takes it from the owner's `vendor_boot`: **byte for byte the public header** (sha256 `7ed6f1d1...`, data-read), never committed |
| `phy-cal-data` | **ABL**, from OTP | required by Google's driver (`:771`), in no dts and not in `vendor_boot`'s trees (data-read): ABL adds it (mainline's series says so) | read from ABL's tree (the loader passes `abl_fdt=`); **no OTP is read here**. Absent: no calibration and it says so |

**What cannot be done here, and what is left if so.** EL3 refusing the clock SMC, or the CPM ignoring this client, cannot be worked around without changing secure firmware, and that is out. The alternatives then are what ABL leaves: as it is
(`xnu-frankel-ufs.img`), or out of Hibern8 (`-H`). There is no way to stay in ABL's UFS driver: nothing of ABL is callable after hand-over (nothing read says otherwise, and `fastboot boot` offers no such thing). Failing those, the system image cannot come from this phone's flash: the RAM route is what remains.

### The order

`ufs-google.c` unless named; steps 3-5 are Google's notifier for a domain power-up, which Linux runs on resume (at its boot the domains are `on-at-init` and it assumes them on, `:300`).

| # | Step | Source | Level |
|---|---|---|---|
| 1 | Mailbox: clear, config as `goog_mba_ctrl_startup`, queue reset (word 0x100 in slot 0), wait outstanding 0 | `goog-mba-cpm-iface.c` `cpm_iface_init_q_mode`, `goog-mba-ctrl.c:332` | source-read; polled instead of interrupts: guess |
| 2 | `hsio_s` state (LPB service 5, id 24, GET); on only if not 3, then wait for its event | `power_controller_main.c:214`, `lpb_service.h` | source-read |
| 3 | `hsio_s_ufs_prep` on (LPCM service 8, `0x01030101`) | `:305`, `lga-base.dtsi:2162`; "no effect" if already there, `ufs_google_init`'s comment | source-read |
| 4 | Read PSM status (0x3C00B108, D210, E108: log only) and `PWR_CTRL`. EXT_LD_DONE and INIT_DONE set: **PHY up: no PHY init** (Linux's first probe: `phy_init_needed` false, `:1478`). Else 5 and 13-18 | `lga-base.dtsi:595`, `:993` | the decision is a **guess** |
| 5 | PRE_ON, cold only: mode 2 (`SRAM_BYPASS` clear, `BOOTLOAD_BYPASS` set), `PHYCLK_SEL` \|= 2, `MPHY_CFG` \|= 1, `CFG_CLKSEL` \|= 2, `REXT_EN` clear | `:955`, `:300` | source-read |
| 6 | `hsio_s_ufs` on (`0x01000101`) | `:631`, `lga-base.dtsi:2170` | source-read |
| 7 | Crypto self-test done: `ENC_STAT` bit 4 (400 us; here 1 ms) | `:300` | source-read |
| 8 | Pads: REFCLK as `refclk_on`; RESETB low; `UFS_PWR_EN` high, 2 ms; reference clock SMC, 310 us; RESETB high. **Different from Google's power-off/on: PWR_EN is never driven low** | `:538` | source-read |
| 9 | Vendor bits of IS cleared; HCE 0, then 1 | `:300`; `ufshcd.c` | source-read |
| 10 | `HCLKDIV` 0xC8; `AWUSER_VC` 1, 1 | `:1715` | source-read |
| 11 | `CBULPH8` 0, `CFG_UPD` 1 | `:1449` | source-read |
| 12 | PHY up: straight to 19 | `:1478` | source-read |
| 13 | RMMI attributes; TX EQ pre-de 0; `CFG_UPD` | `lga/ufs-platform.c` | source-read |
| 14 | PHY reset off (`0x01030604`) | `rst-cpm.c:70`, `reset_v2.h` | source-read |
| 15 | `SRAM_INIT_DONE`, 570 ms | `:1449` | source-read |
| 16 | Calibration through the PHY's indirect registers, then the done bits | `:1421`, `:1370` | source-read |
| 17 | Firmware: `SRAM_APB_MODE` 1, words into 0x3C700000, mode 0, `EXT_LD_DONE` | `:1449` | source-read |
| 18 | `DME_MPHY_DISABLE` 0; TX FSMs 1, RX FSMs nonzero (1 s each) | `lga/ufs-platform.c` | source-read |
| 19 | `DME_LINKSTARTUP`, three tries, HCS.DP | `ufshcd.c` | source-read |
| 20 | `T_ACTIVATE` + 1; C-port both ends; `BUSTHRTL` power gating off; aux clock; `UTRLRDY` | `:1715`, `:1591`, `:1618` | source-read |
| 21 | The driver: NOP OUT, `fDeviceInit`, power mode, READ CAPACITY, GPT | `hc_own_probe` | QEMU |

The link stays at **PWM-G1**: no gear change is written (Google's needs calibration, Adapt and PA_PWRMODE). Enough for NOP OUT, the GPT and a mount; a first look, not SpringBoard's speed.

**Safety.** `hc_pol.ro` stays: `.read_only` on the entry, and the write guard is in force from before the first command. `fDeviceInit` and START STOP UNIT (a query flag and a power state, no data out) are the same as when the driver enables QEMU's host, and pass `hc_refusal`. Every store of the file is through `cold_wr` and its allow list or `cold_host` and its list; the mails are `cold_mails[]`, the SMC is one function with fixed arguments. `audit-image.py` compares those lists with its own copy, refuses names of PMIC, OTP, fuses, GSA, `bl31`, RPMB in the file, a second SMC or another store, and takes `ufs_native_cold` only with `ufs_native_ro=1` and without `h8exit`.

**The firmware** is an entry of the payload, in RAM from the boot image, not a file in the small root: this code runs before there is a root. `ufs-phy-fw.py vendor_boot.img out.bin`, `mkimage.sh -U 5 -F out.bin`.

**QEMU** (`UFS_FW=... qemu/run-lga-ufs.sh 100 ufs_native_cold=1`, `ufs_native_soc=lga-qemu`, with `phy-cal-data` added to the tree): the power steps, mailbox, pads, SMC, SRAM and PHY are skipped, as QEMU has none; firmware entry found (40960 bytes), `abl_fdt=` read and 2 calibration values parsed, HCE, the DME attributes logged (QEMU's host takes only link startup: its failures are let through there alone), link up, then NOP, `fDeviceInit`, the GPT (17 partitions), mount and launchd as before. **Untested anywhere**: every mail and its answers, EL3's answer, the pads, the PSM reads, whether top registers read in PREP, the SRAM load, the PHY, the step-4 decision, the real link, DMA behind `inf_smmu`, and timing.

## CPU features

QEMU 11.1.3's `-cpu max` has pointer authentication (QARMA3, address and generic), BTI, MTE (instructions; no tag memory), SVE and SME; the shim's `cpu:` line
says `pauth addr 5 generic 1, bti 1, mte 1, sve 1, sme 2`. There is no A520, A725 or X4 in QEMU and its cores are all one kind per machine: `cortex-a710`
(Armv9.0) is the nearest; launchd spawned SpringBoard on it too (`cpu:` there: pauth 5/1, bti 1, mte 1, sve 1, sme 0). **XNU 8796 needed no fix** for any of it: it started on all eight cores (`cpus=8 bootcpu=7
core0=2`: `core0=2` gives the loader's own core to the kernel, else seven; `small_cores_after=0` starts the slower cores at once, else after 28 s), ran
launchd and SpringBoard, with no exception, PAC or BTI fault in the log. The kernel is arm64 (not arm64e) and iOS 16.5's iPhone X userland is arm64: neither uses
PAC, BTI, SVE or SME, so this shows they are *harmless* to XNU, not that they work. Nothing was seen that FPAC, `SCTLR` or `CPACR` settings of Google's
firmware could not change on the phone; the cores' real state is what the `cpu:` line there will say.

## Early console

In the order they exist:

1. **Coloured bands**: the shim, once it has the framebuffer. A photograph says how far it got; needs step 4's framebuffer and pixels reaching the panel.
2. **The DesignWare UART** at 0x0DB62000, 16550-style, 1.8 V on SBU: the shim could write it from entry, and needs nothing else on the phone but a breakout.
   `platform_frankel` has `.uart = 0` today: the loader's UART code is PL011's, so this is code to write in the loader and shim.
3. **ramoops** at 0x95200000, kept across a warm restart for ABL: `pmsg` read back from Android. Works with no screen at all, at the price of a restart per look.

## What to take from PixOS

Its top level is MIT, and parts are under other licences (`THIRD_PARTY.md`, row by row). Credited here, nothing copied so far. Worth having, by a reading of its
documents rather than a trial: a **build-time audit** that rejects any path writing to storage in code before the kernel (`docs/SAFETY.md`, Pixel-only: the loader on
the S9 needs writes for its log partition, so it does not transfer unchanged), and **an unattended loop** of build, `fastboot boot`, read the log, reset back to
fastboot (`docs/AUTOMATION.md`). Its QR log channel answers a problem step 4 also has: reading a screen without a cable.

## The GPU's interface, for later

The driver written since does not use this interface: [pixel10-gpu.md](pixel10-gpu.md). None of this is copied. Facts from Google's `private/google-modules/powervr/pvrsrvkm` at the same commit, whose files are headed
**Dual MIT/GPLv2**. What the phone's firmware is: [soc-support.md](soc-support.md).

- **To user space:** one DRM node. `DRM_PVR_SRVKM_CMD` (command 0) carries nearly everything, as a services "bridge" call: 27 server bridges (`srvcore`, `mm`, `sync`, `rgxta3d`
  and others), with `DRM_PVR_SRVKM_INIT` and a few fence commands beside it (`pvr_drm.h`, `pvr_bridge.h`). This is not mainline's `drm/imagination` UAPI, which Mesa's driver speaks.
- **To the firmware:** a kernel CCB, a firmware CCB and client CCBs, per `volcanic/rgx_fwif_km.h`, with its layout tied to the DDK version: 25.3 here.
- **Size:** 559 files; 191 under `volcanic/`, the generation's own.
- **What a port would face:** Imagination's closed user-space driver expects this bridge and is not an option under iOS, Mesa has no Volcanic, the open firmware does not exist for this core
  and the phone's goes through a Trusty app. Metal on Vulkan needs a Vulkan first. The estimate in soc-support.md stands.

## The cameras, a step at a time

What is there (the stock device tree, Google's factory image CP3A.261005.005, overlay for board 0x703xx): four LWIS
devices, `sensor-barghest` (rear wide, on an I3C bus), `sensor-dokkaebi` (front), `sensor-leshen-uw` (ultra-wide) and
`sensor-dokkaebi-tele`, each with an actuator, OIS and EEPROM; their supplies from an SLG51002 (0x75) and an RT6160
(0x77) on I2C bus 7 and from pads of the DA9188; the flash, an LM3644 (0x63), on the same bus. Google's kernel has no
camera driver in the usual sense: LWIS hands register windows of the sensors, the CSI receivers and the ISP to the
camera HAL, which holds the sensors' mode tables and the ISP's programming. None of that is public.

| Step | What | State |
|---|---|---|
| 1 | I2C bus 7 (`lga_i2c=`, `drivers/soc/lga/i2c/hakios.lga_i2c.c` over `drivers/soc/i2c/hakios.dw_i2c.h`) and the flash as a flashlight (`lga_flash=`, `drivers/camera/flash/`): the chip's ID, each LED lit, `/dev/hakios-torch` for iOS | written, tested on a computer, not run on a phone |
| 2 | The cameras' power chips: the SLG51002's and RT6160's IDs (their enables are pads of the DA9188, asked of the CPM) | written, tested on a computer, not run on a phone: `lga_camera=2`, [pixel10-camera.md](pixel10-camera.md) |
| 3 | Each camera's supplies in the stock tree's order, its clock and reset, its ID over its own I2C bus; everything off again | written, tested on a computer, not run on a phone: `lga_camera=3` and `4`; the first rail writes, so with the owner present |
| 4 | CSI-2 receive: raw frames of each sensor into memory, and of the receiver's own test picture | written, tested on a computer, not run on a phone: `lga_camera=5` to `7` |
| 5 | The frames given to iOS's capture stack, which makes the picture itself, as on the S9 | written, tested on a computer in parts, not run on a phone: `lga_camera=8` |

Step 4 needed what only Google's camera HAL holds. A separate reader wrote the facts down; the long sensor tables stay on the
phone's own vendor partition, where the driver reads them at run time.

## USB: the phone as a device (`lga_usb=`)

The kernel's log and a line console on a computer's serial port (`/dev/ttyACM0`), USB 2.0 high speed, as on the Galaxy S9.
**Written and tested on a computer, not run on a phone.** The controller is a DesignWare DWC3 (a DWC_usb31) at 0x0C400000
and its driver is the S9's, `drivers/usb/dwc3`; the Tensor's half is `drivers/usb/lga`: the CPM switches the
port's subsystem, two power domains, clocks and resets on, then the USB 2.0 PHY is set up. The order is not quite that of
mainline Linux's two drivers (`dwc3-google.c`, `phy-google-usb.c`): it has the two changes Omamobile's kernel (GPL-2.0, read for
the fact) needed on a Pixel 10 Pro Fold: the PHY's clocks run before its registers are written, and VBUS is reported after its reset.

`lga_usb=5` is the default where the driver is built, `0` leaves it out, `1` to `4` stop earlier (the driver's head says
where). Nothing is switched without `lga_cpm=3`: the port's registers fault before their clocks run, so the kernel does not
even read them. A first run on a phone, one step at a time:

| Line | Expect | If not |
|---|---|---|
| `lga_cpm=3 lga_usb=1` | the state of subsystem 23 | the CPM's own lines say why |
| `lga_cpm=3 lga_usb=2` | `DWC3 with the port on:` and an ID beginning `3331`; the SMMU's line; the PHY's step | a reset or clock the CPM refused is named |
| `lga_cpm=3 lga_usb=3` | the soft reset done, `set up` | no end of the reset: the PHY gives no clock |
| `lga_cpm=3 lga_usb=5` | a computer sees `1209:0001`, and the log | the questions below |

What only a phone can answer:

- **Do D+ and D- reach the connector?** They pass a repeater (TI's TUSB2E11) and a switch in the USB-C port controller. After
  `fastboot boot` both should be on, after a start from flash the repeater's 3.3 V should be off. `lga_usbc=`
  ([pixel10-usbc.md](pixel10-usbc.md)) says in the log which, and can turn it on.
- **Does the SMMU let the controller at its memory?** It is given a MiB of the boot loader's own reservation, which worked
  on a Pixel 10 Pro (NOTICE). The driver says what the SMMU does and writes nothing to it.
- **Does the port run without SuperSpeed** after a boot loader that may have used it? SuperSpeed itself needs Google's
  firmware for its PHY, which is not ours to carry.

An unplugged cable is noticed where the USB-C driver runs (`lga_spmi=2`); without it the link rests until the computer is back.

The phone is only ever the device: no host mode, no power out. The charger and the gauge stay as the boot loader left them.

## The keys (`lga_keys=`)

Power, volume down and volume up as iOS's side button and volume. **Written and tested on a computer, not run on a phone.**
On a Pixel 10 Pro, whose keys are on the same pads, the Pixel 10 Pro port's owner has seen all three work under iOS (NOTICE).

| Key | Arrives at | Held | Its pull | Its interrupt (not used) |
|---|---|---|---|---|
| power | CPM pin controller (0x05280000), pad 0x30 | low | up, in the pad | SPI 613 |
| volume down | pad 0x33 | low | up, in the pad | SPI 608 |
| volume up | pad 0x34 | low | none in the pad: the board's | SPI 607 |

How sure: the three pads, their level and their pulls are in the phone's stock device tree (`gpio-keys`), the same for
every board revision in it. Power's pad is not the key itself but a copy of the main PMIC's power-key line, which other
chips share; it is only ever read.

`drivers/input/hakios.lga_keys.c` reads the pads from a thread and writes no register. `lga_keys=0` is off, `1` says presses
in the log only, `2` also tells iOS and is the default where the driver is built. It needs `lga_gpio=1`; without it one line
says so and nothing is read. Told to iOS by default because a wrong reading is bounded: a key that reads held from the start
is not believed until it was seen released, a key held for 20 s is let go, a pad that changes over 40 times a second is
dropped, and a pin controller that reads all zeros or all ones is no key.

What the polling costs: 33 wake-ups a second and nine register reads at each, screen on or off, because nothing here can
tell the thread to stop. The pads' interrupts would cost nothing, but need writes to the pads' interrupt registers.

First test, with any image that reaches a log (`lga_gpio=1 lga_keys=1` first, for a run that tells iOS nothing):

| Do | Expect | If not |
|---|---|---|
| start, no key held | for each key `cpm pad 30, function 1, pull 2, reads released` (33: the same; 34: `pull 0`), then `watching every 30 ms` | `not as the stock kernel sets it`: send the line. `reads held` with no finger on it: that key stays silent, on purpose |
| press volume up, volume down and power, one after another | a `down` and an `up` for each, with the right name | nothing for power alone: its line is the PMIC's copy; say so |
| hold power, press volume down | both `down`, then both `up` | |
| leave it alone for five minutes | no key line at all | presses nobody made, most likely of volume up: its pull is the board's |
| again with `lga_keys=2`, once iOS shows a screen | volume moves; a short press of power locks, another wakes | the log has the `down` but iOS does nothing: the HID service, not the keys |

What only a phone can answer: whether the boot loader leaves the pads as the stock kernel sets them; whether volume up has
its pull on the board; whether power's copy follows the key while this kernel runs.

**The way out of a hang is not this driver's.** Holding Power alone restarts the phone from the PMIC, whatever the kernel does;
nothing here writes to it. Google's help says
[at least 30 seconds](https://support.google.com/pixelphone/answer/16250690), and Power with volume down for
[up to 30 seconds](https://support.google.com/pixelphone/answer/16493042) for fastboot on a Pixel 6 or later. Whether either
is shorter on this phone is not known. Android's own power and volume up for 6 s is its kernel's debugging aid and does not exist here.

## Wi-Fi

[pixel10-wifi.md](pixel10-wifi.md): a BCM4383 on PCIe port 1, driven by the Galaxy S9's brcmfmac (`lga_wifi=1` to `5`, off by default) with the phone's own firmware, read
from its Android at run time. Written, built and host-tested, not run on a phone; the page has the first runs, step by step.

## Bluetooth

[pixel10-bluetooth.md](pixel10-bluetooth.md): the other half of the same chip, on a serial port of the main processor (`lga_bt=1` to `7`, off by default; from 4 on also
`lga_bt_power=1`, because it sets two pads of the main power chip). Written, built and host-tested, not run on a phone.

## The modem

[pixel10-modem.md](pixel10-modem.md): Samsung's S5400 on PCIe port 0 (`s5400=1` to `8`, off by default; from 3 on also `s5400_power=1`, for the radio
`s5400_radio=1`). Its files are read from the phone and never written. Written, built and host-tested, not run on a phone. With `s5400_user=1` a program has the telephone
through `/dev/scion-modem`. No emergency calls.

## GPS

[pixel10-gnss.md](pixel10-gnss.md): Samsung's S5540 on SPI bus 6, which works its position out itself. The wire (`lga_gnss=`), the protocol and iOS 27's
daemon are written and host-tested; the chip's firmware comes through the modem (`s5400=7`, [pixel10-modem.md](pixel10-modem.md)), not run on a phone either.

## Temperatures

[pixel10-thermal.md](pixel10-thermal.md): the sensors belong to the CPM, which is asked four to ten times a second (`lga_thermal=1` to `4`, off by default; needs `lga_cpm=3`). When it
is hot the largest cores are left idle and iOS is told; at the stock limit the phone shuts down. Written and host-tested, not run on a phone.

## Calls, texts and mobile data

[pixel10-cellular.md](pixel10-cellular.md): the way from the Samsung modem into iOS, and why it is a daemon of ours and not CommCenter. The conversation with
the modem and the texts' coding are written and tested against a made-up modem; the daemon, iOS's side and the kernel's device are written and compile, none has run on a phone. No emergency calls or texts, and Messages does not show the texts that come yet; both are said in a window.

## The CPU's speed

[pixel10-cpu-speed.md](pixel10-cpu-speed.md): each group of cores has a register that takes a level of the chip's own table (`lga_cpufreq=1` reads, `2` to `4` set, off by
default; needs `lga_cpm=3`, and `lga_thermal=2` to go over 1200 MHz). Its ceiling falls with the temperature. Written and host-tested, not run on a phone.

## The speakers and microphones

[pixel10-audio.md](pixel10-audio.md): the two amplifiers' control bus is the main CPU's and has a driver (`lga_amp=`); their samples and clock, and the
microphones, belong to the AoC, and `lga_sound=1` to `5` plays and records through its firmware, off by default and quiet by design.

[pixel10-aoc.md](pixel10-aoc.md): that core. The kernel can load the phone's own firmware for it from its vendor partition, have the phone's security processor check it, start it
and talk to it (`lga_aoc=1` to `5`, off by default). Written, built and host-tested, not run on a phone; the page has the first runs, step by step.

## The touch screen

[pixel10-touch.md](pixel10-touch.md): the chip is on an SPI bus the main CPU has at the start, and has a driver (`lga_touch=`; 1 a look, 2 the fingers to the
log, 3 to iOS). Once the AoC runs it is asked for the bus. Not run on a phone.

## The sensors

[pixel10-sensors.md](pixel10-sensors.md): motion, compass, barometer, light and proximity are the always-on core's in Android. While that core does not run, the main CPU
reads the chips itself over their pads (`lga_sensors=`; 1 a look, 2 the samples to the log, 3 to iOS). They need two supplies that the boot loader most
likely leaves off (`lga_sensors_power=1`). Not run on a phone.

## What iOS 27 would need for this phone

Not implemented, not planned in this repository: this is what the evidence says, for whoever does it. The kernel here is XNU 8796 (iOS 16.5).

- **Kernel and arm64e.** iOS and iPadOS 27 is **xnu-12377.121.6** (Apple's `xnu-12377.*` tags; the newest is `.121.6`; UniXNU's
  `ipados-27.0.1-24A446` profile pins it, "with the Darwin 26 calls") and is **arm64e only**: UniXNU's `docs/porting/arm64e.md` says 18 is the
  last release that supports arm64. Everything in the userland and the kexts is arm64e, so the kernel has to be built with pointer
  authentication and the cores have to have it. 16.5, what runs today, is arm64.
- **PAC on these cores.** The Cortex-A520 (cores 0-1), A725 (2-6) and X4 (7) are Armv9.2-A. LLVM's AArch64 target lists
  `FeaturePAuth` and `FeatureFPAC` for each of the three (`AArch64Processors.td`, `A520`, `A725`, `X4`; main at 2026-11-06), and
  `HasV9_0aOps` reaches `FeaturePAuth` through v8.3. **Level: the compiler's model of the cores, not a register read.** The first
  probe run reads `ID_AA64ISAR1_EL1`, `ID_AA64ISAR2_EL1`, `ID_AA64PFR1_EL1` on the boot core and prints `pauth addr/generic`, BTI and MTE
  (`cpu:` line), which settles it for that core (UniXNU's check: APA or API, and GPA or GPI, non-zero, or APA3 and GPA3). Not read from a
  Google source: whether Google's firmware leaves them on at EL2 (the shim sets `HCR_EL2.API/APK` where the ID register says the core has
  them, so EL1 may write the five key registers).
- **FPAC.** FEAT_FPAC makes a failed `AUT*` fault at the instruction (ESR EC 0x1C) instead of poisoning the pointer. XNU 12377 knows the
  encodings (`ID_AA64ISAR1_EL1_API_FPAC_EN`, `_FPACCOMBINE` in `proc_reg.h`) and handles `ESR_EC_PAC_FAIL` in `sleh.c` (8796 has the handler
  too); how its boot code and the kernelcache's chained fixups behave on a QARMA3/FPAC core rather than Apple's is the thing to test.
  UniXNU's note: signatures are made on the device, so the CPU's algorithm need not match Apple's.
- **UniXNU's layering**, from its README and docs: a **UEFI environment** (the UniXNU package and `DarwinBoot`, the loader that starts
  XNU) over **shared SoC repositories** (`UniXNU-<soc>-common`: platform support) and **device repositories** (board configuration and
  hardware), with **OS profiles** (`profiles/os/*`: the XNU tag, the IPSW pins, prelink roots, patches; `profiles/arch/arm64` and
  `arm64e`) and **components** (drivers, `components.toml`), packaged by one script with `--os`. This repository is the same split
  by another route: `scion-soc-lga` (SoC), `scion-frankel` (device), `xnuloader` (the loader), a shim in place of a UEFI. The
  mapping, if the Pixel 10 were to move to UniXNU: the shim's job (EL2, RAM map, PSCI, framebuffer, watchdogs) is a UEFI port's
  `LagunaPkg`/`frankelPkg`, which does not exist (README of `scion-soc-lga`, "How HakiOS starts here"); a UEFI is the only thing UniXNU
  asks of the phone.
