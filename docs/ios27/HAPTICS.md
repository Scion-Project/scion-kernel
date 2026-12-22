# Haptics on iOS 27 (the vibration motors of the Galaxy S9 and the Pixel 10)

What iOS plays becomes a request to a motor in one place, `drivers/haptic/hakios.haptic_request.h` (test:
`tools/haptic-request-test.sh`): how strong, for how long, when a run is cut and how long the rest is. Each chip has its
own limits for those rules and its own way to carry a request out. The Galaxy S9's is this page; the Pixel 10's is
[at the end](#the-pixel-10-cs40l27).

Status of the Galaxy S9's: code, unit-tested on a computer; **not yet run on a phone**. Off by default (`haptics=` not given: nothing made,
mapped or written).

## The parts

| Part | Where | What it does |
|---|---|---|
| The rules | `drivers/haptic/max77705/hakios.max77705_haptic.h` (copied into the iOS 27 tree by `profiles/ios-27.copy`) | the allow-list of MAX77705 bits the motor may change, the write helper that enforces it, strength, PWM duty and run-time limits; plain C |
| Their test | `tools/max77705-haptic-test.sh` (CI) | every address, register and mask against the allow-list; a write off the list refused with no bus access (the charger 0x69, the fuel gauge 0x36, the USB-C switch 0x25, every other register); duty never above 70 %; no run longer than the cut, a rest after each cut |
| The driver | the fork's `bsd/dev/starlte_haptic.c` (`haptics=1`) | `/dev/hakios-haptic`; the PWM (pwm@10510000 channel 1, pin gpp3-1), the boost (gpg1-7) and the MAX77705's haptic block (0x66: MAINCTRL1 bit 7, MCONFIG bits 7, 6, 1) |
| The registry entry | the fork's `iokit/Kernel/arm/hid/SweetHaptics.cpp` | `AHSFirmwareReadyNotifier` on IOResources (with `haptics=1` or `2`): iOS's haptic server (com.apple.audio.hapticd in audiomxd) waits for it |
| The device tree | `tools/ios27/haptics/adt-haptics-node.py` (run by `tools/ios27/s9/make-boot-image.sh` when the line has `haptics=1` or `2`) | `/product/haptics` copied from the donor tree: MobileGestalt's `DeviceSupportsClosedLoopHaptics`, by which iOS plays haptics as audio on the "Actuator" device |
| The audio side | `userland/src/audio_plugin.c` (already there, step 92-audio-bt) | the "Actuator" device; what iOS plays on it is written to `/dev/hakios-haptic` |

## The charger is the same chip

The MAX77705 is also the phone's charger (I2C 0x69), fuel gauge (0x36) and USB-C switch (0x25), on one bus with them
(`starlte_muic.c`, taken with `starlte_muic_bus_take()` for each change). The motor's driver changes two registers of
the chip's top block and only these bits: MAINCTRL1 (0x02) bit 7, MCONFIG (0x10) bits 7, 6 and 1. Every change is read,
written with the other bits as read, and read back; one that does not read back stops the motor for the run. Every
change goes through `max77705_haptic_set_bits()`, which refuses anything else before the bus is touched; the driver's
own bus write refuses any register but those two as well. No charger, gauge or switch register is read or written.

## Limits

