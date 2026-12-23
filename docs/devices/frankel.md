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
| buttons | partly | power, volume down and volume up, pads 0x30, 0x33 and 0x34 of the CPM pin controller, read only (lga_keys, on by default once lga_gpio=1 is given): written and host-tested, not run on a phone; the Pixel 10 Pro port has the same three pads working under iOS |
| touch | partly | the FocalTech FT3683U on SPI bus 20 (0x0DB33000), polled, multitouch (lga_touch=3; needs lga_cpm=3 lga_gpio=2 lga_spi=3): written and host-tested, not run on a phone; whether the boot loader leaves its supplies on and its reset high is unknown, and this kernel switches neither |
| storage | partly | Google's UFS host (0x3C400000) read only, the system image from `userdata` (system_apfs=ufs_userdata): seen to SpringBoard in QEMU on QEMU's UFS device (lga-qemu), not on a phone; whether ABL leaves the host up is unknown. Writes to a partition of this port's own (ufs_native_allow=), behind a guard that never lets Android's be written: written, tested in QEMU, not run on the phone; off by default, and no image made here can turn them on |
| gpu | no | PowerVR DXT-48-1536 |
| audio | no | the speakers' samples and clock and the microphones belong to the SoC's always-on core (AoC), which runs only Google's signed firmware: its start with the phone's own file (lga_aoc=, off by default) is written and host-tested, not run on a phone; the sound over it is not here yet; the two amplifiers' control (CS35L43 on SPI, lga_amp=, plays nothing) is written and host-tested, not run on a phone |
| battery | partly | the MAX77779's fuel gauge and charger state, read only over SPMI, into iOS's power source (max77779=2, off by default; needs lga_spmi=2): written and host-tested, not run on a phone |
| haptic | partly | the CS40L27 on I2C bus 10 playing its own ROM waves for iOS (lga_haptic, on by default once lga_i2c=3 is given), no firmware file: written and host-tested, not run on the phone |
| video | no | the Tensor G5's codec (a Chips&Media Wave6: H.264 and HEVC, decode and encode) decodes nothing yet: its firmware starts through the secure side and its memory through an SMMU shared with storage. Written and host-tested, not run on the phone: its protocol against a model, and the block powered, read and powered off (lga_vpu=2) |
| wifi | partly | Broadcom's BCM4383 on port 1 of the SoC's PCIe, with Linux's brcmfmac, up to iOS's own Wi-Fi settings (lga_wifi=1 to 5, off by default; needs lga_cpm=3 lga_gpio=2 and the storage image, because the firmware is read at run time from the phone's own /vendor): written and host-tested, not run on a phone; whether the link trains, the chip reaches memory through the SMMU the boot loader leaves and the firmware starts is unknown |
| bluetooth | partly | the other half of the Wi-Fi's BCM4383, on a serial port of the SoC, with the driver the Galaxy S9 uses (lga_bt=1 to 7, off by default; needs lga_cpm=3 lga_gpio=2, Wi-Fi up first, and lga_bt_power=1 for its power switch): written and host-tested, not run on a phone; iOS's own Bluetooth is not switched on for this phone yet |
| cellular | partly | Samsung's S5400 on port 0 of the SoC's PCIe, with its image, its files and the EFS read off the phone's own partitions, nothing written to any (s5400=1 to 8, off by default; needs lga_cpm=3 lga_gpio=2 and the storage image; power, radio and data each need an argument more): written and host-tested, not run on a phone; no calls, no texts, no emergency calls |
| thermal | partly | the SoC's own temperature sensors, read over the power controller's mailbox, with limits and a shutdown (lga_thermal=1 to 3, off by default; needs lga_cpm=3): written and host-tested, not run on a phone. While it is off nothing in the kernel protects the phone from heat |
| camera | partly | all four cameras: identified, frames taken off the front end behind them and handed to iOS (lga_camera=1 to 8, off by default; needs lga_i2c=3, and lga_cam_power=1 for the supplies): written and host-tested, not run on a phone |
| gps | partly | Samsung's S5540 on SPI bus 6, a receiver that works out the position itself: the driver (lga_gnss=2, the default; touches nothing until it is opened; needs lga_cpm=3 lga_gpio=2 lga_spi=3) and the back end of iOS's location service that speaks its protocol, written and host-tested against a model of the chip, not run on a phone. No position yet: the chip's firmware is handed to it by the modem, whose driver has not run either (s5400=7) |
| sensors | partly | the accelerometer and gyroscope (ICM-45631), compass (MMC5616WA), barometer (SPL07-003), light and proximity (TMD3743), read by the main CPU itself while the always-on core does not run (lga_sensors=1 to 3, off by default; needs lga_cpm=3 lga_gpio=2, and lga_sensors_power=1 if their two supplies are off): written and host-tested, not run on a phone |
| usb | partly | the phone as a USB 2.0 device: the kernel's log and a line console on a serial port (lga_usb=5, the default; needs lga_cpm=3), the Tensor's port and PHY brought up in the order a mainline Linux uses on a Pixel 10 Pro Fold, on the DWC3 driver the Galaxy S9 uses; the USB-C connector (lga_usbc=, needs lga_spmi=2) read for the plug, its side, the current offered and what stands between the data pins and the port, nothing written by default: written and host-tested, not run on a phone; whether the data pins have a way after a start from flash, and whether the SMMU lets the controller at its memory, is unknown; no SuperSpeed, no host mode |

The state is what has been seen on this device, written down in `devices/frankel/device.conf`; a part the table does not name has not been looked at.
