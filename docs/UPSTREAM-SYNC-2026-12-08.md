# Upstream sync, 8 December 2026

This page records what Scion took from HakiOS (oosexgang) since the last sync
([UPSTREAM-SYNC-2026-11-22.md](UPSTREAM-SYNC-2026-11-22.md), merged 28 November 2026), what it left out and why.

## What changed upstream

- **hakios-xnu-kernel `common`**: 58 commits after `62e09f85` (the head the last sync read), up to `e72c3edd`
  (3 December 2026): 54 by vcvkk (most of them the redwood/SM7325 iOS 27 work, merged into `common` by `6744161`),
  4 by asahi0416 and shimoku (a Redmi Note 10 JE device package) and none touching the Galaxy S9. `common` still shares
  no history with Scion, so the method is the last sync's: the commits are read one by one, the parts that touch files
  Scion shares with upstream are ported with the same path mapping (`components/metal/plugin/` -> `hakios-metal/`, its
  `plugin/HakiosMetalCA.m` -> `userland/src/HakiosMetalCA.m`, `userland/userland/src/` -> `userland/src/`,
  `kernel/lx/` -> `wifi/lx/`) by a three-way merge against upstream's parent of each file, and every ported commit keeps
  its author and says which upstream commit it is and which of its files Scion does not have.
- **hakios-uefi**: nothing new (head `93e98ee`). Scion-Project/hakios-uefi#3 merged upstream's seven commits as history
  only (they had been taken as cherry-picks in #2), so the fork is no longer reported as behind.
- **hakios-sm7325**: 2 commits. `f8716f6` (Bluetooth, sensors, GNSS, the data volume, frames shown by address: board
  data and docs) taken in Scion-Project/hakios-sm7325#3; `43e09ef` (a README link to the App Store storefront signer,
  `sapd`) left out.

## Licence position

Unchanged from 22 November (verified again at `e72c3edd`): `common` has no top-level LICENSE; its NOTICE.md sets the
licences by directory. Everything ported this time is in `components/metal/plugin/`, which NOTICE.md says keeps its own
licence: its `LICENSE` is MIT, "Copyright (c) 2025-2026 the HakiOS authors", the same as `hakios-metal/LICENSE` here.
Scion's `NOTICE` names these commits.

## Ported (hakios-metal and the Metal plug-in: the Adreno path; the Galaxy S9's Mali never runs it)

