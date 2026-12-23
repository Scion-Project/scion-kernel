<!-- Made by tools/docs-gen.py from devices/*/device.conf and socs/*/soc.conf. Do not edit: change that, then run tools/docs-gen.py. -->


# Devices

Every device with a repository, and how far each part of it works. A device of yours: [Port a device](../porting/index.md).

| Device | SoC | display | touch | buttons | cpu | gpu | storage | audio | battery | haptic | camera | torch | wifi | bluetooth | cellular | network | thermal | usb | sensors |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| [Pixel 10 Pro](blazer.md) | `lga` | no | no | no | no | no | no | no | no | no |  |  | no | no | no |  | no | no | no |
| [QEMU virt (aarch64)](qemu.md) | `none` | yes | yes | yes |  | no | yes | yes |  |  |  |  |  |  |  | yes |  |  |  |

An empty cell is a part nobody has looked at on that device yet.

## Ports from other projects

Devices whose port began in another project and was brought into Scion with its authors' names on their commits (NOTICE). Their porters are named as the original port, not as maintainers; the maintainer is Scion unless they agree otherwise. Their states are what the original port reported: Scion has not run them yet.

| Device | Codename | SoC | Original port by | Works, as the port reported | Maintainer |
|---|---|---|---|---|---|
| [Galaxy S8 (dreamlte)](dreamlte.md) | `dreamlte` | `exynos8895` | Wiktor Wdowiak, on Scion's kernel, github.com/WiktorWdowiak/s8-ios@ca6b895 (APSL-2.0 (drivers/), MIT and MIT-0 (the rest)) | display, touch, buttons, cpu, gpu, storage, battery, thermal | Scion (no phone: builds, not phone-tested) |
| [Google Pixel 7a](lynx.md) | `lynx` | `gs201` | ArThirtyFour, github.com/ArThirtyFour/hakios-devices-lynx@40166a2 (APSL-2.0 (drivers/, xnu/), MIT (the rest; lynxld/acpm and usb from PixOS, MIT)) | display, touch, buttons, battery | Scion (no phone yet; the original porter has not been asked to maintain it here) |
| [Galaxy S20 (x1slte)](x1slte.md) | `x1slte` | `exynos990` | jesvi-eulah, on the HakiOS authors' kernel, github.com/jesvi-eulah/Jesvi-iOS@1b184e5b (APSL-2.0 (kernel files), MIT (device layer, docs)) | display, touch, buttons, cpu, gpu, storage, audio, battery, haptic, camera, torch, wifi, bluetooth, cellular, network, thermal, usb, sensors | Scion (no phone; Jesvi-iOS's author has not been asked to maintain it here) |

## SoC families

| SoC | What | |
|---|---|---|
| `exynos2100` | Samsung Exynos 2100 (S5E9840) | `socs/exynos2100/` |
| `exynos850` | Samsung Exynos 850 (S5E3830) | `socs/exynos850/` |
| `exynos8895` | Samsung Exynos 8895 (S5E8895) | `socs/exynos8895/` |
| `exynos9810` | Samsung Exynos 9810 (S5E9810) | `socs/exynos9810/` |
| `exynos9820` | Samsung Exynos 9820 (S5E9820) | `socs/exynos9820/` |
| `exynos990` | Samsung Exynos 990 (S5E9830) | `socs/exynos990/` |
| `gs101` | Google Tensor G1 (gs101) | `socs/gs101/` |
| `gs201` | Google Tensor G2 (gs201) | `socs/gs201/` |
| `zuma` | Google Tensor G3 (zuma) | `socs/zuma/` |
| `zumapro` | Google Tensor G4 (zumapro) | `socs/zumapro/` |
