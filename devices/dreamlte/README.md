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
