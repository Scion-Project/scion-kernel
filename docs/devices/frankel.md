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
| display | partly | the boot loader's framebuffer (1080 x 2424) as the shim finds it (the DPU's layer, or scion.fb= on the boot image's command line), through the loader: written, not yet seen; the panel is a command-mode DSI panel, whether a write reaches it without a frame trigger is unknown; the kernel's frame kicker (lga_kick=HZ) starts a frame every period and reads the frame counter: written, run in QEMU against RAM only; the panel's brightness (lga_panel=1 reads the panel's identity and level, =2 also sends iOS's brightness as DCS 0x51 inside the normal range of Google's flea or fleb panel): written and host-tested, not run on a phone |
| cpu | partly | core 0 alone (the first boot); all eight with bootcpu=7 cpus=8 core0=2 through the shim's PSCI (EL2 to EL1): seen in QEMU with -cpu max (PAC, BTI, MTE, SVE, SME on), not on the phone |
| touch | no | FocalTech on SPI (0x0DB33000), shared with the AOC; interrupt on an AOC pin |
| buttons | no |  |
| storage | partly | Google's UFS host (0x3C400000) read only, the system image from `userdata` (system_apfs=ufs_userdata): seen to SpringBoard in QEMU on QEMU's UFS device (lga-qemu), not on a phone; whether ABL leaves the host up is unknown. Writes to a partition of this port's own (ufs_native_allow=), behind a guard that never lets Android's be written: written, tested in QEMU, not run on the phone; off by default, and no image made here can turn them on |
| gpu | no | PowerVR DXT-48-1536 |
| audio | no | blocked: the speakers' samples and clock and the microphones belong to the SoC's always-on core (AoC), which runs only Google's signed firmware, not loaded here; the two amplifiers' control (CS35L43 on SPI, lga_amp=, plays nothing) is written and host-tested, not run on a phone |
| battery | no | MAX77779 fuel gauge |
| haptic | partly | the CS40L27 on I2C bus 10 playing its own ROM waves for iOS (lga_haptic, on by default once lga_i2c=3 is given), no firmware file: written and host-tested, not run on the phone |
| video | no | the Tensor G5's codec (a Chips&Media Wave6: H.264 and HEVC, decode and encode) decodes nothing yet: its firmware starts through the secure side and its memory through an SMMU shared with storage. Written and host-tested, not run on the phone: its protocol against a model, and the block powered, read and powered off (lga_vpu=2) |
| wifi | no |  |
| bluetooth | no |  |
| cellular | no |  |
| thermal | no |  |
| usb | partly | the phone as a USB 2.0 device: the kernel's log and a line console on a serial port (lga_usb=5, the default; needs lga_cpm=3), the Tensor's port and PHY brought up in the order of Google's own mainline driver, on the DWC3 driver the Galaxy S9 uses: written and host-tested, not run on a phone; whether the data pins reach the connector without touching the USB-C controller or the repeater, and whether the SMMU lets the controller at its memory, is unknown; no SuperSpeed, no host mode |

The state is what has been seen on this device, written down in `devices/frankel/device.conf`; a part the table does not name has not been looked at.
