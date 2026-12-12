# The flashlight on iOS 27 (the Galaxy S9's rear LED, as a torch)

Status: code, unit-tested on a computer; **not yet run on a phone**. Off by default (`torch=` not given: nothing made,
mapped or written). A torch only: the camera's flash (the LED's 1.25 A strobe) is not driven, and cannot be from here.

## The parts

| Part | Where | What it does |
|---|---|---|
| The rules | `drivers/camera/exynos/hakios.s2mpb02_flash.h` (copied into the iOS 27 tree by `profiles/ios-27.copy`) | the S2MPB02 bits the torch may change and the values it may give them, the write helper that enforces it, the set-up sequence, the current and time limits; plain C |
| Their test | `tools/s2mpb02-flash-test.sh` (CI) | every address, register, mask and value against the list (no camera supply register, no flash current or timer, no torch above 60 mA); a write off it refused with no bus access; the set-up on a pretend chip changes the four torch fields and nothing else; dark after the limit, when hot, until asked anew |
| The driver | the fork's `bsd/dev/starlte_torch.c` (`torch=1`) | at start, before the camera driver: the S2MPB02's ID and torch bits, once; then `/dev/hakios-torch` drives only the pins (torch1 gpg2-4, flash1 gpg3-5 kept low) |
| The device tree | `tools/ios27/camera/adt-camera-flash.py` (run by `tools/ios27/s9/make-boot-image.sh` when the line has `torch=1`) | `/product/camera`'s `flash` copied from the donor tree: MobileGestalt's `camera-flash`, without which Control Centre offers no Flashlight |
| The camera device | `userland/src/camera_device.c` in `cam.dylib` (already there, root step 94-camera, `cam_s9=7`) | Control Centre's Flashlight sets the back stream's `TorchLevel`; the device writes it, in thousandths, to `/dev/hakios-torch` |

## The camera's PMIC

The S2MPB02 (I2C 0x59 on hsi2c@10920000) makes the cameras' supplies as well, and the camera driver
(`hakios.exynos_camera.c`, `cam_s9=N`) uses its controller without a lock. The torch driver therefore uses the bus once,
at start, in the same thread and before the camera driver is started (IOKitBSDInit), and never again. It writes only
FLED_CTRL1 (0x12) bits 7:6 and 3 to 0, FLED_CTRL2 (0x13) to Android's 0x38, FLED_CUR1 (0x14) bits 3:0 to the torch
current, and FLED_TIME1 (0x15) bits 3:0 to 0xF. Every change goes through `s2mpb02_flash_set_bits()`, is read first, written
with the other bits as read, and read back. After that the light is two pins of the SoC: a restart puts it out.

GPG2's data register also holds the camera sensor's reset (gpg2-5). Each driver changes its own bit with a read and a write.
The torch writes it only when its bit must change. A torch switched in the same instant as the camera sensor's reset could
undo the other's change. This is not seen, and is unlikely, but possible.

## Limits

- Current: fixed at start, `torch_ma=` 20, 40 or 60 mA (default 40; never above 60, Android's own flashlight on the S9).
  Any level iOS asks above 0 lights it at that current.
- On for at most `torch_max_s=` (default 30 s, 5-120), then dark until iOS asks anew.
- Dark at a battery of 45 °C or more (the charger driver's reading, `sweetchg=`), until asked anew. With no battery
  temperature (charger driver off), at most 30 s at a time whatever `torch_max_s=` says.
- The reset to recovery lowers both pins first (`starlte_torch_quiesce()`).

## Unverified until a phone run

- that the chip answers on the camera's bus settings this early in the boot, and takes the set-up;
- that iOS 27's MobileGestalt answers `camera-flash` from `/product/camera`'s `flash`, and that the N104AP donor has it;
- that Control Centre's Flashlight reaches the camera device's `TorchLevel` with `cam_s9=7` and cam.dylib on iOS 27
  (on iOS 16.5 it did, through the same device);
- the LED's brightness at 40 mA.

## Phone test

Needs a boot image with the merged kernel. The LED is bright: do not look into it.

1. **The kernel alone** (`torch=1`). Expected at boot:
   - `STARLTE TORCH: S2MPB02 id 0x..; FLED_CTRL1-TIME1 as found .. .. .. ..`
   - `STARLTE TORCH: set up for a torch of 40 mA (FLED_CTRL1-TIME1 now .. 38 .. ..); the bus not used again`
   - `STARLTE TORCH: /dev/hakios-torch: the flashlight for iOS, 40 mA, at most 30 s at a time, dark at 45 C`
   - from `make-boot-image.sh`: `adt-camera-flash: /product/camera flash from the donor (...)`

   From the console shell, as root:
   `printf '\350\003\000\000' > /dev/hakios-torch` (level 1000, little-endian). The LED lights; the console says
   `STARLTE TORCH: lit (level 1000 of 1000, 40 mA), at most 30 s`, then after 30 s `dark: on for its limit`.
   `printf '\000\000\000\000' > /dev/hakios-torch` puts it out at once (`dark (asked)`).
2. **Control Centre** (`torch=1 cam_s9=7`, root with step 94-camera). Open Control Centre. If the Flashlight button is
   there, tap it: the LED lights and the console has `the flashlight at 1000 of 1000` (cam.dylib) and `STARLTE TORCH: lit`.
   Tap it again: dark. Check the camera still streams (open Camera) after the torch was used.

**Safety stop**: a LED that stays lit past its limit, or a hot back: hold power + volume down (the pins are the SoC's;
the reset puts it out) and boot without `torch=`. A `set-up step N refused` / `bus error` line means no torch for the
run, by design: nothing more is written.
