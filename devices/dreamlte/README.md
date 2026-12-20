# Samsung Galaxy S8 (dreamlte, SM-G950F, Exynos 8895)

**State: builds, not phone-tested.** Original port by Wiktor Wdowiak: [S8-iOS](https://github.com/WiktorWdowiak/s8-ios), iOS 16.5
on the Galaxy S8 on Scion's kernel (forked from scion-kernel at `8accc9ca`, 3 December 2026). Its author booted it to the home
screen with the GPU, touch, keys, storage, the battery and the speaker (`device.conf` has each area as S8-iOS reported it). Much of
its Exynos 8895 driver work came from [scion-greatlte](https://github.com/olivia-hye/scion-greatlte), Rafi Saputra's port to the
Galaxy Note8, the same SoC. Scion builds this phone (`make dreamlte_defconfig kernel`; scion-ci's dreamlte step builds its
loader and payload on every pull request) and has not run it: Scion has no S8.

## What is here

| | |
|---|---|
| `device.conf` | the phone, its origin, the states S8-iOS reported |
| `configs/dreamlte_defconfig`, `configs/dreamlte.config` | the common kernel, the Exynos 8895's layer (`socs/exynos8895`), this phone's own drivers and command line |
| `mkimage.sh` | a boot image: the loader, the kernel and the root in one `XNUP` payload behind the UEFI (`mkxnuimg.py`, target `dreamlte`) |
| `xnuloader/platforms/dreamlte.c` (in the loader) | the phone's memory map from its own device tree, the regions kept from XNU (CP, ABOX), its cores' order |

The Exynos 8895's numbers are in `socs/exynos8895/include/hakios.exynos8895_soc.h`, each with its source. The drivers are the
common repository's: what differs on this SoC is in that table, not in a copy of a driver.

## What Scion builds for it

Each from S8-iOS (and scion-greatlte where it says), in the common drivers, the SoC's numbers in its table; on by
default on this phone. None of it has run in Scion.

| area | driver | on the line |
|---|---|---|
| storage | `HAKIOS_UFS` (the kernel's own UFS driver) | `ufs=2 ufs_write=1 system_apfs=ufs_SYSTEM var_hfs=ufs_USERDATA_data` |
| display | `HAKIOS_EXYNOS_DPU` (scion-greatlte's 8895 scan-out: `EXYNOS_DPU_*` in the table): frames flipped between buffers at the DECON's refresh on the boot loader's G0 window; VGF0's scaler (`fb_dpp=1`, not on the line) with the 8895's set-up. `HAKIOS_S6E3HA8` for the panel, an S6E3HA6: brightness by the AOR alone | `fb_flip=1 fb_rt=1 fb_filter=0 ca_vbl=1 fb_ca_hz=120 panel=1 panel_gamma=0` |
| keys | `HAKIOS_EXYNOS_KEYS`: power, volume and Bixby, the ALIVE block's gpa0/gpa2 | `exynos_keys=1` |
| touch | `HAKIOS_S6SY761` on hsi2c_23 (USI09): the controller only, its clocks and pins as the boot chain left them (S8-iOS's UEFI set them up; another UEFI must too), its supplies not switched | `s6sy761=1` |
| power processor | `HAKIOS_EXYNOS_ACPM` (the 8895's firmware has no build string in its header) | |
| cores | all eight asked for; S8-iOS started its M2s through a PSCI trampoline below 4 GB in its own (uncommitted) xnu tree, which Scion's has not: a core the firmware refuses stays off | `cpus=8` |
| GPU | `HAKIOS_MALI`: the Mali-G71 MP20 on the boot chain's power and clock (no DTZPC call on the 8895), reported to Mesa's panfrost as the G71 (0x6000) | `mali=9` |
| temperatures | `HAKIOS_EXYNOS_TMU`: the 8895's two TMU blocks and zones, read and published; the 9810's sensor start not done (TEM1002X sensors) | `tmu=2` |
| power off | `HAKIOS_EXYNOS_POWEROFF`: PS_HOLD in the 8895's PMU, for `tmu_off=1` and `halt_off=N` | |
| battery | `HAKIOS_MAX77705`: the MAX77865 on hsi2c_32 (USI13), gauge and charger read only (USI13's mode word as the boot chain left it); no motor | `max77705=1` |
| speaker | `HAKIOS_EXYNOS_ABOX` (ABOX with its CPU off, the speaker on UAIF4) and `HAKIOS_MAX98506` (scion-greatlte's) on hsi2c_11 (USI03) | `abox=8 max98506=3` |
| codec, headphones | `HAKIOS_CS47L93` on USI01's SPI, the 3.5 mm jack through UAIF0, the speaker muted while it plays; the headphones' volume at the driver's cap (S8-iOS's `cs47l93_hp_vol=0x80` would be refused) | `cs47l93=6 cs47l93_hp=1` |
| Wi-Fi | `HAKIOS_EXYNOS_PCIE` (scion-greatlte's 8895 PHY, windows and pins) looks at the BCM4361 on PCIe channel 0; `HAKIOS_BRCMFMAC` built, for `wifi_pcie=6 brcmfmac=N` with the phone's own firmware in `fw-wifi/` | `wifi_pcie=1` |
| Bluetooth | `HAKIOS_BCM4361_BT` (scion-greatlte's): UART_BT, BT_EN a GPIO of FSYS1, the PMIC's 32 kHz buffer, the phone's own `bcm4361B0_<module>.hcd` | `bt=7` |

Not ported from S8-iOS: the CPU clocks (`HAKIOS_EXYNOS_CPUFREQ` stays off). On the 8895 ACPM changes the clusters' rates only
with its DVFS plugin, which Samsung's Linux loads from a vendor firmware file and S8-iOS carries as a generated copy; Scion
does not carry it, so the clusters run at the rate the boot chain left them. Open: loading the plugin from the phone's own
firmware.

## Building

    make dreamlte_defconfig      # the ios-16.5 profile (device.conf), the Exynos 8895's table, this phone's drivers
    make kernel loader
    devices/dreamlte/mkimage.sh  # with a UEFI for dreamlte: a Mu-Silicium tree built for it (uefi/README.md) or UEFI_FD=

The UEFI is not in this repository. S-Boot starts it from BOOT as on the S9; the loader finds the S9's framebuffer address and
takes this phone's description from `loader_platform=dreamlte`, which `mkimage.sh` puts on the line.

## Credits

Wiktor Wdowiak wrote S8-iOS (the device layer, the loader's platform, the Mali-G71's bring-up, the storage, touch, audio and
Wi-Fi changes for the Exynos 8895); Rafi Saputra wrote scion-greatlte, whose Exynos 8895 drivers S8-iOS took. Their commits keep
their names as authors. NOTICE has both.
