# iOS 27 on the Pixel 10 (frankel, Tensor G5 "lga")

Written 14 November 2026, brought up to date 22 December 2026: **nothing here has run on a Pixel 10 yet.** Every result
below is from builds on the Mac mini and from QEMU, and says so. A QEMU result is not a phone result.

The order this page answers: what exists for the Pixel 10 on each line; what the Tensor G5 needs that the Galaxy S9's Exynos 9810
did not, and the reverse; the drivers; the iOS 27 kernel for this phone; how far it runs in QEMU; the root; the first test.

## Where each line stands

| Line | Kernel | What exists | Run where |
|---|---|---|---|
| iOS 16.5 (`ios-16.5`, xnu-8796, arm64) | `make frankel_defconfig` / `frankel_ufs_defconfig`, HakiOS's own GICv3 code | the lga boot shim ([scion-soc-lga](https://github.com/Scion-Project/scion-soc-lga)), `xnuloader` `platform_frankel`, read-only UFS for Google's host (`hakios.ufshc.c`'s `lga` entry, and `ufs_native_cold=1`), the frame kicker `lga_kick=`, boot images on the mini (`~/s9/p10/`, [scion-frankel](https://github.com/Scion-Project/scion-frankel) `FIRST-TEST.md`) | QEMU only: to SpringBoard off QEMU's UFS (6 November). Never on a phone |
| iOS 26 (`ios-26`, xnu-12377, VMAPPLE) | Scion's own: `make blazer_defconfig`, `SCION_NATIVE_PAC=1` | `devices/blazer` (Pixel 10 Pro) with the author's MIT `carried/` files, not built; [two-bases.md](../two-bases.md) | QEMU: to `image4 interface not available` (trust caches). Never on a phone |
| iOS 26, ios-on-pixel-10 (Anders Madsen, private `Scion-Project/scion-blazer`, used with permission) | its own xnu-12377 tree, carrying ios-tegu's changes (no licence: not importable) | iOS 26 to Home and Settings on **his Pixel 10 Pro**, five A725 cores, touch, display, UFS reads, a boot chooser (his `NOTES.md`, 4 November) | **On a phone** (his). The only Tensor G5 phone result there is, and not Scion's code |
| iOS 27 (`ios-27`, xnu-12377, the S9's layer) | **`MACHINE_CONFIG=FRANKEL`**, this page: Scion-Project/xnu `p10/frankel-ios27` | the board, its console and PSCI, the UFS driver, the loader's device tree for it, the root recipe changes | QEMU: iOS 27.3 (24C69) through every boot task to SpringBoard and backboardd, on 8 cores, its root writable (below). Never on a phone |

What blazer proves for this SoC, as facts (credit: Anders Madsen, ios-on-pixel-10): XNU 12377 and arm64e iOS user space run on
Tensor G5 cores; ABL's framebuffer and the panel can be driven; Google's UFS host can be read. What it did not do: run on the two
A520s (an erratum workaround bit it found clear) or the X4 (errata not handled), so it used the five A725s.

## Tensor G5 against Exynos 9810

### Pointer authentication and the instruction rewrite: not needed on this phone

The S9's root carries a rewritten shared cache and rewritten Mach-Os ([AOT-REWRITE.md](AOT-REWRITE.md), [FULLROOT.md](FULLROOT.md):
`a64e-rewrite`, `lse-rewrite`, the full AOT rewrite, `10-macho-a64e`) because the 9810's Mongoose M3 cores are ARMv8.0 and its
A55s ARMv8.2, without pointer authentication, while iOS 27's code is ARMv8.5+ arm64e. The Tensor G5's three core types, from Arm's
Technical Reference Manuals (ID register reset values; read 14 November from documentation-service.arm.com):

| Register field | Cortex-A520 (cores 0-1; TRM 102517 r0p3) | Cortex-A725 (2-6; TRM 107652 r0p2) | Cortex-X4 (7; TRM 102484 r0p2) | What it means |
|---|---|---|---|---|
| `ID_AA64ISAR2_EL1.APA3` | `0b0101` | `0b0101` | `0b0101` | address authentication, QARMA3, with EnhancedPAC2, FPAC and FPACCombined |
| `ID_AA64ISAR2_EL1.GPA3` | `0b0001` | `0b0001` | `0b0001` | generic authentication (`PACGA`), QARMA3 |
| `ID_AA64ISAR1_EL1.APA / API / GPA / GPI` | 0 | 0 | 0 | no QARMA5, no IMPLEMENTATION DEFINED algorithm |
| `ID_AA64ISAR1_EL1.LRCPC` | `0b0010` | `0b0010` | `0b0010` | `LDAPR`, `LDAPUR`/`STLUR` (the S9 rewrites these) |
| `ID_AA64ISAR1_EL1.JSCVT`, `FCMA`, `FRINTTS`, `BF16`, `I8MM` | 1 | 1 | 1 | `FJCVTZS`, `FCADD`/`FCMLA`, `FRINT32*`, BFloat16, int8 matrix (the S9 rewrites or traps them) |
| `ID_AA64ISAR0_EL1.TS` (A725, X4 tables) | | `0b0010` | `0b0010` | `CFINV`, `AXFLAG`/`XAFLAG` |

The A520's TRM gives its reset values as `xxxx` (configuration-dependent) and lists one defined value per field, the ones above.
So every instruction class the S9's rewrite exists for is implemented in hardware on all eight cores: **the shared cache and the
Mach-Os run as Apple ships them; no rewrite, no trap emulation.** Level of evidence: Arm's documentation of the cores, not a register
read of Google's silicon. The lga shim prints the boot core's `ID_AA64ISAR1/2_EL1` on its `cpu:` line, which on the first phone run
settles it for that core (QEMU `-cpu max` printed `pauth addr 5 generic 1`, the same encoding).

How PAC is used, chosen to match the S9 exactly: the FRANKEL kernel is plain arm64 like the S9's and leaves `SCTLR_EL1.EnIA/EnIB/EnDA/EnDB`
at 0. With the address keys off, `PAC*`/`AUT*` return the pointer unchanged and `BRAA`/`RETAA`/`LDRAA` act as their plain forms (Arm
ARM pseudocode: the enable check comes before any trap), so arm64e code behaves as it does on the S9's emulation, natively. Two
consequences handled:

- **`PACGA` has no enable bit.** It traps to EL2 when `HCR_EL2.API` is 0 and otherwise uses `APGAKey_EL1`, whose reset value is
  UNKNOWN per core. The shim already sets `HCR_EL2.API/APK` from `APA3` (scion-soc-lga `start.S`); branch `p10/ios27-pac-keys` now
  also zeroes all five EL1 key pairs on every core in `el2_setup`, so a `PACGA` value made on one core checks on another.
- **FPAC** faults a failed `AUT*` only when the key is enabled, so with the keys off it never fires.

Real PAC (per-boot keys, `SCTLR` enables) is possible later from the VMAPPLE layer's `SCION_NATIVE_PAC` code (`0090`, `0098`), behind
a boot argument; not done here.

### The rest

| | Galaxy S9 (Exynos 9810) | Pixel 10 (Tensor G5) | Consequence |
|---|---|---|---|
| Interrupts | GIC-400 (GICv2) | GICv3 with GICv4 redistributors, 256 KB a core | the layer's GICv3 path (SWEET's), frame stride `0x40000` |
| Timer | virtual timer PPI 11 (INTID 27), CNTFRQ 0 at handoff (26 MHz set by the ADT) | PPI 11, CNTFRQ set by firmware (38.4 MHz) | same INTID; no override needed |
| CPUs | 4 A55 + 4 M3, two MPIDR schemes, PSCI by SMC | 2 A520 + 5 A725 + 1 X4, MPIDR Aff1 = core, PSCI by HVC to the shim | SWEET's topology (Aff1) as is; PSCI conduit per board |
| Page size | 4 KB (A5XELTE layout) | 16 KB (SWEET's, iOS's own) | the iOS-native page size |
| Console | framebuffer, USB CDC-ACM (dwc3) | DesignWare 16550 at `0x0DB62000` (reg-shift 2, 32-bit) on USB-C SBU after `fastboot oem uart enable`; framebuffer; ramoops | `snps,dw-apb-uart` support added |
| Boot chain | S-Boot -> Starbite shim (GPL, private) -> XNU | ABL -> lga shim (Scion) -> xnuloader (Scion) -> XNU | Scion's own code end to end; an ADT built by `xnuloader` (`adt_layer=s9`) |
| Display | command-mode panel through DECON, kicked by the S9 driver | command-mode DSI (flea), DC9x00, frame kick at `OUTPUT0_START` | the display core and the DC9x00's driver (`hakios.disp_core.c`, `hakios.lga_dpu.c`), built for both bases; on by default on the phone |
| RAM | 4 GB, banks | 12 GB, ABL's map | xnuloader's window (largest free block, up to 6 GB) |

