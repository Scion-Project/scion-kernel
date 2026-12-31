# The Galaxy S9's motion sensors on iOS 27

The S9's accelerometer and gyroscope (and its magnetometer, barometer, light and proximity sensors) sit behind the
sensor hub inside its Broadcom BCM4775 GNSS chip. `SENSORS.md` of the device's repository (`devices/starlte/`)
has the hardware and the protocol, and the iOS 16.5 line's run. This page is what the ios-27 tree adds, what was seen on
a phone on 12 November 2026, and what is still open.

## The pieces

| Piece | Where | Switched on by |
|---|---|---|
| the hub's driver (the 16.5 line's, shared) | `drivers/input/ssp/`: `hakios.ssp.c` (the bring-up and the hub thread) and the files beside it, one job each (`hakios.ssp_internal.h` lists them), `hakios.bcm_shub.h`, the SPI master `drivers/soc/exynos/hakios.exynos_spi.c`: copied into the tree by `profiles/ios-27.copy`, which adds the new `.c` files to `bsd/conf/files` | `shub=6` |
| its place in the tree | the fork (`Scion-Project/xnu`): `bsd/conf/files`, `bsd/sys/hakios.sensors.h`, `bsd/sys/hakios.exynos_spi.h`, the call in `IOKitBSDInit.cpp`, the PMIC's registers through `starlte_pmic_read/write` | |
| the hub's firmware | not in any repository (below); the fork's `bsd/dev/starlte_fw.c` hands it to the driver from the device tree | `tools/ios27/adt-firmware.py` when the image is packed |
| the accelerometer and the gyroscope for iOS | the fork's `iokit/Kernel/arm/hid/SweetHIDSensors.cpp`: two HID event services of Apple's vendor page (0xFF00, usages 3 and 9), fed through `hakios_ssp_tap()`, which since the Pixel 10's sensors is every phone's (`drivers/input/sensors/hakios.sensor_feed.c`) | `shub_hid=3` |
| the light, proximity, magnetometer and barometer for iOS | the same file: four more services (below), with the units and the rules in `drivers/input/ssp/sensors/hakios.shub_hid.h`, which `profiles/ios-27.copy` puts beside it | `shub_hid=0x10`, `0x20`, `0x40`, `0x80` |
| the device's orientation | `tools/ios27/sensors/orientation.c`, a library in backboardd (`/usr/lib/o.dylib`), put on the root by the root build's step `90-sensors` | `;/usr/lib/o.dylib,backboardd` in `sweetinject=`, which `make-boot-image.sh` adds from the root build's record |

Nothing of this runs without its argument: no `shub=`, nothing mapped or powered; no `shub_hid=`, no HID services; the
library does nothing when `/dev/hakios-sensors` is not there, and is not loaded at all unless `sweetinject=` names it.

## The firmware

The hub runs a RAM image that the driver loads through the chip's ROM at every boot (`bcm_sensorhub_a1.bin`, 413864
bytes). It is Broadcom's and Samsung's and is kept, unchanged, in the S9's device repository (since 20 Dec 2026):
`devices/starlte/tools/fetch-firmware.sh` checks it against `SHA256SUMS`, and can make it again from your own copy or
from the pinned public tree
(`devices/starlte/firmware/sensorhub/README.md`).

On the 16.5 line it travels in the small image's `fw/` directory. An ios-27 boot image has no RAM disk, and the hub is
loaded before there is a root, so it travels in the device tree instead. `tools/ios27/s9/make-boot-image.sh` does this by
default since 17 November: it fetches the file and checks it (`tools/ios27/fullroot/firmware.sh`, as the root build does), stops
if it is missing or wrong, and adds it (`--firmware none`: an image without it, and then no sensors). By hand:

    tools/ios27/adt-firmware.py PLAIN.adt WITH-FW.adt devices/starlte/firmware/sensorhub/bcm_sensorhub_a1.bin

