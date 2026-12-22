<!-- Made by tools/docs-gen.py from devices/frankel/device.conf. Do not edit: change that, then run tools/docs-gen.py. -->


# Pixel 10 (`frankel`)

| | |
|---|---|
| Vendor | Google |
| SoC | `lga` |
| Configuration | `make frankel_defconfig` |
| Maintainer | Scion (README.md) |
| Repository | [scion-frankel](https://github.com/Scion-Project/scion-frankel) |

## What works

| Part | State | |
|---|---|---|
| display | partly | the boot loader's framebuffer (1080 x 2424) as the shim finds it (the DPU's layer, or scion.fb= on the boot image's command line), through the loader: written, not yet seen; the panel is a command-mode DSI panel, whether a write reaches it without a frame trigger is unknown; the kernel's display driver (on by default on the phone: it takes over the boot loader's layer without blanking the panel and starts a frame every refresh, on the panel's tearing-effect pulse where the controller reports it and on a timer where not; lga_kick=HZ is the plain timer): written, compiled and tested on a computer against a model of the controller, not seen on the phone; the panel (Google's flea or fleb, on by default on the phone: its identity and level read, iOS's brightness as DCS 0x51 inside the normal range, sleep in and out, and with lga_panel_kind= its 60 and 120 Hz commands): written and host-tested, not seen on the phone |
| cpu | partly | core 0 alone (the first boot); all eight with bootcpu=7 cpus=8 core0=2 through the shim's PSCI (EL2 to EL1): seen in QEMU with -cpu max (PAC, BTI, MTE, SVE, SME on), not on the phone |
| touch | no | FocalTech on SPI (0x0DB33000), shared with the AOC; interrupt on an AOC pin |
| buttons | no |  |
| storage | partly | Google's UFS host (0x3C400000) read only, the system image from `userdata` (system_apfs=ufs_userdata): seen to SpringBoard in QEMU on QEMU's UFS device (lga-qemu), not on a phone; whether ABL leaves the host up is unknown |
| gpu | no | PowerVR DXT-48-1536 |
| audio | no |  |
| battery | no | MAX77779 fuel gauge |
| haptic | partly | the CS40L27 on I2C bus 10 playing its own ROM waves for iOS (lga_haptic, on by default once lga_i2c=3 is given), no firmware file: written and host-tested, not run on the phone |
| wifi | no |  |
| bluetooth | no |  |
| cellular | no |  |
| thermal | no |  |
| usb | no |  |

The state is what has been seen on this device, written down in `devices/frankel/device.conf`; a part the table does not name has not been looked at.
