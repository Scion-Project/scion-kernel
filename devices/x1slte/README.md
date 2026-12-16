# Samsung Galaxy S20 (x1slte, Exynos 990) and its family

**State: carried, not built.** This is the port of [Jesvi-iOS](https://github.com/jesvi-eulah/Jesvi-iOS) by jesvi-eulah: iOS 16.5
on the Galaxy S20 on the HakiOS kernel (xnu-8796), the same base as Scion's ios-16 profile. Its author reports display at up to
120 Hz, touch, cameras, audio, Wi-Fi, Bluetooth, 4G with VoLTE, and more (`device.conf`, as that port's own device.conf states it).
Scion has not run it: Scion has no S20.

Scion takes from Jesvi-iOS with its owner's approval (26 November 2026; NOTICE). `carried/` holds, with the git history of each
file and its authors' names on every commit:

| `carried/` | What |
|---|---|
| `devices/exynos990/` | its device layer: x1slte, x1s, y2s, y2slte, z3s, c1s, c2s, r8s (the S20, S20+, S20 Ultra, Note20 and S20 FE): boot lines, targets, the old UEFI of the y2s |
| `xnu/files/bsd/dev/redwood_*.c`, `iokit/Kernel/Redwood{GPU,Mali}.cpp` | its kernel drivers for the S20 family: ACPM, USB (DWC3), keys, PCIe, SPI, ABOX sound, CS40L25 haptics, MAX77705, S2MPB02 torch, sec_ts touch, SSP sensor hub, TCS3407, CPU frequency, M2M scaler, Mali-G77, UFS, the S20 cameras |
| `docs/devices/x1slte/` | its documentation of the S20 |

The kernel files are APSL-2.0 (Jesvi-iOS's LICENSE: xnu/files is a derivative of Apple's XNU); the device layer and the documents
are MIT. They are named `redwood_*` as that tree names them (it grew out of HakiOS's redwood port).

Not taken: the Wi-Fi driver for the BCM4375 (written from Samsung's bcmdhd; Scion's Wi-Fi is brcmfmac only), the TEEGRIS
client (Samsung's TEE), the fingerprint and Apple account tools, the y2s flashing script, the camera sensors' register
tables (generated from Samsung's GPL-2.0 setfiles: the camera driver is here without them, so it needs its own tables to run), and the rest of the tree, which is HakiOS's
and which Scion already has.

## To build it

Each driver needs a `drivers/<class>/conf` entry here, `default n`, on only in `configs/x1slte.config`, its symbols matched to
Scion's names (`hakios.*`), and a run on an S20 before anything is on. `socs/exynos990` is the SoC layer it shares with the
other Exynos 990 phones.