What the S9 has that the Pixel does not need: the AOT/PAC rewrite and its repair steps, PAC trap emulation (`sweet_a64e`, compiled
in but nothing reaches it), the LSE stubs, the Exynos PMU reset path for `sweetreboot`.

## Drivers

| Block | iOS 27 FRANKEL kernel (this branch) | Source of facts | State |
|---|---|---|---|
| UART | `pe_serial.c` 16550 with `reg-shift`/`reg-io-width` (`snps,dw-apb-uart`), PL011 for QEMU; xnuloader gives `/defaults serial-device` | Google `lga-lsio.dtsi` (via `lga-check`) | QEMU PL011: works. DW UART: written, not run |
| Timers / GIC | the layer's GICv3 (`pe_fiq.c`, SWEET), `GICR_PE_SIZE` 256 KB, timer INTID 27 | `lga.dtsi`, `frankel.c` | QEMU `virt,gic-version=4`: 8 cores, SGIs verified |
| CPU bring-up / PSCI | SweetCPU, PSCI `CPU_ON` by `hvc #0` to the shim | `frankel.c` (`psci_hvc`) | QEMU: 8/8 cores came alive through the shim. A520/X4 errata: open (blazer kept to the A725s) |
| UFS | Scion's `hakios.ufs.c` + `hakios.ufshc.c` (`lga` entry, `ufs_native_cold=1` path behind its existing argument), `rd=ufsroot0 ufs_root=NAME`; writes only inside the partition `ufs_native_allow=` names | `lga-check.md`, Google `ufs-google.c` | QEMU (`lga-qemu`, QEMU's UFS): GPT read, iOS 27.3 root mounted and written. lga entry: not run; `lga-check` mismatches M1-M2 (LPB state) still open |
| Display | framebuffer from boot_args (xnuloader's GOP via the shim), `sweet-fbcon`, AppleCLCD (`sweet,display`); the display driver `hakios.lga_dpu.c` over the shared display core `hakios.disp_core.c` (on by default on the phone, `lga_display=0` off; only on a controller that reads as a DC9x00: it takes over the boot loader's layer without blanking and starts a frame every refresh, on the panel's pulse where the controller reports it; `lga_kick=HZ` is the plain timer as before), the panel's driver `hakios.lga_panel.c` (brightness, sleep, 60/120 Hz). iOS's display service calls both: frames as they are drawn, the screen off at a lock and on again (the fork's `SweetFramebufferPanel.h`), and the brightness CoreBrightness sets on the backlight service (`SweetBacklight.cpp`); in QEMU, with RAM for the controller and no panel, frames follow what iOS draws and lock, auto-lock and wake work | `pixel10-bringup.md`, `lga-check.md` | framebuffer: written, QEMU had none in these runs. Kicker: QEMU against RAM standing in for the DC9x00 (`q/k1-kicker.log`): it reads the chip id, writes `OUTPUT0_START`/`SW_CONFIG` every 33 ms; the counter cannot move there (plumbing only, as on 16.5) |
| Touch | the FT3683U read on SPI bus 20 (`lga_touch=`, docs/pixel10-touch.md); fingers go to the fork's `sweet_hid_touch()` | stock device tree, Google's GPL-2.0 modules (facts) | written and host-tested, not run on a phone |
| USB | the DWC3 port as a serial console and log (`lga_usb=`), [pixel10-bringup.md](../pixel10-bringup.md) | stock device tree, Google's GPL-2.0 modules (facts) | written and host-tested, not run on a phone |
| USB-C connector | plug, side, current offered, the way of D+ and D- (`lga_usbc=`), [pixel10-usbc.md](../pixel10-usbc.md) | stock device tree, Google's GPL-2.0 modules (facts), the boot loader through a separate reader | written and host-tested, not run on a phone |
| PMIC / charging | the battery gauge and power chips are read; nothing is written. The S9 PMIC entry points are answered "no" (`frankel_stubs.c`) | stock device tree | not run on a phone; any write needs the owner's go |
| GPU | nothing that draws yet: software rendering (CoreAnimation's CPU path, CoreImage software context). The PowerVR driver's kernel half (`lga_gpu=1` to `13`, [pixel10-gpu.md](../pixel10-gpu.md)): the core powered and identified, its firmware started, page tables, queues, recovery, a shader, a triangle into memory and onto the display, and the service programs draw through | the stock device tree, Google's published module (MIT), measurements, MIT, Anders Madsen (facts) | written and host-tested, not run on a phone; expect no GPU for a long time |
| Wi-Fi | the BCM4383 over PCIe ([pixel10-wifi.md](../pixel10-wifi.md)) | brcmfmac (ISC) | written and host-tested, not run on a phone |
| Modem | the S5400 over PCIe, from its power lines to registration, data and the GPS chip's firmware (`s5400=`, off by default; [pixel10-modem.md](../pixel10-modem.md)), on what is shared with the S9's | stock device tree, Google's published driver, a separate reader's pages (facts) | written and tested against a made-up modem, not run on a phone; no texts, no calls, no emergency calls |
| Calls, texts | the modem's messages (SIT) and texts' coding, `userland/src/phone` ([pixel10-cellular.md](../pixel10-cellular.md)); the daemon `scion-phoned` and iOS's side compile, off by default; **no emergency calls or texts; Messages does not show texts that come yet** | omamobile-modem-sit (MIT), a separate reader's page on the phone's own files, 3GPP | host-tested against a made-up modem, not run on a phone |
| GPS | the S5540 on SPI bus 6 as a pipe (`lga_gnss=`), its protocol and a back end of `scion-gnssd` ([pixel10-gnss.md](../pixel10-gnss.md)) | stock device tree, AOSP's CHPP, gpsd (facts) | written and host-tested, not run on a phone; **no position until the modem runs and gives the chip its firmware** |
| Bluetooth | the same chip on a serial port ([pixel10-bluetooth.md](../pixel10-bluetooth.md)), with the S9's driver for what any such chip shares, and one layer for both phones between iOS's bluetoothd and a chip that is not Apple's; on the root with `ENABLE_BT=1` | stock device tree; the phone's own patch | written and host-tested, not run on a phone |
| Temperatures | asked of the CPM (`lga_thermal=`, [pixel10-thermal.md](../pixel10-thermal.md)): the pressure for iOS through `thermald`, the largest cores left idle, a shutdown at the stock limit | stock device tree, Google's GPL-2.0 modules (facts) | written and host-tested, the shutdown seen in QEMU with made-up temperatures, not run on a phone |
| CPU speed | a level of the chip's own table for each group of cores (`lga_cpufreq=`, [pixel10-cpu-speed.md](../pixel10-cpu-speed.md)), by the S9's law, under a ceiling made of the temperatures | stock device tree, Google's GPL-2.0 modules and omamobile's (facts) | written and host-tested, not run on a phone |
| The always-on core | the phone's own firmware for it, read from its vendor partition, checked by its security processor, started, its services for other drivers (`lga_aoc=`, [pixel10-aoc.md](../pixel10-aoc.md)); sound and sensors are behind it | stock device tree, Google's GPL-2.0 modules (facts), the 10 Pro's port (facts) | written and host-tested, not run on a phone |
| Speakers, microphones | through that core to the two CS35L43 amplifiers, to iOS by `/dev/hakios-audio` and `/dev/hakios-mic` (`lga_sound=`, [pixel10-audio.md](../pixel10-audio.md)) | Google's Apache-2.0 header and GPL-2.0 modules, the Fold's Linux (facts) | written and host-tested, not run on a phone |
| Sensors | the ICM-45631, MMC5616WA, SPL07-003 and TMD3743 read by the main CPU over their pads (`lga_sensors=`, with `lga_sensors_power=1`), and the S9's HID services and rotation behind them ([pixel10-sensors.md](../pixel10-sensors.md)); not together with the AoC | the phone's sensor settings and firmware through a separate reader, public data sheets, MIT, Anders Madsen (facts) | written and host-tested, not run on a phone |
| Sleep | a rehearsal that stays awake and says what would have woken the phone (`lga_suspend=`, [pixel10-sleep.md](../pixel10-sleep.md)) | stock device tree, Google's GPL-2.0 modules (facts) | the rule host-tested, not run on a phone; the sleep itself is missing |
| blazer `carried/` (NFC, compass, charger decode, haptics, exit trace, USB readback) | not built on this base yet: each needs hooks of ios-on-pixel-10's kernel that are not importable | MIT, Anders Madsen | not carried tonight |

## The kernel

Scion-Project/xnu branch **`p10/frankel-ios27`**, on the S9's integration branch `s9/p1-everyday-ios27` (read only; a draft PR against
it). One tree for both phones: FRANKEL is a machine configuration of the same layer, not a fork of it.

