# iOS 27 on the Galaxy S9: what works, capability by capability

Status on 12 December 2026, for iOS 27.2.1 (24B156) on the SM-G960F, scion-kernel main `9f49d06f` and the fork's
`scion/xnu-12377` at `98146001`. This page is a list of facts with sources. It does not plan work. A row changes only when a phone
result, a merged pull request or a document says something new; put the source in the row.

**States.**
- **works**: seen working on an iOS 27 phone, on by default.
- **partial**: some of it seen working, or works with a known fault.
- **missing**: nothing gives it to iOS today. The source says why.
- **unknown**: no evidence either way on iOS 27. Treat it as not working until a phone test says otherwise.

**Layers** (where the gap is): **K** kernel driver, **I** IOKit service or personality iOS looks for, **D** a daemon or its
dependency, **U** userland expectation (a library, a cache patch, a preference), **F** firmware or a protocol not documented in public.

**Size** (rough): S under a day, M a few days, L a week or two, XL more, or open-ended.
**Desk** = whether it can be moved forward without a phone (code, unit tests against recorded data, reading).

Sources are named by path. `notes/...` are the project's phone-session notes, kept outside this repository; the PR or doc they fed is
named beside them where there is one. `phone-results` is the per-switch phone record that scion-ci's status page reads.

Out of scope, and not counted below: Apple ID, iCloud, the App Store's purchases, iMessage and FaceTime, activation, Apple Pay, and
anything that needs Apple's servers to vouch for the device (FairPlay, attestation). That line does not move.

## Display, input and feel

