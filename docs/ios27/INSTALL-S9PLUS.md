# iOS 27 on a Galaxy S9+ (SM-G965F)

The S9+ (`star2lte`) has the S9's chip and memory map, so it runs the S9's iOS 27 kernel. Follow [INSTALL-S9.md](INSTALL-S9.md)
with the differences below.

**What is known.** The port to the S9+ is danstronics' ([ios27-s9plus-exynos](https://github.com/danstronics/ios27-s9plus-exynos)):
iOS 27.2.1 on one SM-G965F, tested by its author. This project has not started this kernel on an S9+, and the command line here is
not the author's own: it leaves out what this tree does not have. Treat the first start as a first start. Only the Exynos model:
`flash.sh` refuses the Snapdragon ones (`star2qlte`).

## What differs

| Step | On the S9+ |
|---|---|
| Device repository | `python3 tools/hakios-device.py sync star2lte` |
| Root | `FIRMWARE_DEVICE=star2lte` on the `sudo` line of `build-root.sh` (`sudo` drops what is not on it), and `ENABLE_CAMERA=0` |
| Boot image | `make-boot-image.sh --board star2lte ...`, from the template of the S9+ itself |
| Writing | `flash.sh` as on the S9 |

`--board star2lte` gives the device tree the board's name, takes the firmware of `devices/star2lte`, leaves the camera node out and
uses the line `tools/ios27/cmdline/star2lte.txt`:

| Argument | Why |
|---|---|
| `sweetfb_lh=1702` | the panel's own shape, as on the S9 |
| `shub_acc_pos=7` | the accelerometer sits another way round on the S9+'s board; with the S9's 4 the picture turns wrongly |
| `shub_cold=1 shub_ap_awake=1` | what the sensor hub's driver does by itself in a kernel built for the S9+ |
| `cam_s9=0 cam_switch=0` | the S9+'s cameras need a driver of their own (`drivers/camera/exynos/star2lte`), which this kernel does not contain |
| `cp=0` | the modem has never been started on an S9+ by this kernel |

The torch and the vibration motor are not switched on either. The panel is recognised by its ID (0x911443) and gets its own
gamma tables.

## One image, one phone

The image names its board, and `flash.sh ... boot` refuses an S9 image on an S9+ and the other way round
(`tools/ios27/s9/image-board.py`). The other checks are the S9's, unchanged: only BOOT and USERDATA, the target taken from the
whole partition table, the protected partitions hashed before and after. A root image does not name a board: keep the two apart.

## Known differences not dealt with

* **Battery temperature.** The charger's guard (`sweetchg=2`, on by default) reads the thermistor with the S9's table. By
  Samsung's tables the S9+'s reads about 0.5 C too low near 41 C and about 1 C too low near 60 C, so the hot stop comes
  that much later. The current limits at 5 V are the same on both phones.
* **Memory.** The S9+ has 6 GB. As on the S9, 1.5 GB of the second bank and the first bank's free ranges are used.