- `makedefs/MakeInc.def`: `MACHINE_FLAGS_ARM64_FRANKEL = -DARM64_BOARD_CONFIG_SWEET -DARM64_BOARD_CONFIG_FRANKEL`: the layer's generic
  board (SWEET: GICv3, PSCI, Aff1 cores, 16 KB pages) plus the lga facts in `pexpert/pexpert/arm64/SWEET.h` under
  `ARM64_BOARD_CONFIG_FRANKEL`. `config/MASTER.arm64.frankel` is the S9's option set, so user space sees the same kernel configuration.
- `bsd/dev/frankel_stubs.c` (option `scion_frankel`): answers the S9-only entry points that shared files call; the PMIC calls refuse;
  and the kernel **refuses to boot** with any boot argument that starts an S9 driver (`usb_gadget`, `cp`, `wifi_pcie`, `cam_s9`, `shub`,
  `panel`, `sweetreboot`, ...), since those would program Exynos addresses that are other blocks' registers here.
- UFS: `profiles/ios-27.copy` (scion-kernel `p10/ios27-frankel`) copies Scion's UFS driver and PCI bridge into the tree; only FRANKEL
  compiles them. `hakios.ufs.c` now maps an unmapped buffer (`buf_map`) instead of copying to NULL (the first QEMU root mount hit that).