adds a node `/scion-firmware` with one property for each file (the property's name is the file's name), and the image
is packed with `WITH-FW.adt`. The kernel's `hakios_image_file("fw", NAME)` (the fork's `starlte_fw.c`) answers from the
flat tree, which stays in memory. Keep such an image private: the firmware is not ours to pass on.

## Boot arguments

`shub=`, `shub_sensors=`, `shub_ms=` and the others are the 16.5 line's ([boot-args.md](../boot-args.md)). New with this work:

| Argument | Does |
|---|---|
| `shub_say=N` | every N seconds two lines: the accelerometer's mean (counts and mm/s2) and the gyroscope's (counts and thousandths of a degree a second), the samples, the longest step between two, and how far the gyroscope says the phone has turned |
| `shub_selfread=N` | 30 s after the boot, `/dev/hakios-sensors` read for N seconds from inside the kernel, as a program would: each sensor's rate, the longest step, what the queue lost. `sysctl kern.hakios.sensors_selfread=N` again |
| `shub_hid=N` (the fork) | 1 the accelerometer's HID service, 2 the gyroscope's, 4 send from the start instead of waiting for a client's `ReportInterval`, 8 log what the event system sets, 0x10 the ambient light sensor's, 0x20 the proximity sensor's, 0x40 the magnetometer's, 0x80 the barometer's |

A line of text written to `/dev/hakios-sensors` is put in the kernel's log with the writer's name; the orientation
library says what it does that way, so it shows on the USB console.

## Units

The hub gives Android's frame: x to the right of the screen, y to its top, z out of it. iOS's frame is the same with
the accelerometer's sign turned (lying face up: Android +1 g on z, iOS -1 g).

- Accelerometer: `range / 32768` g a count; the hub's range is 8 g, so 4096 counts are 1 g.
- Gyroscope: a count is a thousandth of the chip's 35 mdps step at its 1000 dps range: 28571 counts are one degree a
  second. The hub says so itself in its log (`Sensor_Gyro-5,-29,14,-0.003,-0.018,-0.009`: steps and rad/s, beside
  `SSP Gyro Send 1 1 4465 -29150 14825`: the same sample in counts). `userland/src/inject.c` of the 16.5 line assumed
  16400 counts a degree a second, which is 1.74 times too fast; it is left as it was there (not run again on 16.5).
  The hub subtracts its own gyroscope calibration a few seconds after the start.

## Light, proximity, magnetometer and barometer (December 2026; not yet run on a phone)

