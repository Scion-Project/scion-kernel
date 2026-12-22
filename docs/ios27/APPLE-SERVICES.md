# iOS 27 Apple ID, App Store, AppSync & Media Services

This page documents the Apple Services compatibility stack ported from
[UniXNU/UniXNU PR #381](https://github.com/UniXNU/UniXNU/pull/381) (through PR #404)
and [HakiOS (`oosexgang/hakios-xnu-kernel`)](https://github.com/oosexgang/hakios-xnu-kernel)
commits `be9b210`, `705f1f1`, `ea3a10b`, `01b45bb`, `a5f7bae`, `d07af09`, `507298a`, and `ca471628d`.

All five fullroot steps are enabled by default (`ENABLE_*=1`) and can be disabled individually
at root-build time (`ENABLE_<NAME>=0`) or at boot via XNU boot-args (`<arg>=0`).

## Architecture overview

| Layer | Source | Fullroot step | Boot-arg (default `1`) | What it provides |
|---|---|---|---|---|
| **Apple ID, iCloud & APNs** | UniXNU `apple-auth-compat` | `87-apple-auth.sh` (`ENABLE_APPLE_AUTH`) | `ios-auth-compat` | On-device `unixnu-anisetted` (`127.0.0.1:6969`, clean-room MIT `apple-auth` v0.1.3 + MbedTLS 3.6.2) + `libunixnu_ios_auth_compat.dylib` (Keychain `akpu`→`cku`, Anisette v3 relay, GSA/iCloud/iTunes/App Store/Music HTTPS header alignment, `cdpd`/`cloudd`/`apsd`/`akd`/`appstored`/`amsaccountsd` compat) + `/usr/local/bin/scion-apple-check` |
| **App Store, Mescal & Weather** | HakiOS `apple-id` + `sapd` (`tools/ios27/appstore/sapd/`) | `88-appstore.sh` (`ENABLE_APPSTORE`) | `appstore-compat` | `libscion_mescal.dylib` (AMS Mescal + Weather sync signature via `sapd` at `127.0.0.1:8099`, plus immediate Private Access Token refusal eliminating the 30 s stall), `libscion_store.dylib` (`appstored`/`amsaccountsd`/`jetpackassetd` bootstrap + `image_added()` deadlock fix + optional `HAKIOS_HOST`), `libscion_fairplay.dylib`, `libscion_mad.dylib`, standalone `/usr/libexec/scion-fairplayd` (fast-error Mach MIG responder for `com.apple.fairplayd`), and auto-built on-device `sapd` (`build/cache/sapd` or `SAPD_DIR`) |
| **App Installation (AppSync)** | UniXNU `appsync` | `89-appsync.sh` (`ENABLE_APPSYNC`) | `appsync` | `UniXNUAppSync.dylib` + `libunixnu-ldid.dylib` + `unixnu-appinst` for installing unsigned, fakesigned, or decrypted IPAs on iOS 27 and keeping them runnable across reboots |
| **CoreFP Helper Daemon** | UniXNU `corefp-helper` | `75-corefp-helper.sh` (`ENABLE_COREFP_HELPER`) | — | Pure-`arm64` Darwin Bionic ELF loader (`unixnu-corefp-helper`) for user-supplied Android Apple Music `libCoreFP.so` (`stage-corefp.py`) |
| **IDS, AirDrop & Music Suites** | UniXNU `ids-compat`, `airdrop-compat`, `music-bridge` | `76-apple-compat-suites.sh` (`ENABLE_APPLE_COMPAT_SUITES`) | `ids-compat`, `airdrop-compat`, `music-bridge` | Software MessageProtection P-256/Kyber + BAA opt-out (`identityservicesd`), same-Apple-ID AirDrop pairing compat (`rapportd`), and Apple Music EME+MSE playback bridge (`Music`) |

## Kernel side (`Scion-Project/xnu`)

Scion's XNU fork (`scion/xnu-12377`) injects these dylibs via file-gated rules inside
`sweet_exec_inject_env()` (`bsd/kern/kern_exec.c`):

- **Zero boot-arg length cost**: does not consume any of the 607-byte bootloader command line
  (`tools/ios27/s9/cmdline-inject.py`).
- **Safe when absent**: checks `vnode_lookup()` + `vnode_isreg()` before appending each dylib
  so omitting a step never breaks daemon startup.
- **Plain `arm64` compatible**: matched processes automatically receive `PTRAUTH_DISABLED_FLAG`
  so plain `arm64` dylibs load cleanly on the Galaxy S9 (ARMv8.0-A) as well as `arm64e` devices.
- **Keystore & Data Protection enabled by default (`osfmk/arm/arm_init.c`)**:
  `sweetspeed=24217599` enables four bits (`0x100000` HFS+ protection classes,
  `0x200000` `MNT_CPROTECT`, `0x400000` `SweetKeyStore` no-passcode contract (always on since 22 December 2026, KEYSTORE.md), `0x1000000`
  APFS purgeable/dir-stats `fsctl`s) required by `installcoordinationd`, Keychain, Apple ID,
  and `appstored`.
  **`0x200000` is NOT on the S9 lines (`starlte-rc.txt`, `starlte-owner.txt`) until it is proven:** on
  20 Dec phone 2 (27.2, HFS+ root) went into a reboot loop, with no console line, on a BOOT that
  differed from a good one only by this bit (`sweetspeed=461211647` against `459114495`; the kernel,
  loader and ADT were otherwise byte-identical). The other three bits are on the S9 lines that boot.
- **Additional UniXNU PR #381 XNU patches**:
  - `osfmk/vm/vm_apple_protect.c`: returns `KERN_MEMORY_ERROR` (SIGBUS) instead of an infinite
    `KERN_ABORTED` retry loop on FairPlay-encrypted (`cryptid=1`) pages.
  - `bsd/kern/kern_ktrace.c`: gates background `tailspind` ktrace behind `ktrace-bg=1`.
  - `bsd/kern/kern_exec.c`, `osfmk/kern/thread_group.c`: connectivity daemon thread-group isolation.
  - `bsd/miscfs/bindfs/bind_vfsops.c`: deterministic `f_fsid` and RFC-4122 `ATTR_VOL_UUID` across reboots.
  - `iokit/Kernel/IOUserClient.cpp`: `com_apple_driver_FairPlayIOKit` external-method call recorder.

## Building optional user-supplied assets

Proprietary Apple/Android binaries are never committed to this repository (`tools/provenance-check.py`):

1. **On-device Mescal signer (`sapd`)**:
   ```sh
   tools/ios27/appstore/sapd/build-ios.sh "$HOME/scion-sapd"
   export SAPD_DIR="$HOME/scion-sapd"
   ```
   Then run `88-appstore.sh` (or `build-full-root.sh`) to install `sapd-ios`, its asset cache, and
   the `org.scion.sapd` LaunchDaemon.

2. **Optional Android `libCoreFP.so` staging**:
   ```sh
   python3 tools/ios27/corefp-helper/stage-corefp.py --from-apk /path/to/apple-music.apk
   export COREFP_LIB_DIR="$PWD/build/cache/corefp"
   ```

3. **Optional APNs client certificate**:
   Run `tools/ios27/apple-auth-compat/tools/mint_macos_apns_identity.sh` on a Mac and pass
   `APNS_IDENTITY_P12=/path/to/apns_identity.p12` to `87-apple-auth.sh`.

## What the store hooks say on the console (`HAKIOS_REPORTS=1`)

`libscion_store.dylib` (`tools/ios27/appstore/src/inject_store.c`) runs in five store processes (appstored,
itunesstored, amsaccountsd, amsengagementd, jetpackassetd) and each used to print a full report every 15 s for its first
ten minutes: on phone 1 (27.3, 20 December 2026) 2.4 MB of the 2.9 MB the console took in six minutes, 1.6 MB of it the
lists of unfinished promises. It is quiet by default now: each process prints its numbers once, at one minute (the `KEY`
lines, hooks `NOT TAKEN`, the entered/returned counters); the lists (promises, tasks, bag keys, errors, threads,
selectors and classes) and the report every 15 s come back with a line `HAKIOS_REPORTS=1` in `/var/hakios-store.conf`
(or the process environment), read once per process: write the line, kill the daemon. What a report does besides
printing (hooks tried again for classes loaded late, prerequisites resolved) still happens every 15 s either way, and
event lines (errors as they are made with `HAKIOS_TRACE_ERRORS=1`, steps with `HAKIOS_TRACE_STEPS=1`) are unchanged.

## App Store downloads and FairPlay (`cryptid=1`)

Stock App Store downloads are FairPlay-encrypted (`LC_ENCRYPTION_INFO_64` with `cryptid=1`) and
require Apple's kernel `FairPlayIOKit` + Secure Enclave UID key to decrypt executable pages on
fault. Without SEP hardware, FairPlay-encrypted binaries fail page decryption cleanly (SIGBUS
via the `vm_apple_protect` fix rather than hanging).

To install and run third-party apps on iOS 27, install decrypted IPAs using AppSync:

```sh
/usr/libexec/unixnu-appinst /path/on/device/Example.ipa
```

## Our own App Store pages, from source lists (`STORE_PAGES=1`)

Apple's own pages do not load on this port: the App Store app shows its tab bar and a loading view. As an option, the
app can show pages of ours instead, made from **source lists the owner adds** (the AltStore / SideStore JSON format:
`name`, `bundleIdentifier`, `downloadURL`, ...). This is ios-hyper's `storepages`
([melvincarroz/ios-hyper](https://github.com/melvincarroz/ios-hyper), `components/store/storepages.m` at `aae0eb9`),
ported as `tools/ios27/appstore/src/inject_storepages.m` (`libscion_storepages.dylib`) with its Apple catalogue taken out.

- **What it shows:** a tab bar of its own over the App Store app: Today, Games, Apps (the sources' apps), Sources (add,
  remove, open a list), Search (the sources' apps by name, developer, bundle id). An app has a page with GET.
- **What GET does:** downloads the IPA at the source's `downloadURL` and installs it with LaunchServices' own
  `installApplication:withOptions:error:` in the App Store app (AppSync in `installd` takes an IPA Apple did not sign).
- **What it does not do:** it asks nothing of Apple (no charts, lookup, search or app pages), has no Apple ID sign-in,
  runs no ipatool, and decrypts nothing. ios-hyper's GET for an Apple chart app (ipatool, then a FairPlay decryption on
  the phone), its installer daemon and its account sign-in were **not** ported, and will not be. An IPA that is still
  FairPlay-encrypted installs and does not run (see the next section).
- **No source is built in.** The list starts empty; add only sources whose apps you may install (your own builds,
  open-source apps, apps their developers distribute as IPAs).
- **The switch:** off by default, because the pages cover Apple's own should those ever load. `STORE_PAGES=1` given to
  `88-appstore.sh` writes `HAKIOS_STORE_PAGES=1` to `/var/hakios-store.conf`; `libscion_store.dylib` then loads the
  library in the App Store app only. It is loaded from the store library, not the kernel's injection list, so a
  root image is enough: no new boot image.
- **State (20 December 2026):** builds; **not yet run on a phone**. Log lines start `hakios: storepages:`.

ios-hyper's notes on three faults were read for the S9 and none applies: Apple's `fairplayd` is not started here
(`scion-fairplayd` stands in and is started once), `locationd` starts once and is not held, and the clock does not
start in 1970 (the kernel's `sweetepoch=`). It does start at the BOOT image's date, though, days behind until
`timed` hears from the network: [CLOCK.md](CLOCK.md) has the floor that the root now carries.

## Licences

- `tools/ios27/apple-auth-compat/`, `tools/ios27/corefp-helper/`, `tools/ios27/apple-compat-suites/`:
  BSD-2-Clause-Patent (UniXNU contributors), with pinned MIT `apple-auth` and Apache-2.0/GPL-2.0 MbedTLS fetched at build time.
- `tools/ios27/appsync/`: GPL-3.0-or-later (`AppSync.m`, `Signing.m`, `appinst.m`) with Procursus `ldid`, OpenSSL, and `libplist` fetched at build time.
- `tools/ios27/appstore/src/`: APSL-2.0 (HakiOS contributors); `tools/ios27/appstore/sapd/`: MIT (HakiOS contributors).
- `tools/ios27/appstore/src/inject_storepages.m`: from ios-hyper (`components/store/storepages.m` at `aae0eb9`), whose `NOTICE.md` has each file of `components/` keep the licence of where it came from and names HakiOS's APSL-2.0 for what came from its user space; the file itself states no licence. Taken as APSL-2.0 (`LICENSE.APSL`); **to verify** with ios-hyper's author.
- `tools/ios27/apple-services/`, `tools/ios27/appstore/build.sh`, `tools/ios27/fullroot/steps.d/{75,76,87,88,89}-*.sh`: MIT-0.