- The SWEET board's Redmi-specific early framebuffer (`0x9c000000`) is off for FRANKEL.
- The display driver (`hakios.disp_core.c`, `hakios.lga_dpu.c`, `hakios.lga_dpu_report.c`) and the panel's (`hakios.lga_panel.c`, `hakios.lga_panel_dsi.c`) are built for FRANKEL from the same files as the 16.5 line (`profiles/ios-27.copy`). They start by themselves on the phone and map nothing in QEMU (`hakios.lga_board.h` reads which machine the loader started on); `lga_dpu=BASE` puts the controller on RAM for a QEMU run. iOS's display service calls `hakios_disp_present()` for each frame it drew. **Not seen on a phone.**

Build from this repository on macOS, with Xcode and the Kernel Debug Kit set as in [IOS27-TARGET.md](IOS27-TARGET.md):

```sh
export DEVELOPER_DIR=/Applications/Xcode_16.4.app/Contents/Developer
export KDKROOT="$HOME/kdk/KDK_26.5_25F71.kdk"
MACHINE_CONFIG=FRANKEL OS_PROFILE=ios-27 JOBS=4 make kernel
```

This uses the shared `ios-27` profile but overrides its default `STARLTE` machine with `FRANKEL`; the output is `./hakios-kernel` (the underlying XNU output is `mach.development.frankel`). Do not change the profile's default machine: the same profile also builds the Galaxy S9. The original build-machine command was `~/s9/agents/p10-ios27-port/kbuild.sh TAG FRANKEL` and produced a roughly 20.9 MB kernel.