The hub reads all four by default (`shub_sensors` 0x2b3; light, proximity and pressure every 200 ms, the magnetometer
every 20 ms), and their samples have reached `/dev/hakios-sensors` since November. The fork's `SweetHIDSensors.cpp`
now has a HID event service for each, every one behind its own bit of `shub_hid`. Each sensor's whole path (the hub's
bytes, the unit, the check, the event's value) is one header of `drivers/input/ssp/`: `hakios.ssp_light.h`,
`hakios.ssp_prox.h`, `hakios.ssp_mag.h`, `hakios.ssp_baro.h` (and `hakios.ssp_motion.h` for the accelerometer and the
gyroscope's counts), read both by the driver (`hakios.ssp_samples.c`) and by `SweetHIDSensors.cpp` through
`hakios.shub_hid.h`:

| Bit | Service | Event | Sent |
|---|---|---|---|
| 0x10 | ambient light, 0xFF00/0x04 | type 12; Level and Illuminance in lux, ColorTemperature in K when the hub's is 1000-20000 | at the first valid reading, then on a change of more than 5 % or more than 2 lux, or once a second; whether or not a client asked. `copyEvent` gives the last one (CoreBrightness asks so) |
| 0x20 | proximity, 0xFF00/0x08, `Placement` 1 | type 14; the Receiver bit (0x40) while something is near, 0 when not; level 0 | at the first valid reading, then on a change; whether or not a client asked |
| 0x40 | magnetometer, 0xFF00/0x0A | type 21; x, y, z in uT (16.16) | every sample while a client asked for reports (or with 4), as the motion sensors |
| 0x80 | barometer, HID sensor page 0x20, usage 0x31 (what locationd opens) | type 31; the level in kPa (16.16), a sequence number | the same |

**What auto-brightness needs of the light's service** (since 25 December 2026, from danstronics' Galaxy S9+; bit 0x100
of `shub_hid` gives the service as it was before, so `shub_hid=0x1f3` for a line that has 0xf3):
- The properties CoreBrightness reads before it follows a light sensor: `Placement`, `Orientation`, `SensorLocation`,
  `ALSSensorType`, the three integration times. The names, values and what each is for come from UniXNU's
  [QcomQshSensors](https://github.com/UniXNU/QcomQshSensors) (`QcomQshAlsHidCore.h`), read for the facts.
- An answer to `copyMatchingEvent`: the last event.
- Readings that keep coming. A hub that gives no sample while the light is steady left CoreBrightness half way to its
  level. The last reading is now given again once a second, for a minute at most. The S9's hub and the Pixel 10's sensor
  read five times a second, and where they do so nothing is given again.

The author saw the backlight at 255 for 20000 lux and at 131 for 300 lux (readings his console made up, on one S9+). When
the brightness never changes, turn Auto-Brightness off and on once: iOS then forgets what it learned from the slider.

The rule over all four: **a reading that is not one gives no event.**
- What is not a reading:
  - a lux the hub's unsigned field could not hold, or more than 200000;
  - a proximity byte that is neither 0 nor 1;
  - a pressure outside 300-1100 hPa;
  - a field axis beyond the chip's ±4900 uT, or an accuracy outside 0-3.
- Such a reading also drops the service's last event, so `copyEvent` answers nothing rather than an old value. The first
  three such readings are logged ("SWEET HID: the ... reading ... is not one").
- Nothing is sent before the first valid reading.

`tools/shub-hid-test.sh` (CI) checks the headers against the hub's own lines in `tools/shub-hid/recorded.txt`:
- all 28 recorded `Sensor_Baro-<raw>,<hPa>` lines agree with raw / 4096 to the hundredth;
- the console's last samples convert: 370 lux at 4430 K, far, 1011.14 hPa (101.11 kPa in the event), and 54.3 uT, which
  is the earth's field;
- invalid values give nothing, and the light's and the proximity's sending rules hold;
- no conversion overflows over the hub's whole range;
- each sensor's sample taken apart from bytes gives its fields: little-endian, signed where the hub's field is, each at
  its offset, and the accelerometer's and gyroscope's counts become mm/s2 and mdps as the driver logs them;
- 26 copies of the headers, each with one decoder, conversion or rule broken on purpose (the pressure in hPa or Pa, a
  range not checked, a negative lux taken, the magnetometer at 0.15 uT, the gyroscope read as s16, the samples read
  big-endian, ...), must each fail.

The barometer's reader on iOS 27 is locationd (its `CLPressure`, read in the 24B156 binary): it opens HID page 0x20 /
usage 0x31 only on a phone whose capabilities list a barometer (the iPhone12,1 identity does), sets a report interval
("Setting pressure batch interval to: N us" in its log), takes events of type 31 and uses the event's level, unscaled,
as kilopascals: everything else that feeds the same buffers is in kPa, and CoreMotion's `CMAltitudeData.pressure` is
kPa. So the event carries kPa, not the hPa the hub prints.

What is not known yet:
- **The magnetometer's scale.** 0.015 uT a count is inferred: the field's size comes out as the earth's (54 uT here, 51
  in 16.5's notes), and at the chip's own 0.15 uT a count it would be ten times that. It has not been checked against a
  compass.
- The hub's accuracy (0-3) is checked but not carried: the compass event has no field for it.
- Which of iOS 27's clients open the four services, and whether auto-brightness follows the light, is for the phone
  (below).

### The light service holds the first display back (20 Dec 2026)

With the light's service (0x10) on, CoreBrightness in backboardd waits 5-7 s between its last backlight question
(`SWEET BACKLIGHT: asked for DisplayID`, then `pab-scaler-index`) and the panel's `SWEET FB: display on`; without
it, 0-3 s. Measured on every backboardd start in the 16-19 Dec console logs: 19 of 19 with the service at 5-7 s, 121 of
121 without at 0-3 s (the 18 Dec 17:43Z change to `shub_hid=243` is the line between them). Those seconds are on
backboardd's main thread while the window server starts, so chronod's 5 s wait for the displays runs out and it aborts
(`CRASH chronod[...] sig 6`, 0xfb294002) on every cold boot.
- The S9 line therefore has `shub_hid=227` (0xe3): proximity, magnetometer and barometer stay, the light goes.
- What CoreBrightness waits for is not known yet. Its first-sample and ALS-arrival paths both carry 5 s timeouts
  (`-[BLControl waitForALSArrival]` waits only when no 0xFF00/4 service is found, and ours is found). A spindump of
  backboardd's first 16 s on a boot with `shub_hid=243` names it; the light comes back once that is fixed.

### Phone test needed

Nothing here needs the owner: the services only report.
1. Boot with `shub=6 shub_hid=0x33`: the motion pair, light and proximity.
   - Expect "SWEET HID: ambient light sensor registered (page 0xff00 usage 4; shub_hid=0x33)", then "... proximity
     sensor registered (page 0xff00 usage 8 ...)".
   - Within a second or two of the boot, expect "SWEET HID: the ambient light sensor's first event (L C 0 0 from the hub;
     N clients)" and "the proximity sensor's first event (0 ADC 0 0 ...)".
   - On the USB console, `sensors` shows the same light and proximity samples. The lux in the event line must be the
     console's lux; it is never another number.
