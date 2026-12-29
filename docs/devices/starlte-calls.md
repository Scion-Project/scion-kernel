# Galaxy S9: calls under iOS 16.5 (development branch)

> **This phone cannot make emergency calls while it runs iOS here.** The driver refuses to dial 112, 911, 999 and the like, on
> purpose: nothing here has been tested for them. Keep another phone at hand.

December 2026, one SM-G960F (starlte) on Play (Poland). This branch is the whole working state, as used on that phone, on top
of `main`: for people who want to try it or take parts of it, not a pull request. Mobile data alone, cleaned up, is
the branch `s9-cellular-data` ([starlte-cellular.md](starlte-cellular.md)), which also describes the modem's start.

| | seen on the phone |
|---|---|
| a call made from the Phone app, a call received | both sides hear each other |
| the call screen over the lock screen: answer, decline, mute, speaker, keypad | works |
| the call's volume with the volume keys | works |
| keypad tones | heard on this phone; the other side of a mobile call did not hear them |
| mobile data, its switch in Settings, network selection, the status bar | works |
| SMS in the Messages app: sent, received (also in several parts), the notification on the lock screen | works |
| MMS, iMessage | not tried |
| emergency calls | refused by the driver |
| VoLTE | no: a call falls back to 3G |

## How a call gets its voice

The voice runs on ABOX's own CPU (VSS, part of the modem's image), not on the application cores. With that CPU off the modem
crashed as soon as a call's audio opened. What it took (`drivers/audio/abox/hakios.abox_fw.h`):

1. ABOX's firmware, "calliope", booted **before** the modem (`abox_fw=1`): VSS and the modem shake hands only in that order.
2. VSS's code at 0xF7900000 and its parameters (0xF9000000, seen by ABOX at 0xA1000000) mapped in ABOX's SysMMU.
3. What Android's audio HAL does at a call's start: the route (RDMA4 to SIFS0 to UAIF1; UAIF0 through NSRC1 to WDMA2), and the
   PCM open, buffer, parameters, prepare and trigger messages for both.
4. ABOX_CHANGE_GEAR answered with ABOX_CHANGED_GEAR.
5. The bottom amplifier off during a call: next to the main microphone, it sent the caller's own voice back.

## Building

ABOX's firmware is Samsung's and is not here. Take it from your own phone, then:

```sh
xnu/apply.sh
git -C "$(python3 tools/os-profile.py get src)" apply "$PWD/xnu/patches/s9-dev/xnu-core.patch"
git -C "$(python3 tools/os-profile.py get src)" apply "$PWD/xnu/patches/s9-dev/minisandbox-blastdoor.patch"   # SMS: BlastDoor's sandbox check
git -C "$(python3 tools/os-profile.py get src)" apply "$PWD/xnu/patches/s9-dev/finger-unlock.patch"   # the fingerprint and ext4: this branch does not link without it
tools/starlte-abox-firmware.sh DIR      # DIR: your phone's /vendor/firmware files
make kernel
```

then the image as in [starlte-cellular.md](starlte-cellular.md), with `cp_vdp=1 abox_fw=1 cs47l93_mic_vol=148 baseband=1`
besides the mobile data arguments. **Back up EFS first.** Do not pass on a kernel or an image you built: it holds Samsung's and
Apple's files.

Files and applications over the USB cable: [starlte-usb-files.md](starlte-usb-files.md).

**Working on it?** You do not have to flash for every change: [starlte-hot-swap.md](starlte-hot-swap.md) replaces a program on the
running phone over USB (`devsh=1`; root over the cable, so for development only).