**The S9 kernel is unaffected.** Every edit to a file the S9 compiles keeps its line count (conditions extended on their own line,
new code in blocks the S9 does not compile, at the end of a file, or in new files), so no `__LINE__` moves. The S9 kernel was built from
the integration branch and from this branch at one build path and compared (results in the draft PR and in "Checks" below).

## The loader

scion-kernel branch `p10/ios27-frankel`, `xnuloader`: boot argument `adt_layer=s9` (off by default: the tree is unchanged for every other
kernel) makes the device tree this layer reads: 256 bytes of seed, `google,lga` after the identity's root compatible (SweetPlatformExpert),
`arm,armv9` on each CPU (SweetCPU), the GIC's `virtual-timer-intid`, the console UART with a phandle and `/defaults serial-device` (PL011 in
QEMU, the DesignWare UART on frankel), `disp0` (`sweet,display`) and `sweet-fbcon` from the firmware's framebuffer.

## QEMU: how far it runs

Mac mini, QEMU 11.1.3 (Homebrew), `-M virt,virtualization=on,gic-version=4 -cpu cortex-a710`, 8 cores, 8 GB, TCG; the lga shim at EL2,
xnuloader platform `qemu-lga`, the FRANKEL kernel, QEMU's UFS with a GPT whose `ios` partition is the iOS 27.3 root (below). Not
`-cpu max`: it claims 52-bit addresses, which the kernel's `vm_sanitize` checks refuse and none of the Tensor G5's cores has.

| What | State, 22 December 2026 |
|---|---|
| root | `rd=ufsroot0 ufs_root=ios ufs_native_allow=ios rootrw=1`: mounted, then made writable by `mount-phase-1` |
| `launchd` | every early boot task passes, the FIPS self test with Apple's own corecrypto among them |
| shared cache | Apple's own, not rewritten |
| backboardd | up once and stays; finds no Metal device and takes CoreAnimation's software renderer; the first frames reach the 1080 x 2424 framebuffer |
| SpringBoard | up once and stays; on a new root it first waits about 40 minutes (TCG) for LaunchServices to register the built-in apps |
| Lock Screen | drawn: the iPhone 14 Pro's wallpaper, the date, battery and home bar; a swipe up opens it |
| Setup | not shown: marked done by `40-prefs`, and `88-appstore`'s library in `mobileactivationd` answers for the activation state |
| Home Screen | drawn with its wallpaper and its icons, answers touch, the time in the status bar; the widgets at the top stay blank on a new root, on a started one Calendar draws |
| Settings, Phone, Clock | open by touch, with whole tab bars; the dock on Home is solid white, as long as the CPU draws |
| Search | opens from the Home Screen in about 40 seconds, its keyboard types. iOS locks itself after 30 seconds without a touch and QEMU then keeps the last picture: touch the screen now and then before calling it hung |
| a second start | the Lock Screen after about 5 minutes instead of 22, the Home Screen after 7 instead of 36: a new root registers its apps and draws their icons once |
| App Store | opens and stays at "Loading": QEMU's phone has no network |

What it needed after `mount-phase-1`, each a trap for the next board of this layer:

- **A partition the driver may write.** Only one that `ufs_native_allow=` names, whose own name begins with `scion`, `ios` or `darwin`;
  never `userdata`. Without it `mount_hfs` says `Read-only file system` and launchd stops. `GetMasterBlock: Error 16 opening
  /dev/ufs_NAME` is XNU's usual answer for a mounted volume's device and harmless.
- **Real owners on the root.** A root staged on a volume mounted with owners off has every file owned by the builder, and dyld refuses a
  shared cache that root does not own.
- **The layer's fixes for iOS 27's user space**, which were compiled for STARLTE only (work queue limits, ACLs, exit reasons and others):
  both boards have them now. Without them SpringBoard and backboardd start over and over.
- **Default boot arguments** (`osfmk/arm/frankel_bootargs.h`), as the S9 has: the loader's own arguments come after them and win.

- **No Home button.** The loader's device tree has a `buttons` node (`home-button-type` 2); without it the Lock Screen says "Press home
  to open". MobileGestalt keeps the old answer in its cache on a root that has already run.