2. Turn Auto-Brightness on (Settings > Accessibility > Display & Text Size). Cover the sensors at the top of the screen,
   beside the earpiece, for 5 s, then uncover them: the backlight should dim, then come back.
   - backboardd's and CoreBrightness's log lines say whether they took the service.
3. Proximity: hold a hand over the top of the screen. `sensors` should say NEAR, and the SpringBoard log should show a
   proximity change. (The screen blanks only during a call.)
4. Add 0x40 and 0x80 (`shub_hid=0xf3`) and open Compass. Expect "the magnetometer's reports on" when Compass
   starts, and a heading that turns with the phone. "the barometer's reports on" should come when locationd starts
   (it asks for reports itself); if it never comes, no client opened that service: note it here. Barometer check: the
   console's `sensors` pressure (hPa) divided by ten is the event's level in kPa, 95-105 at most places.

Safety stop: none needed, nothing is driven. To take a service away, drop its bit and reboot. An unknown fault in the
services: `shub_hid=3`, as before.

## Seen on the phone (12 November 2026, one Galaxy S9, iOS 27.0.1)

1. **The hub**: CHUB's domain on, LDO37 on (CTRL 0xEC), ASIC 004775b0, ROM 0004527c, the 452 writes in 3.2 s, the
   application's ROM 0006431f, WHOAMI 0x55, the sensors found 0x1fff07f6bf, firmware revision 21031900, range 8 g.
   The accelerometer with the phone standing on a long edge: -9675 -19 258 mm/s2 (gravity on -x), and after the phone
   was turned over, +x; in a hand, screen up: -775 3466 8997 (most on +z). The gyroscope at rest: 0, -5, -1 mdps.
2. **To user space**: 3114 samples read through `/dev/hakios-sensors` in 20.0 s; the accelerometer, the gyroscope and
   the magnetometer 50.0 a second each, no step longer than 20 ms, none lost, none out of order.
3. **iOS**: backboardd's event system opens both HID services. With the library, backboardd logs "Updating device
   orientation from CoreMotion to: landscapeLeft (3)" and "Sending orientation: landscapeLeft (3) event to
   SpringBoard"; SpringBoard: "[EmbeddedPipeline][Accelerometer] did change device orientation to: Ll". With the phone
   in a hand the orientation went landscape left, face up, landscape left, face up as it was turned.
