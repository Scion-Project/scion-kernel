# Drivers

The kernel's own drivers, by kind of hardware. They are files of Apple's XNU tree (`bsd/dev/`, `iokit/Kernel/`), kept here so that
they can be found and reviewed by what they do.

```
drivers/
├── map                 each file: its directory here, and its path in the XNU tree
├── <class>/conf        which drivers there are, and which files each one is
├── core/               what every kernel has: version, shared locks, stand-ins for drivers left out, physical memory
├── soc/exynos/         what the Exynos family's drivers share: I2C and SPI on USI, ACPM, the big cluster, the secure OS
├── soc/pci/            what every PCIe root complex shares: a function's configuration space, the DesignWare core's common part
├── soc/spi/            the DesignWare SPI master any SoC with one shares
├── soc/spmi/           SmartDV's SPMI master: reads, and writes in a header of their own
├── soc/trusty/         the link to Trusty, the secure side's OS on Google's Tensor phones: calls, FF-A shares, queues, messages
├── usb/                dwc3/ (the DesignWare controller in device mode), function/ (CDC-ACM, the log and the console on it), and the SoCs' halves: exynos/, lga/ (the Tensor G5, and its USB-C connector); typec/ (a USB-C port's rules for any phone in core/, and the chips: tcpci/, max77779/, tusb2e11/)
├── soc/lga/            the Tensor G5's own blocks, a folder each: cpm/ (the power-management processor and its mailbox), gpio/ (the pads), i2c/, spi/, spmi/ (its buses), pcie/ (the two ports), gpu/ (the GPU's power and its service in Trusty), gsa/ (the security processor), aoc/ (the always-on core, its firmware and services), restart/ (restart and power-off)
├── virtio/             virtio over PCI and MMIO and its devices (QEMU, AVF)
├── display/            core/ (the display core: one interface for every controller and panel, frame pacing), dpu/exynos/ (DECON, DPP), dpu/lga/ (the Pixel 10's DC9x00), panel/ (the backlight service; s6e3ha8/; lga/, the Pixel 10's flea and fleb)
├── media/mfc/          the video codec
├── gpu/                adreno/, mali/, pvr/ (PowerVR, the Pixel 10's), vgpu/, and the IOKit object user space talks to
├── camera/             the camera interface and the torch; exynos/ (CSIS, the sensors on it); flash/ (the LM3644, the Pixel 10's flashlight)
├── audio/              /dev/hakios-audio, the mic, the guard, Qualcomm's DSP; abox/, aoc/ (the Pixel 10's sound), codec/ (cs47l93/, max98/ (the S9's codec and amplifiers), cs35l43/ (the Pixel 10's))
├── input/              the event queue and buttons; touch/, ssp/ (the sensor hub: hub/ the link and firmware, sensors/ what each sensor's samples become); sensors/ (the way from any phone's sensors to iOS; chips/ one file a sensor chip; lga/ the Pixel 10's); the S9's keys
├── power/              battery/, thermal/ (what phones share; lga/ the Pixel 10's), pmic/, cpufreq/ (the speed governor; lga/ the Pixel 10's), idle/ (cores switched off when idle; exynos/, lga/), suspend/ (suspend to idle; lga/ the Pixel 10's rehearsal); exynos/ (cpufreq/, thermal/, suspend/), max77705/, max77779/ (the Pixel 10's gauge)
├── storage/            ufs/ (host/ UFSHCI with per-SoC hooks, disk/ the block device, partition/ the GPT, guard/ what may be written), ext4, sparse and image devices
├── wifi/               the station and Apple80211 surface; lx/ (the Linux-driver layer), brcmfmac/ (BCM4361 on Exynos PCIe)
├── bluetooth/          bcm4361/, the WCN6750's first step
├── gnss/               kepler/ (the Pixel 10's satellite receiver, a pipe over SPI)
├── haptic/             the vibration motors: the rules they share; max77705/ (the S9's), cs40l27/ (the Pixel 10's)
├── modem/, net/
```

What each driver is, its files, its boot arguments and which devices build it: [docs/reference/drivers.md](../docs/reference/drivers.md),
made from the conf files. SoC numbers are not here: they are in `socs/<soc>/include/` ([How the repositories fit](../docs/porting/repositories.md)).

| Tool | Does |
|---|---|
| `xnu/apply.sh` | takes the fork of XNU at the profile's commit (Scion-Project/xnu, [docs/xnu-fork.md](../docs/xnu-fork.md)) and lays these drivers into it |
| `tools/drivers-check.py` | CI: the map and the directories agree, nothing is listed twice, nothing is kept in two places |

## Adding a driver

[docs/architecture.md](../docs/architecture.md) says which layer each part of a driver belongs to, how a driver of several files
is named and listed, and what CI checks (`tools/arch-check.py`: no file here over 800 lines unless `tools/arch-size.allow`
lists it). In short:

Put it in `drivers/<class>/` (a directory of its own if it is more than one file or more than a few hundred lines), add a line to
`drivers/map`, a `driver` block (or a `standard` line) to `drivers/<class>/conf`, then `python3 tools/drivers-check.py`. The
`bsd/conf/files` and `iokit/conf/files` lines are made from the conf files (`tools/hakios-config.py kernel`). If the rest of the
kernel calls the driver, a stand-in for when it is left out goes into `core/hakios.stubs.c`. A driver started by a boot argument has to
be in `docs/boot-args.md` (`python3 tools/boot-args.py --check`).

Every driver opens with a comment of this shape, short enough to read at a glance:

```c
/*
 * What it drives, on which hardware, in one or two sentences.
 *
 * What the hardware needs that the code cannot say: ordering, what the firmware leaves behind, why a workaround exists.
 *
 * <name>=  each boot argument and what its values do.
 *
 * Sources: the device tree, the GPL kernel's files read for the facts, public ports. Not yet run on a phone, if so.
 */
```

Logs go through `hakios_say()` (`sys/hakios.log.h`). Addresses, interrupts and PMU and CMU offsets go in the SoC's header, under
`EXYNOS_*`; the driver keeps its own names for them. What has been seen working on a phone goes in the device's `device.conf`.

## Reviews

`docs/driver-review/` has one read-only audit per group (what was checked, what was found, how sure). They are
findings to verify, not a certificate: read the report before relying on a driver, and fix findings in the driver,
not in the report.

The head of each driver says what was checked about it (compiled, run in QEMU, run on the phone) and what is a guess.

The kernel is built from the C and C++ files only; the drivers need no files that are not in this repository,
except the touch firmware header (`input/hakios.focaltech_fw.h`), which `tools/provenance.allow` marks as pending.