- Strength: in proportion to the waveform's loudest sample, at least a floor a tap is felt at, at most the cap:
  `haptics_max=` (1-10000; default 6000, i.e. 62 % duty; 10000 = 70 %, Samsung's own maximum, never more).
- A run (iOS playing without a pause of 30 ms) is cut at `haptics_ms=` (20-1000 ms; default 500); the motor then rests
  as long, whatever iOS plays. The motor is never driven more than about half of any stretch of time once a run is cut.
- The boost (gpg1-7) is high only while the motor runs (`haptics_boost_hold=1`: held high from start, as iOS 16.5 did).
- The reset to recovery stops the PWM and lowers the boost first (`starlte_haptic_quiesce()`).

## Boot arguments

| Argument | Meaning |
|---|---|
| `haptics=1` | the motor |
| `haptics=2` | a dry run: `/dev/hakios-haptic` made, what iOS plays counted and logged once a minute ("would buzz"); nothing mapped, nothing on the bus, the motor never driven |
| `haptics_max=N` | strength cap, 1-10000 (default 6000) |
| `haptics_ms=N` | a run's cut, 20-1000 ms (default 500) |
| `haptics_boost_hold=1` | the boost held high from start |

## Test phones stay silent

The test phones sit on a desk in a family home. On 18 Dec scripted taps, keyboard tests and boots made the motor buzz,
and it was heard. Test and automation phones never drive the motor; only a user or demo image does. Three layers:

| Layer | Where | What it does |
|---|---|---|
| The image | `tools/ios27/s9/make-boot-image.sh` through `tools/ios27/s9/cmdline-haptics.sh` | every image is a test image unless it is made with **`USER_IMAGE=1`**: the line's `haptics=1` becomes `haptics=2` (the dry run: counted and logged, nothing mapped, the motor never driven). Same length, so the 607-byte limit is not touched. `--payload` with a line that has `haptics=1` is refused without `USER_IMAGE=1`. `tools/ios27/cmdline/starlte-rc.txt` keeps `haptics=1`, which is what a user image gets |
| The channel | `gate/channel/stage.sh` | refuses an image whose line has `haptics=1` (`STAGE-REFUSED`) unless `GATE_HAPTICS=1` |
| The running phone | `gate/lib/common.sh` `quiet_motor` | at every attach (once per boot of the phone) and right after every boot `lib/install.sh`, `channel/revert.sh` and `gate.sh --installed` wait for, before any button press: `sysctl -w kern.hakios.haptics=0` when the kernel has it; else, if `/dev/hakios-haptic` exists and is not mode 000, `chmod 000 /dev/hakios-haptic; killall audiomxd` (launchd starts audiomxd again as `mobile`, which can no longer open the motor; until the next boot). One `QUIET-MOTOR` mark line says what it did |

**`kern.hakios.haptics`** (the fork's `starlte_haptic.c`, from xnu #160; used once `fork_commit` in
`profiles/ios-27.conf` has it, the chmod/killall fallback until then):

| | |
|---|---|
| read | the mode now: 0 off, 1 the motor, 2 the dry run |
| `=0` | the motor stilled at once (by the motor's thread, which owns its registers; the write waits for it, 200 ms at most) and what iOS writes from then on dropped |
| `=2` | the dry run (EPERM on a boot without `haptics=`) |
| `=1` | the motor again, only on a boot that set it up (`haptics=1`); EPERM otherwise: a dry-run boot mapped nothing |

Each change prints one `STARLTE HAPTIC: kern.hakios.haptics=...` line.

The motor is not the only thing that buzzes: Samsung's bootloader and TWRP vibrate the phone at every power-on. So the
gate also refuses to reboot or flash between 21:00 and 08:00 Europe/Dublin unless `GATE_OWNER_DRIVING=1`
(`gate/lib/quiet-hours.sh`, gate/README.md "Quiet hours").

**A haptics leg** (the phone test below) is the only exception, and the owner must be there: an image made with
`USER_IMAGE=1`, staged and run with `GATE_HAPTICS=1` (`quiet_motor` then leaves the motor as booted and says so).
Afterwards the phone goes back to a test image.

`gate/tests/quiet_motor_test.sh` (check.yml; scion-ci/check-linux) checks it all on a fake phone: the commands sent in
each case, `GATE_HAPTICS=1` sending nothing, once a boot at attach, the boots the gate waits for, the line rewrite and
`stage.sh`'s refusal.

## Unverified until a phone run

- that iOS 27's audiomxd plays on the plug-in's Actuator device at all (the dry run, step 1 below, answers it);
- that the haptic server takes this `AHSFirmwareReadyNotifier` (by class or by name; it holds no properties);
- that iOS 27's MobileGestalt still answers `DeviceSupportsClosedLoopHaptics` from `/product/haptics`, and that the
  N104AP donor has that node (`adt-haptics-node` says so when it builds the image);
- that the boost may be switched with the motor (iOS 16.5 held it high from start: `haptics_boost_hold=1` if the motor
  is weak or late at the start of a tap).

## Phone test

Needs: a boot image with the merged kernel and the line below; the root with step 92-audio-bt (HakiosAudio.driver).
**The first run with `haptics=1` is only with the owner present**, the phone on a table, a hand ready on the power key.
Steps 2 and 3 need an image made with `USER_IMAGE=1` and `GATE_HAPTICS=1` for any gate script ("Test phones stay
silent" above); step 1 is what every test image boots.

1. **Dry run, no owner needed** (`haptics=2`). Expected console lines at boot:
   - `STARLTE HAPTIC: haptics=2, a dry run: /dev/hakios-haptic counts what iOS plays; ...`
   - `STARLTE HAPTIC: /dev/hakios-haptic made (dry run)`
   - `STARLTE HAPTIC: AHSFirmwareReadyNotifier published (haptics=2): the haptic server may start`
   - from `make-boot-image.sh`: `adt-haptics-node: /product/haptics from the donor (...)`

   Then toggle the ring/silent switch in Control Centre, type on the keyboard, long-press an icon. Expected within a
   minute: `STARLTE HAPTIC: a minute: N writes from iOS, M runs would buzz (haptics=2), ...` with N > 0 (and from the
   plug-in `hakios: audio: the actuator plays: ...`). If N stays 0: iOS does not play on the Actuator; look for hapticd
   in the audiomxd log and for `ioreg -c AHSFirmwareReadyNotifier`. Nothing moves in this step.
2. **The motor, owner present** (`haptics=1 haptics_max=4000 haptics_ms=200`, low limits first). Expected at boot:
   `STARLTE HAPTIC: the motor for iOS: PWM 1270 ticks of 26000000 Hz a period, strength up to 4000 of 10000, runs cut
   at 200 ms, boost with the motor` (the tick count depends on the PWM's prescaler as the boot leaves it). No line with
   `refused`, `bus error` or `did not read back`. Then one tap (long-press an icon): a short buzz.
3. Then the defaults (`haptics=1`), and a long ring/vibrate pattern: each buzz cut at 500 ms with a rest.

**Safety stop**: a buzz that does not end, a hot motor, or any `STARLTE CHG` line that changes: hold power + volume
down (the reset stops the PWM: the pin and the boost are the SoC's), and boot without `haptics=`. Any
`STARLTE HAPTIC: ... refused` line is a bug in the driver and stops it for the run by itself.

## The Pixel 10 (CS40L27)

Status: written, tested on a computer; **not run on the phone**.

| Part | Where |
|---|---|
| The chip | `drivers/haptic/cs40l27/hakios.cs40l27.h` and `hakios.cs40l27_regs.h` (plain C; `tools/cs40l27-test.sh`): the list of writes ever made, waking, playing a wave, stopping, sleeping, the faults |
| The driver | `drivers/haptic/cs40l27/hakios.lga_haptic.c`: `/dev/hakios-haptic`, the reset pad, the policy |
| The bus | I2C bus 10 of `drivers/soc/lga/i2c/hakios.lga_i2c.c` (`lga_i2c=3`, with `lga_cpm=3` and `lga_gpio=2`) |

**What is there** (the phone's stock device tree, Google's factory image CP3A.261005.005): a Cirrus Logic CS40L27B at 0x43
on the I2C master at 0x3a331000 (bus 10, shared with the USB 2 repeater at 0x3e and NFC at 0x08, which are not spoken to);
its reset on lsioe pad 31, active low; its interrupt on the CPM's line 0x2a, not used; a trigger pin on lsioe pad 30, whose
waves the driver takes away. Google allows its boost 11 V and 2.5 A.

**What it plays.** Google's kernel loads the chip with a program and waves made for the phone. Those files are not free and
not here. Without them the chip runs the program in its ROM, which plays any of 39 waves by number and stops on command. So
a tap, a click and a buzz differ in strength and length only: iOS's own waveforms are not followed, and nothing holds the
motor to its resonance. The chip's one-time memory and its calibration are never touched.

**Limits.** The ROM has no gain that is known, so strength is a ceiling on the boost: 4.5 V (0) to 8 V (10000), at most 6.6 V
unless `lga_haptic_max=` says more; the boost coil held to 1.5 A; a wave stopped or started again after 100 ms; a run cut at
500 ms (`lga_haptic_ms=`, never over 1000) with as long a rest. A fault the chip reports (output shorted, too hot, a steady
voltage, the boost) or a message it does not take puts it in reset for the rest of the run.

**On by default.** The driver is only in the Pixel 10's kernels and needs no argument of its own, but the bus does: with no
`lga_i2c=3` it says so and touches nothing.

| Argument | Meaning |
|---|---|
| `lga_haptic=0` | off |
| `lga_haptic=1` | the motor for iOS: the default |
| `lga_haptic=2` | a dry run: what iOS plays counted, nothing on the bus. Also what `haptics=2`, a test image's, means here |
| `lga_haptic=3` | a look: the chip identified, woken and its limits read back; nothing played |
| `lga_haptic=4` | a tap, a click and a buzz at start, then as 1 |
| `lga_haptic_wave=N` | the ROM's wave, 0-38 (default 0) |

`kern.hakios.lga_haptic` (0, 1, 2) is the mode while the system runs. The gate's `quiet_motor` writes the S9's
`kern.hakios.haptics`, which changes nothing on this phone: a gate for the Pixel 10 has to write this one.

For iOS to play at all the line also needs `haptics=1` (or 2) for `AHSFirmwareReadyNotifier`, `/product/haptics` in the
device tree and HakiosAudio.driver, as on the S9; on the Pixel 10 `haptics=1` starts no motor of its own.

**The first run, owner present**: `lga_cpm=3 lga_gpio=2 lga_i2c=3 lga_haptic=3`. Expected: `lga_haptic: a CS40L27 (40a270)
revision b2: its ROM's program runs, ...`. Then `lga_haptic=4 lga_haptic_max=3000`: a line and a short buzz for each of the
three. **To stop it**: hold power and volume down.

**Unknown until then**: whether the chip's supplies are on when the kernel starts (the stock tree names no regulator, and
none is switched here); whether the boot loader leaves bus 10 free; which revision this phone has (A1, B0, B1 and B2 are
known, any other is left alone); what each ROM wave feels like, whether wave 0 lasts 100 ms, and whether a lower ceiling is
felt as weaker; what the chip does with a wave if the kernel stops while it plays: the reset pad is then left high.
