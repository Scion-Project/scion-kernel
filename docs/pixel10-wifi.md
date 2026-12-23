# The Pixel 10's Wi-Fi: what is where, what is written, and the first runs

The Pixel 10 (`frankel`, Tensor G5) has a Broadcom **BCM4383**, revision a3, on a PCIe port of its own. The driver is the Galaxy
S9's: Linux's brcmfmac, with Asahi Linux's work for chips of this generation and two patches of ours for this one. The firmware is
the phone's own, read out of its Android at run time. **Nothing on this page has been run on a Pixel 10.** Off unless asked for:
`lga_wifi=N`.

## How sure each fact is

| Fact | Value | From | How sure |
|---|---|---|---|
| The chip | BCM4383, revision a3 | the phone's vendor image loads the 4383's module on this model and carries that revision's firmware | strong; the first run's PCI name settles it |
| Its PCI name | `14e4:4449` | Google's published driver | strong |
| Its port | PCIe port 1, `0x3c500000`, one lane, up to generation 2 | the stock device tree | certain |
| Its power pad, its reset pad | 0x0d and 0x0b of the port's own pin controller; 200 ms between them | the stock device tree | certain |
| What else must be on | nothing this kernel has to switch: no rail, no PMIC | a Pixel 10 Pro, on the phone | good for this one, not seen on it |
| The link | generation 1, one lane, with the phone's own corrections of the port's PHY | a Pixel 10 Pro, on the phone | good |
| The IOMMU in front of the port | `inf_smmu`, shared with the phone's storage and USB | the stock device tree | certain |
| Its state when the boot loader is done | everything passes through as it is | a Pixel 10 Pro, on the phone | good; read again at every run, before anything is switched on |
| The chip sees memory at its physical addresses | yes | a Pixel 10 Pro: a scan answered | good |
| The port is coherent with the CPUs' caches | yes | the stock device tree | certain as a claim, not measured |
| The chip's memory | `0x6e0000`, 2.1 MB, through a window that moves | Google's published driver | strong |
| Where the files are | `/vendor/firmware`, a logical ext4 partition in `super` | a public copy of this model's image | strong |
| The phone's address | `/chosen/config`, `wlan_mac1`, of the boot loader's own tree | Google's published driver | strong; whether the property is there is the phone's to say |

The Pixel 10 Pro's radio is another chip on the same port and the same SoC: what its port showed about the port, the PHY and the
IOMMU carries over, what it showed about the chip does not.

## What is written

| File | What |
|---|---|
| [`drivers/wifi/lga/hakios.lga_wifi.c`](../drivers/wifi/lga/hakios.lga_wifi.c), `hakios.lga_wifi_plan.h` | this phone's half: the five steps of `lga_wifi=`, the IOMMU looked at, the chip given to the driver and switched off again |
| [`drivers/wifi/lga/hakios.lga_wifi_phone.c`](../drivers/wifi/lga/hakios.lga_wifi_phone.c) | what the phone has for its radio: its address and its files |
| [`drivers/storage/super/hakios.vendor_file.c`](../drivers/storage/super/hakios.vendor_file.c), `hakios.lpro.h` | a file of `/vendor`, where Android keeps that as a logical partition; read only |
| `drivers/soc/lga/board/hakios.lga_abl.c`, over `drivers/soc/fdt/hakios.fdt_ro.h` | what the boot loader's device tree says: the address, the slot; Bluetooth's too |
| `drivers/soc/lga/pcie/` | the port: a chip's driver asks for it by number and gives it back; the PHY's corrections |
| [`drivers/wifi/lx/hakios.radio_port.h`](../drivers/wifi/lx/hakios.radio_port.h) | the line between a phone's half and the shared half (`hakios.lx.c`, `hakios.brcmfmac.c`). The S9 sets none, and goes the way it went |
| `drivers/wifi/brcmfmac/hakios.bcm4383.h` | the chip's PCI name, its files, their sizes |
| `wifi/lx/brcmfmac/patches/bcm4383/`, `tools/mk-brcmfmac.sh bcm4383` | the driver for this chip, built beside the S9's; `tools/ios27/build-xnu-ios.sh` links it into FRANKEL kernels |