4. **The screen**: with Notes in front and the phone on its side SpringBoard turns the interface ("Active
   interface orientation changing from portrait (1) to landscapeRight (3)") and turns it back when the phone is
   upright again.
   - With the OpenGL ES compositor (no `sbgl=0`, backboardd not among the root's Metal clients) Notes is drawn in
     landscape on the panel, goes back to portrait and to landscape again. The way back was driven by the console's
     `sensors fake 0 4096 0 14` (nobody was at the phone to turn it); the landscape was the phone's real position.
   - With the Metal compositor, before the Metal bundle's turned textures, the turned interface was not drawn: the Metal plug-in refused the texture CoreAnimation
     asks for over the panel's surface (`BufferTexture(RowPitch { bytes_per_row: 3328, row_bytes: 7168 })`: a
     1792-pixel-wide target over the 832-pixel-wide portrait surface), sixty times a turn, and the panel keeps its last
     portrait picture until the interface is portrait again. That is the compositor's work, not the sensors'. The same
     day the bundle learnt to give CoreAnimation a turned texture (`frontend-turned`, a frontend change, in
     `tools/ios27/metal2` since 11 Dec; until then a patch `tools/ios27/metal/mk-bundle27.sh` applied), and Notes turned to landscape and back under the
     Metal compositor too ([METAL-ROTATION.md](METAL-ROTATION.md), "Seen"; the turns there were driven from the console's
     `sensors fake`).

## Why the library is needed

The iOS 27 root runs as an iPhone 11. For that model CoreMotion's `CLPlatformInfo::queryMotionCaps()` says the
orientation comes from the motion coprocessor, so `CLOrientationNotifier` opens the coprocessor's HID device and never
starts its own detector that works from the accelerometer (`CLOrientationDetector`). The S9 has no such coprocessor.
The library replaces `CMDeviceOrientationManager`'s `startDeviceOrientationUpdatesToQueue:withHandler:`,
`stopDeviceOrientationUpdates`, `deviceOrientationBlocking` and `isDeviceOrientationAvailable` in backboardd, and works
the orientation out from the accelerometer (the axis with more than 0.75 g, held for 300 ms), as `inject.c` does on 16.5.

Build and install: the root build does both (`tools/ios27/fullroot/steps.d/90-sensors.sh`, on by default,
`ENABLE_SENSORS=0` leaves it out; docs/ios27/INSTALL-S9.md, "The S9's features in the root"). It builds the library with
`tools/ios27/sensors/build.sh` (arm64, signed ad hoc), puts it at `/usr/lib/o.dylib` (mode 755) and records it in
`root-full.img.inject` beside the image, from which `tools/ios27/s9/make-boot-image.sh` writes the kernel's line:

    sweetinject=<the kernel's built-in three>;/usr/lib/o.dylib,backboardd

On a root that is already built: `sudo tools/ios27/fullroot/apply-step.sh IMG tools/ios27/fullroot/steps.d/90-sensors.sh`
(it makes `IMG.inject` again), then the boot image again with `--inject-record IMG.inject`. To remove it: the same with
`undo` at the end, and the boot image again (a line that names `o.dylib` on a root without it would stop backboardd).
The step has not been run on a phone; the library it installs is the one seen on the phone above.

## Open

- A turn by hand under the Metal compositor (the turns seen with turned textures were driven from the console); a turn
  by hand with an application in front (the turns by hand were on the home screen and in Settings, which do not turn on
  a phone of this size).
- An application reading raw values through CoreMotion: nothing on the test root asked for them (`ReportInterval` was
  never set on the services), so the events' units are checked only against the hub's own figures.
- The light, proximity, magnetometer and barometer services (above) have not run on a phone; the magnetometer's scale is
  a guess to be checked.
- The hub's record 0x0B (its gyroscope calibration, once after the start) is not parsed: one frame a boot is counted bad.
- The hub thread polls the hub's request pin every 4 ms (Samsung uses an interrupt).
