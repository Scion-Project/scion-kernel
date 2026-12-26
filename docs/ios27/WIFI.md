# Wi-Fi on iOS 27 (xnu-12377, STARLTE): Scion's S9 radio, stage 2

Written 9 November 2026. Everything here is **off by default** (boot-args `wifi_pcie=` and `brcmfmac=`). It is built and
linked, and the boot ladder below is how it is brought up on a phone, one step per boot. How far it has run is in the
table at the end.

The radio is the S9's Broadcom BCM4361 on PCIe channel 0. On iOS 16.5 Scion brings it up in two stages: the link, then
Linux's brcmfmac on Scion's Linux layer. With an Apple80211 surface on top, that build joined WPA2 networks, got DHCP
and answered pings (scion-starlte `WIFI.md`, stages a-e). The iOS 27 kernel uses the same drivers:

| What | Where |
|---|---|
| the drivers | `drivers/wifi/brcmfmac/hakios.exynos_pcie.c`, `hakios.brcmfmac.c`, `drivers/wifi/lx/hakios.lx.c`, `drivers/wifi/hakios.sta.c`, `hakios.apple80211.c`, `hakios.wlan.cpp`, `drivers/net/hakios.net.c`: copied into the fork's tree at build time (`profiles/ios-27.copy`) |
| brcmfmac itself | `tools/mk-brcmfmac.sh` (Linux 7.0.14's brcmfmac, ISC, on `wifi/lx`) makes `xnu-deps/build/brcmfmac/out/brcmfmac.o`; `tools/ios27/build-xnu-ios.sh` links it in (`HAKIOS_OBJECTS`), its debug map stripped; for STARLTE it runs `tools/mk-brcmfmac.sh` first when the object is missing and stops when it cannot be made (`NOWIFI=1`: a kernel without Wi-Fi, on purpose; until 17 November a missing object gave a kernel without Wi-Fi, said only in its boot log) |
| what this tree lacks | the fork's `bsd/dev/starlte_wifi.c`: the radio's files from the root filesystem, polling instead of INTx, the late start |
| the files | `tools/ios27/wifi/60-wifi-firmware.sh ROOT` (run by the root build's step `tools/ios27/fullroot/steps.d/91-wifi.sh`, by default since 17 November; INSTALL-S9.md, "The S9's firmware"): every file of scion-starlte's `firmware/wifi/` (`bcmdhd_sta.bin_b0`/`_b2`, `bcmdhd_clm.blob`, the three `nvram.txt_*`; the kernel takes the NVRAM of the module the chip's OTP names), fetched by `devices/starlte/tools/fetch-firmware.sh` through `tools/ios27/fullroot/firmware.sh` and checked against `firmware/wifi/SHA256SUMS`, into `/private/var/hakios/wifi/`; a file missing or wrong stops the root build (until 17 November the step skipped without `WIFI_FW_DIR`, and the root had no Wi-Fi). `WIFI_FW_DIR` still names a directory of your own. None of them is in any repository |

## How it differs from 16.5

- **Files.** iOS 27 has no small image and no VENDOR reader: a root without these files has no Wi-Fi, whatever the phone's
  VENDOR holds. The radio's files are read with `vnode_open()` from
  `/private/var/hakios/wifi/` (`wifi_dir=` for another directory) once the root filesystem is mounted. A request waits
  at most `wifi_root_wait=` seconds (120 by default) for it. `mac.info` (the phone's `/efs/wifi/.mac.info`) and `network`
  (two lines: name, passphrase) are read there too, if present. The root build copies them only on request
  (`WIFI_EXTRAS=1`, with `WIFI_FW_DIR`), so a release root never carries a passphrase.
- **Interrupt.** This tree has no GIC SPI attach yet. `brcmfmac_poll` defaults to 1, so a thread runs brcmfmac's handler
  every `brcmfmac_poll_ms` (2 ms by default) instead of taking INTx (16.5's `brcmfmac=5`).
- **Start.** `starlte_wifi_init()` (from IOKitBSDInit) starts a thread. The thread waits for the root filesystem, then
  `wifi_delay=` seconds (60 by default), then brings the link up. That way the USB console is up, and every line of
  the PCIe bring-up reaches it as it is printed. `wifi_delay=0` starts at once.
- **Apple80211.** iOS 27.0.1's IO80211.framework still falls back to ioctls when the interface has no user client:
  `SIOCGA80211`/`SIOCSA80211`, the same request numbers and events, the same registry matching
  (`IO80211InterfaceRole` "Infrastructure", `IOInterfaceName`), and the same bind probe (CARD_CAPABILITIES). Three
  layouts changed:
  - SCAN_REQ is 5528 bytes; its first 5456 are the old request.
  - SCAN_RESULT and CURRENT_NETWORK are 2280 bytes, with 2048 bytes of elements.
  - ASSOCIATE is 656 bytes. Its authentication fields are 32 bits wide, which moves everything after them by 4: the SSID
    length is at 0x10, the key length at 0x40, the cipher at 0x44, the key at 0x4c.

  `hakios.apple80211.c` has both layouts under `HAKIOS_APPLE80211_27`, which the fork's ios-27 tree defines. The change
  is line-neutral, so the 16.5 object does not change.

## The ladder: one step per boot

Lines start with `wifi:`, `exynos_pcie:`, `brcmfmac:` or `lx:`. Watch the console from the moment the phone boots:
phone 1's console first appears as `/dev/cu.usbmodem4` and moves to `/dev/cu.usbmodem01` about 60 s later. The
built-in boot-args (fork commit c1cfa83) keep `sweetreboot`, so a panic resets into TWRP with the console's tail in
`/sys/fs/pstore/pmsg-ramoops-0`.

| Line (on top of the built-in args) | What | Expected |
|---|---|---|
| `wifi_pcie=1` | reads only: PMU, CMU_FSYS1 gates and Q-channels, the pins, as S-Boot left them | `exynos_pcie: 1: ...`; no gate `CLOSED` |
| `wifi_pcie=5` | WLAN_REG_ON, the PHY, the link, the endpoint's ID and BARs | `LINK UP ... Gen2 x1`, `1:00.0 is 14e4:441f` |
| `wifi_pcie=6 brcmfmac=1` | brcmfmac's probe: the chip and its cores through BAR0 | `BCM4361/5`, `the probe returns 0` |
| `wifi_pcie=6 brcmfmac=2` | the files found (needs the root's `/private/var/hakios/wifi/`) | `wifi: /private/var/hakios/wifi/bcmdhd_sta.bin_b2: N bytes` |
| `wifi_pcie=6 brcmfmac=4` | the firmware up, the first command over the rings (DMA) | `Firmware: BCM4361/5 wl0: ... 13.50.37` |
| `wifi_pcie=6 brcmfmac=7` | the station: en0, the registry objects, scans for Settings | `lx: a scan for the kernel: ... N access points`; console `wifi scan` |
| `wifi_pcie=6 brcmfmac=8` | joining from Settings (or `network` in the directory) | `lx: THE NETWORK IS JOINED`; console `wifi ip`, `wifi ping` |

## Where it is

| Step | State |
|---|---|
| kernel built (iOS target, STARLTE) with brcmfmac's object | done, 9 Nov |
| iOS 27 userland checked for the ioctl path and the layouts | done (disassembly, 9 Nov); layouts fixed |
| `wifi_pcie=1` on a phone (phone 1, bp root) | 9 Nov 22:02Z: clean. S-Boot leaves every PCIe gate open, the PHY isolated, WLAN_REG_ON and PERST# low |
| stage 1 to the chip's ID (phone 2, RC1 line) | 10 Nov 00:39Z: PLL locked, `LINK UP after 10 us: Gen1 x1`, `1:00.0 is 14e4:441f ... rev 05`, BARs placed; then `lx: no 46137344 bytes of memory in one piece` (the pool asked a minute after boot) |
| firmware, scan, join, DHCP, ping, HTTP (phone 2, one boot, `wifi_pcie=6 brcmfmac=8`, the pool taken at boot) | 10 Nov 00:46Z: NVRAM from the OTP (SEMCO 91 33: `nvram.txt_r02a_b2`), `Firmware: BCM4361/5 wl0: ... 13.50.37`, CLM; scan; WPA2 on 5 GHz, the handshake by `lx_wpa.c`, joined 225 ms after connect; configd's DHCP on en0; console `wifi ping` gateway 4/4 (about 5 ms), 1.1.1.1 4/4 (about 15 ms); `wifi tcp example.com`: `HTTP/1.1 200 OK` |
| Settings | wifid is not started on a stock root: its launchd job has `_LimitLoadToDeviceTree` = `wlan` and the S9's ADT has no such node, so Settings shows Wi-Fi off. Two ways: an image whose ADT has `/arm-io/wlan` (`tools/ios27/wifi/adt-wlan-node.py`), the way wifid was seen started and Settings joining (13 Nov), or the root step `tools/ios27/wifi/62-wifid-loadable.sh`, which drops the key from the job as Scion's 16.5 `userland/mkjobs.py` does. Since 17 November the root build's Wi-Fi step runs it by default (`WIFI_WIFID=0` leaves wifid out); that way has NOT been run on a phone. `WIFI_LOG=1` (tests) also puts wifid's stderr and os_log into `/private/var/local/oslog/wifid.err` (private: it names the network; see [VOLUME.md](VOLUME.md), "The Settings Wi-Fi row"). The job is Apple's, unchanged but for that key (`KeepAlive` and `RunAtLoad` true, no `ThrottleInterval`: launchd's own interval of 10 seconds between starts holds if wifid keeps failing). With wifid absent, opening Settings > Wi-Fi made Preferences and launchd spin (95% and 58% CPU) until the app was left |

`tools/ios27/wifi/63-wifi-netservice.sh` writes configd's Wi-Fi service when the root has configd's preferences; a root
that has never booted has none (the root build's output), so the first Wi-Fi boot of a fresh root has DHCP wait some
minutes once, as on 13 November. `64-wifi-nettest.sh` is a test root's job and is never run by the root build.

## The outcome of a join

iOS 27's IO80211.framework reads a join's outcome from the data of Apple80211's event 9 (ASSOC_DONE) and does not look at
the event's length. 16.5 asked with ASSOCIATE_RESULT (21) instead, so our event was empty. On 27 an empty event leaves the
framework the 0xaa bytes of its own buffer. The join then counts as failed though the network is up: wifid does not keep it
among the known networks and does not join it by itself after a reboot.

The event now carries 0x21c bytes: the status at 0x214 (the numbers of ASSOCIATE_RESULT) and 1 at 0x218 (the status is
here). All else is zero. The kernel counts it as 580 bytes, over one mbuf, so it needs Scion-Project/xnu #114 as the RSSI
event does. Found and tested by danstronics on one Galaxy S9+; not run by us.

To check on a phone: join a network in Settings, then look for `apple80211: the station says: a join is over, 0` on the console,
restart, and see that the phone joins by itself.

## The status bar's bars

What iOS 27 (24B156) does, read from IO80211.framework, wifid and SpringBoard (behaviour only, no code):

- IO80211.framework reads Apple80211's kernel events from a PF_SYSTEM socket (class 6, subclass 1). The RSSI event (39) needs a payload of at least 0x250 bytes. The framework reads these fields, each only when its flag is set:
  - RSSI;
  - one RSSI per core (0x80: no such core);
  - SNR, noise and CCA.

  It hands them to wifid as a dictionary (`drivers/wifi/hakios.apple80211_lqm.h` has the offsets).
- wifid keeps the raw RSSI plus a scaled RSSI between 0 and 1. The scaled RSSI is a function of the raw RSSI alone; noise, SNR and CCA don't count.
  - It sets them once from the link event when a network comes up, then from every RSSI event.
  - `ScaledRSSI` / `Strength` and `RSSI` are what it hands its clients.
- SpringBoard shows ceil(3 × scaled RSSI) bars, at least 1 while associated:

  | RSSI (dBm) | Bars |
  |---|---|
  | −69 and above | 3 |
  | −84 to −70 | 2 |
  | −85 and below | 1 |

  At −73 dBm, phone 1's 2 of 3 bars (10 Dec) was right. At −65 dBm it should be 3.

**Why the bars did not move**

- The kernel's events take nothing larger than one mbuf (under 512 bytes). The RSSI event is 24 + 16 + 0x250 = 632 bytes, so every one was refused with EMSGSIZE, and nobody saw it: `post()` did not look at the error.
- wifid therefore had one RSSI: the link event's, the last scan's before the join.
- Scion-Project/xnu #114 posts larger events in a cluster.
- The console now says, every 5 s for the first few minutes and then now and then:

  `apple80211: the link as the radio hears it: -61 dBm, noise -91 dBm, 390 Mbit/s out, 433 in; iOS 27 should show 3 bars for it (events posted N, refused M)`

  M must stay 0. With a kernel without #114, the log also shows `apple80211: event 39 (632 bytes as the kernel counts it) NOT POSTED: error 40`.

**Noise**

- The noise floor is the firmware's own: brcmfmac's PHY_NOISE, read with the RSSI. When the firmware has not measured one (or the station is ath11k's), no noise and no SNR are told: NOISE (17) is refused, and the flags stay clear.
- Until 12 December a stand-in of −92 dBm was told instead. It never moved the bars.
- `wifi_noise=0` turns the noise off everywhere and gives the RSSI event 16.5's layout, with the rates.

## A join refused at boot (`sta_rejoin=`, off by default)

The network given to the kernel (`network`, or the ADT) is a standing request (`drivers/wifi/hakios.sta.c`): joined once
the station is up, and again when the radio is turned back on. Until 9 December nothing asked for it a second time when
that first join failed. In the saved console logs of phone 1 and phone 2 (17 Nov - 9 Dec, 262 boots that tried the join)
the first join failed on 3 boots (L1 9 Dec 15:12, L6bt-d2s 23 Nov 00:49, cs5 18 Nov 18:32), each time the same way:
brcmfmac's SET_SSID event with status 1 (fail) 380-450 ms after the connect, no LINK event, `lx: THE NETWORK IS NOT
JOINED: the association is refused or lost (status 16)` (16 is the status brcmfmac gives cfg80211 for every failed
connect, not the access point's), and then no Wi-Fi for the rest of the boot: wifid never asked for a join on its own.
Signal does not separate them (-74, -72 dBm; joins at -78 succeeded) and the next boot joined each time.

`sta_rejoin=N` asks for the standing network again after such a failure (refused, timed out, or not heard), up to N
times, 3, 10, 30, then 60 s apart; a power change, a leave or another network asked for ends the waiting. Console:
`wifi: the standing network is not joined (61): asked for again in 3 s (0 of sta_rejoin=3 tried)`, then
`wifi: the standing network asked for again (try 1 of sta_rejoin=3)` and, when it comes through,
`wifi: the standing network is joined, at try 1 of sta_rejoin=3`. Not yet run on a phone.

About status 16:

- It is brcmfmac's WLAN_STATUS_AUTH_TIMEOUT, given for every connect that does not complete:
  - a SET_SSID event with a status other than success;
  - a link-down while connecting;
  - a failed in-firmware supplicant.
- The firmware's own status and reason are not passed on. To see them on a phone, boot with `brcmfmac_debug=0x188404`: the default 0x180004 plus CONN (0x8000) and EVENT (0x400) gives brcmfmac's "Processing connecting & no network found", or "Linkdown", together with the event's status and reason.
- Because the reason is not known, the retry (`sta_rejoin=3`, on the S9's default line since 10 December) takes ECONNREFUSED, which is what every status-16 failure becomes, as worth another try.

Test images that join a network take it from the ADT (`tools/ios27/wifi/adt-wifi-network.py`; the kernel removes it from the
registry and never logs it); such images are private.