| Capability | State | Evidence | What is missing | Layer | Size | Desk |
|---|---|---|---|---|---|---|
| Display, 60 Hz, panel-shaped canvas | works | INSTALL-S9.md "What works"; #426 (828x1702) | — | — | — | — |
| Smoothness (frames shown per second in motion) | partial | xnu #103 `sweetfb_hold` (on): dropped frames 4–7.6 % to 0.1–0.5 %; motion fps flicks 44, Settings 55, app open/close 52, switcher 57 (notes vsync-1212, 9 rounds a gesture) | Flicks lose frames because SpringBoard is CPU-bound at the start of each flick (spindump, notes vsync-1212). Frame info for CoreAnimation locks the phase but costs 1.7 fps (same notes) | U, K | L | partly: profiles are read at the desk, every change needs a phone A/B |
| Brightness slider | works | INSTALL-S9.md "What works" (`b.dylib`, `tools/ios27/brightness/`) | — | — | — | — |
| Auto-brightness | missing | SENSORS.md: the light sensor reaches `/dev/hakios-sensors` only, with no HID service | an ambient-light HID service in the shape backboardd reads; the hub's lux scale | I | M | yes: service and unit maths against recorded hub samples |
| Rotation (accelerometer, gyroscope) | works | SENSORS.md (12 Nov: orientation followed the hand; `shub=6 shub_hid=3`, step `90-sensors`, defaults) | — | — | — | — |
| Proximity (screen off at the ear) | missing | SENSORS.md: read by the kernel only | a proximity HID service; it matters once calls exist | I | S–M | yes |
| Compass (magnetometer) | missing | SENSORS.md: read by the kernel only | a magnetometer HID service, calibration; the gyroscope's and magnetometer's units are unconfirmed | I | M | yes |
| Barometer | missing | SENSORS.md: read by the kernel only | a pressure service | I | S | yes |
| Touch | works | INSTALL-S9.md "What works" | — | — | — | — |
| Side, volume and Home keys | partial | VOLUME.md (keys reach SpringBoard; volume HUD with the audio step); notes p1-services-1212: Home key 599 ms to the first frame of the close, swipe-up 40 ms | the Home key's delay is the double-press window of a Home-button iPhone (the identity is iPhone12,1); xnu #106 changes only the console's `button home` | U | S–M | yes |
| Haptics | partial | the fork's `starlte_haptic.c` (#613) drives the MAX77705 motor with `haptics=1`; `haptics=2` is a dry run that counts what iOS plays. **Test phones stay silent**: images are built with `haptics=2` unless `USER_IMAGE=1` (make-boot-image.sh), stage.sh refuses `haptics=1`, and the gate's `quiet_motor` stills the motor at every attach and boot (`kern.hakios.haptics=0` from xnu #160 once pinned, else chmod 000 and killall audiomxd; docs/ios27/HAPTICS.md) | the dry run on a phone (N > 0 in the minute line), then the motor with the owner present | K | S | no; the first motor run needs the owner |
| Flashlight | missing | CONTROL-CENTRE.md: "Flashlight is not shown at all ... this port drives no torch" | `hakios.s2mpb02_torch.c` (written for iOS 16.5, never seen lit) in the iOS 27 kernel; the torch service the Control Centre module looks for | K, I | M | yes |
| Control Centre | partial | INSTALL-S9.md "Known problems": Calculator, Timer, Camera, Code Scanner empty; Airplane Mode shows on; CONTROL-CENTRE.md | the controls' extensions crash at start (CONTROL-CENTRE.md); the volume slider does not move (VOLUME.md) | D, U | M | partly |
| Lock screen clock | unknown | INSTALL-S9.md "Known problems" (17 Nov: the clock not drawn); no later record | — | — | — | — |

## Sound

| Capability | State | Evidence | What is missing | Layer | Size | Desk |
|---|---|---|---|---|---|---|
| Loudspeaker | unknown | kernel on by default (`abox=8 max98512=3`), step `92-audio-bt` (INSTALL-S9.md); notes fps-session-A-1209: `abox: from iOS 0 frames` in every boot of that session; test phones are kept silent since (the vibration motor too: docs/ios27/HAPTICS.md "Test phones stay silent"). The audio host clock is right since #595 | a phone run that plays a sound and reads the `abox` counters | — | — | no |
| Earpiece | missing | no call audio route exists (no calls, below) | a receiver route in the HAL plug-in | U | M | yes |
| Headphones (3.5 mm) | missing | README.md "Known issues"; docs/devices/starlte.md: the headphone output is written behind `cs47l93_hp=1`, never tried, not a default | the codec's output and jack detection tried on a phone, then a route in the HAL plug-in | K, U | M | partly |
| Microphone | unknown | on by default (`abox_mic=1`); recorded by an app on iOS 16.5 (docs/devices/starlte.md, 3 Nov); no iOS 27 record | a phone run that records | — | — | no |
| Bluetooth audio (A2DP, hands-free) | unknown | no record | — | — | — | — |
| Timing of sound and haptic patterns | partial | TIMEBASE.md, #595: host clock 26 MHz patched in the audio stack (155 sites), 3 s measures 0.99998 s; scheduled playback and CoreHaptics timing not measured | a measurement with an app | U | S | no |

## Radios

| Capability | State | Evidence | What is missing | Layer | Size | Desk |
|---|---|---|---|---|---|---|
| Wi-Fi scan and join (WPA2) | works | phone-results `sta_rejoin` passed (joined 158 ms after connect); xnu #96 phone check (rejoins in 247 ms after off/on) | — | — | — | — |
| Wi-Fi signal bars | partial | phone-results `wifi_noise` partial (a fan of 2 of 3 bars); VOLUME.md: Settings' Wi-Fi row shows no network name; WIFI.md "The status bar's bars": the RSSI event (632 bytes) was refused by the kernel's events, fixed by xnu #114 with the scion-kernel side, not yet on a phone | the phone test of xnu #114 (bars at near/mid/far), and of `wifi_relink` for the Settings row | K | S | yes |
| WPA3 | unknown | no record | — | — | — | — |
| Personal hotspot | missing | `lists/launchd-override-disabled.list`: `bootpd` off; no access-point mode in the station layer (`hakios.sta.c`) | an AP interface under Apple80211's hotspot calls (brcmfmac supports AP), bootpd back on | K, D | L | yes |
| Bluetooth on, scanning | partial | GM-CHECKLIST.md: up on 10 of 10 boots after xnu #72; Settings scanning recorded on iOS 16.5 only (docs/devices/starlte.md) | a pairing and a data transfer recorded on iOS 27 | — | — | no |
| Cellular registration, bars, operator | partial | MODEM-IOS.md: registered with a SIM (13 Nov); `scion-celld` and the status bar's `c.dylib` (step `93-modem`); Apple's CommCenter is off (`lists/daemons-bp.keys`) | everything CommCenter gives (Settings > Mobile Service, CoreTelephony clients) | D | XL | partly |
| Mobile data | partial | MODEM-IOS.md: `pdp_ip0` with a route and DNS through `scion-celld`; needs `cp_apn=` on the boot line; `cp_if_kb=` budget 2048 KB a boot by default | an APN from Settings, not the boot line; the per-boot budget is a test limit | K, D | M | yes |
| Calls and SMS | missing | MODEM-IOS.md; CommCenter off (`lists/daemons-bp.keys`) | a CommCenter-facing baseband layer for the Shannon modem, call audio. Not started; calls and SMS are tested only with the owner's say-so | D, F, K | XL | partly (reading) |
| GPS | missing | [LOCATION.md](ios27/LOCATION.md) (12 Dec): Apple's `gpsd` exits -1 every minute waiting for the iPhone 11's baseband GNSS; `locationd` crashes 0 to 3 times at boot in a libdispatch callout; gnss.md (13 Nov): the chip's engine runs and finds no satellite; gnssd.md is the iOS 16.5 path | Wi-Fi positioning measured on a phone; a provider of ours behind `com.apple.gpsd`; the chip's radio side (LNA, oscillator, reference) and a position engine | F, D | XL | partly (the provider and its protocol; the radio needs the phone outdoors) |
| NFC | missing | no driver for the S9's NFC controller in either kernel | not looked at; payments are out of scope | K | L | — |
| AirDrop, AirPlay, Continuity | missing | `lists/daemons-bp.keys`: `wifip2pd` and `replicatord` off, "the S9's Broadcom firmware has no AWDL"; `nearbyd` off (no UWB) | AirDrop needs AWDL; AirPlay to a receiver on the same network has no record either way | F | XL (AirDrop) | — |

## Cameras

| Capability | State | Evidence | What is missing | Layer | Size | Desk |
|---|---|---|---|---|---|---|
| Camera viewfinder (rear and front) | partial | GM-CHECKLIST.md: black without `cam_metal=1`; phone-results `cam_metal` **failed** 10 Dec (CPU runaway, over 80 C, cameracaptured busy after Home) | a preview path that does not burn a core (`cam_metal`'s cost), then the orientation check of both cameras (#430) | U, K | L | partly |
| Photographs | unknown | #446 (open) asks for the first photographs; no iOS 27 record | — | — | — | — |
| Video recording | unknown | no record; no hardware encoder is driven (below) | — | — | — | — |
| Zoom, lens switch | unknown | `cam_switch=1` default (both cameras in one boot), never seen switching (CAMERA.md) | — | — | — | — |
| Photo flash | missing | as the flashlight | — | K | M | yes |
| Face ID, Touch ID, iris | missing | BIOMETRICS.md: no Secure Enclave; the iris camera's frames reach only the secure world (docs/iris-camera.md); recommendation: passcode only. The S9's fingerprint reader is not driven. How Settings presents the absence has no record | — (by design, until the owner decides BIOMETRICS.md's questions) | — | — | — |

## Power and storage

| Capability | State | Evidence | What is missing | Layer | Size | Desk |
|---|---|---|---|---|---|---|
| Wired charging | partial | CHARGING.md (phone 2): charges at what S-Boot set (1500 mA); the guard `sweetchg=2` is on; fast charging `sweetafc` off | fast charging, tested only with the owner present (CHARGING-TEST.md). Charger and gauge registers are never written in other tests | K | M | read-only work only |
| Wireless charging | unknown | CHARGING.md: the Qi receiver is "not used or touched here" | — | — | — | — |
| Battery level | unknown | `sweetfg=1` on by default (gauge read only); INSTALL-S9.md listed it "never run on a phone" on 17 Nov; no later record | a phone check of the level and charge state in the status bar | — | — | no |
| Battery health, usage graphs | missing | notes p1-services-1212: no IOReport legend in the kernel, analyticsd crashes on it; xnu #105 (IOReportHub) is open | IOReportHub and drivers that publish channels | K, I | L | yes |
| Heat protection | partial | `tmu=3` (stop at 110 C) on by default; phone-results `thermgov` passed (peak 71.8 C against 78–80 C) but oscillates between levels 0 and 1 | trips and hysteresis tuned | K | S | partly (from recorded traces) |
| Sleep and idle drain | missing | SLEEP.md (12 Dec): no system sleep, all cores in WFI only, the M3s held at 1794 MHz, Wi-Fi polled 444/s and touch 200/s at idle, iOS 27 never asks for display off; stage-1 switches built, all off and not yet run (`panel_sleep`, `gov_off_big_min`, `startouch_off_ms`, `brcmfmac_poll_idle_ms`, `sweetdrain`); CPU-IDLE.md: `sweetc2` built, never run | SLEEP.md's phone tests (drain protocol D against a baseline), then c2, CPD, SICD, suspend; idle drain never measured | K | XL | partly (code, QEMU) |
| Restart and power off from iOS | unknown | `sweethalt=1` on by default; INSTALL-S9.md (17 Nov): never run on a phone | — | — | — | — |
| Unattended running | partial | the fork's `starlte_default_bootargs` has `sweetreboot=86400`: the phone resets into TWRP 24 hours after every boot, on purpose while hard hangs are open (INSTALL-S9.md "Known problems"); it is also what arms panic-to-TWRP (SLEEP.md section 1) | `sweetpanic=1` (panic-to-TWRP alone) in its place on the built-in line, test lines naming `sweetreboot=` themselves; the hang's cause found; a hang watchdog (HANG-WATCHDOG.md, `sweetwdog`, off) | K | L | partly |
| Boot time | partial | first picture 30 s after the flash (INSTALL-S9.md); SpringBoard 15–21 s on later boots (GM-CHECKLIST.md, notes 9 Dec); first boot of a fresh root about 2 minutes | not measured end to end against a target | — | — | — |
| Internal storage | works | UFS read-write; the root grown to fill USERDATA (`hfs-grow.py`, #437; gate channel roots too, at staging: `gate/channel/fitroot.sh`); clonefile as a copy since xnu #104; a booted root's leftover temp (`/private/var/dirs_cleaner`, 7.3 GB on the Dec 2026 base) emptied in every channel root (root step `99-var-temp`, `gate/channel/mkroot.sh`): ~7 GB more free on a 32 GiB root | — | — | — | — |
| microSD | missing | GM-CHECKLIST.md: not in the iOS 27 image; the fork's `starlte_sd.c` reads only and is off | a read-write card under iOS's external-storage path | K, I | L | partly |
| USB charging | partial | CHARGING.md: a computer's port is seen as CDP | as wired charging | — | — | — |
| USB data to a computer (Finder, photos) | missing | the port is a CDC-ACM serial console only (`usb_gadget=5`) | the device-mode functions iOS offers a computer | K, D | XL | partly |
| USB host (OTG) | missing | no host-mode driver | DWC3 host mode and XHCI under IOKit | K, I | XL | partly |
| USB console | works | `usb_gadget=5`, every phone session | — | — | — | — |

## System and apps

| Capability | State | Evidence | What is missing | Layer | Size | Desk |
|---|---|---|---|---|---|---|
| Updates | missing | UPDATING-IOS.md: an update is a new root built from a new restore image; only 24B156 and 24A446 are accepted | Apple's over-the-air path needs personalisation, which this port does not do | — | — | — |
| Installing apps | partial | Sileo and Zebra are on the root (SILEO.md, `persona_lax=1`); README.md: refreshing sources and installing not tested. No path for unencrypted `.ipa` files | an install of a package recorded; an `.ipa` installer for unencrypted apps | D, U | M | yes |
| Notifications | unknown | no record | — | — | — | — |
| Home Screen widgets | partial | INSTALL-S9.md: Books and Podcasts widgets need `sweetatpath=1` (on); chronod's abort at boot: CoreAnimation's shader warm-up is skipped by default (`sbwarm`, sbca_warmup.h; `sbwarm=0` runs it) | — | U | S | — |
| Wallpaper | partial | #556 (open, on hold): the picker opens; PosterBoard aborts on first open unless listed in `/var/local/mtl2-clients` (+154 MiB wired); previews stay grey | a Metal device for PosterBoard at a cost the owner accepts, then the grey previews | U, D | M | partly |
| Spotlight | partial | notes phone2-session-1211: the first search after boot returns stale results 2 of 3 times, later 0 of 6 | the first-use cause | D | M | no |
| Files | partial | xnu #104 (merged): fileindexerd stays up now that HFS reports clone support | a browse and an index recorded | — | — | — |
| Photos | unknown | the About crash was a missing media-library setup (#470); no record of Photos itself | — | — | — | — |
| Safari and WebKit | partial | notes phone-session-1-1209: Safari opened, a page ended in "This webpage was reloaded because a problem occurred" | why WebContent ends (JIT, memory or a sandbox) | U | M | partly |
| Siri and dictation (on-device) | unknown | `aned` off (no Neural Engine, `lists/daemons-hw.list`); no record | — | — | — | — |
| Hardware video decode and encode | missing | VIDEO.md: off by default behind one switch (`ENABLE_VIDEO_MFC=1` at the root's build; the kernel follows it). H.264 decode ran right on phone 2 on 13 Dec 2026, through `/dev/hakios-mfc` and through VideoToolbox (640x480 to 1080p with B-frames, every frame's CRC right, a seventh of software's processor time). HEVC (8-bit Main, to 1080p) ran right on phone 2 on 20 Dec 2026 the same two ways, with the one switch and the block started at the first open (a quarter of software's processor time at 1080p). Everything else is left to software; no encode | 33 bytes of room on the boot line for the library's entry; shown frames given back, then a default; 10-bit HEVC, 4K, encode || K, I | XL | partly |
| Metal for apps and games | partial | NATIVE-METAL.md: the native driver is on for backboardd only; a process gets a Metal device only when listed in `/var/local/mtl2-clients` (#556 comments: "not listed ... no Metal device") | a Metal device for any app at an acceptable memory cost | U | L | partly |
| Find My (on the phone) | partial | #594: searchpartyd back on after the Swift timebase fix (#592) | no NVRAM service (#592 notes); the rest needs an Apple ID | — | — | — |
| Home (HomeKit) | partial | #605 (open): homed back on with rapportd; 45-min soak flat at 11–12 MB | accessories without an account have no record | — | — | — |
| Accessibility | unknown | `axassetsd` back on (#598); no feature record | — | — | — | — |
| Passcode | partial | KEYSTORE.md: protects keychain items only, no Secure Enclave, files not encrypted | — (by design) | — | — | — |
| Crash reports | partial | INSTALL-S9.md: ReportCrash not in the job set at the time; the console's `CRASH` lines and `.ips` files are what the sessions read | — | — | — | — |

## Counts

Of the 69 rows above: works 7, partial 25, missing 22, unknown 15.

## Enable sweep, 18 December 2026

Merged-but-default-off hardware turned on by default (Dylan's "merge all, enable stuff"), each with the way to turn it off.
On the S9's boot line (`tools/ios27/cmdline/starlte-rc.txt`, which is at XNU's 607-byte limit) unless said otherwise. A
state here is the result on the main image both phones run; "on-but-unverified" = on by default, not yet seen working.

| Switch | What | State | Off |
|---|---|---|---|
| `cs47l93_hp=3` | wired headphones and a headset's microphone as iOS routes (#622, #651) | on-but-unverified | `cs47l93_hp=0` |
| `audio_receiver=1` | the earpiece as an iOS route (#623) | on-but-unverified | `audio_receiver=0` |
| `abox_mic=3` | the top microphone for iOS to pick (#645) | on-but-unverified | `abox_mic=1` |
| `shub_hid=227` | proximity, magnetometer, barometer as iOS HID events (#618; barometer in kPa, #801); the light (0x10) is off: with it the first display waits 5-7 s (docs/ios27/SENSORS.md) | on-but-unverified | `shub_hid=3`; the light back: `shub_hid=243` |
| `haptics=1` | the MAX77705 vibration motor (#613); test images get `haptics=2` (the dry run) unless made with `USER_IMAGE=1` | on-but-unverified | `haptics=0`, or `kern.hakios.haptics=0` at run time |
| `torch=1` | the S2MPB02 torch, 60 mA cap, auto-off (#614); user-triggered only | on-but-unverified | `torch=0` |
| `shub_lcd=1` | the sensor hub told when the screen goes off and on (#641) | on-but-unverified | `shub_lcd=0` |
| `sweetsleep=47` | Stage A CPU idle (c2, M3 CPD) and Stage B suspend-to-idle (#766, xnu #152) | OFF (18 Dec 19:21Z): the first power-key sleep on phone 2 never woke (wake=none), CL1 watchdog reset (#825) | on for a test: `sweetsleep=47` on the line |
| root step 80: `SWEET_M2V_CACHE_SPLIT=1`, `SWEET_MTL2_COMPILE_POLICY=1`, `SWEET_MTL2_CACHE_LINE_S=120` | shader-cache switches (#545) | on-but-unverified | `METAL_CA_CACHE_SWITCHES=0` |
| root step 96 (`ENABLE_MACHO_LSE`) | LSE atomics outside the dyld cache rewritten (#545) | on in source; needs a full root build | `ENABLE_MACHO_LSE=0` |
| `TEXTDATA_RULE_E` | rule E: nine LSE leaf functions in the cache translated (#545) | on in source; needs a full root build | `TEXTDATA_RULE_E=0` |
| `PANVK_CACHE_ID=content` | PanVK's pipeline-cache UUID follows the build (#545; bridge only) | on in source; next bundle build | `PANVK_CACHE_ID=` |
| root step 97 (`ENABLE_HEVC_ENC`) + `hevcenc=1` | software HEVC encoder for HEIC (#692) | off: the step is on in source but `hevcenc=1` does not fit the line; default moves into hevcenc27.c | — |
| `sbwarm` | CoreAnimation's shader warm-up skipped, so backboardd shows its displays before chronod gives up (#545, #682) | on in source (sbca_warmup.h; the root's sbca build) | `sbwarm=0` |
| root step 95 (`ENABLE_VIDEO_MFC=1`; the kernel's side follows it, `mfc=0` overrules) | MFC hardware decode: H.264 (#671, #721), HEVC | off: shown frames stay held until backboardd restarts (open, VIDEO.md); HEVC and the one switch not yet run on a phone | — |
| `cam_metal=1` | Camera viewfinder on Metal | off: failed 10 Dec (CPU runaway, >80 C) | — |
| `sweetafc`, the S9+/Note9 charger guard (#703) | fast charging; the guard | off by order (charger safety) | — |
| `sweetfb_nowait` | display path experiment | off by order | — |
| `sweetfb_dpp` | the present by the DPU's scaler, flips latched at a refresh (no tearing) | ON (code default, xnu#159) | `sweetfb_dpp=0`, or `sysctl kern.hakios.sweetfb_dpp=0` |
