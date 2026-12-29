# The Galaxy S9's fingerprint at the lock screen (development branch)

The saved finger on the reader opens the phone, with the screen on or dark. The work is jacobjjcc's
[s9-ios-fingerprint](https://github.com/jacobjjcc/s9-ios-fingerprint) (APSL-2.0 and MIT, `NOTICE`), ported here with changes. It is
a convenience of this port, not Apple's Touch ID: Settings calls it *Fingerprints*, and no application is told of a Touch ID sensor.

## Who does what

- `drivers/soc/exynos/hakios.exynos_tee.c` starts the phone's secure OS, powers the reader and asks Samsung's own fingerprint
  application, read from the phone's VENDOR partition, about each touch. Whose finger it is, is that application's answer alone.
- `iokit/Kernel/MiniAppleKeyStore.cpp` (`xnu/patches/s9-dev/finger-unlock.patch`) has the rules and the unlock. Only the driver can
  call it: no selector and no sysctl unlocks.
- `userland/src/inject_sb.c` hears of it when it has happened, lights a dark screen and opens the lock screen.
- `userland/src/touchid_settings.m` is the page in Settings: save a finger, delete it, the switch.
- `drivers/soc/exynos/hakios.exynos_srpmb.h`: the secure OS's reads of the flash's RPMB unit are passed on. Writes and key
  programming are refused, there and again in the flash driver. EFS is not touched.

## The keys: with and without a passcode

**With no passcode** the finger opens the screen and nothing else. A lock wipes no key then, so none is kept and none is put back.
This case is this tree's own (`fingerNoPasscodeMay()`). It is the one that was tried on the phone.

**With a passcode** a lock wipes the keys of classes A, B and P ([keystore.md](keystore.md)), and only the passcode brings them back.
For a finger to unlock, **a copy of them stays in the kernel's memory** while a finger may unlock, and the finger puts them back.
There is no Secure Enclave to keep them in, so against someone who can read the kernel's memory, a phone locked like this protects
them no better than an unlocked one. The copy is wiped the moment a finger may no longer unlock. To have none, turn the switch off in
Settings, or save no finger. The passcode is needed first:

- after a restart
- after five other fingers in a row, or while a wrong passcode's delay runs
- after 48 hours locked, or when it was not entered for 156 hours and no finger unlocked in the last 4
- after a new finger was saved, unless it was entered in the five minutes before

## What is kept

`/private/var/hakios-fp-finger` (the finger) and `/private/var/hakios-fp-calibration` (the reader's), root's alone, both sealed by the
secure OS of that phone. Do not pass them on. The logs have lengths and results, no picture and no template.

## Building

`CONFIG_HAKIOS_EXYNOS_TEE` and `CONFIG_HAKIOS_BCM4361_BT` (the reader's reset pin is on a chip of the Bluetooth driver's), and the patch:

```sh
xnu/apply.sh
git -C "$(python3 tools/os-profile.py get src)" apply "$PWD/xnu/patches/s9-dev/xnu-core.patch"
git -C "$(python3 tools/os-profile.py get src)" apply "$PWD/xnu/patches/s9-dev/finger-unlock.patch"
```

The boot arguments need `ufs=3` and `panel_sleep=1`: without the second the driver does not know that the screen is dark.

## Checked

| | |
|---|---|
| saving a finger in Settings, one SM-G960F | works |
| opening with it, no passcode, the screen on and dark | works |
| opening with a passcode set | not tried on a phone yet |
| the pop-up for applications, the test application of the original | not ported |
