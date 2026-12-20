<!-- Made by tools/docs-gen.py from devices/dreamlte/device.conf. Do not edit: change that, then run tools/docs-gen.py. -->


# Galaxy S8 (dreamlte) (`dreamlte`)

| | |
|---|---|
| Vendor | Samsung |
| SoC | `exynos8895` |
| Configuration | `make dreamlte_defconfig` |
| Maintainer | Scion (no phone: builds, not phone-tested) |
| Repository | [`devices/dreamlte/`](https://github.com/Scion-Project/scion-kernel/tree/main/devices/dreamlte) |
| Original port by | Wiktor Wdowiak, on Scion's kernel, github.com/WiktorWdowiak/s8-ios@ca6b895 (APSL-2.0 (drivers/), MIT and MIT-0 (the rest)) |

## What works

| Part | State | |
|---|---|---|
| display | works | 1440 x 2960 through the DECON and the S6E3HA8-family panel, page flips (fb_flip=1, panel=1) |
| touch | works | S6SY761 on USI09's HSI2C (hsi2c_23) |
| buttons | works | power, volume up and down, Bixby (exynos_keys) |
| cpu | works | all eight cores (four Cortex-A53, four Exynos M2); ACPM, cpufreq and TMU taught the Exynos 8895 |
| gpu | works | Mali-G71 MP20, all 20 cores (mali=9), OpenGL ES through Mesa's Panfrost |
| storage | works | the system from SYSTEM (APFS) through the kernel's own UFS driver, /private/var kept in USERDATA (HFS+) |
| audio | partly | the speaker (ABOX and a MAX98506); the 3.5 mm jack through the CS47L93 with crackles at UI sounds; the microphone records static |
| battery | works | the MAX77705's fuel gauge and charger (max77705=1) |
| haptic | partly | the motor turns (PWM1), iOS does not drive it yet |
| wifi | no | BCM4361 on PCIe written for the Exynos 8895, not run |
| bluetooth | no | BCM4361's Bluetooth written for the Exynos 8895, not run |
| thermal | works | the Exynos 8895's six-sensor TMU |

The state is what the original port reported seeing on this device, written down in `devices/dreamlte/device.conf`; Scion has not run this device yet. A part the table does not name has not been looked at.
