<!-- Made by tools/docs-gen.py from devices/lynx/device.conf. Do not edit: change that, then run tools/docs-gen.py. -->


# Google Pixel 7a (`lynx`)

| | |
|---|---|
| Vendor | Google |
| SoC | `gs201` |
| Configuration | `make lynx_defconfig` |
| Maintainer | Scion (no phone yet; the original porter has not been asked to maintain it here) |
| Repository | [`devices/lynx/`](https://github.com/Scion-Project/scion-kernel/tree/main/devices/lynx) |
| Original port by | ArThirtyFour, github.com/ArThirtyFour/hakios-devices-lynx@40166a2 (APSL-2.0 (drivers/, xnu/), MIT (the rest; lynxld/acpm and usb from PixOS, MIT)) |

## What works

| Part | State | |
|---|---|---|
| display | works | 1080x2400, the bootloader's scanout buffer kept running by lynxld (DECON0); drawn in software |
| touch | works | Goodix GT9895 on SPI, powered and set up by lynxld (lynx_touch=1) |
| buttons | works | power and volume down seen working; volume up is in the driver but untested: that button is broken on the test phone (lynx_touch=1) |
| cpu | partly | 7 of 8 cores (2 X1, 2 A78, 3 A55) at fixed middle rates through ACPM DVFS; no thermal control |
| gpu | no | no Mali-G710 driver: no Metal, no OpenGL ES |
| storage | partly | none of the phone's: the system image comes over USB into RAM at every boot (lynxld + tools/lynxrun) |
| battery | works | MAX77759 fuel gauge and charger read over I2C: charge, voltage, current, charger state (lynx_battery=1) |
| bluetooth | no | step one only: lynxld loads the chip's firmware, the kernel scans the air (lynx_bt=1); nothing Darwin can use |
| wifi | no | probes only: PCIe link up and the chip seen; its firmware download does not complete |
| audio | no | not started |
| cellular | no | not started |
| thermal | no | not started: the SoC's own hardware trip is the only guard |

The state is what the original port reported seeing on this device, written down in `devices/lynx/device.conf`; Scion has not run this device yet. A part the table does not name has not been looked at.