- **CoreAnimation without asynchronous drawing** (`84-ca-software`): backboardd's software renderer aborts in
  `CA::OGL::Context::push_surface` when the Lock Screen is swiped up. Off until the PowerVR driver draws.
- **Bars without Liquid Glass** (`84-ca-software`): the software renderer has no glass, so the tab bar of Phone and Clock was one torn grey
  pill. SwiftUI's feature flag `Solarium` is off while the CPU draws, and UIKit follows it: whole bars, as before iOS 26. The price, seen on
  Home: the dock and the Search button are solid white, where the glass had simply been missing. Reduce Transparency does not mend that.
- **Setup's version.** Setup's own check asks for it again when `SetupVersion` is 14 or lower, although `SetupDone` is set: `40-prefs`
  writes 15. This alone does not reach Home.
- **The Apple service steps** (75, 76, 87, 88, 89), which the S9's root has too. Without `88-appstore` MobileActivation says
  "Unactivated" and SpringBoard goes to Setup whatever the preferences say. Their libraries go into Apple's own arm64e programs, so
  on this phone they are built with `SCION_ARCH=arm64e SCION_PAGE_SIZE=16384` (`build-full-root.sh` sets both for `DEVICE=frankel`).

Touch and buttons in QEMU: `virtio_input=1`, with a virtio tablet and keyboard; `qemu/touch.py` swipes, taps and presses.

To see what a process waits for: `sweetsample=NAME`. What the system itself says is in the root's `/private/var/db/diagnostics` after a run. With `-v` the serial console keeps its log after iOS takes the screen.

What QEMU cannot show: Google's firmware state (ABL, the SMMU, whether the UFS host is up), the real cores' behaviour (a `cortex-a710` is
not an A520/A725/X4: no errata), the panel, every timing.

## The iOS 27 root for the Pixel

[`tools/ios27/pixel/build-root.sh`](../../tools/ios27/pixel/build-root.sh): the steps of the S9's recipe (`tools/ios27/fullroot/steps.d`) with
`DEVICE=frankel`, `SCION_ARCH=arm64e`, 16 KB pages, on a Mac and as an ordinary user. It stages the iPhone 14 Pro's 27.3 (24C69) images
(the owner's own IPSW; the closest iPhone in shape with a Dynamic Island) on a case-sensitive HFS+ volume with owners off, runs the steps,
writes the owners into the volume's catalogue (`hfs-sync-owners.py`), and runs the offline checks (`check-root.sh`, `check-root-frankel.sh`,
`fsck_hfs`) on the finished image. Built on the mini on 23 December; it is what QEMU ran below.

- **No cache pipeline**: the stock `dyld_shared_cache_arm64e*` is staged as is (no a64e, LSE, PACGA or AOT rewrite, no `fix-cs`), but for
  the counter's rate:
- **`46-timebase`**: iOS has 24 MHz built in as constants; the Tensor's counter runs at 38.4 MHz as every document says. The step puts 625/24
  in the places [TIMEBASE.md](TIMEBASE.md) lists. **The loader's first line prints `CNTFRQ=`**: another number there means building the root
  again with `TIMEBASE_HZ=` that number; until then every clock and animation of iOS runs at the wrong speed.
- **`48-cache-words`**: twelve words of the cache, listed in `tools/ios27/pixel/cache-words-24C69.txt`; the S9's root has had four of them since
  October, at its own cache's addresses; three are the size of the screen (below); three keep Weather's animated backgrounds, which are
  Metal's, from starting while there is no Metal device (the app ended itself at every start and when it left the screen; now its background
  stands still); one is the 30 seconds QuartzCore waits for a GPU in every program that wants to draw with Metal (300 looks, 100 ms apart). backboardd
  does not pay them (the kernel answers it), but Safari's drawing process did, and WebKit ends that after 15 seconds without an answer, again and
  again, so every web page stayed white. Those four are marked `cpu:`, and the step puts the words back when the GPU draws. PosterFoundation asks for one resource value instead of two (HFS+ has no file protection, so no wallpaper
  was ever stored: the poster database of the first Pixel root was empty after 48 minutes); Core Image without a Metal device gives its software
  context instead of nil; SystemConfiguration does not wait for IOKit to become quiet (Settings hung in it on the S9); SafariCore's call that crashed
  `kbd` returns at once. A new iOS build needs a new list: `tools/ios27/speed/samecode.py` finds the words from the old one.
