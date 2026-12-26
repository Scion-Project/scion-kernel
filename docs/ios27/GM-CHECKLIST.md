# Gold master 1 (gm-1): the checklist

iOS 27.2.1 (24B156) on the Galaxy S9 (SM-G960F, Exynos 9810) on Scion's XNU fork. Started 28 November 2026 at the owner's
word ("Get gold master ready, we need all support merged in. Rock solid."). Kept by the release coordinator (scion-gm-1128);
each row has an owner and a status: **merged**, **passed** (phone or CI), **needs phone test**, **blocked** (why), or
**deferred** (why; a deferral needs the owner's OK and says so). `gm-1` is tagged only when every row is merged/passed or
an approved deferral. No built image is published: every image carries its builder's IPSW and is built with
scion-installer from the user's own restore image.

Phones: phone 1 = 2ab4dd7d2a037ece, phone 2 = 23edfb2021027ece (both SM-G960F, TWRP 3.7.0_9-0, iOS 27.2.1 roots).

## 1. Pull requests and branches

| Item | Repo | Owner | Status |
|---|---|---|---|
| Regression of everything merged since the last phone run (#398 #408 #416 #418-#422, xnu #70) | scion-kernel, xnu | scion-regress-1128 | **passed**: phone 2, main `adbb15d6` + fork `f2f59ddd`, SpringBoard x3 (21 s), Wi-Fi + BT each boot, home drawn, idle 16-17 %, no panic (28 Nov) |
| #425, #432 profile pin: fork `5d485cfa` -> `f2f59ddd` -> `03ac856a` (a plain build of main had none of xnu #65-#72) | scion-kernel | gm | **merged** 28 Nov (phone passes above and on xnu #72) |
| xnu #71 phone-tested arguments built in: `bt_vsc=1 bt_addr_efs=1 sweet_priv_ent=1 wifi_delay=10` | xnu | gm | **merged** 28 Nov after 13 boots of phone 1 with the short line only (line 1123 of 2048 bytes, nothing left out; Wi-Fi at 10 s; BT address from EFS) |
| #426 make-boot-image: canvas 828x1702 + `sweetfb_lh=1702`, `sweetspeed=442337279` (the phones' tree and line) | scion-kernel | gm | **merged**: an image made by make-boot-image.sh with its defaults (sboot loader, 24B156 donor) booted on phone 1 (SpringBoard 15 s, Wi-Fi, BT, home drawn) |
| #427 24B156 is the default and supported build; INSTALL-S9.md asks for 27.2.1; Apple's IPSW SHA-256 in the manifests | scion-kernel | gm | **merged** (installer dry run passed) |
| #428 the ios-27 kernel builds on a stock Mac (mk-brcmfmac.sh: shasum, Xcode's ld, the applied tree); found by the installer dry run | scion-kernel | gm | **merged**: clean `make kernel` in 207 s on the mini, Wi-Fi driver made by the build |
| #430 the rear camera's frames turned half a turn like the front's (`cam_s9_rear_turn`, on) | scion-kernel | gm | **merged** 3 Dec 2026 without the orientation check: phone 1 on 29 Nov (cm1, `cam_metal=1`) gave the owner's "upside down and zoomed in and blurry" and "rotating sideways makes [the selfie] upside down", not yet tied to one camera. **Still needs a phone check** of both cameras, upright and sideways (front: M2M transform 6, whose flip/turn order is only inferred) |
| #431 the root's userland in one command (`build-overlay.sh`, `build-small-libs.sh`, the brightness slider's source) | scion-kernel | gm | **merged**: b.dylib byte-for-byte the phones', m.dylib same symbols, 24/24 wallpaper layers byte-for-byte; the Mesa/Metal steps (existing scripts) not yet run end to end from a fresh clone |
| #406 HakiOS upstream sync (user space, loader, Wi-Fi layer); licence decided by the owner: APSL-2.0 for the sync's lines, mixed files, NOTICE | scion-kernel | parent / scion-regress-1128 | **merged** 28 Nov. Its Bluetooth follow-up is still owed: s4 0/3 BT, control 1/2 (inconclusive against the 36 % base rate). The GM kernel is rebuilt on it (gm2) |
| hakios-uefi #2, hakios-sm7325 #2 (upstream syncs, same licence decision) | hakios-* | scion-regress-1128 | **merged** 28 Nov (7e6ff6d5, 95e1478b) |
| scion-installer #34 prebuilt by default | scion-installer | scion-regress-1128 | **merged** 28 Nov (e9770869), CI green |
| scion-installer #37: iOS 27 (`build-installer.sh --ios27`, ios27/build-ios27.sh, README) | scion-installer | gm | **merged** (CI green; dry run passed to the boot image) |
| xnu #70 camera preview composited (viewfinder no longer black) | xnu | scion-p1-1128 | **passed with `cam_metal=1`**: live rear viewfinder on phone 1 (28 Nov); without `cam_metal=1` the preview path is not built (see 2) |
| #433, #435, xnu #73: the Mali's counters and PanVK's fragment footprint (diagnostics, off by default) | scion-kernel, xnu | scion-fps60-1128 | **merged** 3 Dec (not in the build's defaults) |
| #434 + xnu #74: converted camera textures hold their image only while in use (LazySurface.h); the GPU cap frees a client's closed buffers first and says its holdings (`sbm_holdings`) | scion-kernel, xnu | scion-camera-mem-1128 / scion-camera-r2 | **merged** 3 Dec. Partly tested: phone 1, 29 Nov, T1 (`cm1t`): remakes work (no null handles), stream stops on Home, but the camera ran 7 s only (heat). **The 60 s backboardd holdings run is still owed** (cam-r2-1129/RESUME.md) |
| Unmerged branches with no PR: scion-kernel `s9/mfc-idle` (iOS 16.5 MFC idle, never run), `installer/16.5-pin` (11 Nov, superseded by installer #35); xnu `wip/ios27-wifi-rc1`, `wip/m3-residual-loudlog(-r2)` (9-10 Nov WIP, superseded by the merged Wi-Fi defaults and M3 work); scion-installer `ci/fresh-build-mesa` (10 Nov); scion-boot-exynos9810 `web/landing-demo` (site demo) | all | owner | **deferred, not in GM** (stale or iOS 16.5 only; deleting branches is the owner's call) |

## 2. Features that are off by default (iOS 27 kernel: the fork's `starlte_default_bootargs`)

| Feature (argument) | Decision for gm-1 | Evidence |
|---|---|---|
| Bluetooth vendor replies, own BT address, privileges by entitlement, Wi-Fi at 10 s (`bt_vsc bt_addr_efs sweet_priv_ent wifi_delay=10`) | **on** (xnu #71) | on every test phone's line since 18 Nov (78 line files) |
| Panel-shaped canvas (`sweetfb_lh=1702`, ADT canvas 828x1702) | **on** (#426) | every phone since 18 Nov |
| Camera preview through Metal (`cam_metal=1`) | **off: blocked** | the viewfinder is live only with it (phone 1, 28 Nov), but with it cameracaptured takes 99-100 % of a core even in the background, the big cores sit at 51-64 C idle and reach 82-83 C within 10 s of opening Camera; phone 1 dropped off USB during the test. Needs a fix before it can be on; until then Camera opens with a black viewfinder. **Owner's OK needed to ship gm-1 with it off.** |
| Fast charging (`sweetafc=1`) | **off** | live charging tests only with the owner beside the phones (rule) |
| M3s above 1794 MHz (`m3off=`, `gov_policy=3`, `ocp_guard=4`) | **off** | BIG-CORES.md: no faster interface, +6-8 C |
| Display scaler (`sweetfb_dpp`), core power-down (`sweetc2`), `sgu_depth` | **off** | arm_init.c: probe boot pending / never came back on a phone / measured harmful |
| Hang watchdog (`sweetwd`), warm restart (`sweetwarm`), console root shell (`devsh`), traces (`cam_trace`, `sbprof`, frame timeline) | **off by design** | diagnostics or test-only; `devsh` is a root shell for whoever holds the cable |
| microSD (`sdcard=`, #422), charger guard `max77705_chg=` (#421) | **not in the iOS 27 image** | iOS 16.5 kernel drivers; the iOS 27 kernel has its own guard (`sweetchg=2`, on since 24 Nov); microSD write support stays off |
| `keystore_real`, `panel_sleep`, `sleep_cores`, web clips | **not in the iOS 27 image** | iOS 16.5 line |
| Hardware video (`ENABLE_VIDEO_MFC=1`) | **off** | VIDEO.md: H.264 and HEVC ran on a phone (20 Dec); shown frames were not given back; since 25 Dec they are copied, which no phone of ours has run, and the boot line has no room for the library's entry |

## 3. Known bugs

| Bug | Owner | Status |
|---|---|---|
| Bluetooth does not come up on ~36 % of boots (BlueTool never exec'd): 50 of 140 logged boots of both phones, every kernel | gm | **fixed, merged** (xnu #72; phone 1: 10 of 10 boots with BT up): a deadlock in the fork's 16K-on-4K dyld pager froze securityd (three threads in `vm_page_sleep <- vm_fault_page <- dyld_pager_data_request`), and bluetoothd's boot-time keychain query waited on it forever. Likely behind some "rare hard hangs" too |
| Camera viewfinder black without `cam_metal=1`; with it: (a) first use on a fresh root compiles cameracaptured's PanVK shaders for 10+ minutes (30-98 s each, 100 % of a core; on a root whose cache is warm, none: phone 1 28 Nov) -> the warm-cache step (81-m2v-cache) needs cameracaptured's entries; (b) **backboardd crashes ~10 s into a camera session**: its GPU buffers grow 24 MiB at a time to the per-client cap (510/514 MiB; 629/640 with the cap raised on 24 Nov) and the refused allocation is a SIGSEGV, SpringBoard respawns; (c) big cores 50 -> 83 C in 8 s | gm | **blocked: not GM-ready**. `cam_metal=1` stays off; shipping gm-1 with a black viewfinder needs the owner's OK. For (b), #434 + xnu #74 are merged since 3 Dec; the 60 s run that shows backboardd's holdings stay flat is still owed |
| Camera preview upside down (owner, 28 Nov) | gm | #430 merged 3 Dec; the phone check of both cameras is still owed (above) |
| The 18:13 "USB wedge" of phone 1 (28 Nov) | - | **not a phone fault**: the phone kept running; the console came back on a new cable |
| chronod and locationd crash at boot (once each, then fine) | - | baseline since 18 Nov; not a respawn storm |
| scion-kernel #410 status bar laid out for the iPhone X notch | - | open; cosmetic |
| INSTALL-S9.md "Known problems": rare hard hang (24 h return to TWRP), lock screen clock not drawn, wallpaper picker, four Control Centre controls, volume slider, no crash reports | - | open; listed in the release notes |
| INSTALL-S9.md section 4 (the root's userland: sbca, Metal bundle, m.dylib, b.dylib, wallpapers) has no single command and two libraries have no public recipe | gm / owner | **blocked**: without it a user's root draws nothing past the console. Needed for "installable by someone else" |
| scion-installer #28 (S9+ won't boot): iOS 16.5. #16 (64 GB not used): the iOS 27 root was written at its built 32 GiB; `flash.sh root` now grows it to fill USERDATA (hfs-grow.py) | - | #28 open; #16 fixed at the desk, needs a phone install |
| scion-kernel #402 (no speaker sound, iOS 16.5) | - | not iOS 27; open |

## 4. Installer

| Step | Status |
|---|---|
| `build-installer.sh --ios27 --dry-run` on the Mac mini, 24B156 IPSW (SHA-256 = Apple's), clean clone of scion-kernel gm/candidate | run 1: kernel failed (fixed, #428); run 2: kernel built clean, boot image failed (devices/starlte not synced; fixed in #37 and INSTALL-S9); **run 3: boot image made** (e7abf3e0, 828x1702, the short line) |
| scion-kernel CI | **blocked**: GitHub Actions has started no run for scion-kernel since 24 Nov 22:30Z (a manual re-run sits queued); the checks were run locally on gm/candidate and pass (owner: repository settings); still so on 8 Dec (the re-run from 28 Nov sits queued): PRs are checked locally and say so |
| The root from a clean clone (`--overlay`, sudo, 62 GB free) | **blocked**: the mini has 41 GB free; owner asked |

## 5. Soak (rock solid), on a FREE phone, the GM candidate (main + the rows above, defaults as decided)

| Test | Result |
|---|---|
| 2 cold boots to SpringBoard | **passed** on phone 1 (13 boots of main + the fork's #71/#72, short line; 1 boot of the make-boot-image image) |
| 60 min idle, screen on/off cycles | **started, cut at +5 min** (20:52-20:57Z, phone 1, main f98e0192): both phones then left the Mac's USB together (host side or unplugged). Found before that: **cameracaptured at 124-151 % CPU from 7 min after boot without `cam_metal=1`** (it loaded the Metal plug-in; big cores 61-67 C at idle). That is a soak failure to fix before gm-1 |
| 20 min mixed use (flicks, Settings, Camera open/close, Wi-Fi reconnect, BT on/off) | **not run** |
| Reboot loop x5 | **passed**: 10 consecutive boots (G3-L1..L10, 19:56-20:37Z): SpringBoard, Wi-Fi and BT each time, no panic, crashes only chronod/locationd once each, idle 7-13 %, big 48-50 C |
| Pass = no panics, no crash loops, no respawn storms, temperatures in range, battery drain recorded | pending |