| Upstream | Author | What |
|---|---|---|
| `d7170b7f` (18 Nov; was "waiting" on 22 Nov) | shimoku74 | in part: a command queue lives while its command buffers do (the last reference let go on the queue's own waiting thread detached it instead of joining itself, which aborted the process), and the Gpu waits for its queues. Its other fixes (the per-user stage cache, texture-over-buffer bounds, deferred-commit locking) still conflict and wait |
| `46dae65` | vcvkk | the test of that: a queue freed in its last buffer's completion handler, twenty times. On main it aborts the test binary ("Resource deadlock avoided"); with `d7170b7f`'s part it passes |
| `a181870` | vcvkk | the plug-in's part: a ten-bit view of a surface asked for as `w30r` reads alpha as one |
| `529d602` | vcvkk | the completion waiter at the user-interactive QoS class (Apple builds only) |

Plus one commit of Scion's: `<chrono>` and `<thread>` included in `hakios-metal/tests/c_api_test.cpp` for the ported test.

Checked on the VPS: hakios-metal's host tests built with `c++ -std=c++17 -Wall -Wextra -Werror
-Wno-error=unused-function` (the warning main has too): 264 tests, 0 failed (263 on main), and clean under ASan and TSan.
The iOS build of the plug-in (`make ios`, `METAL_PLUGIN=ca`) was not run: it needs the iOS SDK.

## 9 December: the thirteen "waiting" commits

Each read again against Scion's copies of its files and ported by hand where it applies, its author kept (cherry-pick
with the conflicts resolved in favour of Scion's working code). Nothing here is merged before a phone test where it
changes the Galaxy S9.

| Upstream | Decision | Changes the S9? |
|---|---|---|
| `9b8b928` | ported: user-space part (camera base zoom, photographs on their own queue, nearest/bilinear preview paths, every haptic burst said) in [#446](https://github.com/Scion-Project/scion-kernel/pull/446); its kernel half (`hakios_camera.c`, `hakios_haptic.c`, `hakios_torch.c`) is upstream's kernel overlay, not Scion's | yes: cam.dylib and HakiosAudio.driver of the iOS 27 root (and mediaserverd on 16.5); needs a phone test |
| `32f64f9` | left out: its `init.c`/`var_store.c` half drives a kernel APFS writer (`bsd/miscfs/apfs/apfs_w.c` and kin, 13 000 lines) and a `/dev/ufs_darwin_var` window in the POCO's darwin partition that neither of Scion's kernels has (the S9 has no darwin partition); and `var_store.c` here is older than upstream's base for it (chronod and MobileGestalt cache skips, the LaunchServices store rule, all not taken): 13 conflicts where Scion's side is the older code. Taking it means porting those earlier commits and the writer first: a project of its own, not a port | - |
| `06ac006` | left out: backboardd services for `sys/hakios_motion.h` (the Qualcomm sensor hub) and `/dev/hakios-hid` (bluetoothd's HID devices), kernel interfaces neither Scion kernel has; 17 conflicts in `inject.c` | - |
| `409135e` | left out: libEDR's server started in backboardd at a place of upstream's iOS 26/27 path that Scion's `inject.c` (the iOS 16.5 line) does not have, with a job change (`root26-darwin.sh`) Scion's 16.5 root has no counterpart for; the S9's iOS 27 does not load `inject.c` | - |
| `236d342` | left out here: it patches iOS 27.2's CoreAnimation at fixed addresses from `inject.c`, which Scion loads only on iOS 16.5, so it could never run. Its symptom (chronod and others aborting in `query_displays` while the window server warms its shaders) may be the S9's iOS 27 "chronod crash every boot": worth a port into the iOS 27 root's own backboardd library (tools/ios27), not done | - |
| `161f1d0` | left out: its `inject.c` part reworks `06ac006`'s code for upstream's host workbench; the rest is upstream's workbench and boards | - |
| `e85a4a8` | left out: built on upstream's display-link rate machinery (`set_fps`, `dl_max`, `display_link_rates()`) that Scion's `inject_sb.c` does not have, and on `06ac006`'s CoreMotion fix | - |
| `229d893` | ported in [#447](https://github.com/Scion-Project/scion-kernel/pull/447) (only the include lists conflicted) | iOS 16.5 line only (SpringBoard's library); needs a phone test |
| `308ad99` | left out: its only `mkjobs.py` change fixes the version test of the iOS 26+ deny list, which Scion's `mkjobs.py` does not have; the rest is upstream's image tools | - |
| `6744161` | nothing of its own to port: the merge's changes to files Scion shares are those of the commits above | - |
| `f93ee78` | ported in part in [#448](https://github.com/Scion-Project/scion-kernel/pull/448): the noise and SNR in CURRENT_NETWORK, the link and RSSI events, NOISE answered (the S9's Wi-Fi bars). Its `lx_80211.c` half is ath11k's mac80211 layer, which the S9's brcmfmac does not build, and needs new fields of `struct hakios_sta_state` in the fork's `bsd/sys/hakios.sta.h` (both kernel branches); its join retry and leave (`hakios.sta.c`, `hakios.wifi.c`) conflict (11 hunks). Not taken | #448: yes (kernel); the rest cannot affect the S9 |
| `22e6af7` | left out: needs `forgetSurfaceBuffer()` and the surface bookkeeping of `f5d98b6d` ("the second Metal device", Metal development), not a contained fix; Adreno only | no (the S9's Mali never runs the plug-in) |
| `09c1253` | left out: fixes the kept-translation list (`gKept`) that `f5d98b6d` brought; Scion's `compiler.cpp` has none | no |

## Every upstream commit

| Upstream | Date | Author | Subject | Decision |
|---|---|---|---|---|
| `c580699` | 2026-11-29 | vcvkk | Boards: Bluetooth is a part a board can list, and the scanout pipe of frames shown by address | not applicable: kernel-side (kernel/overlay, kernel/patches, drivers/iokit: Scion's kernel source is the fork Scion-Project/xnu), Qualcomm/MediaTek board drivers and data, or the new tree's own tools, image builders, workbench and docs |
| `17101b5` | 2026-11-29 | vcvkk | kernel: built for ARMv8.2 and scheduled on asymmetric cores | not applicable: kernel-side (kernel/overlay, kernel/patches, drivers/iokit: Scion's kernel source is the fork Scion-Project/xnu), Qualcomm/MediaTek board drivers and data, or the new tree's own tools, image builders, workbench and docs |
| `32f64f9` | 2026-11-29 | vcvkk | Storage: /private/var is an APFS data volume on the flash, written by the kernel | waiting: /private/var as an APFS volume written by the kernel: conflicts in init.c and var_store.c; the kernel side (hakios_ufs*.c) is in Scion-Project/xnu; would change what the S9 saves |
| `e069a56` | 2026-11-29 | vcvkk | Bluetooth: the WCN6750 brought up and handed to iOS's bluetoothd; keyboards and game controllers pair | not applicable: the WCN6750 Bluetooth bring-up (Qualcomm); the kernel side is in xnu and the only file that applies (userland/src/hid_parse.h) is used by nothing here |
| `c094016` | 2026-11-29 | vcvkk | Sensors: Qualcomm's sensor hub on the audio DSP, for iOS's motion, compass, light and proximity | not applicable: kernel-side (kernel/overlay, kernel/patches, drivers/iokit: Scion's kernel source is the fork Scion-Project/xnu), Qualcomm/MediaTek board drivers and data, or the new tree's own tools, image builders, workbench and docs |
| `f126305` | 2026-11-29 | vcvkk | Location: the modem's GNSS receiver to iOS's locationd, and on to Maps | not applicable: kernel-side (kernel/overlay, kernel/patches, drivers/iokit: Scion's kernel source is the fork Scion-Project/xnu), Qualcomm/MediaTek board drivers and data, or the new tree's own tools, image builders, workbench and docs |
| `9b8b928` | 2026-11-29 | vcvkk | Camera, flashlight, haptics: the lock screen's buttons work and their taps are felt at once | waiting: conflicts with Scion's diverged camera_device.c, camera_isp.c and audio_plugin.c, which the S9's iOS 27 build uses (would need a phone test on the S9); the rest is kernel-side (xnu) or the Qualcomm boards' |
| `6721d12` | 2026-11-29 | vcvkk | touch: the Goodix panel's reports reach iOS at the chip's rate | not applicable: kernel-side (kernel/overlay, kernel/patches, drivers/iokit: Scion's kernel source is the fork Scion-Project/xnu), Qualcomm/MediaTek board drivers and data, or the new tree's own tools, image builders, workbench and docs |
| `f93ee78` | 2026-11-29 | vcvkk | Wi-Fi: a refused join is tried again, the network is left at the end, the link's quality is told | waiting: the Wi-Fi layer part (wifi/lx/src/lx_80211.c, ath11k, the POCO) needs new fields of `struct hakios_sta_state` (noise, tx rate, country) from the kernel side, which is in Scion-Project/xnu; ported alone it would not build. Port together with the kernel side |
| `8aa0667` | 2026-11-29 | vcvkk | Metal and the display: frames shown by address, Maps' passes in GMEM, the GPU's state cached per pass | left as Metal development (frames shown by address, GMEM passes, per-pass GPU state; Adreno); conflicts; as in the earlier syncs, only fixes are taken |
| `d059dc2` | 2026-11-29 | vcvkk | kernel: iOS's own 24 MHz timebase, workloop owner hints, larger events, errtrace | not applicable: kernel-side (kernel/overlay, kernel/patches, drivers/iokit: Scion's kernel source is the fork Scion-Project/xnu), Qualcomm/MediaTek board drivers and data, or the new tree's own tools, image builders, workbench and docs |
| `167fb48` | 2026-11-29 | vcvkk | Sandbox: a process without a container is told it has none | not applicable: kernel-side (kernel/overlay, kernel/patches, drivers/iokit: Scion's kernel source is the fork Scion-Project/xnu), Qualcomm/MediaTek board drivers and data, or the new tree's own tools, image builders, workbench and docs |
| `be9b210` | 2026-11-29 | vcvkk | store: the App Store's front page loads, its Mescal signatures made on the phone | left out: App Store, Mescal signatures made on the phone (Apple ID / App Store / FairPlay work, excluded by the rules) |
| `06ac006` | 2026-11-29 | vcvkk | backboardd: the sensors, Raise to Wake and Bluetooth's HID devices as iOS's HID services | waiting: conflicts with Scion's diverged inject.c (backboardd HID services for the Qualcomm boards' sensors and Bluetooth HID) |
| `e85a4a8` | 2026-11-29 | vcvkk | SpringBoard: the home screen's pages without the swipe's extra work, focus left to the applications | waiting: conflicts with Scion's diverged inject_sb.c (home-screen paging work) |
| `31a28cb` | 2026-11-29 | vcvkk | Weather: the city's page and its sky at a cold launch | not applicable: kernel-side (kernel/overlay, kernel/patches, drivers/iokit: Scion's kernel source is the fork Scion-Project/xnu), Qualcomm/MediaTek board drivers and data, or the new tree's own tools, image builders, workbench and docs |
| `308ad99` | 2026-11-29 | vcvkk | Images: placeholders of the downloadable posters, more applications kept, the new libraries built | waiting: conflicts with Scion's userland/mkjobs.py; the rest is the new tree's image tools |
| `78ca8a3` | 2026-11-29 | vcvkk | docs: the boot arguments, the drivers and the device table as they are now | not applicable: kernel-side (kernel/overlay, kernel/patches, drivers/iokit: Scion's kernel source is the fork Scion-Project/xnu), Qualcomm/MediaTek board drivers and data, or the new tree's own tools, image builders, workbench and docs |
| `6744161` | 2026-11-30 | vcvkk | Merge the redwood iOS 27 work into common | waiting: the merge of upstream's redwood iOS 27 branch: its changes to shared files are those of the commits above and conflict the same way |
| `161f1d0` | 2026-11-30 | vcvkk | workbench: the whole suite passes again; the loader banner says HakiOS | waiting: conflicts with Scion's diverged inject.c; the rest is the new tree's workbench and boards |
| `9fb61a0` | 2026-11-30 | vcvkk | Metal: the wallpaper gallery's Astronomy and iOS 27 previews drawn | left as Metal development (wallpaper gallery); conflicts in HakiosMetalCA.m |
| `a9e2bfa` | 2026-11-30 | vcvkk | Metal: PosterBoard and the posters shown the device by default | left as Metal development (PosterBoard); conflicts in HakiosMetalCA.m |
| `a181870` | 2026-11-30 | vcvkk | IOSurface: iOS 27's values, attachments and transactions; w30r reads opaque | taken: its plug-in part (userland/src/HakiosMetalCA.m: a ten-bit view of a surface asked for as 'w30r' reads alpha as one). Its kernel part (drivers/iokit/MiniIOSurface.*) belongs to Scion-Project/xnu, not ported; without it the plug-in's new branch is not reached |
| `409135e` | 2026-11-30 | vcvkk | backboardd: libEDR's server in the window server, as CoreBrightness runs it | waiting: conflicts with Scion's diverged inject.c (libEDR's server in the window server) |
| `80dfcc2` | 2026-11-30 | vcvkk | AIR front end: resource indices computed from function constants | left as Metal development (AIR front end); conflicts |
| `22e6af7` | 2026-11-30 | vcvkk | Metal: a texture read whatever its usage; one plane of a surface as a texture | waiting: hakios-metal development; it applies as text but needs surface-buffer bookkeeping (forgetSurfaceBuffer) from earlier Metal development this tree has not taken (does not compile alone) |
| `7439f0f` | 2026-11-30 | vcvkk | mkimage26: links with the host's path to the rootfs made the phone's | not applicable: kernel-side (kernel/overlay, kernel/patches, drivers/iokit: Scion's kernel source is the fork Scion-Project/xnu), Qualcomm/MediaTek board drivers and data, or the new tree's own tools, image builders, workbench and docs |
| `46dae65` | 2026-11-30 | vcvkk | metal: a queue freed inside its last command buffer's completion | taken (hakios-metal test; the fix it checks is the ported part of `d7170b7f`, below) |
| `09c1253` | 2026-11-30 | vcvkk | Metal: the kept translations' list is never destroyed | waiting: fixes the kept-translation list (gKept) of the Metal compiler, which this tree's compiler.cpp does not have yet |
| `c5bae19` | 2026-11-30 | vcvkk | Metal: the image's paths under HM_IMAGE_ROOT | left as Metal development (image paths under HM_IMAGE_ROOT); conflicts |
| `608f943` | 2026-11-30 | vcvkk | Metal: each user's stage cache inside the shared directory | left as Metal development (per-user stage cache directory); conflicts; depends on the stage cache of d7170b7f not yet ported |
| `236d342` | 2026-11-30 | vcvkk | backboardd: CoreAnimation's shader warm-up off the main thread | waiting: conflicts with Scion's diverged inject.c (CoreAnimation shader warm-up off the main thread) |
| `5aa84f5` | 2026-11-30 | vcvkk | metal-cache-pull: the seed keeps only this build's stages | not applicable: kernel-side (kernel/overlay, kernel/patches, drivers/iokit: Scion's kernel source is the fork Scion-Project/xnu), Qualcomm/MediaTek board drivers and data, or the new tree's own tools, image builders, workbench and docs |
| `39b1289` | 2026-11-30 | vcvkk | spawn: a persona of uid 0 for a caller entitled to manage personas | not applicable: kernel patch (spawn personas), belongs to Scion-Project/xnu |
| `b45b526` | 2026-11-30 | vcvkk | iOS 27: the package manager's prefix made ready at every boot | not applicable: kernel-side (kernel/overlay, kernel/patches, drivers/iokit: Scion's kernel source is the fork Scion-Project/xnu), Qualcomm/MediaTek board drivers and data, or the new tree's own tools, image builders, workbench and docs |
| `705f1f1` | 2026-11-30 | vcvkk | store library: no deadlock in the first pass over the images | left out: the App Store library (components/apple-id), excluded by the rules |
| `ea3a10b` | 2026-11-30 | vcvkk | mescal library: a Private Access Token is refused at once | left out: the Mescal library and Private Access Tokens (components/apple-id), excluded by the rules |
| `e9380f0` | 2026-12-01 | vcvkk | metal: stageCachePrune without the compiler | not applicable: fixes a link error of stageCachePrune(), which this tree does not have |
| `0cd3406` | 2026-12-01 | vcvkk | metal: static groups -- group 0 shared, all or none per pass | left as Metal development: static groups, turned off again by 044aa09 |
| `a84c96d` | 2026-12-01 | vcvkk | metal: widgets drawn on the GPU; waitUntilScheduled; diagnostics | left as Metal development (widgets drawn on the GPU); conflicts |
| `044aa09` | 2026-12-01 | vcvkk | metal: static groups off: the command processor loses draws with them | left as Metal development: turns off 0cd3406's static groups (net nothing for this tree) |
| `229d893` | 2026-12-01 | vcvkk | SpringBoard: the card's clip held through the close gesture's end | waiting: conflicts with Scion's diverged inject_sb.c (card clip at the close gesture's end) |
| `02f5fc1` | 2026-12-01 | vcvkk | IOSurface: keep the last snapshot while its maker writes the next one | not applicable: kernel-side (kernel/overlay, kernel/patches, drivers/iokit: Scion's kernel source is the fork Scion-Project/xnu), Qualcomm/MediaTek board drivers and data, or the new tree's own tools, image builders, workbench and docs |
| `a5f7bae` | 2026-12-01 | vcvkk | sapd: build the on-device signer and its asset directory on Linux | left out: `sapd`, the on-device App Store storefront signer (FairPlay SAP), excluded by the rules |
| `d07af09` | 2026-12-01 | vcvkk | docs: the App Store catalog settings beside the ramdisk build | left out: App Store catalog settings and sapd docs, excluded by the rules |
| `9ea8984` | 2026-12-02 | asahi0416 | arch/arm64/boot/dts/redmi-note-10-je: add board.dts (SM4350) | not applicable: a new device package (Redmi Note 10 JE, SM4350) in the new tree's layout; Scion's devices come from device repositories |
| `1e220ac` | 2026-12-02 | asahi0416 | arch/arm64/boot/dts/redmi-note-10-je: add soc.dtsi (SM4350) | not applicable: as 9ea8984 |
| `842de65` | 2026-12-02 | asahi0416 | arch/arm64/boot/dts/redmi-note-10-je: add README.md (SM4350) | not applicable: as 9ea8984 |
| `0ebf04e` | 2026-12-02 | shimoku | dts: add Xiaomi Redmi Note 10 JE (SM4350) device package | not applicable: as 9ea8984 |
| `01b45bb` | 2026-12-02 | vcvkk | apple-id: take the helper computer from HAKIOS_HOST only | left out: components/apple-id (sign-in helper); its one line in mkjobs.py only serves that, excluded by the rules |
| `507298a` | 2026-12-02 | vcvkk | docs: sapd from its sources to a check on the phone | left out: docs for sapd and the storefront signer, excluded by the rules |
| `aae6e8b` | 2026-12-03 | vcvkk | iokit: IOReportHub, so libIOReport can subscribe to reports | not applicable: kernel-side (kernel/overlay, kernel/patches, drivers/iokit: Scion's kernel source is the fork Scion-Project/xnu), Qualcomm/MediaTek board drivers and data, or the new tree's own tools, image builders, workbench and docs |
| `f1d7b07` | 2026-12-03 | vcvkk | mkimage26: leave ipsw's .a2s caches out of the system image | not applicable: kernel-side (kernel/overlay, kernel/patches, drivers/iokit: Scion's kernel source is the fork Scion-Project/xnu), Qualcomm/MediaTek board drivers and data, or the new tree's own tools, image builders, workbench and docs |
| `529d602` | 2026-12-03 | vcvkk | metal: the completion waiter at the user-interactive class | taken (hakios-metal: the completion waiter at the user-interactive QoS class; Apple builds only) |
| `cfca0a3` | 2026-12-03 | vcvkk | gnss: XTRA for the modem's receiver | not applicable: kernel-side (kernel/overlay, kernel/patches, drivers/iokit: Scion's kernel source is the fork Scion-Project/xnu), Qualcomm/MediaTek board drivers and data, or the new tree's own tools, image builders, workbench and docs |
| `789b0a8` | 2026-12-03 | vcvkk | workbench: mpss_driver_test has the LOC client's XTRA calls | not applicable: kernel-side (kernel/overlay, kernel/patches, drivers/iokit: Scion's kernel source is the fork Scion-Project/xnu), Qualcomm/MediaTek board drivers and data, or the new tree's own tools, image builders, workbench and docs |
| `8637bd1` | 2026-12-03 | vcvkk | sleep: the system sleeps (syssleep=1) | not applicable: kernel-side (kernel/overlay, kernel/patches, drivers/iokit: Scion's kernel source is the fork Scion-Project/xnu), Qualcomm/MediaTek board drivers and data, or the new tree's own tools, image builders, workbench and docs |
| `e72c3ed` | 2026-12-03 | vcvkk | Documentation/drivers.md: the system's sleep and XTRA | not applicable: kernel-side (kernel/overlay, kernel/patches, drivers/iokit: Scion's kernel source is the fork Scion-Project/xnu), Qualcomm/MediaTek board drivers and data, or the new tree's own tools, image builders, workbench and docs |

## Not checked

- The kernel-side commits (`kernel/overlay`, `kernel/patches`, `drivers/iokit`) were not compared with Scion-Project/xnu,
  which this sync did not touch. Among them are generic fixes that may matter to Scion's kernel (for example `02f5fc1`,
  IOSurface's last snapshot kept while its maker writes the next one; `a181870`'s IOSurfaceRoot protocol of iOS 27).
- The "waiting" user-space commits conflict with Scion's diverged copies and were not ported by hand. Two of them (`9b8b928`,
  `32f64f9`) touch files the S9's iOS 27 build uses (`camera_device.c`, `camera_isp.c`, `audio_plugin.c`, `init.c`, `var_store.c`), so a
  hand port of those needs a phone test on the S9.
- Nothing was run on a phone.