- **HEIC pictures** (the wallpaper's layers, photographs) need no step. Without Apple's video decoder they are decoded in software, and that
  asked three things of the kernel's IOSurface stand-in that it answered "done" and did not do; they stayed black. Attachments are taken away
  again (a picture's second tile was refused, `CMPhotoScaleAndRotateSession`, -16990), a surface knows whether another process still uses it
  (tiles were drawn from buffers already filled again), and a plane carries its extended pixels (a picture of one piece, 1000 x 700, was
  refused by the decoder, which writes 1008 x 704). `sweetsurfbook=N` (1 use counts, 2 taking away, 4 extended pixels, 8 a surface let
  go in iOS 27's two steps; default 15 here, 8 on the S9, where nobody tried the others yet) turns each off: `drivers/display/sweetsurf/`.
- **`93-bt-hal-plugin`**: audiomxd's Bluetooth plug-in is renamed while bluetoothd is off (it is, unless `ENABLE_BT=1`). It asks launchd for
  bluetoothd's service again and again without a pause: 903608 of the 1086659 lines the system logged in one QEMU run, up to 66000 a minute.
- **`93-thermald`**: iOS's `thermald` with a table for this phone, fed by the kernel's temperatures (`lga_thermal=`). It is iOS's own idea of heat (a dimmer
  screen, fewer frames); the phone's protection is the kernel's and needs none of it.
- **`94-camera`**: `/usr/lib/cam.dylib` built arm64e from the repository. It does something only with `lga_camera=8`, which also makes the loader
  put the cameras' nodes under `/arm-io/isp`; and the kernel inserts it only if the boot image's line says so (`mkimage.sh -j`).
- **`84-ca-software`**: everything drawn by the CPU, without Liquid Glass. This is the default and the only thing the root draws with until the GPU was seen;
  `ENABLE_PVR_METAL=1` (or `CA_SOFTWARE=0`) brings the glass back.
- **Options, off**: `ENABLE_PVR_METAL=1` with a bundle built by `tools/ios27/metal/mk-bundle27.sh` (`79-pvr-metal`); `ENABLE_PVR_ASK=1` (`78-pvr-ask`,
  [the GPU's first day](../pixel10-gpu.md#the-first-day-pvr-ask)); `ENABLE_WIFI=1` (`91-wifid`: iOS's `wifid`; the
  radio needs `lga_wifi=5`); `ENABLE_BT=1` (`92-bt`, [pixel10-bluetooth.md](../pixel10-bluetooth.md)); `ENABLE_SILEO=1`.
- `flash` refuses for `DEVICE=frankel`: nothing in the repository writes to a Pixel.
- **Display values**: the panel is 1080 x 2424. The identity is the iPhone 14 Pro's (1179 x 2556 at @3x, Dynamic Island): its device tree
  from the builder's own IPSW, turned into `identity.h` by `mkidentity.py`, never in git.
- Where the image lives while the phone's storage is Android's: [pixel10-root.md](../pixel10-root.md).

### The status bar and the size of the screen

The panel is 360 x 808 points at three pixels a point, and no iPhone has that. Three places in iOS had to be told what to take instead:

- **The Home Screen's layout.** SpringBoardHome knows a phone by its exact size or else goes down a ladder of sizes, and a screen smaller than all
  of them comes out as type 4, "iPhone X (D22, Zoomed)": the small icons of an iPhone with Display Zoom. The word at `0x1c6d855fc` makes the
  last step type 9, "iPhone 12 mini (D52)", the nearest in points. A screen with an exact entry never gets there.
- **The status bar's layout**, which SystemStatusUI picks by the width in pixels and the size of the notch. For 1080 pixels it has the two minis'
  only. SpringBoard takes the notch from the same type, but the bar multiplies it by the screen's scale over the mini's 2.88 (the mini draws at 3
  and scales down), so at our 3 nothing fitted and the bar had no time. The word at `0x229af55e0` says 3 for that layout.
- **Voice Memos' columns.** The app gives its list the width that 388 points for the recording leave over: 360 - 0.5 - 388 - 1 = -29.5. UIKit has
  two split views and picks by the same switch as Liquid Glass. Every iPhone gets the new one, which takes the number (in one column it means
  nothing); while the CPU draws, glass is off (`84-ca-software`) and we get the old one, which throws, so the app ended at every start. The word
  at `0x18537bf60` lets the old one take it as well.
- **Pictures that exist only in wide colour.** The loader tells iOS that the screen is sRGB (`dt_identity()` in `xnuloader/devicetree.c`): with the
  iPhone's own P3, WebKit and UIKit draw into ten-bit surfaces, which our drivers do not all take. But CoreUI looks for a picture in P3 first and
  then in sRGB when the screen is P3, and in sRGB alone when it is not, so whatever Apple ships in P3 only was not found: Journal ended itself at
  its empty page, Reminders' welcome page showed a question mark. The word at `0x1bc71d9f4` makes CoreUI always look the first way. The surfaces
  stay as they are.

The S9 has the first problem too; there `userland/src/inject_sb.c` sets the stored type before anything asks.

Left out for this phone (`lists/skip-frankel.list`), and why:

| Step | Why not here |
|---|---|
| `10-macho-a64e`, `85-textdata-restore`, `96-macho-lse` | rewrite programs for a CPU without pointer authentication and LSE atomics, and mend what that broke. The Tensor has both |
| `80` to `83` (Metal, its cache, the list of programs) | the Mali driver and what is built on it. The PowerVR's is `79-pvr-metal` |
| `30-overlay` | the private overlay is the S9's. The wallpaper's layers in it are not needed: HEIC pictures decode here. `WITH_OVERLAY=1` takes one |
| `86-coreimage-sw-context` | `48-cache-words` changes the word it is for |
| `90-sensors` | its library is arm64 and turns the S9's axes. The Pixel's driver speaks to iOS's HID services itself (`shub_hid=`) |
| `91-wifi`, `92-audio-bt`, `93-modem` | the S9's firmware files and chips. The Pixel's firmware is read off the phone's own `/vendor` |
| `95-video`, `97-hevc-enc` | the S9's codec; the Pixel's decodes nothing yet |
| `98-gnss` | the S9's receiver |

### A root that was already started

The first start of a root makes everything a start needs: LaunchServices' database, the data containers, hundreds of files of posters and what
the Home Screen draws once. [`tools/ios27/pixel/warm-root.sh`](../../tools/ios27/pixel/warm-root.sh) `COLD.img OUT.img KERNEL` lets QEMU do it: it
starts a clone of `build-root.sh`'s image with the disk writable, swipes up until Home is there, looks at a copy of the disk every five
minutes until the names under the icons and the posters are there and hardly grow, ends the run, and cleans and checks what came out.

`warm-clean.sh` then takes out what belongs to that run and not to a phone: the logs and crash reports, the test root's switch that writes private data into the log ([LOGS.md](LOGS.md)), the temporary files (`99-var-temp`),
MobileGestalt's answers about the hardware, the list of network interfaces, the random numbers' seed, and **the keychain**: its items are wrapped with a key made from
the storage chip's serial number ([KEYSTORE.md](KEYSTORE.md)), QEMU's disk has another one, so the phone could open none of them; securityd
makes a new one. It removes files only, so every owner stays as iOS set it.

Measured on 24 December in QEMU (eight cores on the mini), from the start to Home with its wallpaper and all its icons: about 16 minutes
for the image `build-root.sh` had just made, about 6 for the same one after `warm-root.sh`. Making it took 48 minutes: the last 800 poster files came
after the first half hour, long after Home looked finished, so do not lower `WARM_LABELS` to end the run sooner.

## First test (for the owner)

The decision to unlock is the owner's alone: **unlocking wipes the phone**, and it is his daily phone. Nothing here unlocks, flashes or
changes a Pixel by itself; the images below are made and have run in QEMU only.

1. **Which images, in which order**: [scion-frankel](https://github.com/Scion-Project/scion-frankel) `FIRST-TEST.md` (submodule
   `devices/frankel`), with what each one must show before the next is started. `devices/frankel/first-images.sh KERNEL OUTDIR` makes
   all six: the probe, XNU on one core, on eight, the look at the CPM, USB, the look at the storage controller. Each keeps its root in
   RAM and is started with `fastboot boot`, so nothing on the phone changes and a restart (hold Power) brings Android back.
2. **iOS itself** needs a partition of its own, or files inside Android's data mapped by extent:
   `devices/frankel/docs/dual-boot.md`. It is never written to `userdata`, `super` or `boot`: Android stays installed and keeps its
   updates, and the kernel's write guard refuses `userdata` whatever the boot arguments say.
3. **Risks**: the unlock wipes the phone once (re-locking wipes it again); a command-mode panel may stay dark; the A520/X4 errata (the
   order starts with one core); ABL refusing the image, the SMMU, a UFS host that is down. No PMIC, OTP, fuse, GSA, bl31 or RPMB write
   exists in this kernel or the shim (the shim's `audit.py` passes; the cold UFS path keeps its own audit).

## Checks

- Kernel builds: FRANKEL links on the mini (Xcode 16.4 toolchain `x164`, KDK 26.5 25F71), iOS target.
- **S9 byte check** (mini, 14 November, both builds with scion-kernel `p10/ios27-frankel` at one build path `dxb-s9cmp`, `NOWIFI`):
  the STARLTE kernel from the integration branch (`7fbd34c`) and from `p10/frankel-ios27` (`edec0d1`, and again at `153e1bf` with the same result). Of 1226 objects, 1221 are
  byte-identical; `version.o` differs (build date, commit), and `KernelConfigTables.cpo`, `pe_serial.o`, `arm_vm_init.o`,
  `sweet_early.o` differ only inside their DWARF debug sections (source file checksums): their code and every other section are
  identical. The two kernels have all 93983 symbols at the same addresses and every section identical except `__TEXT,__const` (34
  bytes: the version string's date and commit, twice) and `__CTF`. `__CTF` is not reproducible on its own: two builds of the very same
  integration commit (`sbase`, `sbase2`) differ in 853540 of its bytes and in nothing else. Tool: `~/s9/agents/p10-ios27-port/kcmp.py`.
- scion-soc-lga shim: `make audit` passes with the key change.
- Not tested: anything on a phone; the DW UART path; the `lga` UFS entry on this base.