Above the station nothing is new: `en0`, the Apple80211 surface and `HakiosWLAN` are the S9's
([the S9's page](ios27/WIFI.md)), and so is joining a network.

Run on a computer, with every planted mistake caught: `tools/lga-wifi-test.sh`, `tools/bcm4383-test.sh`,
`tools/android-super-test.sh`, `tools/lga-pcie-test.sh`.
The whole kernel links for this phone and for the S9, and starts to process 1 in QEMU (`qemu/frankel-ios27-gate.sh`), which has
neither the chip nor its port: there it shows only that nothing else broke.

## What it will not do

- **Write the IOMMU.** The phone's storage goes through the same one. Found in any state but "passes through", steps 3 to 5 stop
  before anything has power and say so.
- **Write a rail, a PMIC or SPMI register**, or any partition of the phone's.
- **Start the chip with a file missing.** The firmware, the NVRAM and the table of what the law allows by country (CLM) are all
  needed; the phone's own table of limits (`txcap`) is given to the chip when it is there.
- **Make up an address.** The phone's own is used as its boot loader gives it. Without it the radio keeps the one in its own memory.
  No address, whose ever, is in the log: the lines of the driver and of the chip's firmware are cleaned of them.
- **Stay on after a failure.** The driver goes down in its order, then: no more reads and writes of memory, the link stopped, the
  reset held, the chip without power, the port's domain off.

## The arguments

| Argument | What |
|---|---|
| `lga_wifi=1` | a look: the port, its subsystem's state, the IOMMU, read. Nothing is switched |
| `lga_wifi=2` | the chip powered, the link up, the chip's PCI name; brcmfmac's probe (which chip, which cores). Then off |
| `lga_wifi=3` | ... the phone's firmware written into the chip and started. Then off |
| `lga_wifi=4` | ... the interface, and one scan: how many networks, how strong; no names. iOS does not see it. Then off |
| `lga_wifi=5` | ... `en0` and iOS's Wi-Fi; stays on |
| `lga_wifi_phy=0` | the port's PHY on its ROM's firmware, without the phone's corrections |
| `lga_wifi_slot=a` or `b` | which half of the phone's partitions the files are from, whatever the boot loader says; Bluetooth's patch too |
| `lga_wifi_coherent=0` | the memory shared with the chip mapped uncached |
| `wifi_ssid=`, `wifi_psk=` | with step 5: a network to join at once. **An image made with these carries the password.** Keep it to yourself, or join from Settings |

All need `lga_cpm=3 lga_gpio=2`. From step 2 on the phone's storage has to be up, which on this kernel comes with the root on UFS
(`mkimage.sh -I -U 5`): step 2 goes on without the PHY's corrections after a minute of waiting, 3 to 5 stop.

## Before the first run

1. In Android, the phone up to date and **the update finished**: after an update, start Android once and leave it a few minutes. While
   an update is still being merged, part of the new `/vendor` is not where this kernel looks.
2. Which half it runs from: `adb shell getprop ro.boot.slot_suffix` (`_a` or `_b`). If the log says that no slot is named, give it as
   `lga_wifi_slot=a` or `b`.
3. Which model it is: Settings, About phone, Model. A phone sold in the United States with mmWave has a table of limits of its own
   (`bcmdhd_txcap.blob_MMW`); this driver takes the common one. **For such a phone, stop after step 3** until that is settled: from
   step 4 on the radio transmits.

## The first runs, one image each

Each is one `devices/frankel/run.sh IMAGE`: the image runs from the phone's RAM, restarts by itself, and the log comes back. Go on to
the next only when the one before said what it should. With `lga_usb=` working, the console's `wifi` says the kept log again.

`mkimage.sh -I -U 5 -s 180 -o wifi-N.img lga_cpm=3 lga_gpio=2 lga_wifi=N` (with `-F FW` or `-H` if the phone's storage needs it).

| Run | What the log should say | If not |
|---|---|---|
| **1** `lga_wifi=1` | `lga_wifi: before anything: the port's SMMU: CR0 0 (acknowledged 0), GBPA 2e1f: everything passes through it as it is` | `IT TRANSLATES` or `IT REFUSES`: steps 3 to 5 will not start. **The line is the answer, send it back: what to do about it is a decision, not a try** |
| **2** `lga_wifi=2` | `vendor: vendor_a: ...`, the PHY's file read, `lga_pcie: the link is up`, **`THE BCM4383 IS THERE: 14e4:4449`**, then brcmfmac's own lines with the chip `4383` and its revision | `training stopped in state N`: once more with `lga_wifi_phy=0`; both logs. Another PCI name: another chip, nothing further is done with it |
| **3** `lga_wifi=3` | four files read (the firmware is about 1.2 MB), then the firmware's version and `lx: brcmfmac=3: stops before step 4` | `THE RADIO IS NOT STARTED WITHOUT ...`: the file's name, and the slot. The firmware silent for 5 s: the log has the chip's own console, if there is one |
| **4** `lga_wifi=4` | `brcmfmac's interface to the firmware is up`, `THE STATION IS THERE`, **`THE SCAN HEARD N NETWORKS`** | the first command timing out is the sign that the chip and the kernel do not see the same memory: once more with `lga_wifi_coherent=0` |
| **5** `lga_wifi=5 -s 600` | `iOS has the radio`; Settings, Wi-Fi: the networks; join one; `wifi ip` and `wifi ping` on the USB console | the log; `wifi` on the console |

Take every log, a good one too: the lines about the IOMMU, the link's generation and the firmware's version are the facts this page
still lacks.

## What only a phone can answer

- Is it `14e4:4449`, and which revision? Another revision finds no firmware here and stops.
- Does the link train, and does it need the corrections?
- Is the IOMMU passing through on this model, as on the Pro?
- Does what the chip writes reach the caches the CPUs read (the device tree says so)?
- Has the boot loader's tree the phone's address, and does it name the slot?
- Does this firmware take brcmfmac's start (it names the shared memory's layout by a version; 5, 6, 7 and 9 are taken), its scan and
  its join?
- Does it stay up: power saving, roaming, hours of use, the phone asleep.

## Not done

- **Interrupts.** The chip is polled, as the S9's is on this kernel: less often when nothing happens, but it costs battery. MSI needs
  the kernel's interrupt controller to take message interrupts from this port first.
- **Low-power states** of the link and the chip; waking the phone (the chip's wake pad, 0x20, is known and unused).
- **WPA3**, 6 GHz and Wi-Fi 6 rates above what the S9's station asks for: joining is open networks and WPA2, as there.
- **Limits by model** (above), and a country set by anything but the chip's own default.
- **Bluetooth**, the same chip's other half, has [a page of its own](pixel10-bluetooth.md): it starts after this.

## Sources

Linux's brcmfmac 7.0.14 (ISC) and Asahi Linux's patches to it (ISC, their authors' names in each file) are the driver. The Pixel 10 Pro
port (`Scion-Project/scion-blazer`, `research/ios26-wifi-r1`, MIT) is where the port, the PHY and the IOMMU were seen working. Google's
published kernel (GPL-2.0), the stock device trees and public copies of the phone's image were read for single facts; none of their
code or files is here. [`NOTICE`](../NOTICE) has the credits.
